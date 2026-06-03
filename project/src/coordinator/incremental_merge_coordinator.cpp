#include "coordinator.h"
#include "incremental_merge_lrc.h"
#include <sys/time.h>
#include <thread>
#include <map>

namespace ECProject
{
  /**
   * RS到LRC的增量合并实现
   * 将两个RS(k,m)条带合并成一个LRC(2k,2,m-1)条带
   * 全局校验块只使用 P1..P_{m-1} 增量计算（跳过 P0，避免跨集群开销）
   */
  void Coordinator::rs_to_lrc_incremental_merge(
      MergeResp& response,
      MergePerformanceStats& perf_stats)
  {
    struct timeval start_time, end_time, step_start, step_end;
    gettimeofday(&start_time, NULL);
    
    std::cout << "\n========================================\n";
    std::cout << "Starting RS to LRC Incremental Merge\n";
    std::cout << "========================================\n\n";
    
    // 初始化统计
    perf_stats.num_stripes_merged = 0;
    perf_stats.merge_bandwidth = 0;
    perf_stats.merge_compute_time = 0;
    perf_stats.merge_cross_cluster_count = 0;
    perf_stats.merge_cross_cluster_blocks = 0;
    perf_stats.num_deleted_blocks = 0;
    
    std::cout << "Merge encoder: IncrementalMergeLRC will be created for each merged stripe\n\n";
    
    int total_merge_groups = merge_groups_.size();
    int merge_group_idx = 0;
    std::vector<std::vector<unsigned int>> new_merge_groups;
    
    // 获取原始RS参数（用于合并后更新ec_schema_）
    int orig_rs_k = 0;
    int orig_rs_m = 0;
    
    // 遍历每个合并组
    for (auto& merge_group : merge_groups_) {
      std::vector<unsigned int> s_merge_group;
      std::cout << "Processing merge group " << ++merge_group_idx 
                << "/" << total_merge_groups << "\n";
      
      int group_size = merge_group.size();
      my_assert(group_size % 2 == 0);  // 必须是偶数条带
      
      // 两两合并
      for (int i = 0; i < group_size; i += 2) {
        gettimeofday(&step_start, NULL);
        
        unsigned int stripe1_id = merge_group[i];
        unsigned int stripe2_id = merge_group[i + 1];
        
        std::cout << "  Merging Stripe " << stripe1_id 
                  << " + Stripe " << stripe2_id << "\n";
        
        Stripe &stripe1 = stripe_table_[stripe1_id];
        Stripe &stripe2 = stripe_table_[stripe2_id];
        
        // 检查条带是否有效
        if (stripe1.ec == nullptr) {
          std::cerr << "ERROR: stripe1.ec is nullptr!" << std::endl;
          continue;
        }
        if (stripe2.ec == nullptr) {
          std::cerr << "ERROR: stripe2.ec is nullptr!" << std::endl;
          continue;
        }
        
        int k = stripe1.ec->k;
        int m = stripe1.ec->m;
        if (orig_rs_k == 0) { orig_rs_k = k; orig_rs_m = m; }
        
        // 步骤1: 确定校验集群
        // 两条带应该共享同一个校验集群
        // 注意：当 b = k % m > 0 时，P0 在剩余组集群（非校验集群）
        // 我们使用 P1 的位置来确定校验集群（P1 一定在校验分区）
        unsigned int parity_cluster_id = UINT_MAX;
        
        // 使用 p1 的位置来确定校验集群（p1 一定在校验分区）
        unsigned int p1_node = stripe1.blocks2nodes[k + 1];
        parity_cluster_id = node_table_[p1_node].map2cluster;
        
        std::cout << "    Parity cluster ID: " << parity_cluster_id 
                  << " (determined by p1 location)\n";
        
        // 步骤2: 创建新的合并条带
        Stripe merged_stripe;
        merged_stripe.stripe_id = cur_stripe_id_++;
        merged_stripe.block_size = ec_schema_.block_size;
        // 为每个合并后的条带创建独立的LRC编码器副本
        merged_stripe.ec = new IncrementalMergeLRC(k, m);
        
        // 数据块: 保留所有12个数据块
        for (int j = 0; j < k; j++) {
          merged_stripe.blocks2nodes.push_back(stripe1.blocks2nodes[j]);
          merged_stripe.block_ids.push_back(stripe1.block_ids[j]);
        }
        for (int j = 0; j < k; j++) {
          merged_stripe.blocks2nodes.push_back(stripe2.blocks2nodes[j]);
          merged_stripe.block_ids.push_back(stripe2.block_ids[j]);
        }
        // 合并对象列表（只插入一次）
        merged_stripe.objects.insert(merged_stripe.objects.end(),
                                   stripe1.objects.begin(),
                                   stripe1.objects.end());
        merged_stripe.objects.insert(merged_stripe.objects.end(),
                                   stripe2.objects.begin(),
                                   stripe2.objects.end());
        
        std::cout << "    Data blocks preserved: " << (k * 2) << "\n";
        
        // 步骤3: 局部校验块 (复用旧的p0) - 必须在块 14-15 位置
        // l1 = s1_p0 (保持在 stripe1 的数据集群)
        merged_stripe.blocks2nodes.push_back(stripe1.blocks2nodes[k]);
        merged_stripe.block_ids.push_back(stripe1.block_ids[k]);
        
        // l2 = s2_p0 (保持在 stripe2 的数据集群)
        merged_stripe.blocks2nodes.push_back(stripe2.blocks2nodes[k]);
        merged_stripe.block_ids.push_back(stripe2.block_ids[k]);
        
        std::cout << "    Local parity blocks (reused): 2\n";
        std::cout << "      l1 = stripe1_p0 (block " << stripe1.block_ids[k] << ")\n";
        std::cout << "      l2 = stripe2_p0 (block " << stripe2.block_ids[k] << ")\n";
        
        // 步骤4: 全局校验块 (增量计算) - 必须在块 16-17 位置
        // 收集旧的校验块信息
        IncrementalRecalPlan recal_plan;
        recal_plan.block_size = ec_schema_.block_size;
        recal_plan.parity_cluster_id = parity_cluster_id;
        recal_plan.rs_k = k;
        recal_plan.rs_m = m;
        
        // stripe1的校验块位置（只发送 P1..P_{m-1}，跳过 P0）
        for (int j = k + 1; j < k + m; j++) {
          unsigned int node_id = stripe1.blocks2nodes[j];
          Node &node = node_table_[node_id];
          recal_plan.stripe1_parity_info.push_back(
              std::make_pair(node.node_ip, node.node_port));
          recal_plan.stripe1_parity_ids.push_back(stripe1.block_ids[j]);
        }
        
        // stripe2的校验块位置（只发送 P1..P_{m-1}，跳过 P0）
        for (int j = k + 1; j < k + m; j++) {
          unsigned int node_id = stripe2.blocks2nodes[j];
          Node &node = node_table_[node_id];
          recal_plan.stripe2_parity_info.push_back(
              std::make_pair(node.node_ip, node.node_port));
          recal_plan.stripe2_parity_ids.push_back(stripe2.block_ids[j]);
        }
        
        // 新全局校验块的位置 (在校验集群中分配)
        // g = m-1，由 P1..P_{m-1} 增量计算得到
        int global_parity_count = m - 1;
        Cluster &parity_cluster = cluster_table_[parity_cluster_id];
        for (int j = 0; j < global_parity_count; j++) {
          unsigned int node_id = parity_cluster.nodes[(j + 10) % parity_cluster.nodes.size()];
          merged_stripe.blocks2nodes.push_back(node_id);
          merged_stripe.block_ids.push_back(cur_block_id_++);
          
          Node &node = node_table_[node_id];
          recal_plan.new_global_parity_info.push_back(
              std::make_pair(node.node_ip, node.node_port));
          recal_plan.new_global_parity_ids.push_back(cur_block_id_ - 1);
        }
        
        recal_plan.keep_g0_g1 = true;  // 默认保留前 g 个全局校验块
        
        if (IF_DEBUG) {
          std::cout << "    Global parity blocks (incremental): " << global_parity_count << "\n";
          std::cout << "      Computing g0";
          for (int j = 1; j < global_parity_count; j++) {
            std::cout << ", g" << j;
          }
          std::cout << " in parity cluster " << parity_cluster_id << "...\n";
        }
        
        // 跨集群传输次数统计
        // P0 不参与全局校验计算（只被复用为局部校验块），无需跨集群读取
        // P1..P_{m-1} 的跨集群传输取决于放置策略：
        //   共享校验集群（OPTIMAL_MERGE/STAGED_O/AGG）: 0
        //   不共享校验集群（DIS等）: 需要跨集群传输
        int cross_cluster_count = 0;
        {
          // 按集群分组统计不在校验集群的帮助块数
          std::map<unsigned int, int> help_cluster_blocks;
          for (int j = k + 1; j < k + m; j++) {
            unsigned int cid1 = node_table_[stripe1.blocks2nodes[j]].map2cluster;
            if (cid1 != parity_cluster_id) {
              help_cluster_blocks[cid1]++;
            }
            unsigned int cid2 = node_table_[stripe2.blocks2nodes[j]].map2cluster;
            if (cid2 != parity_cluster_id) {
              help_cluster_blocks[cid2]++;
            }
          }
          for (auto& [cid, block_num] : help_cluster_blocks) {
            if (ec_schema_.partial_decoding && global_parity_count < block_num) {
              cross_cluster_count += global_parity_count;
            } else {
              cross_cluster_count += block_num;
            }
          }
        }
        perf_stats.merge_cross_cluster_blocks += cross_cluster_count;
        if (IF_DEBUG) {
          std::cout << "    Cross-cluster transfers for this merge: " << cross_cluster_count
                    << "\n";
        }
        
        // 分布式派发: 按集群分组校验块，本地块由 main proxy 读，远程块由 help proxy 转发
        int num_parities = m - 1;  // P1..P_{m-1}
        
        // 分类: 哪些校验块在本地（parity_cluster），哪些在远程
        // help_cluster_map: remote_cluster_id -> HelpIncrementalRecalPlan
        std::map<unsigned int, HelpIncrementalRecalPlan> help_cluster_map;
        
        for (int j = 0; j < num_parities; j++) {
          // stripe1 P_{j+1}
          unsigned int cid1 = node_table_[stripe1.blocks2nodes[k + 1 + j]].map2cluster;
          if (cid1 == parity_cluster_id) {
            recal_plan.local_s1_indices.push_back(j);
          } else {
            auto& hp = help_cluster_map[cid1];
            hp.block_size = ec_schema_.block_size;
            hp.main_proxy_ip = parity_cluster.proxy_ip;
            hp.main_proxy_port = parity_cluster.proxy_port + SOCKET_PORT_OFFSET;
            hp.blocks_info.push_back(recal_plan.stripe1_parity_info[j]);
            hp.block_ids.push_back(recal_plan.stripe1_parity_ids[j]);
            hp.stripe_flags.push_back(1);
            hp.parity_indices.push_back(j);
          }
          
          // stripe2 P_{j+1}
          unsigned int cid2 = node_table_[stripe2.blocks2nodes[k + 1 + j]].map2cluster;
          if (cid2 == parity_cluster_id) {
            recal_plan.local_s2_indices.push_back(j);
          } else {
            auto& hp = help_cluster_map[cid2];
            hp.block_size = ec_schema_.block_size;
            hp.main_proxy_ip = parity_cluster.proxy_ip;
            hp.main_proxy_port = parity_cluster.proxy_port + SOCKET_PORT_OFFSET;
            hp.blocks_info.push_back(recal_plan.stripe2_parity_info[j]);
            hp.block_ids.push_back(recal_plan.stripe2_parity_ids[j]);
            hp.stripe_flags.push_back(2);
            hp.parity_indices.push_back(j);
          }
        }
        
        recal_plan.num_help_clusters = (int)help_cluster_map.size();
        
        // 发送增量重计算任务到校验集群
        std::string chosen_proxy = parity_cluster.proxy_ip +
            std::to_string(parity_cluster.proxy_port);
        
        gettimeofday(&step_end, NULL);
        double setup_time = step_end.tv_sec - step_start.tv_sec +
            (step_end.tv_usec - step_start.tv_usec) / 1000000.0;
        
        gettimeofday(&step_start, NULL);
        
        // 分布式并行派发: main + help RPCs
        auto lock_ptr = std::make_shared<std::mutex>();
        MainRecalResp resp;
        bool main_success = false;
        
        auto send_main = [this, &recal_plan, chosen_proxy, &resp, &main_success]() {
          auto recal_result = async_simple::coro::syncAwait(
              proxies_[chosen_proxy]->call<&Proxy::incremental_recal>(recal_plan)
          );
          if (!recal_result.has_value()) {
            std::cerr << "[Coordinator] RPC incremental_recal to proxy " << chosen_proxy
                      << " failed: " << recal_result.error().msg << std::endl;
          } else {
            resp = recal_result.value();
            main_success = true;
          }
        };
        
        auto send_help = [this](unsigned int cluster_id, HelpIncrementalRecalPlan help_plan) {
          std::string hp = cluster_table_[cluster_id].proxy_ip +
              std::to_string(cluster_table_[cluster_id].proxy_port);
          auto result = async_simple::coro::syncAwait(
              proxies_[hp]->call<&Proxy::help_incremental_recal>(help_plan)
          );
        };
        
        try {
          std::thread main_thread(send_main);
          std::vector<std::thread> help_threads;
          for (auto& [cid, help_plan] : help_cluster_map) {
            help_threads.emplace_back(send_help, cid, help_plan);
          }
          for (auto& t : help_threads) {
            t.join();
          }
          main_thread.join();
        } catch (const std::exception &e) {
          std::cerr << "[Coordinator] Exception during distributed incremental: " << e.what() << std::endl;
        }
        
        if (!main_success) {
          continue;
        }
        
        gettimeofday(&step_end, NULL);
        double compute_time = resp.computing_time;  // 使用真实的计算时间
        perf_stats.merge_compute_time += compute_time;
        
        std::cout << "    Computation time: " << compute_time << " s\n";
        
        // 步骤5: 删除多余的旧校验块
        // P0 已复用为局部校验块（保留），删除 P1..P_{m-1} 的旧副本
        std::vector<unsigned int> blocks_to_delete;
        for (int j = k + 1; j < k + m; j++) {
          blocks_to_delete.push_back(stripe1.block_ids[j]);
          blocks_to_delete.push_back(stripe2.block_ids[j]);
        }
        
        perf_stats.num_deleted_blocks += blocks_to_delete.size();
        
        std::cout << "    Deleted old parity blocks: " << blocks_to_delete.size() << "\n";
        
        // 验证合并后条带的完整性
        int expected_blocks = merged_stripe.ec->k + merged_stripe.ec->m;
        std::cout << "    Merged stripe validation:\n";
        std::cout << "      Expected blocks: " << expected_blocks << "\n";
        std::cout << "      blocks2nodes size: " << merged_stripe.blocks2nodes.size() << "\n";
        std::cout << "      block_ids size: " << merged_stripe.block_ids.size() << "\n";
        std::cout << "      objects size: " << merged_stripe.objects.size() << "\n";
        
        if ((int)merged_stripe.blocks2nodes.size() != expected_blocks) {
          std::cerr << "ERROR: blocks2nodes size mismatch!" << std::endl;
        }
        if ((int)merged_stripe.block_ids.size() != expected_blocks) {
          std::cerr << "ERROR: block_ids size mismatch!" << std::endl;
        }
        
        // 步骤6: 更新元数据
        stripe_table_[merged_stripe.stripe_id] = merged_stripe;
        // ec 
        merged_stripe.ec = nullptr;
        stripe_table_.erase(stripe1_id);
        stripe_table_.erase(stripe2_id);
        
        // 更新集群的条带索引
        for (auto& kv : cluster_table_) {
          kv.second.holding_stripe_ids.erase(stripe1_id);
          kv.second.holding_stripe_ids.erase(stripe2_id);
          kv.second.holding_stripe_ids.insert(merged_stripe.stripe_id);
        }
        
        // 更新对象表：将对象的条带引用从旧条带更新为新条带
        for (const auto& obj_key : merged_stripe.objects) {
          if (commited_object_table_.contains(obj_key)) {
            auto& obj_info = commited_object_table_[obj_key];
            // 移除旧条带引用
            obj_info.stripes.erase(
                std::remove(obj_info.stripes.begin(), obj_info.stripes.end(), stripe1_id),
                obj_info.stripes.end());
            obj_info.stripes.erase(
                std::remove(obj_info.stripes.begin(), obj_info.stripes.end(), stripe2_id),
                obj_info.stripes.end());
            // 添加新条带引用
            obj_info.stripes.push_back(merged_stripe.stripe_id);
          }
        }
        
        perf_stats.num_stripes_merged += 2;
        
        // 步骤7: 合并后迁移超限块
        if (ec_schema_.multistripe_placement_rule == STAGED_O && (k % m) > 0) {
          int migrations = ecwide_post_merge_migration(merged_stripe.stripe_id, m);
          perf_stats.merge_cross_cluster_blocks += migrations;
          if (migrations > 0) {
            std::cout << "    [STAGED_O Migration] Relocated " << migrations 
                      << " blocks from overloaded cl cluster\n";
          }
        }
        if (ec_schema_.multistripe_placement_rule == AGG) {
          int migrations = ecwide_post_merge_migration(merged_stripe.stripe_id, m);
          perf_stats.merge_cross_cluster_blocks += migrations;
          if (migrations > 0) {
            std::cout << "    [AGG Migration] Relocated " << migrations 
                      << " blocks from overloaded clusters\n";
          }
        }
        
        std::cout << "    ✓ Merge completed! New stripe ID: " 
                  << merged_stripe.stripe_id << "\n\n";
        
        s_merge_group.push_back(merged_stripe.stripe_id);
      }
      new_merge_groups.push_back(s_merge_group);
    }
    
    gettimeofday(&end_time, NULL);
    perf_stats.merge_total_time = end_time.tv_sec - start_time.tv_sec +
        (end_time.tv_usec - start_time.tv_usec) / 1000000.0;
    
    // 更新全局状态（与 rs_merge 保持一致）
    merge_groups_.clear();
    merge_groups_ = new_merge_groups;
    if (orig_rs_k > 0 && orig_rs_m > 0) {
      // 创建合并后的 LRC 编码器作为 ec_schema_ 的全局 EC
      ErasureCode *merged_ec = new IncrementalMergeLRC(orig_rs_k, orig_rs_m);
      ec_schema_.set_ec(merged_ec);
      ec_schema_.ec_type = AZURE_LRC;  // 合并后变为 LRC
    }
    ec_schema_.x = 1;  // 合并完成，x 变为 1
    merged_flag_ = true;
    
    response.merging_time = perf_stats.merge_total_time;
    response.computing_time = perf_stats.merge_compute_time;
    response.cross_cluster_transfers = perf_stats.merge_cross_cluster_blocks;
    response.cross_cluster_time = 0;  // 跨集群时间（未单独计时，包含在 merging_time 中）
    response.meta_time = 0;  // 元数据操作时间（已包含在 merging_time 中）
    
    std::cout << "========================================\n";
    std::cout << "Incremental Merge Completed!\n";
    std::cout << "  Total stripes merged: " << perf_stats.num_stripes_merged << "\n";
    std::cout << "  Total time: " << perf_stats.merge_total_time << " s\n";
    std::cout << "  Computation time: " << perf_stats.merge_compute_time << " s\n";
    std::cout << "  Cross-cluster transfers: " << perf_stats.merge_cross_cluster_blocks << " blocks\n";
    std::cout << "  Cross-cluster bandwidth: " << perf_stats.merge_bandwidth << " MB\n";
    std::cout << "  Deleted blocks: " << perf_stats.num_deleted_blocks << "\n";
    std::cout << "========================================\n\n";
  }
  
} // namespace ECProject
