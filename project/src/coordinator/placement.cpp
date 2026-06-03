#include "coordinator.h"

namespace ECProject
{
  void Coordinator::generate_placement(unsigned int stripe_id)
  {
    Stripe &stripe = stripe_table_[stripe_id];
    int n = stripe.ec->k + stripe.ec->m;
    for (int i = 0; i < n; i++) {
      stripe.block_ids.push_back(cur_block_id_++);
    }
    stripe.ec->placement_rule = ec_schema_.placement_rule;
    // 如果是 ECWIDE 策略，使用特殊的分区方法
    if (ec_schema_.multistripe_placement_rule == ECWIDE && ec_schema_.ec_type == RS) {
      RSCode* rs_ec = dynamic_cast<RSCode*>(stripe.ec);
      if (rs_ec) {
        rs_ec->partition_plan.clear();
        rs_ec->partition_ecwide();
      } else {
        stripe.ec->generate_partition();
      }
    } else {
      stripe.ec->generate_partition();
    }
    stripe.ec->print_info(stripe.ec->partition_plan, "partition");

    int idx = merge_groups_.size() - 1;
    bool new_group = false;
    if (idx < 0 || merge_groups_[idx].size() == ec_schema_.x) {
      new_group = true;
    }

    if (ec_schema_.placement_rule == OPTIMAL &&
        ec_schema_.multistripe_placement_rule != RAND) {
      if (ec_schema_.multistripe_placement_rule == OPTIMAL_MERGE) {
        // OPTIMAL_MERGE: 针对 RS → LRC(2k,2,m-1) 增量合并优化的混合策略
        // 数据组/剩余组分散（不同条带使用不相交的集群）+ 校验分区聚合（同组条带共享校验集群）
        // 合并时全局校验块只用 P1..P_{m-1}（都在校验集群），避免跨集群读取 P0
        int num_partitions = (int)stripe.ec->partition_plan.size();

        bool is_rs = (ec_schema_.ec_type == RS);
        if (!is_rs || num_partitions <= 1) {
          // 非 RS 或分区数不足时，退回到全分散策略
          if (new_group) {
            free_clusters_.clear();
            for (unsigned int i = 0; i < num_of_clusters_; i++) {
              free_clusters_.push_back(i);
            }
          }
          int required_cluster_num = num_partitions;
          my_assert((int)free_clusters_.size() >= required_cluster_num);
          select_nodes_by_random(free_clusters_, stripe_id, required_cluster_num);
        } else {
          int parity_idx = num_partitions - 1;       // 最后一个分区作为校验分区
          int data_partition_count = parity_idx;      // 前面的分区都是数据分区

          if (new_group) {
            // 初始化本合并组可用于数据分区的集群列表
            free_clusters_.clear();
            for (unsigned int i = 0; i < num_of_clusters_; i++) {
              free_clusters_.push_back(i);
            }

            // 为本合并组选择一个共享的校验集群 lucky_cid_
            my_assert((int)free_clusters_.size() >= data_partition_count + 1);
            int idx_par = random_index((int)free_clusters_.size());
            lucky_cid_ = free_clusters_[idx_par];
            // 将校验集群从 free_clusters_ 中移除，避免被数据分区占用
            free_clusters_.erase(free_clusters_.begin() + idx_par);
          } else {
            // 非首条带：保证仍有足够的集群用于数据分区，且校验集群有效
            my_assert(lucky_cid_ < (unsigned int)num_of_clusters_);
            my_assert((int)free_clusters_.size() >= data_partition_count);
          }

          // 1) 数据分区分散：在本组内不同条带之间使用不相交的集群集合
          select_nodes_by_random(free_clusters_, stripe_id, data_partition_count);

          // 2) 校验分区聚合：本组内所有条带的校验分区都放在同一个集群
          place_partition_to_cluster(stripe_id, parity_idx, lucky_cid_);
        }
      } else if (ec_schema_.multistripe_placement_rule == DISPERSED) {
        // DISPERSED: 原始的全分散策略（所有分区都分散）
        if (new_group) {
          free_clusters_.clear();
          for (unsigned int i = 0; i < num_of_clusters_; i++) {
            free_clusters_.push_back(i);
          }
        }
        int required_cluster_num = (int)stripe.ec->partition_plan.size();
        my_assert((int)free_clusters_.size() >= required_cluster_num);
        select_nodes_by_random(free_clusters_, stripe_id, required_cluster_num);
      } else if (ec_schema_.multistripe_placement_rule == AGGREGATED ||
                 ec_schema_.multistripe_placement_rule == VERTICAL) {
        if (new_group) {
          lucky_cid_ = random_index(num_of_clusters_);
        }
        select_nodes_in_order(stripe_id);
      } else if (ec_schema_.multistripe_placement_rule == HORIZONTAL) {
        if (new_group) {
          lucky_cid_ = random_index(num_of_clusters_);
          free_clusters_.clear();
          for (unsigned int i = 0; i < num_of_clusters_; i++) {
            if (i != lucky_cid_) {
              free_clusters_.push_back(i);
            }
          }
        }
        int required_cluster_num = (int)stripe.ec->partition_plan.size();
        my_assert((int)free_clusters_.size() >= required_cluster_num - 1);
        select_nodes_by_random(free_clusters_, stripe_id, required_cluster_num - 1);
      } else if (ec_schema_.multistripe_placement_rule == DATA_DISPERSED_PARITY_AGGREGATED) {
        // DATA_DISPERSED_PARITY_AGGREGATED: 数据块分散（按数量分组）+ 校验块聚集
        // 策略说明：
        // 1. 数据块分成两组：前m个数据块放在集群c1，后k-m个数据块放在集群c2
        // 2. 校验块全部聚集在一个专用校验集群c3（同一合并组内共享）
        // 3. 合并后位置不变，通过增量计算或传统计算生成校验块
        
        bool is_rs = (ec_schema_.ec_type == RS);
        if (!is_rs) {
          // 非RS编码，退回到分散策略
          if (new_group) {
            free_clusters_.clear();
            for (unsigned int i = 0; i < num_of_clusters_; i++) {
              free_clusters_.push_back(i);
            }
          }
          int required_cluster_num = (int)stripe.ec->partition_plan.size();
          my_assert((int)free_clusters_.size() >= required_cluster_num);
          select_nodes_by_random(free_clusters_, stripe_id, required_cluster_num);
        } else {
          int k = stripe.ec->k;
          int m = stripe.ec->m;
          
          if (new_group) {
            // 初始化本合并组可用的集群列表
            free_clusters_.clear();
            for (unsigned int i = 0; i < num_of_clusters_; i++) {
              free_clusters_.push_back(i);
            }
            
            // 为本合并组选择一个共享的校验集群 lucky_cid_
            // 需要至少 2*x + 1 个集群（x个条带，每个条带2个数据集群，1个共享校验集群）
            my_assert((int)free_clusters_.size() >= 2 * ec_schema_.x + 1);
            int idx_par = random_index((int)free_clusters_.size());
            lucky_cid_ = free_clusters_[idx_par];
            // 将校验集群从 free_clusters_ 中移除，避免被数据块占用
            free_clusters_.erase(free_clusters_.begin() + idx_par);
          } else {
            // 非首条带：保证仍有足够的集群用于数据块，且校验集群有效
            my_assert(lucky_cid_ < (unsigned int)num_of_clusters_);
            my_assert((int)free_clusters_.size() >= 2);
          }
          
          // 放置数据块和校验块
          place_data_dispersed_parity_aggregated(stripe_id, k, m);
        }
      } else if (ec_schema_.multistripe_placement_rule == ECWIDE) {
        // ECWIDE策略：每m个数据块一分区分散，剩余数据块+P0共享集群cl，其余校验块共享集群c0
        // 分区结构（以RS(8,3)为例）：
        //   分区0: [D0,D1,D2]   → 数据分区，分散
        //   分区1: [D3,D4,D5]   → 数据分区，分散
        //   分区2: [D6,D7,P0]   → 共享集群 cl（倒数第二个分区）
        //   分区3: [P1,P2]      → 共享校验集群 c0（最后一个分区）
        
        bool is_rs = (ec_schema_.ec_type == RS);
        int num_partitions = (int)stripe.ec->partition_plan.size();
        
        if (!is_rs || num_partitions < 2) {
          // 非RS或分区数不足，退回到分散策略
          if (new_group) {
            free_clusters_.clear();
            for (unsigned int i = 0; i < num_of_clusters_; i++) {
              free_clusters_.push_back(i);
            }
          }
          int required_cluster_num = num_partitions;
          my_assert((int)free_clusters_.size() >= required_cluster_num);
          select_nodes_by_random(free_clusters_, stripe_id, required_cluster_num);
        } else {
          // ECWIDE 放置逻辑
          place_ecwide(stripe_id, new_group);
        }
      } else if (ec_schema_.multistripe_placement_rule == STAGED_O) {
        // STAGED_O策略：
        // b>0时：数据组分散 + 剩余组(b data+P0)共享cl + 校验(P1..P_{m-1})共享c0
        // b=0时：同OPTIMAL_MERGE（数据组分散 + 所有校验块共享一个集群）
        bool is_rs = (ec_schema_.ec_type == RS);
        int num_partitions = (int)stripe.ec->partition_plan.size();
        
        if (!is_rs || num_partitions < 2) {
          if (new_group) {
            free_clusters_.clear();
            for (unsigned int i = 0; i < num_of_clusters_; i++) {
              free_clusters_.push_back(i);
            }
          }
          int required_cluster_num = num_partitions;
          my_assert((int)free_clusters_.size() >= required_cluster_num);
          select_nodes_by_random(free_clusters_, stripe_id, required_cluster_num);
        } else {
          place_staged_o(stripe_id, new_group);
        }
      } else if (ec_schema_.multistripe_placement_rule == AGG) {
        // AGG策略：同组条带所有分区共享集群，合并后迁移超限块
        bool is_rs = (ec_schema_.ec_type == RS);
        int num_partitions = (int)stripe.ec->partition_plan.size();
        if (!is_rs || num_partitions < 2) {
          if (new_group) {
            free_clusters_.clear();
            for (unsigned int i = 0; i < num_of_clusters_; i++) {
              free_clusters_.push_back(i);
            }
          }
          int required_cluster_num = num_partitions;
          my_assert((int)free_clusters_.size() >= required_cluster_num);
          select_nodes_by_random(free_clusters_, stripe_id, required_cluster_num);
        } else {
          place_agg(stripe_id, new_group);
        }
      } else if (ec_schema_.multistripe_placement_rule == DIS) {
        // DIS策略：同组条带所有分区使用不相交集群，合并后无需迁移
        bool is_rs = (ec_schema_.ec_type == RS);
        int num_partitions = (int)stripe.ec->partition_plan.size();
        if (!is_rs || num_partitions < 2) {
          if (new_group) {
            free_clusters_.clear();
            for (unsigned int i = 0; i < num_of_clusters_; i++) {
              free_clusters_.push_back(i);
            }
          }
          int required_cluster_num = num_partitions;
          my_assert((int)free_clusters_.size() >= required_cluster_num);
          select_nodes_by_random(free_clusters_, stripe_id, required_cluster_num);
        } else {
          place_dis(stripe_id, new_group);
        }
      }
    } else {
      std::vector<unsigned int> free_clusters;
      for (unsigned int i = 0; i < num_of_clusters_; i++) {
        free_clusters.push_back(i);
      }
      int required_cluster_num = (int)stripe.ec->partition_plan.size();
      select_nodes_by_random(free_clusters, stripe_id, required_cluster_num);
    }
    if (new_group) {
      std::vector<unsigned int> temp;
      temp.push_back(stripe_id);
      merge_groups_.push_back(temp);
    } else {
      merge_groups_[idx].push_back(stripe_id);
    }

    if (IF_DEBUG) {
      print_placement_result("Generate placement:");
    }
  }

  void Coordinator::select_nodes_by_random(
            std::vector<unsigned int>& free_clusters,
            unsigned int stripe_id, int split_idx)
  {
    Stripe &stripe = stripe_table_[stripe_id];
    int n = stripe.ec->k + stripe.ec->m;
    for (unsigned int i = 0; i < n; i++) {
      stripe.blocks2nodes.push_back(i);
    }

    // place each partition into a seperate cluster
    size_t free_clusters_num = free_clusters.size();
    int num_of_partitions = int(stripe.ec->partition_plan.size());
    for (int i = 0; i < split_idx; i++) {
      my_assert(free_clusters_num);
      // randomly select a cluster
      int cluster_idx = random_index(free_clusters_num);
      unsigned int cluster_id = free_clusters[cluster_idx];
      Cluster &cluster = cluster_table_[cluster_id];
      std::vector<unsigned int> free_nodes;
      for (int j = 0; j < num_of_nodes_per_cluster_; j++) {
        free_nodes.push_back(cluster.nodes[j]);
      }
      int partition_size = int(stripe.ec->partition_plan[i].size());
      size_t free_nodes_num = int(free_nodes.size());
      for (int j = 0; j < partition_size; j++) {
        my_assert(free_nodes_num);
        // randomly select a node
        int node_idx = random_index(free_nodes_num);
        unsigned int node_id = free_nodes[node_idx];
        int block_idx = stripe.ec->partition_plan[i][j];
        stripe.blocks2nodes[block_idx] = node_id;
        // remove the chosen node from the free list
        auto it_n = std::find(free_nodes.begin(), free_nodes.end(), node_id);
        free_nodes.erase(it_n);
        free_nodes_num--;
      }
      // remove the chosen cluster from the free list
      auto it_r = std::find(free_clusters.begin(), free_clusters.end(), cluster_id);
      free_clusters.erase(it_r);
      free_clusters_num--;
    }

    for (int i = split_idx; i < num_of_partitions; i++) {
      unsigned int cluster_id = lucky_cid_;
      Cluster& cluster = cluster_table_[cluster_id];
      std::vector<unsigned int> free_nodes;
      for (int j = 0; j < num_of_nodes_per_cluster_; j++) {
        free_nodes.push_back(cluster.nodes[j]);
      }
      int partition_size = int(stripe.ec->partition_plan[i].size());
      size_t free_nodes_num = free_nodes.size();
      for (int j = 0; j < partition_size; j++) {
        my_assert(free_nodes_num);
        // randomly select a node
        int node_idx = random_index(free_nodes_num);
        unsigned int node_id = free_nodes[node_idx];
        int block_idx = stripe.ec->partition_plan[i][j];
        stripe.blocks2nodes[block_idx] = node_id;
        // remove the chosen node from the free list
        auto it_n = std::find(free_nodes.begin(), free_nodes.end(), node_id);
        free_nodes.erase(it_n);
        free_nodes_num--;
      }
    }
  }

  void Coordinator::select_nodes_in_order(unsigned int stripe_id)
  {
    Stripe &stripe = stripe_table_[stripe_id];
    int n = stripe.ec->k + stripe.ec->m;
    for (unsigned int i = 0; i < n; i++) {
      stripe.blocks2nodes.push_back(i);
    }

    // place each partition into a seperate cluster
    int num_of_partitions = int(stripe.ec->partition_plan.size());
    for (int i = 0; i < num_of_partitions; i++) {
      unsigned int cluster_id = (lucky_cid_ + i) % num_of_clusters_;
      Cluster &cluster = cluster_table_[cluster_id];
      std::vector<unsigned int> free_nodes;
      for (int j = 0; j < num_of_nodes_per_cluster_; j++) {
        free_nodes.push_back(cluster.nodes[j]);
      }
      int partition_size = int(stripe.ec->partition_plan[i].size());
      size_t free_nodes_num = free_nodes.size();
      for (int j = 0; j < partition_size; j++) {
        my_assert(free_nodes_num);
        // randomly select a node
        int node_idx = random_index(free_nodes_num);
        unsigned int node_id = free_nodes[node_idx];
        int block_idx = stripe.ec->partition_plan[i][j];
        stripe.blocks2nodes[block_idx] = node_id;
        // remove the chosen node from the free list
        auto it_n = std::find(free_nodes.begin(), free_nodes.end(), node_id);
        free_nodes.erase(it_n);
        free_nodes_num--;
      }
    }
  }
// （实现）把某条带的某个 partition_idx 全部块放到指定 cluster_id，节点在该集群内随机选。
  void Coordinator::print_placement_result(std::string msg)
  {
    std::cout << std::endl;
    std::cout << msg << std::endl;
    for (auto& kv : stripe_table_) {
      find_out_stripe_partitions(kv.first);
      std::cout << "Stripe " << kv.first << " block placement:\n";
      for (auto& vec : kv.second.ec->partition_plan) {
        unsigned int node_id = kv.second.blocks2nodes[vec[0]];
        unsigned int cluster_id = node_table_[node_id].map2cluster;
        std::cout << cluster_id << ": ";
        for (int ele : vec) {
          std::cout << "B" << ele << "N" << kv.second.blocks2nodes[ele] << " ";
        }
        std::cout << "\n";
      }
    }
    std::cout << "Merge Group: ";
    for (auto it1 = merge_groups_.begin(); it1 != merge_groups_.end(); it1++) {
      std::cout << "[ ";
      for (auto it2 = (*it1).begin(); it2 != (*it1).end(); it2++) {
        std::cout << (*it2) << " ";
      }
      std::cout << "] ";
    }
    std::cout << std::endl;
    std::cout << std::endl;
  }
  void Coordinator::place_partition_to_cluster(unsigned int stripe_id,
                                             int partition_idx,
                                             unsigned int cluster_id)
{
  Stripe &stripe = stripe_table_[stripe_id];
  Cluster &cluster = cluster_table_[cluster_id];

  std::vector<unsigned int> free_nodes;
  for (int j = 0; j < num_of_nodes_per_cluster_; j++) {
    free_nodes.push_back(cluster.nodes[j]);
  }

  int partition_size = (int)stripe.ec->partition_plan[partition_idx].size();
  size_t free_nodes_num = free_nodes.size();

  for (int j = 0; j < partition_size; j++) {
    my_assert(free_nodes_num);
    int node_idx = random_index((int)free_nodes_num);
    unsigned int node_id = free_nodes[node_idx];

    int block_idx = stripe.ec->partition_plan[partition_idx][j];
    stripe.blocks2nodes[block_idx] = node_id;

    auto it_n = std::find(free_nodes.begin(), free_nodes.end(), node_id);
    free_nodes.erase(it_n);
    free_nodes_num--;
  }
}

void Coordinator::place_data_dispersed_parity_aggregated(unsigned int stripe_id, int k, int m)
{
  Stripe &stripe = stripe_table_[stripe_id];
  int n = k + m;
  
  // 初始化blocks2nodes数组
  stripe.blocks2nodes.clear();
  for (int i = 0; i < n; i++) {
    stripe.blocks2nodes.push_back(i);
  }
  
  // 从可用集群中选择两个集群用于数据块
  my_assert((int)free_clusters_.size() >= 2);
  
  // 选择第一个数据集群（放置前m个数据块）
  int cluster_idx1 = random_index((int)free_clusters_.size());
  unsigned int cluster_id1 = free_clusters_[cluster_idx1];
  free_clusters_.erase(free_clusters_.begin() + cluster_idx1);
  
  // 选择第二个数据集群（放置后k-m个数据块）
  int cluster_idx2 = random_index((int)free_clusters_.size());
  unsigned int cluster_id2 = free_clusters_[cluster_idx2];
  free_clusters_.erase(free_clusters_.begin() + cluster_idx2);
  
  // 1. 放置前m个数据块到集群c1
  Cluster &cluster1 = cluster_table_[cluster_id1];
  std::vector<unsigned int> free_nodes1;
  for (int j = 0; j < num_of_nodes_per_cluster_; j++) {
    free_nodes1.push_back(cluster1.nodes[j]);
  }
  
  int first_group_size = std::min(m, k);  // 前m个数据块（如果k<m则只有k个）
  for (int i = 0; i < first_group_size; i++) {
    my_assert(!free_nodes1.empty());
    int node_idx = random_index((int)free_nodes1.size());
    unsigned int node_id = free_nodes1[node_idx];
    stripe.blocks2nodes[i] = node_id;
    auto it = std::find(free_nodes1.begin(), free_nodes1.end(), node_id);
    free_nodes1.erase(it);
  }
  
  // 2. 放置后k-m个数据块到集群c2（如果k>m）
  if (k > m) {
    Cluster &cluster2 = cluster_table_[cluster_id2];
    std::vector<unsigned int> free_nodes2;
    for (int j = 0; j < num_of_nodes_per_cluster_; j++) {
      free_nodes2.push_back(cluster2.nodes[j]);
    }
    
    for (int i = m; i < k; i++) {
      my_assert(!free_nodes2.empty());
      int node_idx = random_index((int)free_nodes2.size());
      unsigned int node_id = free_nodes2[node_idx];
      stripe.blocks2nodes[i] = node_id;
      auto it = std::find(free_nodes2.begin(), free_nodes2.end(), node_id);
      free_nodes2.erase(it);
    }
  }
  
  // 3. 放置所有校验块到校验集群lucky_cid_
  Cluster &parity_cluster = cluster_table_[lucky_cid_];
  std::vector<unsigned int> free_parity_nodes;
  for (int j = 0; j < num_of_nodes_per_cluster_; j++) {
    free_parity_nodes.push_back(parity_cluster.nodes[j]);
  }
  
  for (int i = 0; i < m; i++) {
    my_assert(!free_parity_nodes.empty());
    int node_idx = random_index((int)free_parity_nodes.size());
    unsigned int node_id = free_parity_nodes[node_idx];
    stripe.blocks2nodes[k + i] = node_id;
    auto it = std::find(free_parity_nodes.begin(), free_parity_nodes.end(), node_id);
    free_parity_nodes.erase(it);
  }
  
  if (IF_DEBUG) {
    std::cout << "[DATA_DISPERSED_PARITY_AGGREGATED] Stripe " << stripe_id 
              << ": First " << first_group_size << " data blocks -> Cluster " << cluster_id1;
    if (k > m) {
      std::cout << ", Next " << (k - m) << " data blocks -> Cluster " << cluster_id2;
    }
    std::cout << ", All " << m << " parity blocks -> Cluster " << lucky_cid_ << std::endl;
  }
}

// ECWide放置策略实现
// 分区结构（以RS(8,3)为例）：
//   分区0: [D0,D1,D2]   → 数据分区，分散到不同集群
//   分区1: [D3,D4,D5]   → 数据分区，分散到不同集群
//   分区2: [D6,D7,P0]   → 共享集群 cl（倒数第二个分区）
//   分区3: [P1,P2]      → 共享校验集群 c0（最后一个分区）
void Coordinator::place_ecwide(unsigned int stripe_id, bool new_group)
{
  Stripe &stripe = stripe_table_[stripe_id];
  int k = stripe.ec->k;
  int m = stripe.ec->m;
  int n = k + m;
  int num_partitions = (int)stripe.ec->partition_plan.size();
  
  // 初始化 blocks2nodes
  stripe.blocks2nodes.clear();
  for (int i = 0; i < n; i++) {
    stripe.blocks2nodes.push_back(i);
  }
  
  // 分区索引：
  // - 前 num_partitions-2 个是数据分区（每m个数据块）
  // - 倒数第二个是 cl 分区（剩余数据块+P0）
  // - 最后一个是 c0 分区（P1,P2,...）
  int data_partition_count = num_partitions - 2;  // 数据分区数量
  int cl_partition_idx = num_partitions - 2;       // cl 分区索引
  int c0_partition_idx = num_partitions - 1;       // c0 分区索引
  
  if (new_group) {
    // 初始化本合并组可用的集群列表
    free_clusters_.clear();
    for (unsigned int i = 0; i < num_of_clusters_; i++) {
      free_clusters_.push_back(i);
    }

    // 计算需要的集群数量：
    // - 数据分区：每条带 data_partition_count 个，共 x 条带，需要 x * data_partition_count 个
    // - 当 k % m == 0 时，所有校验块(P0..P(m-1))共享同一个集群 → 只需要 1 个 parity 集群
    // - 其他情况保持原有语义：cl 集群 1 个 + c0 集群 1 个
    int required_clusters = 0;
    if (m > 0 && (k % m) == 0) {
      required_clusters = ec_schema_.x * data_partition_count + 1;
    } else {
      required_clusters = ec_schema_.x * data_partition_count + 2;
    }
    my_assert((int)free_clusters_.size() >= required_clusters);

    if (m > 0 && (k % m) == 0) {
      // 特殊情况：k % m == 0 时，cl 分区只包含 P0（无剩余数据块）
      // 希望本合并组内所有条带的 P0..P(m-1) 都在同一个集群
      int idx_par = random_index((int)free_clusters_.size());
      unsigned int parity_cid = free_clusters_[idx_par];
      lucky_cid_ = parity_cid;       // 作为 c0 集群
      ecwide_cl_cid_ = parity_cid;   // cl 分区也使用同一个集群
      // parity_cid 不再用于数据分区，从可用列表中移除
      free_clusters_.erase(free_clusters_.begin() + idx_par);
    } else {
      // 默认 ECWIDE 语义：P0 和其余校验块使用两个共享集群
      // 选择共享校验集群 c0 (lucky_cid_)
      int idx_c0 = random_index((int)free_clusters_.size());
      lucky_cid_ = free_clusters_[idx_c0];
      free_clusters_.erase(free_clusters_.begin() + idx_c0);

      // 选择共享 cl 集群 (ecwide_cl_cid_)
      int idx_cl = random_index((int)free_clusters_.size());
      ecwide_cl_cid_ = free_clusters_[idx_cl];
      free_clusters_.erase(free_clusters_.begin() + idx_cl);
    }
  } else {
    // 非首条带：验证集群有效性
    my_assert(lucky_cid_ < (unsigned int)num_of_clusters_);
    my_assert(ecwide_cl_cid_ < (unsigned int)num_of_clusters_);
    my_assert((int)free_clusters_.size() >= data_partition_count);
  }
  
  // 1) 放置数据分区（前 data_partition_count 个分区）到不同集群
  for (int i = 0; i < data_partition_count; i++) {
    my_assert(!free_clusters_.empty());
    int cluster_idx = random_index((int)free_clusters_.size());
    unsigned int cluster_id = free_clusters_[cluster_idx];
    free_clusters_.erase(free_clusters_.begin() + cluster_idx);
    
    Cluster &cluster = cluster_table_[cluster_id];
    std::vector<unsigned int> free_nodes;
    for (int j = 0; j < num_of_nodes_per_cluster_; j++) {
      free_nodes.push_back(cluster.nodes[j]);
    }
    
    int partition_size = (int)stripe.ec->partition_plan[i].size();
    for (int j = 0; j < partition_size; j++) {
      my_assert(!free_nodes.empty());
      int node_idx = random_index((int)free_nodes.size());
      unsigned int node_id = free_nodes[node_idx];
      int block_idx = stripe.ec->partition_plan[i][j];
      stripe.blocks2nodes[block_idx] = node_id;
      auto it = std::find(free_nodes.begin(), free_nodes.end(), node_id);
      free_nodes.erase(it);
    }
  }
  
  // 2) 放置 cl 分区（剩余数据块+P0）到共享集群 ecwide_cl_cid_
  {
    Cluster &cluster = cluster_table_[ecwide_cl_cid_];
    std::vector<unsigned int> free_nodes;
    for (int j = 0; j < num_of_nodes_per_cluster_; j++) {
      free_nodes.push_back(cluster.nodes[j]);
    }
    
    int partition_size = (int)stripe.ec->partition_plan[cl_partition_idx].size();
    for (int j = 0; j < partition_size; j++) {
      my_assert(!free_nodes.empty());
      int node_idx = random_index((int)free_nodes.size());
      unsigned int node_id = free_nodes[node_idx];
      int block_idx = stripe.ec->partition_plan[cl_partition_idx][j];
      stripe.blocks2nodes[block_idx] = node_id;
      auto it = std::find(free_nodes.begin(), free_nodes.end(), node_id);
      free_nodes.erase(it);
    }
  }
  
  // 3) 放置 c0 分区（P1,P2,...）到共享校验集群 lucky_cid_
  {
    Cluster &cluster = cluster_table_[lucky_cid_];
    std::vector<unsigned int> free_nodes;
    for (int j = 0; j < num_of_nodes_per_cluster_; j++) {
      free_nodes.push_back(cluster.nodes[j]);
    }
    
    int partition_size = (int)stripe.ec->partition_plan[c0_partition_idx].size();
    for (int j = 0; j < partition_size; j++) {
      my_assert(!free_nodes.empty());
      int node_idx = random_index((int)free_nodes.size());
      unsigned int node_id = free_nodes[node_idx];
      int block_idx = stripe.ec->partition_plan[c0_partition_idx][j];
      stripe.blocks2nodes[block_idx] = node_id;
      auto it = std::find(free_nodes.begin(), free_nodes.end(), node_id);
      free_nodes.erase(it);
    }
  }
  
  if (IF_DEBUG) {
    std::cout << "[ECWIDE] Stripe " << stripe_id << ": ";
    for (int i = 0; i < data_partition_count; i++) {
      unsigned int nid = stripe.blocks2nodes[stripe.ec->partition_plan[i][0]];
      unsigned int cid = node_table_[nid].map2cluster;
      std::cout << "DataPart" << i << "->C" << cid << " ";
    }
    std::cout << "| cl(D+P0)->C" << ecwide_cl_cid_ 
              << " | c0(P1..)->C" << lucky_cid_ << std::endl;
  }
}

// STAGED_O放置策略实现
// b>0时：数据组分散 + 剩余组(b data+P0)共享cl + 校验(P1..P_{m-1})共享c0
// b=0时：同OPTIMAL_MERGE（数据组分散 + 所有校验块共享一个集群）
//
// 分区来自 partition_optimal()：
//   b>0: [D0..D_{m-1}], ..., [D_{k-b}..D_{k-1}, P0], [P1..P_{m-1}]
//   b=0: [D0..D_{m-1}], ..., [P0, P1..P_{m-1}]
void Coordinator::place_staged_o(unsigned int stripe_id, bool new_group)
{
  Stripe &stripe = stripe_table_[stripe_id];
  int k = stripe.ec->k;
  int m = stripe.ec->m;
  int n = k + m;
  int b = k % m;
  int num_partitions = (int)stripe.ec->partition_plan.size();

  // 初始化 blocks2nodes
  stripe.blocks2nodes.clear();
  for (int i = 0; i < n; i++) {
    stripe.blocks2nodes.push_back(i);
  }

  if (b == 0) {
    // b=0: 同OPTIMAL_MERGE
    // 分区结构: [数据组0], [数据组1], ..., [P0,P1,...,P_{m-1}]
    int parity_idx = num_partitions - 1;
    int data_partition_count = parity_idx;

    if (new_group) {
      free_clusters_.clear();
      for (unsigned int i = 0; i < num_of_clusters_; i++) {
        free_clusters_.push_back(i);
      }
      my_assert((int)free_clusters_.size() >= data_partition_count + 1);
      int idx_par = random_index((int)free_clusters_.size());
      lucky_cid_ = free_clusters_[idx_par];
      free_clusters_.erase(free_clusters_.begin() + idx_par);
    } else {
      my_assert(lucky_cid_ < (unsigned int)num_of_clusters_);
      my_assert((int)free_clusters_.size() >= data_partition_count);
    }

    // 数据分区分散
    select_nodes_by_random(free_clusters_, stripe_id, data_partition_count);
    // 校验分区聚合到 lucky_cid_
    place_partition_to_cluster(stripe_id, parity_idx, lucky_cid_);
  } else {
    // b>0: 数据组分散 + 剩余组共享cl + 校验共享c0
    // 分区结构: [数据组0], ..., [D+P0(剩余组)], [P1..P_{m-1}(校验)]
    int c0_partition_idx = num_partitions - 1;       // 校验分区(P1..P_{m-1})
    int cl_partition_idx = num_partitions - 2;       // 剩余组分区(b data+P0)
    int data_partition_count = num_partitions - 2;   // 数据分区数量

    if (new_group) {
      free_clusters_.clear();
      for (unsigned int i = 0; i < num_of_clusters_; i++) {
        free_clusters_.push_back(i);
      }
      // 需要的集群: x*data_partition_count (数据) + 1 (cl) + 1 (c0)
      int required = ec_schema_.x * data_partition_count + 2;
      my_assert((int)free_clusters_.size() >= required);

      // 选择共享校验集群 c0 (lucky_cid_)
      int idx_c0 = random_index((int)free_clusters_.size());
      lucky_cid_ = free_clusters_[idx_c0];
      free_clusters_.erase(free_clusters_.begin() + idx_c0);

      // 选择共享剩余组集群 cl (ecwide_cl_cid_)
      int idx_cl = random_index((int)free_clusters_.size());
      ecwide_cl_cid_ = free_clusters_[idx_cl];
      free_clusters_.erase(free_clusters_.begin() + idx_cl);
    } else {
      my_assert(lucky_cid_ < (unsigned int)num_of_clusters_);
      my_assert(ecwide_cl_cid_ < (unsigned int)num_of_clusters_);
      my_assert((int)free_clusters_.size() >= data_partition_count);
    }

    // 1) 数据分区分散到不同集群
    for (int i = 0; i < data_partition_count; i++) {
      my_assert(!free_clusters_.empty());
      int cluster_idx = random_index((int)free_clusters_.size());
      unsigned int cluster_id = free_clusters_[cluster_idx];
      free_clusters_.erase(free_clusters_.begin() + cluster_idx);

      Cluster &cluster = cluster_table_[cluster_id];
      std::vector<unsigned int> free_nodes;
      for (int j = 0; j < num_of_nodes_per_cluster_; j++) {
        free_nodes.push_back(cluster.nodes[j]);
      }

      int partition_size = (int)stripe.ec->partition_plan[i].size();
      for (int j = 0; j < partition_size; j++) {
        my_assert(!free_nodes.empty());
        int node_idx = random_index((int)free_nodes.size());
        unsigned int node_id = free_nodes[node_idx];
        int block_idx = stripe.ec->partition_plan[i][j];
        stripe.blocks2nodes[block_idx] = node_id;
        auto it = std::find(free_nodes.begin(), free_nodes.end(), node_id);
        free_nodes.erase(it);
      }
    }

    // 2) 剩余组(b data+P0)放到共享集群 cl
    place_partition_to_cluster(stripe_id, cl_partition_idx, ecwide_cl_cid_);

    // 3) 校验(P1..P_{m-1})放到共享集群 c0
    place_partition_to_cluster(stripe_id, c0_partition_idx, lucky_cid_);

    if (IF_DEBUG) {
      std::cout << "[STAGED_O] Stripe " << stripe_id << ": ";
      for (int i = 0; i < data_partition_count; i++) {
        unsigned int nid = stripe.blocks2nodes[stripe.ec->partition_plan[i][0]];
        unsigned int cid = node_table_[nid].map2cluster;
        std::cout << "DataGrp" << i << "->C" << cid << " ";
      }
      std::cout << "| cl(D+P0)->C" << ecwide_cl_cid_
                << " | c0(P1..)->C" << lucky_cid_ << std::endl;
    }
  }
}

// AGG放置策略实现
// 同组条带的所有分区共享集群（数据组共享、剩余组共享、校验组共享）
// 合并后因为同一集群块数超过 m，需要迁移超限块
//
// 分区来自 partition_optimal()：
//   b>0: [D0..D_{m-1}], ..., [D_{k-b}..D_{k-1}, P0], [P1..P_{m-1}]
//   b=0: [D0..D_{m-1}], ..., [P0, P1..P_{m-1}]
//
// 例: RS(5,3), x=2:
//   S1 和 S2 的 [d0,d1,d2] 都在 C1, [d3,d4,p0] 都在 C2, [p1,p2] 都在 C3
//   合并后将 S1 的 d0-d2 移到 C4, d3-d4 移到 C5, 校验不变
void Coordinator::place_agg(unsigned int stripe_id, bool new_group)
{
  Stripe &stripe = stripe_table_[stripe_id];
  int k = stripe.ec->k;
  int m = stripe.ec->m;
  int n = k + m;
  int num_partitions = (int)stripe.ec->partition_plan.size();

  // 初始化 blocks2nodes
  stripe.blocks2nodes.clear();
  for (int i = 0; i < n; i++) {
    stripe.blocks2nodes.push_back(i);
  }

  if (new_group) {
    // 首条带：为每个分区选择一个集群，存储到 agg_partition_clusters_
    agg_partition_clusters_.clear();
    free_clusters_.clear();
    for (unsigned int i = 0; i < num_of_clusters_; i++) {
      free_clusters_.push_back(i);
    }
    my_assert((int)free_clusters_.size() >= num_partitions);

    for (int p = 0; p < num_partitions; p++) {
      int cluster_idx = random_index((int)free_clusters_.size());
      unsigned int cluster_id = free_clusters_[cluster_idx];
      free_clusters_.erase(free_clusters_.begin() + cluster_idx);
      agg_partition_clusters_.push_back(cluster_id);
    }
  } else {
    // 后续条带：复用同组首条带选好的集群
    my_assert((int)agg_partition_clusters_.size() == num_partitions);
  }

  // 将每个分区放到对应的共享集群
  for (int p = 0; p < num_partitions; p++) {
    unsigned int cluster_id = agg_partition_clusters_[p];
    Cluster &cluster = cluster_table_[cluster_id];
    std::vector<unsigned int> free_nodes;
    for (int j = 0; j < num_of_nodes_per_cluster_; j++) {
      free_nodes.push_back(cluster.nodes[j]);
    }

    int partition_size = (int)stripe.ec->partition_plan[p].size();
    for (int j = 0; j < partition_size; j++) {
      my_assert(!free_nodes.empty());
      int node_idx = random_index((int)free_nodes.size());
      unsigned int node_id = free_nodes[node_idx];
      int block_idx = stripe.ec->partition_plan[p][j];
      stripe.blocks2nodes[block_idx] = node_id;
      auto it = std::find(free_nodes.begin(), free_nodes.end(), node_id);
      free_nodes.erase(it);
    }
  }

  if (IF_DEBUG) {
    std::cout << "[AGG] Stripe " << stripe_id << ": ";
    for (int p = 0; p < num_partitions; p++) {
      std::cout << "Part" << p << "->C" << agg_partition_clusters_[p] << " ";
    }
    std::cout << (new_group ? "(new group)" : "(shared)") << std::endl;
  }
}

// DIS放置策略实现
// 同组条带的所有分区使用完全不相交的集群
// 合并后无需迁移，因为每个集群最多只有 m 个块
//
// 分区来自 partition_optimal()：
//   b>0: [D0..D_{m-1}], ..., [D_{k-b}..D_{k-1}, P0], [P1..P_{m-1}]
//   b=0: [D0..D_{m-1}], ..., [P0, P1..P_{m-1}]
//
// 例: RS(5,3), x=2:
//   S1: [d0,d1,d2]->C1, [d3,d4,p0]->C3, [p1,p2]->C5
//   S2: [d0,d1,d2]->C2, [d3,d4,p0]->C4, [p1,p2]->C6
//   合并后无需迁移
void Coordinator::place_dis(unsigned int stripe_id, bool new_group)
{
  Stripe &stripe = stripe_table_[stripe_id];
  int k = stripe.ec->k;
  int m = stripe.ec->m;
  int n = k + m;
  int num_partitions = (int)stripe.ec->partition_plan.size();

  // 初始化 blocks2nodes
  stripe.blocks2nodes.clear();
  for (int i = 0; i < n; i++) {
    stripe.blocks2nodes.push_back(i);
  }

  if (new_group) {
    // 初始化可用集群列表
    free_clusters_.clear();
    for (unsigned int i = 0; i < num_of_clusters_; i++) {
      free_clusters_.push_back(i);
    }
    // DIS 需要 x * num_partitions 个不同集群
    my_assert((int)free_clusters_.size() >= ec_schema_.x * num_partitions);
  } else {
    // 后续条带：剩余 free_clusters_ 足够分配
    my_assert((int)free_clusters_.size() >= num_partitions);
  }

  // 为每个分区从 free_clusters_ 中选一个独立的集群（不同条带不复用）
  for (int p = 0; p < num_partitions; p++) {
    my_assert(!free_clusters_.empty());
    int cluster_idx = random_index((int)free_clusters_.size());
    unsigned int cluster_id = free_clusters_[cluster_idx];
    free_clusters_.erase(free_clusters_.begin() + cluster_idx);

    Cluster &cluster = cluster_table_[cluster_id];
    std::vector<unsigned int> free_nodes;
    for (int j = 0; j < num_of_nodes_per_cluster_; j++) {
      free_nodes.push_back(cluster.nodes[j]);
    }

    int partition_size = (int)stripe.ec->partition_plan[p].size();
    for (int j = 0; j < partition_size; j++) {
      my_assert(!free_nodes.empty());
      int node_idx = random_index((int)free_nodes.size());
      unsigned int node_id = free_nodes[node_idx];
      int block_idx = stripe.ec->partition_plan[p][j];
      stripe.blocks2nodes[block_idx] = node_id;
      auto it = std::find(free_nodes.begin(), free_nodes.end(), node_id);
      free_nodes.erase(it);
    }

    if (IF_DEBUG) {
      std::cout << "[DIS] Stripe " << stripe_id 
                << " Part" << p << "->C" << cluster_id << " ";
    }
  }
  if (IF_DEBUG) {
    std::cout << std::endl;
  }
}

}
