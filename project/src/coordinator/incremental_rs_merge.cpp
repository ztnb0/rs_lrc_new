#include "coordinator.h"
#include "ec/rs.h"
#include <sys/time.h>

namespace ECProject
{
  /**
   * RS到RS的增量合并实现
   * 将两个RS(k,m)条带合并成一个RS(2k,m)条带
   * 使用增量计算方式生成新的m个校验块
   * 
   * 增量计算公式（基于Vandermonde矩阵）：
   * pi' = s1_pi ⊕ (base^k × s2_pi)  for i=0 to m-1
   * 其中 base = i+1, 在 GF(2^8) 中计算
   * 
   * 特别地：
   * p0' = s1_p0 ⊕ s2_p0                (系数 1^k = 1)
   * p1' = s1_p1 ⊕ (2^k × s2_p1)       (系数 2^k in GF(2^8))
   * p2' = s1_p2 ⊕ (3^k × s2_p2)       (系数 3^k in GF(2^8))
   * p3' = s1_p3 ⊕ (4^k × s2_p3)       (系数 4^k in GF(2^8))
   */
  void Coordinator::rs_to_rs_incremental_merge(MergeResp& response, int step_size)
  {
    struct timeval start_time, end_time, compute_start, compute_end;
    gettimeofday(&start_time, NULL);
    
    int x = ec_schema_.x;
    my_assert(step_size == 2);  // 目前只支持两个条带合并
    
    // 统计信息
    int t_cross_cluster = 0;
    double merging_time = 0;
    double computing_time = 0;
    
    std::cout << "[Incremental RS Merge] Starting merge process..." << std::endl;
    
    // 为每个合并组执行合并
    std::vector<std::vector<unsigned int>> new_merge_groups;
    for (auto& merge_group : merge_groups_) {
      int group_len = (int)merge_group.size();
      my_assert(group_len % step_size == 0);
      
      std::vector<unsigned int> s_merge_group;
      for (int mi = 0; mi < group_len; mi += step_size) {
        // 获取两个待合并的条带
        unsigned int stripe1_id = merge_group[mi];
        unsigned int stripe2_id = merge_group[mi + 1];
        Stripe &stripe1 = stripe_table_[stripe1_id];
        Stripe &stripe2 = stripe_table_[stripe2_id];
        
        int k = stripe1.ec->k;
        int m = stripe1.ec->m;
        size_t block_size = ec_schema_.block_size;
        
        std::cout << "[Incremental RS Merge] Merging stripe " << stripe1_id 
                  << " and " << stripe2_id << " -> RS(" << 2*k << "," << m << ")" << std::endl;
        
        // 创建新的合并后条带
        Stripe larger_stripe;
        larger_stripe.stripe_id = cur_stripe_id_++;
        larger_stripe.block_size = block_size;
        
        // 使用ec_factory正确初始化EC对象
        CodingParameters new_cp;
        stripe1.ec->get_coding_parameters(new_cp);
        new_cp.k = 2 * k;  // 合并后数据块翻倍
        larger_stripe.ec = ec_factory(ec_schema_.ec_type, new_cp);
        larger_stripe.ec->placement_rule = ec_schema_.placement_rule;
        
        // 根据放置策略生成分区
        if (ec_schema_.multistripe_placement_rule == ECWIDE && ec_schema_.ec_type == RS) {
          RSCode* rs_ec = dynamic_cast<RSCode*>(larger_stripe.ec);
          if (rs_ec) {
            rs_ec->partition_plan.clear();
            rs_ec->partition_ecwide();
          } else {
            larger_stripe.ec->generate_partition();
          }
        } else {
          larger_stripe.ec->generate_partition();
        }
        
        // 1. 复制数据块（位置不变）
        std::cout << "  Step 1: Copying " << 2*k << " data blocks (positions unchanged)" << std::endl;
        for (int i = 0; i < k; i++) {
          larger_stripe.blocks2nodes.push_back(stripe1.blocks2nodes[i]);
          larger_stripe.block_ids.push_back(stripe1.block_ids[i]);
        }
        for (int i = 0; i < k; i++) {
          larger_stripe.blocks2nodes.push_back(stripe2.blocks2nodes[i]);
          larger_stripe.block_ids.push_back(stripe2.block_ids[i]);
        }
        
        // 合并objects列表，避免重复（使用unordered_set去重）
        std::unordered_set<std::string> unique_objects;
        for (const auto& obj : stripe1.objects) {
          unique_objects.insert(obj);
        }
        for (const auto& obj : stripe2.objects) {
          unique_objects.insert(obj);
        }
        larger_stripe.objects.assign(unique_objects.begin(), unique_objects.end());
        
        // 2. 准备校验块信息
        // 在DATA_DISPERSED_PARITY_AGGREGATED策略下，两个条带的校验块都在同一个集群
        unsigned int parity_cluster_id = node_table_[stripe1.blocks2nodes[k]].map2cluster;
        unsigned int parity_cluster_id2 = node_table_[stripe2.blocks2nodes[k]].map2cluster;
        
        if (parity_cluster_id != parity_cluster_id2) {
          std::cerr << "[Error] Parity blocks are not in the same cluster! "
                    << "cluster1=" << parity_cluster_id << ", cluster2=" << parity_cluster_id2 << std::endl;
          my_assert(false);
        }
        
        std::cout << "  Step 2: Incremental computing " << m << " new parity blocks in cluster " 
                  << parity_cluster_id << std::endl;
        
        // 准备旧校验块信息
        std::vector<std::pair<std::string, int>> s1_parity_info;
        std::vector<unsigned int> s1_parity_ids;
        std::vector<std::pair<std::string, int>> s2_parity_info;
        std::vector<unsigned int> s2_parity_ids;
        
        for (int i = 0; i < m; i++) {
          unsigned int node_id1 = stripe1.blocks2nodes[k + i];
          Node &node1 = node_table_[node_id1];
          s1_parity_info.push_back(std::make_pair(node1.node_ip, node1.node_port));
          s1_parity_ids.push_back(stripe1.block_ids[k + i]);
          
          unsigned int node_id2 = stripe2.blocks2nodes[k + i];
          Node &node2 = node_table_[node_id2];
          s2_parity_info.push_back(std::make_pair(node2.node_ip, node2.node_port));
          s2_parity_ids.push_back(stripe2.block_ids[k + i]);
        }
        
        // 准备新校验块位置（复用原来的节点，位置不变）
        std::vector<std::pair<std::string, int>> new_parity_info;
        std::vector<unsigned int> new_parity_ids;
        
        for (int i = 0; i < m; i++) {
          // 复用stripe1的校验块位置
          unsigned int node_id = stripe1.blocks2nodes[k + i];
          larger_stripe.blocks2nodes.push_back(node_id);
          larger_stripe.block_ids.push_back(cur_block_id_++);
          
          Node &node = node_table_[node_id];
          new_parity_info.push_back(std::make_pair(node.node_ip, node.node_port));
          new_parity_ids.push_back(cur_block_id_ - 1);
        }
        
        // 3. 调用proxy进行增量计算
        Cluster &parity_cluster = cluster_table_[parity_cluster_id];
        std::string proxy_ip = parity_cluster.proxy_ip;
        int proxy_port = parity_cluster.proxy_port;
        
        gettimeofday(&compute_start, NULL);
        
        // 准备增量计算参数
        IncrementalRSRecalPlan recal_plan;
        recal_plan.block_size = block_size;
        recal_plan.parity_cluster_id = parity_cluster_id;
        recal_plan.rs_k = k;
        recal_plan.rs_m = m;
        recal_plan.stripe1_parity_info = s1_parity_info;
        recal_plan.stripe1_parity_ids = s1_parity_ids;
        recal_plan.stripe2_parity_info = s2_parity_info;
        recal_plan.stripe2_parity_ids = s2_parity_ids;
        recal_plan.new_parity_info = new_parity_info;
        recal_plan.new_parity_ids = new_parity_ids;
        
        // 调用proxy的增量计算接口
        std::string key = proxy_ip + ":" + std::to_string(proxy_port);
        auto &proxy_stub = proxies_[key];
        if (proxy_stub == nullptr) {
          proxy_stub = std::make_unique<coro_rpc::coro_rpc_client>();
          async_simple::coro::syncAwait(
              proxy_stub->connect(proxy_ip, std::to_string(proxy_port)));
        }
        
        auto rst = async_simple::coro::syncAwait(
            proxy_stub->call<&Proxy::incremental_rs_merge_parity>(recal_plan));
        if (rst.has_value()) {
          std::cout << "    [Proxy] Incremental parity computation completed!" << std::endl;
        } else {
          std::cerr << "    [Error] Incremental parity computation failed! Aborting merge..." << std::endl;
          // 合并失败，不要删除旧数据，也不要更新元数据
          continue;  // 跳过这次合并，继续下一组
        }
        
        gettimeofday(&compute_end, NULL);
        double t_compute = compute_end.tv_sec - compute_start.tv_sec + 
                          (compute_end.tv_usec - compute_start.tv_usec) * 1.0 / 1000000;
        computing_time += t_compute;
        
        std::cout << "    Incremental computation time: " << t_compute << "s" << std::endl;
        
        // 4. 删除旧校验块
        DeletePlan delete_plan;
        for (int i = 0; i < m; i++) {
          unsigned int node_id1 = stripe1.blocks2nodes[k + i];
          unsigned int node_id2 = stripe2.blocks2nodes[k + i];
          Node &node1 = node_table_[node_id1];
          Node &node2 = node_table_[node_id2];
          
          delete_plan.block_ids.push_back(stripe1.block_ids[k + i]);
          delete_plan.blocks_info.push_back(std::make_pair(node1.node_ip, node1.node_port));
          delete_plan.block_ids.push_back(stripe2.block_ids[k + i]);
          delete_plan.blocks_info.push_back(std::make_pair(node2.node_ip, node2.node_port));
        }
        
        // 调用proxy删除旧块
        auto del_rst = async_simple::coro::syncAwait(
            proxy_stub->call<&Proxy::delete_blocks>(delete_plan));
        
        // 5. 更新元数据
        cluster_table_[parity_cluster_id].holding_stripe_ids.insert(larger_stripe.stripe_id);
        for (int i = 0; i < 2*k; i++) {
          unsigned int node_id = larger_stripe.blocks2nodes[i];
          unsigned int cluster_id = node_table_[node_id].map2cluster;
          cluster_table_[cluster_id].holding_stripe_ids.insert(larger_stripe.stripe_id);
        }
        
        // 删除旧条带
        cluster_table_[parity_cluster_id].holding_stripe_ids.erase(stripe1_id);
        cluster_table_[parity_cluster_id].holding_stripe_ids.erase(stripe2_id);
        for (int i = 0; i < k; i++) {
          unsigned int node_id1 = stripe1.blocks2nodes[i];
          unsigned int node_id2 = stripe2.blocks2nodes[i];
          unsigned int cluster_id1 = node_table_[node_id1].map2cluster;
          unsigned int cluster_id2 = node_table_[node_id2].map2cluster;
          cluster_table_[cluster_id1].holding_stripe_ids.erase(stripe1_id);
          cluster_table_[cluster_id2].holding_stripe_ids.erase(stripe2_id);
        }
        
        // 保存stripe_id，因为move后larger_stripe会失效
        unsigned int new_stripe_id = larger_stripe.stripe_id;
        
        // 更新 object table
        std::unordered_set<std::string> updated_objects;
        for (auto& object : stripe1.objects) {
          auto& vec = commited_object_table_[object].stripes;
          vec.erase(std::remove(vec.begin(), vec.end(), stripe1_id), vec.end());
          if (updated_objects.find(object) == updated_objects.end()) {
            vec.push_back(new_stripe_id);
            updated_objects.insert(object);
          }
        }
        for (auto& object : stripe2.objects) {
          auto& vec = commited_object_table_[object].stripes;
          vec.erase(std::remove(vec.begin(), vec.end(), stripe2_id), vec.end());
          if (updated_objects.find(object) == updated_objects.end()) {
            vec.push_back(new_stripe_id);
            updated_objects.insert(object);
          }
        }
        
        stripe_table_[new_stripe_id] = larger_stripe;
        // 防止在 larger_stripe 析构时重复释放 EC 对象
        larger_stripe.ec = nullptr;
        stripe_table_.erase(stripe1_id);
        stripe_table_.erase(stripe2_id);
        
        s_merge_group.push_back(new_stripe_id);
        
        std::cout << "  Merged stripe " << new_stripe_id << " created successfully!" << std::endl;
      }
      new_merge_groups.push_back(std::move(s_merge_group));
    }
    
    merge_groups_ = std::move(new_merge_groups);
    
    gettimeofday(&end_time, NULL);
    merging_time = end_time.tv_sec - start_time.tv_sec + 
                   (end_time.tv_usec - start_time.tv_usec) * 1.0 / 1000000;
    
    response.computing_time = computing_time;
    response.merging_time = merging_time;
    // 当前增量 RS 合并未单独计时跨集群时间和元数据时间，这里显式置 0，避免未初始化
    response.cross_cluster_time = 0;
    response.meta_time = 0;
    response.cross_cluster_transfers = t_cross_cluster;
    
    std::cout << "[Incremental RS Merge] Summary:" << std::endl;
    std::cout << "  Total time: " << merging_time << "s" << std::endl;
    std::cout << "  Computation time: " << computing_time << "s" << std::endl;
    std::cout << "  Merged stripe groups: " << merge_groups_.size() << std::endl;
    
    // 暂时禁用详细调试输出，避免访问可能未完全初始化的数据结构
    // if (IF_DEBUG) {
    //   print_placement_result("After Incremental RS Merging:");
    // }
    std::cout << "[Incremental RS Merge] Placement updated successfully." << std::endl;
    
    // ECWide 策略：合并后需要迁移超出容错限制的数据块
    if (ec_schema_.multistripe_placement_rule == ECWIDE) {
      std::cout << "[ECWIDE] Starting post-merge migration..." << std::endl;
      int total_migrations = 0;
      for (auto& merge_group : merge_groups_) {
        for (unsigned int stripe_id : merge_group) {
          Stripe& stripe = stripe_table_[stripe_id];
          int migrations = ecwide_post_merge_migration(stripe_id, stripe.ec->m);
          total_migrations += migrations;
        }
      }
      response.cross_cluster_transfers += total_migrations;
      std::cout << "[ECWIDE] Post-merge migration completed. Total blocks migrated: " 
                << total_migrations << std::endl;
    }
  }
  
  /**
   * ECWide 合并后迁移
   * 检查 cl 集群中的块数是否超过 m，如果超过则迁移多余的数据块
   * 迁移时尽量将块放在同一个新集群，只有超过 m 个时才使用新集群
   * 
   * 返回迁移的块数（跨集群传输数）
   */
  int Coordinator::ecwide_post_merge_migration(unsigned int stripe_id, int m)
  {
    Stripe& stripe = stripe_table_[stripe_id];
    int k = stripe.ec->k;
    int n = (int)stripe.blocks2nodes.size();  // 总块数（数据+校验）

    // 记录需要实际迁移的数据块和节点
    std::vector<unsigned int> blocks_to_move;
    std::vector<unsigned int> src_nodes;
    std::vector<unsigned int> des_nodes;

    // 统计每个集群中的块数（按当前元数据）
    std::unordered_map<unsigned int, std::vector<int>> cluster_blocks;
    for (int i = 0; i < n; i++) {
      unsigned int node_id = stripe.blocks2nodes[i];
      unsigned int cluster_id = node_table_[node_id].map2cluster;
      cluster_blocks[cluster_id].push_back(i);
    }

    // 找出超出容错限制的集群，并决定要迁移哪些块
    // 注意：纯校验集群（不含数据块）不受限制，因为即使全部丢失也可从数据块重算
    for (auto& kv : cluster_blocks) {
      unsigned int src_cluster_id = kv.first;
      std::vector<int>& blocks = kv.second;

      if ((int)blocks.size() <= m) {
        continue;  // 不超限，无需迁移
      }

      // 检查是否为纯校验集群（所有块索引 >= k）
      bool has_data_block = false;
      for (int block_idx : blocks) {
        if (block_idx < k) { has_data_block = true; break; }
      }
      if (!has_data_block) {
        continue;  // 纯校验集群，无需迁移
      }

      int excess = (int)blocks.size() - m;
      std::cout << "[ECWIDE Migration] Cluster " << src_cluster_id
                << " has " << blocks.size() << " blocks, exceeds limit " << m
                << ", need to migrate " << excess << " blocks" << std::endl;

      // 优先迁移数据块，其次迁移除最后一个之外的校验块
      std::vector<int> blocks_to_migrate;
      for (int block_idx : blocks) {
        if (block_idx < k) {  // 数据块
          blocks_to_migrate.push_back(block_idx);
          if ((int)blocks_to_migrate.size() >= excess) break;
        }
      }
      if ((int)blocks_to_migrate.size() < excess) {
        for (int block_idx : blocks) {
          if (block_idx >= k && block_idx < k + m - 1) {  // 非最后一个校验块
            blocks_to_migrate.push_back(block_idx);
            if ((int)blocks_to_migrate.size() >= excess) break;
          }
        }
      }

      // 为这些块选择目标集群
      std::vector<unsigned int> available_clusters;
      // 先考虑已有块的集群
      for (auto& ckv : cluster_blocks) {
        if (ckv.first == src_cluster_id) continue;
        int current_count = (int)ckv.second.size();
        if (current_count < m) {
          available_clusters.push_back(ckv.first);
        }
      }
      // 再考虑当前没有该条带块的集群
      for (auto& ckv : cluster_table_) {
        if (cluster_blocks.find(ckv.first) == cluster_blocks.end() &&
            ckv.first != src_cluster_id) {
          available_clusters.push_back(ckv.first);
        }
      }

      int migrated = 0;
      size_t target_cluster_idx = 0;
      unsigned int current_target_cluster =
          available_clusters.empty() ? src_cluster_id : available_clusters[0];
      int blocks_in_current_target = 0;

      for (int block_idx : blocks_to_migrate) {
        if (available_clusters.empty()) {
          std::cerr << "[ECWIDE Migration] Warning: no available target clusters, "
                    << "skip remaining migrations." << std::endl;
          break;
        }

        // 当前目标集群已经达到 m 个块，切换到下一个目标集群
        if (blocks_in_current_target >= m) {
          target_cluster_idx++;
          if (target_cluster_idx < available_clusters.size()) {
            current_target_cluster = available_clusters[target_cluster_idx];
            blocks_in_current_target = 0;
          } else {
            std::cerr << "[ECWIDE Migration] Warning: No more available clusters!" << std::endl;
            break;
          }
        }

        Cluster& target_cluster = cluster_table_[current_target_cluster];
        if (target_cluster.nodes.empty()) continue;

        unsigned int old_node_id = stripe.blocks2nodes[block_idx];
        unsigned int new_node_id =
            target_cluster.nodes[blocks_in_current_target % target_cluster.nodes.size()];

        // 记录迁移计划（后续通过 Proxy::block_relocation 实际迁移数据）
        blocks_to_move.push_back(stripe.block_ids[block_idx]);
        src_nodes.push_back(old_node_id);
        des_nodes.push_back(new_node_id);

        // 立即更新 blocks2nodes，保持条带元数据与计划中的目标位置一致
        stripe.blocks2nodes[block_idx] = new_node_id;

        std::cout << "  Block " << block_idx << ": Node " << old_node_id
                  << " (C" << src_cluster_id << ") -> Node " << new_node_id
                  << " (C" << current_target_cluster << ")" << std::endl;

        blocks_in_current_target++;
        migrated++;
      }

      std::cout << "[ECWIDE Migration] Migrated " << migrated
                << " blocks from Cluster " << src_cluster_id << std::endl;
    }

    int total_migrations = (int)blocks_to_move.size();

    // 通过 Proxy 实际迁移数据块，保持物理位置与元数据一致
    if (total_migrations > 0) {
      RelocatePlan reloc_plan;
      reloc_plan.block_size = stripe.block_size;

      for (int i = 0; i < total_migrations; i++) {
        reloc_plan.blocks_to_move.push_back(blocks_to_move[i]);

        Node& src_node = node_table_[src_nodes[i]];
        reloc_plan.src_nodes.push_back(std::make_pair(
            src_node.map2cluster,
            std::make_pair(src_node.node_ip, src_node.node_port)));

        Node& des_node = node_table_[des_nodes[i]];
        reloc_plan.des_nodes.push_back(std::make_pair(
            des_node.map2cluster,
            std::make_pair(des_node.node_ip, des_node.node_port)));
      }

      unsigned int ran_cluster_id = (unsigned int)random_index(num_of_clusters_);
      std::string chosen_proxy = cluster_table_[ran_cluster_id].proxy_ip +
          std::to_string(cluster_table_[ran_cluster_id].proxy_port);

      try {
        auto resp = async_simple::coro::syncAwait(
            proxies_[chosen_proxy]->call<&Proxy::block_relocation>(reloc_plan));
        (void)resp;  // 当前只关心迁移次数，不关心时间
      } catch (const std::exception& e) {
        std::cerr << "[ECWIDE Migration] block_relocation RPC failed: "
                  << e.what() << std::endl;
      }
    }

    // 迁移完成后，基于最终 blocks2nodes 重新同步 holding_stripe_ids
    for (auto& kv : cluster_table_) {
      kv.second.holding_stripe_ids.erase(stripe_id);
    }
    for (int i = 0; i < n; i++) {
      unsigned int node_id = stripe.blocks2nodes[i];
      unsigned int cluster_id = node_table_[node_id].map2cluster;
      cluster_table_[cluster_id].holding_stripe_ids.insert(stripe_id);
    }

    return total_migrations;
  }
  
} // namespace ECProject
