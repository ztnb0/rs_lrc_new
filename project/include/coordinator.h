#pragma once

#include "tinyxml2.h"
#include "metadata.h"
#include "proxy.h"
#include "ec/incremental_merge_lrc.h"
#include <mutex>
#include <condition_variable>
#include <ylt/coro_rpc/coro_rpc_client.hpp>
#include <ylt/coro_rpc/coro_rpc_server.hpp>

namespace ECProject
{
  class Coordinator
  {
  public:
    Coordinator(std::string ip, int port, std::string xml_path);
    ~Coordinator();

    void run();
    // rpc调用, coordinator.cpp
    std::string checkalive(std::string msg);
    // set parameters
    void set_erasure_coding_parameters(ParametersInfo paras);
    // set, return proxy's ip and port
    SetResp request_set(std::vector<std::pair<std::string, size_t>> objects);
    void commit_object(std::vector<std::string> keys, bool commit);
    // get, return size of value
    size_t request_get(std::string key, std::string client_ip, int client_port);
    // delete
    void request_delete_by_stripe(std::vector<unsigned int> stripe_ids);
    // repair, repair a list of blocks in specified stripes (stripe_id>=0) or nodes (stripe_id=-1)
    RepairResp request_repair(std::vector<unsigned int> failed_ids, int stripe_id);
    // merge
    MergeResp request_merge(int step_size);

    // others
    std::vector<unsigned int> list_stripes();
    // aux.cpp
    void init_ec_schema(std::string config_file);

    private:
    // aux.cpp
    void init_cluster_info();
    void init_proxy_info();
    void reset_metadata();
    Stripe& new_stripe(size_t block_size, ErasureCode *ec);
    ErasureCode* new_ec_for_merge(int step_size);
    void find_out_stripe_partitions(unsigned int stripe_id);
    void init_placement_info(PlacementInfo &placement, std::string key,
                             size_t value_len, size_t block_size,
                             size_t tail_block_size);
    bool if_subject_to_fault_tolerance_lrc(
            ErasureCode *ec, std::vector<int> blocks_in_cluster,
            std::unordered_map<int, std::vector<int>> &group_blocks);
    bool if_subject_to_fault_tolerance_pc(
            ErasureCode *ec, std::vector<int> blocks_in_cluster,
            std::unordered_map<int, std::vector<int>> &col_blocks);

    // placement.cpp
    // placement: partition -> place, a partition in a seperate region(cluster)
    void generate_placement(unsigned int stripe_id);
    // node selection
    void select_nodes_by_random(std::vector<unsigned int>& free_clusters,
                                unsigned int stripe_id, int split_idx);
    void select_nodes_in_order(unsigned int stripe_id);
    // place a specific partition of a stripe onto a given cluster
    void place_partition_to_cluster(unsigned int stripe_id,
                                    int partition_idx,
                                    unsigned int cluster_id);
    // place data blocks dispersed and parity blocks aggregated
    void place_data_dispersed_parity_aggregated(unsigned int stripe_id, int k, int m);
    // ECWide placement strategy
    void place_ecwide(unsigned int stripe_id, bool new_group);
    // STAGED_O placement strategy
    void place_staged_o(unsigned int stripe_id, bool new_group);
    // AGG placement strategy: same-group stripes share all partition clusters
    void place_agg(unsigned int stripe_id, bool new_group);
    // DIS placement strategy: same-group stripes use disjoint clusters for all partitions
    void place_dis(unsigned int stripe_id, bool new_group);
    void print_placement_result(std::string msg);

    // repair
    void check_out_failures(
            int stripe_id, std::vector<unsigned int> failed_ids,
            std::unordered_map<unsigned int, std::vector<int>>& failure_map);
    bool concrete_repair_plans(int stripe_id,
                               std::vector<RepairPlan>& repair_plans,
                               std::vector<MainRepairPlan>& main_repairs,
                               std::vector<std::vector<HelpRepairPlan>>& help_repairs);
    bool concrete_repair_plans_pc(int stripe_id,
                                  std::vector<RepairPlan>& repair_plans,
                                  std::vector<MainRepairPlan>& main_repairs,
                                  std::vector<std::vector<HelpRepairPlan>>& help_repairs);
    void do_repair(std::vector<unsigned int> failed_ids, int stripe_id,
                   RepairResp& response);
    void simulation_repair(std::vector<MainRepairPlan>& main_repair,
                           int& cross_cluster_transfers);

    // merge
    void do_stripe_merge(MergeResp& response, int step_size);
    void rs_merge(MergeResp& response, int step_size);
    void rs_to_lrc_incremental_merge(MergeResp& response, MergePerformanceStats& perf_stats);//（实现）RS → LRC 增量计算
    void rs_to_lrc_traditional_merge(MergeResp& response, int step_size);//（实现）RS → LRC 传统重编码
    void rs_to_rs_incremental_merge(MergeResp& response, int step_size);//（实现）RS → RS 增量计算
    // ECWide 合并后迁移：将超出容错限制的数据块迁移到新集群
    int ecwide_post_merge_migration(unsigned int stripe_id, int m);
    void azu_lrc_merge(MergeResp& response, int step_size);
    // void lrc_merge(MergeResp& response, int step_size);
    void pc_merge(MergeResp& response, int step_size);
    void hpc_merge(MergeResp& response);
    void simulation_recalculation(MainRecalPlan& main_plan,
            int& cross_cluster_transfers);

    std::unique_ptr<coro_rpc::coro_rpc_server> rpc_server_{nullptr};
    std::unordered_map<std::string, std::unique_ptr<coro_rpc::coro_rpc_client>> proxies_;
    ECSchema ec_schema_;
    std::unordered_map<unsigned int, Cluster> cluster_table_;
    std::unordered_map<unsigned int, Node> node_table_;
    std::unordered_map<unsigned int, Stripe> stripe_table_;
    std::unordered_map<std::string, ObjectInfo> commited_object_table_;
    std::unordered_map<std::string, ObjectInfo> updating_object_table_;

    std::mutex mutex_;
    std::condition_variable cv_;
    unsigned int cur_stripe_id_;
    int num_of_clusters_;
    int num_of_nodes_per_cluster_;
    std::string ip_;
    int port_;
    std::string xml_path_;
    double time_;
    unsigned int cur_block_id_;
    unsigned int lucky_cid_;      // 共享校验集群 c0
    unsigned int ecwide_cl_cid_;   // ECWide 共享 cl 集群（剩余数据块+P0）
    std::vector<unsigned int> agg_partition_clusters_;  // AGG策略：每个分区对应的共享集群ID
    std::vector<std::vector<unsigned int>> merge_groups_;
    std::vector<unsigned int> free_clusters_;
    bool merged_flag_ = false;
  };
}
