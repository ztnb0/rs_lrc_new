#include "client.h"
#include <unistd.h>

using namespace ECProject;

void test_single_block_repair(Client &client, int block_num)
{
  auto stripe_ids = client.list_stripes();
  int stripe_num = stripe_ids.size();
  std::vector<double> repair_times;
  std::vector<double> decoding_times;
  std::vector<double> cross_cluster_times;
  std::vector<double> meta_times;
  std::vector<int> cross_cluster_transfers;
  std::vector<double> data_block_repair_times;  // 只记录数据块的修复时间
  std::vector<double> parity_block_repair_times;  // 只记录校验块的修复时间
  // std::cout << "Single-Block Repair:" << std::endl;
  for (int i = 0; i < stripe_num; i++) {
    // std::cout << "[Stripe " << i << " (ID=" << stripe_ids[i] << ")]" << std::endl;
    double temp_repair = 0;
    double temp_decoding = 0;
    double temp_cross_cluster = 0;
    double temp_meta = 0;
    int temp_cc_transfers = 0;
    int repair_count = 0;
    int data_block_count = 0;
    int parity_block_count = 0;
    double temp_data_repair = 0;
    double temp_parity_repair = 0;
    
    // 获取数据块数量 (假设前 k 个块是数据块)
    int k = 12;  // 默认值
    // 根据 block_num 判断数据块数量
    if (block_num == 8) {
      k = 5;   // RS(5,3)
    } else if (block_num == 10) {
      k = 6;   // RS(6,4)
    } else if (block_num == 11) {
      k = 7;   // RS(7,4)
    } else if (block_num == 13) {
      k = 10;  // RS(10,3) - 合并后
    } else if (block_num == 16) {
      k = 12;  // LRC(12,2,2)
    } else if (block_num == 18) {
      k = 14;  // LRC(14,2,2)
    }
    
    for (int j = 0; j < block_num; j++) {
      std::vector<unsigned int> failures;
      failures.push_back((unsigned int)j);
      try {
        auto resp = client.blocks_repair(failures, stripe_ids[i]);
        temp_repair += resp.repair_time;
        temp_decoding += resp.decoding_time;
        temp_cross_cluster += resp.cross_cluster_time;
        temp_meta += resp.meta_time;
        temp_cc_transfers += resp.cross_cluster_transfers;
        repair_count++;
        
        // 统计数据块 / 校验块的修复时间
        if (j < k) {
          temp_data_repair += resp.repair_time;
          data_block_count++;
        } else {
          temp_parity_repair += resp.repair_time;
          parity_block_count++;
        }
        
        // 输出单个块的修复时间
        // std::cout << "  Block " << j << ": repair_single = " << resp.repair_time 
        //           << "s, decoding = " << resp.decoding_time << "s" << std::endl;
      } catch (const std::exception& e) {
        std::cerr << "  [Warning] Failed to repair block " << j << ": " << e.what() << std::endl;
        std::cerr << "  Skipping this block and continuing..." << std::endl;
      }
    }
    
    // 记录数据块 / 校验块的平均修复时间
    if (data_block_count > 0) {
      data_block_repair_times.push_back(temp_data_repair / data_block_count);
    }
    if (parity_block_count > 0) {
      parity_block_repair_times.push_back(temp_parity_repair / parity_block_count);
    }
    
    if (repair_count == 0) {
      std::cerr << "  [Error] No blocks were successfully repaired for stripe " << i << std::endl;
      continue;
    }
    repair_times.push_back(temp_repair / repair_count);
    decoding_times.push_back(temp_decoding / repair_count);
    cross_cluster_times.push_back(temp_cross_cluster / repair_count);
    meta_times.push_back(temp_meta / repair_count);
    cross_cluster_transfers.push_back(temp_cc_transfers / repair_count);
    // std::cout << "repair = " << temp_repair / repair_count
    //           << "s, decoding = " << temp_decoding / repair_count
    //           << "s, cross-cluster = " << temp_cross_cluster / repair_count
    //           << "s, meta = " << temp_meta / repair_count
    //           << "s, cross-cluster-count = " << temp_cc_transfers / repair_count
    //           << ", repaired_blocks = " << repair_count << "/" << block_num
    //           << std::endl;
  }
  auto avg_repair = std::accumulate(repair_times.begin(),
      repair_times.end(), 0.0) / stripe_num;
  auto avg_decoding = std::accumulate(decoding_times.begin(),
      decoding_times.end(), 0.0) / stripe_num;
  auto avg_cross_cluster = std::accumulate(cross_cluster_times.begin(),
      cross_cluster_times.end(), 0.0) / stripe_num;
  auto avg_meta = std::accumulate(meta_times.begin(),
      meta_times.end(), 0.0) / stripe_num;
  auto avg_cc_transfers = std::accumulate(cross_cluster_transfers.begin(),
      cross_cluster_transfers.end(), 0) / stripe_num;
  
  // 计算数据块 / 校验块的平均修复时间
  double avg_data_repair = 0;
  if (!data_block_repair_times.empty()) {
    avg_data_repair = std::accumulate(data_block_repair_times.begin(),
        data_block_repair_times.end(), 0.0) / data_block_repair_times.size();
  }
  double avg_parity_repair = 0;
  if (!parity_block_repair_times.empty()) {
    avg_parity_repair = std::accumulate(parity_block_repair_times.begin(),
        parity_block_repair_times.end(), 0.0) / parity_block_repair_times.size();
  }
  
  std::cout << "[Single-Block Repair Average] "
            << "blocks = " << avg_repair << "s, "
            << "data blocks = " << avg_data_repair << "s, "
            << "parity blocks = " << avg_parity_repair << "s, "
            << "cross-cluster-count = " << avg_cc_transfers << std::endl;
}

void test_multiple_blocks_repair(Client &client, int block_num)
{
  auto stripe_ids = client.list_stripes();
  int stripe_num = stripe_ids.size();
  std::vector<double> repair_times;
  std::vector<double> decoding_times;
  std::vector<double> cross_cluster_times;
  std::vector<double> meta_times;
  std::vector<int> cross_cluster_transfers;
  int run_time = 5;
  // std::cout << "Multi-Block Repair:" << std::endl;
  for (int i = 0; i < stripe_num; i++) {
    // std::cout << "[Stripe " << i << "]" << std::endl;
    double temp_repair = 0;
    double temp_decoding = 0;
    double temp_cross_cluster = 0;
    double temp_meta = 0;
    int temp_cc_transfers = 0;
    for (int j = 0; j < run_time; j++) {
      int failed_num = random_range(2, 4);
      std::vector<int> failed_blocks;
      random_n_num(0, block_num - 1, failed_num, failed_blocks);
      std::vector<unsigned int> failures;
      for (auto& block : failed_blocks) {
        failures.push_back((unsigned int)block);
      }
      auto resp = client.blocks_repair(failures, stripe_ids[i]);
      temp_repair += resp.repair_time;
      temp_decoding += resp.decoding_time;
      temp_cross_cluster += resp.cross_cluster_time;
      temp_meta += resp.meta_time;
      temp_cc_transfers += resp.cross_cluster_transfers;
    }
    repair_times.push_back(temp_repair);
    decoding_times.push_back(temp_decoding);
    cross_cluster_times.push_back(temp_cross_cluster);
    meta_times.push_back(temp_meta);
    cross_cluster_transfers.push_back(temp_cc_transfers);
    // std::cout << "repair = " << temp_repair / block_num
    //           << "s, decoding = " << temp_decoding / block_num
    //           << "s, cross-cluster = " << temp_cross_cluster / block_num
    //           << "s, meta = " << temp_meta / block_num
    //           << "s, cross-cluster-count = " << temp_cc_transfers / block_num
    //           << std::endl;
  }
  auto avg_repair = std::accumulate(repair_times.begin(),
      repair_times.end(), 0.0) / (stripe_num * block_num);
  auto avg_decoding = std::accumulate(decoding_times.begin(),
      decoding_times.end(), 0.0) / (stripe_num * block_num);
  auto avg_cross_cluster = std::accumulate(cross_cluster_times.begin(),
      cross_cluster_times.end(), 0.0) / (stripe_num * block_num);
  auto avg_meta = std::accumulate(meta_times.begin(),
      meta_times.end(), 0.0) / (stripe_num * block_num);
  auto avg_cc_transfers = std::accumulate(cross_cluster_transfers.begin(),
      cross_cluster_transfers.end(), 0) / (stripe_num * block_num);
  // std::cout << "[Multi-Block Repair Summary] "
  //           << "repair = " << avg_repair << "s, "
  //           << "cross-cluster-count = " << avg_cc_transfers << std::endl;
}

void test_stripe_merging(Client &client, int step_size, const ParametersInfo &paras)
{
  my_assert(step_size > 1);
  auto stripe_ids = client.list_stripes();
  int stripe_num = stripe_ids.size();
  int merge_group_count = stripe_num / step_size;
  
  // 计算合并前后的编码参数
  int rs_k = paras.cp.k;
  int rs_m = paras.cp.m;
  
  std::cout << "\n========== Stripe Merging ==========" << std::endl;
  std::cout << "  Input stripes: " << stripe_num << " (" << merge_group_count << " merge groups)" << std::endl;
  
  auto resp = client.merge(step_size);
  
  // 根据 merge_strategy 显示不同的输出
  if (paras.merge_strategy == INCREMENTAL || paras.merge_strategy == TRADITIONAL_LRC) {
    int lrc_k = rs_k * step_size;
    int lrc_l = 2;  // 局部校验块数
    int lrc_g = rs_m - 1;  // 全局校验块数
    std::string tag = (paras.merge_strategy == INCREMENTAL) ? "INCREMENTAL" : "TRADITIONAL_LRC";
    std::cout << "  Merge: RS(" << rs_k << "," << rs_m << ") × " << step_size
              << " → LRC(" << lrc_k << "," << lrc_l << "," << lrc_g << ") [" << tag << "]" << std::endl;
  } else if (paras.merge_strategy == INCREMENTAL_RS) {
    int merged_rs_k = rs_k * step_size;
    std::cout << "  Merge: RS(" << rs_k << "," << rs_m << ") × " << step_size
              << " → RS(" << merged_rs_k << "," << rs_m << ") [INCREMENTAL_RS]" << std::endl;
  } else {
    int merged_rs_k = rs_k * step_size;
    std::cout << "  Merge: RS(" << rs_k << "," << rs_m << ") × " << step_size
              << " → RS(" << merged_rs_k << "," << rs_m << ") [TRADITIONAL]" << std::endl;
  }
  
  std::cout << "  Total merging time: " << resp.merging_time << "s" << std::endl;
  std::cout << "  Total computing time: " << resp.computing_time << "s" << std::endl;
  std::cout << "  Total cross-cluster transfers: " << resp.cross_cluster_transfers << std::endl;
  std::cout << "  Average per merge group: "
            << "merging = " << resp.merging_time / merge_group_count << "s, "
            << "computing = " << resp.computing_time / merge_group_count << "s" << std::endl;
  std::cout << "====================================\n" << std::endl;
}

int main(int argc, char **argv)
{
  if (argc != 3) {
    std::cout << "./run_client stripe_num config_file" << std::endl;
    exit(0);
  }

  char buff[256];
  getcwd(buff, 256);
  std::string cwf = std::string(argv[0]);
  std::string config_path = std::string(buff) +
      cwf.substr(1, cwf.rfind('/') - 1) + "/../" + std::string(argv[2]);

  ParametersInfo paras;
  parse_args(paras, config_path);
  int block_num = paras.cp.k + paras.cp.m;

  int stripe_num = std::stoi(argv[1]);
  // 确保条带数是 x 的倍数
  if (stripe_num % paras.cp.x != 0) {
    std::cerr << "Error: stripe_num (" << stripe_num << ") must be a multiple of x (" 
              << paras.cp.x << ")" << std::endl;
    exit(1);
  }
  
   //Client client("192.168.0.81", CLIENT_PORT, "192.168.0.81", COORDINATOR_PORT);     
  Client client("0.0.0.0", CLIENT_PORT, "0.0.0.0", COORDINATOR_PORT);

  // set erasure coding parameters
  client.set_ec_parameters(paras);

  struct timeval start_time, end_time;
  // generate key-value pair
  int value_length = (int)paras.block_size * paras.cp.k;
  std::unordered_map<std::string, std::string> key_value;
  generate_unique_random_strings(5, value_length, stripe_num, key_value);

  // set
  double set_time = 0;
  for (auto& kv : key_value) {
    gettimeofday(&start_time, NULL);
    double encoding_time = client.set(kv.first, kv.second);
    gettimeofday(&end_time, NULL);
    double temp_time = end_time.tv_sec - start_time.tv_sec +
        (end_time.tv_usec - start_time.tv_usec) / 1000000.0;
    set_time += temp_time;
  }
  std::cout << "Total set time: " << set_time << "s, average set time: "
            << set_time / stripe_num << "s" << std::endl;

  // single-block repair (pre-merge) - disabled for faster testing
  // std::cout << "[Pre-merging] ";
  // test_single_block_repair(client, block_num);

  // merge
  test_stripe_merging(client, paras.cp.x, paras);

  // // single-block repair (post-merge)
  // block_num = stripe_wide_after_merge(paras, paras.cp.x);
  // std::cout << "[Post-merging] ";
  // test_single_block_repair(client, block_num);

  // final summary
  std::string strategy_name;
  if (paras.merge_strategy == INCREMENTAL) {
    strategy_name = "INCREMENTAL";
  } else if (paras.merge_strategy == INCREMENTAL_RS) {
    strategy_name = "INCREMENTAL_RS";
  } else if (paras.merge_strategy == TRADITIONAL_LRC) {
    strategy_name = "TRADITIONAL_LRC";
  } else {
    strategy_name = "TRADITIONAL";
  }
  std::cout << "[Summary] " << strategy_name << " merge of " << stripe_num 
            << " stripes completed successfully!" << std::endl;

  // delete
  client.delete_all_stripes();

  return 0;
}