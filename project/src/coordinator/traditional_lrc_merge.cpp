#include "coordinator.h"
#include "incremental_merge_lrc.h"
#include <sys/time.h>

namespace ECProject
{
  /**
   * RS到LRC的传统合并实现
   * 将两个RS(k,m)条带合并成一个LRC(2k,2,m-1)条带
   * 传统方法：复用P0为局部校验，从各集群收集所有2k个数据块，用LRC全局编码矩阵计算全局校验块
   * G_{t-1} = Σ_{j=0}^{2k-1} α_t^j * d_j,  t = 1,2,...,g
   * 
   * 与INCREMENTAL的区别：
   * - INCREMENTAL: 复用旧P0为局部校验，从旧P1..P_{m-1}增量计算全局校验（无需跨集群传数据块）
   * - TRADITIONAL_LRC: 复用旧P0为局部校验，收集所有数据块用LRC全局编码矩阵计算全局校验（需跨集群传数据块）
   */
  void Coordinator::rs_to_lrc_traditional_merge(MergeResp& response, int step_size)
  {
    struct timeval start_time, end_time;
    struct timeval m_start_time, m_end_time;
    my_assert(step_size == 2);  // 目前只支持两个条带合并

    int tot_stripe_num = int(stripe_table_.size());
    int stripe_cnt = 0;
    std::vector<std::vector<unsigned int>> new_merge_groups;
    int t_cross_cluster = 0;
    double merging_time = 0;
    double computing_time = 0;
    double meta_time = 0;
    double cross_cluster_time = 0;

    // 获取原始RS参数
    int orig_rs_k = 0;
    int orig_rs_m = 0;

    // 创建合并后的LRC编码器，用于proxy端重编码
    // 先从第一个条带获取参数（在循环中设置）
    ErasureCode *temp_ec = nullptr;

    for (auto& merge_group : merge_groups_) {
      int group_len = (int)merge_group.size();
      my_assert(group_len % step_size == 0);
      std::vector<unsigned int> s_merge_group;

      for (int mi = 0; mi < group_len; mi += step_size) {
        gettimeofday(&start_time, NULL);
        gettimeofday(&m_start_time, NULL);

        unsigned int stripe1_id = merge_group[mi];
        unsigned int stripe2_id = merge_group[mi + 1];
        Stripe &stripe1 = stripe_table_[stripe1_id];
        Stripe &stripe2 = stripe_table_[stripe2_id];

        int k = stripe1.ec->k;
        int m = stripe1.ec->m;
        if (orig_rs_k == 0) {
          orig_rs_k = k;
          orig_rs_m = m;
          // 创建LRC编码器: Azu_LRC(2k, 2, m-1)
          // 用Azu_LRC而不是IncrementalMergeLRC，因为这是全量重编码
          temp_ec = new Azu_LRC(k * step_size, 2, m - 1);
        }

        int lrc_k = k * step_size;     // 数据块数
        int lrc_l = 2;                  // 局部校验块数
        int lrc_g = m - 1;             // 全局校验块数
        int lrc_m = lrc_l + lrc_g;     // 总校验块数
        size_t block_size = ec_schema_.block_size;

        // 构建合并后的条带
        Stripe larger_stripe;
        larger_stripe.stripe_id = cur_stripe_id_++;
        larger_stripe.block_size = block_size;

        // 收集数据块位置信息（用于发送给proxy重编码）
        std::unordered_set<int> old_stripe_id_set;
        old_stripe_id_set.insert(stripe1_id);
        old_stripe_id_set.insert(stripe2_id);
        std::unordered_map<unsigned int, LocationInfo> block_location;

        // 收集旧校验块信息（用于删除）
        DeletePlan old_parities;
        std::unordered_set<int> old_parities_cluster_set;

        // stripe1的数据块 → 新条带的前k个数据块
        for (int i = 0; i < k; i++) {
          unsigned int t_node_id = stripe1.blocks2nodes[i];
          unsigned int t_cluster_id = node_table_[t_node_id].map2cluster;
          larger_stripe.blocks2nodes.push_back(t_node_id);
          larger_stripe.block_ids.push_back(stripe1.block_ids[i]);
          cluster_table_[t_cluster_id].holding_stripe_ids.insert(larger_stripe.stripe_id);

          if (block_location.find(t_cluster_id) == block_location.end()) {
            LocationInfo new_location;
            new_location.cluster_id = t_cluster_id;
            new_location.proxy_port = cluster_table_[t_cluster_id].proxy_port;
            new_location.proxy_ip = cluster_table_[t_cluster_id].proxy_ip;
            block_location[t_cluster_id] = new_location;
          }
          LocationInfo& t_location = block_location[t_cluster_id];
          Node &t_node = node_table_[t_node_id];
          int new_idx = i;  // 在新条带中的索引
          t_location.blocks_info.push_back(
              std::make_pair(new_idx, std::make_pair(t_node.node_ip, t_node.node_port)));
          t_location.block_ids.push_back(stripe1.block_ids[i]);
        }

        // stripe2的数据块 → 新条带的后k个数据块
        for (int i = 0; i < k; i++) {
          unsigned int t_node_id = stripe2.blocks2nodes[i];
          unsigned int t_cluster_id = node_table_[t_node_id].map2cluster;
          larger_stripe.blocks2nodes.push_back(t_node_id);
          larger_stripe.block_ids.push_back(stripe2.block_ids[i]);
          cluster_table_[t_cluster_id].holding_stripe_ids.insert(larger_stripe.stripe_id);

          if (block_location.find(t_cluster_id) == block_location.end()) {
            LocationInfo new_location;
            new_location.cluster_id = t_cluster_id;
            new_location.proxy_port = cluster_table_[t_cluster_id].proxy_port;
            new_location.proxy_ip = cluster_table_[t_cluster_id].proxy_ip;
            block_location[t_cluster_id] = new_location;
          }
          LocationInfo& t_location = block_location[t_cluster_id];
          Node &t_node = node_table_[t_node_id];
          int new_idx = k + i;  // 在新条带中的索引
          t_location.blocks_info.push_back(
              std::make_pair(new_idx, std::make_pair(t_node.node_ip, t_node.node_port)));
          t_location.block_ids.push_back(stripe2.block_ids[i]);
        }

        // 合并对象列表
        larger_stripe.objects.insert(larger_stripe.objects.end(),
                                     stripe1.objects.begin(), stripe1.objects.end());
        larger_stripe.objects.insert(larger_stripe.objects.end(),
                                     stripe2.objects.begin(), stripe2.objects.end());

        // 收集旧校验块（P1..P_{m-1}需要删除，P0复用为局部校验块）
        for (int i = k + 1; i < k + m; i++) {
          unsigned int t_node_id = stripe1.blocks2nodes[i];
          unsigned int t_cluster_id = node_table_[t_node_id].map2cluster;
          Node& t_node = node_table_[t_node_id];
          old_parities.blocks_info.push_back(
              std::make_pair(t_node.node_ip, t_node.node_port));
          old_parities.block_ids.push_back(stripe1.block_ids[i]);
          old_parities_cluster_set.insert(t_cluster_id);
        }
        for (int i = k + 1; i < k + m; i++) {
          unsigned int t_node_id = stripe2.blocks2nodes[i];
          unsigned int t_cluster_id = node_table_[t_node_id].map2cluster;
          Node& t_node = node_table_[t_node_id];
          old_parities.blocks_info.push_back(
              std::make_pair(t_node.node_ip, t_node.node_port));
          old_parities.block_ids.push_back(stripe2.block_ids[i]);
          old_parities_cluster_set.insert(t_cluster_id);
        }

        // 确定校验集群（使用stripe1的P1所在集群）
        unsigned int parity_cluster_id = 0;
        {
          unsigned int p1_node = stripe1.blocks2nodes[k + 1];
          parity_cluster_id = node_table_[p1_node].map2cluster;
        }
        Cluster &parity_cluster = cluster_table_[parity_cluster_id];

        // 分配新的校验块位置
        // LRC块布局: [0, lrc_k) 数据块, [lrc_k, lrc_k+lrc_g) 全局校验, [lrc_k+lrc_g, lrc_k+lrc_m) 局部校验
        // 但Azu_LRC的布局是: [0, k) data, [k, k+g) global, [k+g, k+g+l) local
        MainRecalPlan main_plan;
        std::vector<unsigned int> parity_node_ids;

        // 全局校验块 g 个 (在校验集群)
        for (int i = 0; i < lrc_g; i++) {
          unsigned int node_id = parity_cluster.nodes[(i + 10) % parity_cluster.nodes.size()];
          larger_stripe.blocks2nodes.push_back(node_id);
          larger_stripe.block_ids.push_back(cur_block_id_++);
          cluster_table_[parity_cluster_id].holding_stripe_ids.insert(larger_stripe.stripe_id);
          Node &t_node = node_table_[node_id];
          main_plan.new_locations.push_back(
              std::make_pair(lrc_k + i,
              std::make_pair(t_node.node_ip, t_node.node_port)));
          main_plan.new_parity_block_ids.push_back(cur_block_id_ - 1);
        }

        // 局部校验块 l 个: 直接复用源RS条带的P0
        // LRC局部校验 = XOR(组内数据块) = RS的P0，无需重新计算
        // l0 = S1的P0, l1 = S2的P0
        {
          unsigned int l0_node = stripe1.blocks2nodes[k];
          unsigned int l0_cluster = node_table_[l0_node].map2cluster;
          larger_stripe.blocks2nodes.push_back(l0_node);
          larger_stripe.block_ids.push_back(stripe1.block_ids[k]);
          cluster_table_[l0_cluster].holding_stripe_ids.insert(larger_stripe.stripe_id);
        }
        {
          unsigned int l1_node = stripe2.blocks2nodes[k];
          unsigned int l1_cluster = node_table_[l1_node].map2cluster;
          larger_stripe.blocks2nodes.push_back(l1_node);
          larger_stripe.block_ids.push_back(stripe2.block_ids[k]);
          cluster_table_[l1_cluster].holding_stripe_ids.insert(larger_stripe.stripe_id);
        }

        if (IF_DEBUG) {
          std::cout << "[TRADITIONAL_LRC] Finish generate new stripe information for stripe "
                    << larger_stripe.stripe_id << std::endl;
        }

        // 超限块迁移（与TRADITIONAL的rs_merge相同逻辑）
        std::vector<unsigned int> blocks_to_move;
        std::vector<unsigned int> src_nodes;
        std::vector<unsigned int> des_nodes;
        std::unordered_map<int, int> cluster_block_cnt;
        std::unordered_map<unsigned int, std::vector<int>> cluster_blocks;
        std::vector<unsigned int> free_clusters;
        for (unsigned int i = 0; i < num_of_clusters_; i++) {
          free_clusters.push_back(i);
        }

        int block_idx = 0;
        for (auto& node_id : larger_stripe.blocks2nodes) {
          int cluster_id = node_table_[node_id].map2cluster;
          if (cluster_block_cnt.find(cluster_id) == cluster_block_cnt.end()) {
            cluster_block_cnt[cluster_id] = 1;
            cluster_blocks[cluster_id] = std::vector({block_idx});
          } else {
            cluster_block_cnt[cluster_id] += 1;
            cluster_blocks[cluster_id].push_back(block_idx);
          }
          block_idx++;
          auto it = std::find(free_clusters.begin(), free_clusters.end(),
                              (unsigned)cluster_id);
          if (it != free_clusters.end()) {
            free_clusters.erase(it);
          }
        }

        // 检查节点冲突（同一节点上多个块）
        std::vector<int> node_map(num_of_clusters_ * num_of_nodes_per_cluster_, 0);
        for (auto& node_id : larger_stripe.blocks2nodes) {
          node_map[(int)node_id]++;
        }
        block_idx = 0;
        for (auto& node_id : larger_stripe.blocks2nodes) {
          int idx = (int)node_id;
          if (node_map[idx] > 1) {
            int cid = idx / num_of_nodes_per_cluster_;
            int rand_idx = random_range(cid * num_of_nodes_per_cluster_,
                (cid + 1) * num_of_nodes_per_cluster_);
            while (node_map[rand_idx] != 0) {
              rand_idx = random_range(cid * num_of_nodes_per_cluster_,
                  (cid + 1) * num_of_nodes_per_cluster_);
            }
            blocks_to_move.push_back(larger_stripe.block_ids[block_idx]);
            src_nodes.push_back(node_id);
            des_nodes.push_back((unsigned int)rand_idx);
            larger_stripe.blocks2nodes[block_idx] = (unsigned int)rand_idx;
            node_map[rand_idx]++;
            node_map[idx]--;
          }
          block_idx++;
        }

        RelocatePlan reloc_plan;
        reloc_plan.block_size = block_size;
        int move_num = (int)blocks_to_move.size();
        if (move_num > 0) {
          for (int i = 0; i < move_num; i++) {
            reloc_plan.blocks_to_move.push_back(blocks_to_move[i]);
            auto& src_node = node_table_[src_nodes[i]];
            reloc_plan.src_nodes.push_back(std::make_pair(src_node.map2cluster,
                std::make_pair(src_node.node_ip, src_node.node_port)));
            auto& des_node = node_table_[des_nodes[i]];
            reloc_plan.des_nodes.push_back(std::make_pair(des_node.map2cluster,
                std::make_pair(des_node.node_ip, des_node.node_port)));
            if (src_node.map2cluster != des_node.map2cluster) {
              t_cross_cluster++;
            }
          }
        }

        // 构建重编码计划
        // 使用 AZURE_LRC ec_type，让proxy用LRC编码矩阵编码
        main_plan.ec_type = AZURE_LRC;
        temp_ec->get_coding_parameters(main_plan.cp);
        main_plan.cluster_id = parity_cluster_id;
        main_plan.cp.x = step_size;
        main_plan.block_size = block_size;
        main_plan.partial_decoding = ec_schema_.partial_decoding;
        main_plan.cp.local_or_column = false;
        for (auto& kv : block_location) {
          if (kv.first == parity_cluster_id) {
            main_plan.inner_cluster_help_blocks_info = kv.second.blocks_info;
            main_plan.inner_cluster_help_block_ids = kv.second.block_ids;
          } else {
            main_plan.help_clusters_info.push_back(kv.second);
          }
        }

        // 模拟重编码
        simulation_recalculation(main_plan, t_cross_cluster);
        gettimeofday(&m_end_time, NULL);
        meta_time += m_end_time.tv_sec - m_start_time.tv_sec
            + (m_end_time.tv_usec - m_start_time.tv_usec) / 1000000.0;

        auto lock_ptr = std::make_shared<std::mutex>();
        auto send_main_plan = [this, main_plan, parity_cluster_id,
                               lock_ptr, &computing_time,
                               cross_cluster_time]() mutable
        {
          std::string chosen_proxy = cluster_table_[parity_cluster_id].proxy_ip +
              std::to_string(cluster_table_[parity_cluster_id].proxy_port);
          auto result = async_simple::coro::syncAwait(proxies_[chosen_proxy]
                          ->call<&Proxy::main_recal>(main_plan));
          if (!result.has_value()) {
            std::cerr << "[TRADITIONAL_LRC] RPC main_recal to proxy " << chosen_proxy
                      << " failed: " << result.error().msg << std::endl;
            return;
          }
          auto resp = result.value();
          lock_ptr->lock();
          computing_time += resp.computing_time;
          cross_cluster_time += resp.cross_cluster_time;
          lock_ptr->unlock();
        };

        auto send_help_plan = [this, block_size, block_location, main_plan,
                              parity_cluster_id](unsigned int cluster_id) mutable
        {
          HelpRecalPlan help_plan;
          help_plan.ec_type = AZURE_LRC;
          help_plan.cp = main_plan.cp;
          help_plan.block_size = block_size;
          help_plan.partial_decoding = ec_schema_.partial_decoding;
          help_plan.cp.local_or_column = false;
          help_plan.main_proxy_port = cluster_table_[parity_cluster_id].proxy_port + SOCKET_PORT_OFFSET;
          help_plan.main_proxy_ip = cluster_table_[parity_cluster_id].proxy_ip;
          auto& location = block_location[cluster_id];
          help_plan.inner_cluster_help_blocks_info = location.blocks_info;
          help_plan.inner_cluster_help_block_ids = location.block_ids;
          for (int i = 0; i < int(main_plan.new_locations.size()); i++) {
            help_plan.new_parity_block_idxs.push_back(main_plan.new_locations[i].first);
          }
          std::string chosen_proxy = cluster_table_[cluster_id].proxy_ip +
              std::to_string(cluster_table_[cluster_id].proxy_port);
          async_simple::coro::syncAwait(proxies_[chosen_proxy]
              ->call<&Proxy::help_recal>(help_plan));
        };

        if (!IF_SIMULATION) {
          // 重编码：收集数据块，用LRC全局编码矩阵仅计算全局校验块
          try {
            std::thread my_main_thread(send_main_plan);
            std::vector<std::thread> senders;
            int parity_num = (int)main_plan.new_parity_block_ids.size();
            for (auto& location : main_plan.help_clusters_info) {
              if ((IF_DIRECT_FROM_NODE && parity_num < (int)location.block_ids.size()
                  && ec_schema_.partial_decoding) || !IF_DIRECT_FROM_NODE) {
                senders.push_back(std::thread(send_help_plan, location.cluster_id));
              }
            }
            for (int j = 0; j < int(senders.size()); j++) {
              senders[j].join();
            }
            my_main_thread.join();
          }
          catch (const std::exception &e)
          {
            std::cerr << e.what() << '\n';
          }

          // 块迁移
          if (move_num > 0) {
            unsigned int ran_cluster_id = (unsigned int)random_index(num_of_clusters_);
            std::string chosen_proxy = cluster_table_[ran_cluster_id].proxy_ip +
              std::to_string(cluster_table_[ran_cluster_id].proxy_port);
            auto result = async_simple::coro::syncAwait(proxies_[chosen_proxy]
                            ->call<&Proxy::block_relocation>(reloc_plan));
            if (result.has_value()) {
              cross_cluster_time += result.value().cross_cluster_time;
            }
          }

          // 删除旧校验块
          if (!old_parities_cluster_set.empty()) {
            int idx = random_index(old_parities_cluster_set.size());
            int del_cluster_id = *(std::next(old_parities_cluster_set.begin(), idx));
            std::string chosen_proxy = cluster_table_[del_cluster_id].proxy_ip +
                std::to_string(cluster_table_[del_cluster_id].proxy_port);
            async_simple::coro::syncAwait(proxies_[chosen_proxy]
                  ->call<&Proxy::delete_blocks>(old_parities));
          }
        }

        gettimeofday(&m_start_time, NULL);
        // 更新元数据
        for (auto it = old_stripe_id_set.begin();
            it != old_stripe_id_set.end(); it++) {
          for (auto& object : stripe_table_[*it].objects) {
            auto& vec = commited_object_table_[object].stripes;
            vec.erase(std::remove(vec.begin(), vec.end(), *it), vec.end());
            vec.push_back(larger_stripe.stripe_id);
          }
          stripe_table_.erase(*it);
          for (auto& kv : cluster_table_) {
            kv.second.holding_stripe_ids.erase(*it);
          }
        }
        stripe_table_[larger_stripe.stripe_id] = larger_stripe;
        stripe_table_[larger_stripe.stripe_id].ec = clone_ec(AZURE_LRC, temp_ec);

        // 合并后迁移超限块
        // LRC(k,l,g) 最小距离 g+2，单集群最多放 g+1 个块
        if (ec_schema_.multistripe_placement_rule == STAGED_O && (k % m) > 0) {
          int migrations = ecwide_post_merge_migration(larger_stripe.stripe_id,
              lrc_g + 1);
          t_cross_cluster += migrations;
          if (migrations > 0) {
            std::cout << "    [STAGED_O Migration] Relocated " << migrations
                      << " blocks from overloaded clusters" << std::endl;
          }
        }
        if (ec_schema_.multistripe_placement_rule == AGG) {
          int migrations = ecwide_post_merge_migration(larger_stripe.stripe_id,
              lrc_g + 1);
          t_cross_cluster += migrations;
          if (migrations > 0) {
            std::cout << "    [AGG Migration] Relocated " << migrations
                      << " blocks from overloaded clusters" << std::endl;
          }
        }

        s_merge_group.push_back(larger_stripe.stripe_id);
        stripe_cnt += step_size;

        gettimeofday(&m_end_time, NULL);
        meta_time += m_end_time.tv_sec - m_start_time.tv_sec
            + (m_end_time.tv_usec - m_start_time.tv_usec) / 1000000.0;
        gettimeofday(&end_time, NULL);
        double temp_time = end_time.tv_sec - start_time.tv_sec +
            (end_time.tv_usec - start_time.tv_usec) * 1.0 / 1000000;
        merging_time += temp_time;
        std::cout << "[TRADITIONAL_LRC] Process " << stripe_cnt << "/" << tot_stripe_num
                  << " total_time:" << merging_time << " latest:" << temp_time
                  << std::endl;
      }
      new_merge_groups.push_back(s_merge_group);
    }

    // 更新全局状态
    merge_groups_.clear();
    merge_groups_ = new_merge_groups;
    ec_schema_.set_ec(temp_ec);
    ec_schema_.ec_type = AZURE_LRC;  // 合并后变为 LRC
    ec_schema_.x = 1;
    merged_flag_ = true;

    // response
    response.computing_time = computing_time;
    response.cross_cluster_time = cross_cluster_time;
    response.merging_time = merging_time;
    response.meta_time = meta_time;
    response.cross_cluster_transfers = t_cross_cluster;

    if (IF_DEBUG) {
      print_placement_result("After TRADITIONAL_LRC Merging:");
    }
  }
} // namespace ECProject
