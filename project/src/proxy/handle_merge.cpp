#include "proxy.h"
#include "ec/incremental_merge_lrc.h"
#include <thread>

namespace ECProject
{
  MainRecalResp Proxy::main_recal(MainRecalPlan recal_plan)
  {
    struct timeval start_time, end_time;
    double computing_time = 0;
    double cross_cluster_time = 0;

    bool if_partial_decoding = recal_plan.partial_decoding;
    size_t block_size = recal_plan.block_size;
    auto ec = ec_factory(recal_plan.ec_type, recal_plan.cp);
    ec->init_coding_parameters(recal_plan.cp);

    int parity_num = recal_plan.new_parity_block_ids.size();
    auto parity_idx_ptr = std::make_shared<std::vector<int>>();
    for (int i = 0; i < parity_num; i++) {
      parity_idx_ptr->push_back(recal_plan.new_locations[i].first);
    }

    auto original_lock_ptr = std::make_shared<std::mutex>();
    auto original_blocks_ptr = std::make_shared<std::vector<std::vector<char>>>();
    auto original_blocks_idx_ptr = std::make_shared<std::vector<int>>();

    auto get_from_node = [this, original_lock_ptr, original_blocks_ptr,
                          original_blocks_idx_ptr, block_size](
                          int block_idx, unsigned int block_id,
                          std::string node_ip, int node_port) mutable
    {
      std::string block_id_str = std::to_string(block_id);
      std::vector<char> tmp_val(block_size);
      bool res = read_from_datanode(block_id_str.c_str(), block_id_str.size(), 
              tmp_val.data(), block_size, node_ip.c_str(), node_port);
      if (!res) {
        pthread_exit(NULL);
      }
      original_lock_ptr->lock();
      original_blocks_ptr->push_back(tmp_val);
      original_blocks_idx_ptr->push_back(block_idx);
      original_lock_ptr->unlock();
    };

    auto partial_lock_ptr = std::make_shared<std::mutex>();
    auto partial_blocks_ptr = std::make_shared<std::vector<std::vector<char>>>();
    auto computing_time_ptr = std::make_shared<std::vector<double>>();

    auto get_from_proxy = [this, original_lock_ptr, original_blocks_ptr,
                           original_blocks_idx_ptr, partial_lock_ptr,
                           partial_blocks_ptr, block_size,
                           computing_time_ptr, parity_num]
                           (std::shared_ptr<asio::ip::tcp::socket> socket_ptr) mutable
    {
      asio::error_code error;
      std::vector<unsigned char> int_buf(sizeof(int));
      asio::read(*socket_ptr, asio::buffer(int_buf, int_buf.size()), error);
      int t_cluster_id = ECProject::bytes_to_int(int_buf);
      std::vector<unsigned char> int_flag_buf(sizeof(int));
      asio::read(*socket_ptr, asio::buffer(int_flag_buf, int_flag_buf.size()), error);
      int t_flag = ECProject::bytes_to_int(int_flag_buf);
      std::string msg = "data";
      if(t_flag)
        msg = "partial";
      if (IF_DEBUG) {
        std::cout << "[Main Proxy " << self_cluster_id_ << "] Try to get "
                  << msg << " blocks from the proxy in cluster " << t_cluster_id
                  << ". " << std::endl;
      }
      if (t_flag) {  // receive partial blocks from helper proxies
        std::vector<unsigned char> int_buf_num_of_blocks(sizeof(int));
        asio::read(*socket_ptr, asio::buffer(int_buf_num_of_blocks,
            int_buf_num_of_blocks.size()), error);
        int partial_block_num = ECProject::bytes_to_int(int_buf_num_of_blocks);
        if (partial_block_num != parity_num) {
          std::cout << "Error! partial_blocks_num != parity_num" << std::endl;
        }
        partial_lock_ptr->lock();
        for (int i = 0; i < parity_num; i++) {
          std::vector<char> tmp_val(block_size);
          asio::read(*socket_ptr, asio::buffer(tmp_val.data(), block_size), error);
          partial_blocks_ptr->push_back(tmp_val);
        }
        partial_lock_ptr->unlock();
      } else {  // receive data blocks from help proxies
        std::vector<unsigned char> int_buf_num_of_blocks(sizeof(int));
        asio::read(*socket_ptr, asio::buffer(int_buf_num_of_blocks,
            int_buf_num_of_blocks.size()), error);
        int block_num = ECProject::bytes_to_int(int_buf_num_of_blocks);
        for (int i = 0; i < block_num; i++) {
          std::vector<char> tmp_val(block_size);
          std::vector<unsigned char> block_idx_buf(sizeof(int));
          asio::read(*socket_ptr, asio::buffer(block_idx_buf,
              block_idx_buf.size()), error);
          int block_idx = ECProject::bytes_to_int(block_idx_buf);
          asio::read(*socket_ptr, asio::buffer(tmp_val.data(), block_size), error);
          original_lock_ptr->lock();
          original_blocks_ptr->push_back(tmp_val);
          original_blocks_idx_ptr->push_back(block_idx);
          original_lock_ptr->unlock();
        }
        std::vector<unsigned char> computing_time_buf(sizeof(double));
        asio::read(*socket_ptr, asio::buffer(computing_time_buf,
                                        computing_time_buf.size()));
        double temp_computing_time = bytes_to_double(computing_time_buf);
        computing_time_ptr->push_back(temp_computing_time);
      }

      if (IF_DEBUG){
        std::cout << "[Main Proxy " << self_cluster_id_
                  << "] Finish getting data from the proxy in cluster "
                  << t_cluster_id << std::endl;
      }
    };

    auto send_to_datanode = [this, block_size](
        unsigned int block_id, char *data, std::string node_ip, int node_port)
    {
      std::string block_id_str = std::to_string(block_id);
      write_to_datanode(block_id_str.c_str(), block_id_str.size(),
                        data, block_size, node_ip.c_str(), node_port);
    };

    // get original blocks inside cluster
    int num_of_original_blocks =
        (int)recal_plan.inner_cluster_help_blocks_info.size();
    if (num_of_original_blocks > 0) {
      std::vector<std::thread> readers;
      for (int i = 0; i < num_of_original_blocks; i++) {
        readers.push_back(std::thread(get_from_node,
            recal_plan.inner_cluster_help_blocks_info[i].first,
            recal_plan.inner_cluster_help_block_ids[i],
            recal_plan.inner_cluster_help_blocks_info[i].second.first,
            recal_plan.inner_cluster_help_blocks_info[i].second.second));
      }
      for (int i = 0; i < num_of_original_blocks; i++) {
        readers[i].join();
      }
    }
    if (IF_DEBUG) {
      std::cout << "[Main Proxy " << self_cluster_id_
                << "] Finish getting " << num_of_original_blocks
                << " blocks inside main cluster." << std::endl;
    }

    if (recal_plan.ec_type == Hierachical_PC) {
      int data_num = num_of_original_blocks;
      std::vector<char *> vt_data(data_num);
      std::vector<char *> vt_coding(parity_num);
      char **t_data = (char **)vt_data.data();
      char **t_coding = (char **)vt_coding.data();
      std::vector<std::vector<char>> vt_coding_area(parity_num, std::vector<char>(block_size));
      for (int i = 0; i < parity_num; i++) {
        t_coding[i] = vt_coding_area[i].data();
      }
      for (int i = 0; i < data_num; i++) {
        t_data[i] = original_blocks_ptr->at(i).data();
      }
      gettimeofday(&start_time, NULL);
      ec->perform_addition(t_data, t_coding, block_size, data_num, parity_num);
      gettimeofday(&end_time, NULL);
      double computing_time = end_time.tv_sec - start_time.tv_sec +
          (end_time.tv_usec - start_time.tv_usec) * 1.0 / 1000000;

      if (IF_DEBUG) {
        std::cout << "[Main Proxy" << self_cluster_id_
                  << "] set new parity blocks!" << std::endl;
      }
      std::vector<std::thread> writers;
      for (int i = 0; i < parity_num; i++) {
        writers.push_back(std::thread(send_to_datanode,
            recal_plan.new_parity_block_ids[i], t_coding[i],
            recal_plan.new_locations[i].second.first,
            recal_plan.new_locations[i].second.second));
      }
      for (int i = 0; i < parity_num; i++) {
        writers[i].join();
      }
    } else {
      gettimeofday(&start_time, NULL);
      // get blocks or partial blocks from other clusters
      int num_of_help_clusters = (int)recal_plan.help_clusters_info.size();
      int partial_cnt = 0;  // num of partial-block sets
      if (num_of_help_clusters > 0) {
        std::vector<std::thread> readers;
        for (int i = 0; i < num_of_help_clusters; i++) {
          int num_of_blocks_in_cluster =
              (int)recal_plan.help_clusters_info[i].blocks_info.size();
          bool t_flag = true;
          if (num_of_blocks_in_cluster <= parity_num) {
            t_flag = false;
          }
          t_flag = (if_partial_decoding && t_flag);
          if(!t_flag && IF_DIRECT_FROM_NODE) {  // transfer blocks directly
            num_of_original_blocks += num_of_blocks_in_cluster;
            for (int j = 0; j < num_of_blocks_in_cluster; j++) {
              readers.push_back(std::thread(get_from_node,
                  recal_plan.help_clusters_info[i].blocks_info[j].first, 
                  recal_plan.help_clusters_info[i].block_ids[j],
                  recal_plan.help_clusters_info[i].blocks_info[j].second.first,
                  recal_plan.help_clusters_info[i].blocks_info[j].second.second));
            }
          } else {  // transfer blocks through proxies
            if(t_flag) { // encode partial blocks and transfer
              partial_cnt++;
            } else {   // direct transfer original blocks
              num_of_original_blocks += num_of_blocks_in_cluster;
            }
            std::shared_ptr<asio::ip::tcp::socket>
                socket_ptr = std::make_shared<asio::ip::tcp::socket>(io_context_);
            acceptor_.accept(*socket_ptr);
            readers.push_back(std::thread(get_from_proxy, socket_ptr));
          }
        }
        int num_of_readers = (int)readers.size();
        for (int i = 0; i < num_of_readers; i++) {
          readers[i].join();
        }

        // simulate cross-cluster transfer
        if (IF_SIMULATE_CROSS_CLUSTER) {
          for (int i = 0; i < num_of_help_clusters; i++) {
            int num_of_blocks = (int)recal_plan.help_clusters_info[i].block_ids.size();
            bool t_flag = true;
            if (num_of_blocks <= parity_num) {
              t_flag = false;
            }
            t_flag = (if_partial_decoding && t_flag);
            if (t_flag) {
              num_of_blocks = parity_num;
            }
            size_t t_val_len = (int)block_size * num_of_blocks;
            std::string t_value = generate_random_string((int)t_val_len);
            transfer_to_networkcore(t_value.c_str(), t_val_len);
          }
        }

        if (computing_time_ptr->size() > 0) {
          auto max_decode = std::max_element(computing_time_ptr->begin(),
              computing_time_ptr->end());
          computing_time += *max_decode;
        }
      }
      gettimeofday(&end_time, NULL);
      cross_cluster_time += end_time.tv_sec - start_time.tv_sec +
          (end_time.tv_usec - start_time.tv_usec) * 1.0 / 1000000;

      if (IF_DEBUG) {
        std::cout << "[Main Proxy " << self_cluster_id_
                  << "] Finish getting blocks from other "
                  << num_of_help_clusters << " clusters." << std::endl;
      }
      
      my_assert(num_of_original_blocks == (int)original_blocks_ptr->size());
      if (num_of_original_blocks > 0 && if_partial_decoding) {  // encode-and-transfer
        std::vector<char *> v_data(num_of_original_blocks);
        std::vector<char *> v_coding(parity_num);
        char **data = (char **)v_data.data();
        char **coding = (char **)v_coding.data();
        for (int j = 0; j < num_of_original_blocks; j++) {
          data[j] = (*original_blocks_ptr)[j].data();
        }
        std::vector<std::vector<char>>
            v_coding_area(parity_num, std::vector<char>(block_size));
        for (int j = 0; j < parity_num; j++) {
          coding[j] = v_coding_area[j].data();
        }
              
        gettimeofday(&start_time, NULL);
        ec->encode_partial_blocks_for_encoding(data, coding, block_size,
            *original_blocks_idx_ptr, *parity_idx_ptr);
        gettimeofday(&end_time, NULL);
        computing_time += end_time.tv_sec - start_time.tv_sec +
            (end_time.tv_usec - start_time.tv_usec) * 1.0 / 1000000;
              
        partial_lock_ptr->lock();
        for (int j = 0; j < parity_num; j++) {
          partial_blocks_ptr->push_back(v_coding_area[j]);
        }
        partial_lock_ptr->unlock();
        partial_cnt++;
      }

      if (IF_DEBUG) {
        std::cout << "[Main Proxy " << self_cluster_id_
                  << "] Ready to decode! " << num_of_original_blocks << " vs "
                  << partial_cnt<< std::endl;
      }

      int data_num = num_of_original_blocks;
      if (if_partial_decoding) {
        data_num = partial_cnt * parity_num;
      }
      std::vector<char *> vt_data(data_num);
      std::vector<char *> vt_coding(parity_num);
      char **t_data = (char **)vt_data.data();
      char **t_coding = (char **)vt_coding.data();
      std::vector<std::vector<char>> vt_coding_area(parity_num, std::vector<char>(block_size));
      for (int i = 0; i < parity_num; i++) {
        t_coding[i] = vt_coding_area[i].data();
      }

      if (if_partial_decoding) {
        for (int i = 0; i < data_num; i++) {
          t_data[i] = partial_blocks_ptr->at(i).data();
        }
      } else {
        for (int i = 0; i < data_num; i++) {
          t_data[i] = original_blocks_ptr->at(i).data();
        }
      }

      if (IF_DEBUG) {
        std::cout << "[Main Proxy" << self_cluster_id_
                  << "] encoding!" << std::endl;
      }

      gettimeofday(&start_time, NULL);
      if (if_partial_decoding){
        ec->perform_addition(t_data, t_coding, block_size, data_num, parity_num);
      } else {
        ec->encode_partial_blocks_for_encoding(t_data, t_coding, block_size,
            *original_blocks_idx_ptr, *parity_idx_ptr);
      }
      gettimeofday(&end_time, NULL);
      computing_time += end_time.tv_sec - start_time.tv_sec +
          (end_time.tv_usec - start_time.tv_usec) * 1.0 / 1000000;
      
      if (IF_DEBUG) {
        std::cout << "[Main Proxy" << self_cluster_id_
                  << "] set new parity blocks!" << std::endl;
      }

      std::vector<std::thread> writers;
      for (int i = 0; i < parity_num; i++) {
        writers.push_back(std::thread(send_to_datanode,
            recal_plan.new_parity_block_ids[i], t_coding[i],
            recal_plan.new_locations[i].second.first,
            recal_plan.new_locations[i].second.second));
      }
      for (int i = 0; i < parity_num; i++) {
        writers[i].join();
      }
    }

    if (IF_DEBUG) {
      std::cout << "[Main Proxy" << self_cluster_id_ << "] finish recalculation! "
                << parity_num << " blocks! Computing time : "
                << computing_time << std::endl;
    }

    if (ec != nullptr) {
      delete ec;
      ec = nullptr;
    }

    MainRecalResp resp;
    resp.computing_time = computing_time;
    resp.cross_cluster_time = cross_cluster_time;
    return resp;
  }

  void Proxy::help_recal(HelpRecalPlan recal_plan)
  {
    struct timeval start_time, end_time;
    double computing_time = 0;

    bool if_partial_decoding = recal_plan.partial_decoding;
    bool t_flag = true;
    int num_of_original_blocks = (int)recal_plan.inner_cluster_help_blocks_info.size();
    int parity_num = (int)recal_plan.new_parity_block_idxs.size();
    if (num_of_original_blocks <= parity_num) {
      t_flag = false;
    }
    t_flag = (if_partial_decoding && t_flag);
    if (!t_flag && IF_DIRECT_FROM_NODE) {
      return;
    }

    size_t block_size = recal_plan.block_size;
    auto ec = ec_factory(recal_plan.ec_type, recal_plan.cp);
    ec->init_coding_parameters(recal_plan.cp);

    auto parity_idx_ptr = std::make_shared<std::vector<int>>(
        recal_plan.new_parity_block_idxs);

    auto original_lock_ptr = std::make_shared<std::mutex>();
    auto original_blocks_ptr = std::make_shared<std::vector<std::vector<char>>>();
    auto original_blocks_idx_ptr = std::make_shared<std::vector<int>>();

    auto get_from_node = [this, original_lock_ptr, original_blocks_ptr,
                          original_blocks_idx_ptr, block_size](
                          unsigned int block_id, int block_idx,
                          std::string node_ip, int node_port) mutable
    {
      std::string block_id_str = std::to_string(block_id);
      std::vector<char> tmp_val(block_size);
      bool res = read_from_datanode(block_id_str.c_str(), block_id_str.size(), 
              tmp_val.data(), block_size, node_ip.c_str(), node_port);
      if (!res) {
        pthread_exit(NULL);
      }
      original_lock_ptr->lock();
      original_blocks_ptr->push_back(tmp_val);
      original_blocks_idx_ptr->push_back(block_idx);
      original_lock_ptr->unlock();
    };
    if (IF_DEBUG) {
      std::cout << "[Helper Proxy" << self_cluster_id_
                << "] Ready to read blocks from data node!" << std::endl;
    }

    if (num_of_original_blocks > 0) {
      std::vector<std::thread> readers;
      for (int i = 0; i < num_of_original_blocks; i++) {
        readers.push_back(std::thread(get_from_node, 
                          recal_plan.inner_cluster_help_block_ids[i], 
                          recal_plan.inner_cluster_help_blocks_info[i].first,
                          recal_plan.inner_cluster_help_blocks_info[i].second.first,
                          recal_plan.inner_cluster_help_blocks_info[i].second.second));
      }
      for (int i = 0; i < num_of_original_blocks; i++) {
        readers[i].join();
      }
    }

    my_assert(num_of_original_blocks == (int)original_blocks_ptr->size());

    int value_size = 0;

    if (t_flag) {
      if (IF_DEBUG) {
        std::cout << "[Helper Proxy" << self_cluster_id_
                  << "] partial encoding with blocks " << std::endl;
        for (auto it = original_blocks_idx_ptr->begin();
             it != original_blocks_idx_ptr->end(); it++) {
          std::cout << (*it) << " ";
        }
        std::cout << std::endl;
      }
      // encode partial blocks
      std::vector<char *> v_data(num_of_original_blocks);
      std::vector<char *> v_coding(parity_num);
      char **data = (char **)v_data.data();
      char **coding = (char **)v_coding.data();
      std::vector<std::vector<char>> v_coding_area(parity_num, std::vector<char>(block_size));
      for (int j = 0; j < parity_num; j++) {
        coding[j] = v_coding_area[j].data();
      }
      for (int j = 0; j < num_of_original_blocks; j++) {
        data[j] = (*original_blocks_ptr)[j].data();
      }
      gettimeofday(&start_time, NULL);
      ec->encode_partial_blocks_for_encoding(data, coding, block_size,
          *original_blocks_idx_ptr, *parity_idx_ptr);
      gettimeofday(&end_time, NULL);
      computing_time = end_time.tv_sec - start_time.tv_sec +
          (end_time.tv_usec - start_time.tv_usec) * 1.0 / 1000000;

      // send to main proxy
      asio::ip::tcp::socket socket_(io_context_);
      asio::ip::tcp::resolver resolver(io_context_);
      asio::error_code con_error;
      if (IF_DEBUG) {
        std::cout << "[Helper Proxy" << self_cluster_id_
                  << "] Try to connect main proxy port "
                  << recal_plan.main_proxy_port << std::endl;
      }
      asio::connect(socket_, resolver.resolve({recal_plan.main_proxy_ip,
          std::to_string(recal_plan.main_proxy_port)}), con_error);
      if (!con_error && IF_DEBUG) {
        std::cout << "[Helper Proxy" << self_cluster_id_
                  << "] Connect to " << recal_plan.main_proxy_ip
                  << ":" << recal_plan.main_proxy_port << " success!"
                  << std::endl;
      }
      std::vector<unsigned char>
          int_buf_self_cluster_id = ECProject::int_to_bytes(self_cluster_id_);
      asio::write(socket_,
          asio::buffer(int_buf_self_cluster_id, int_buf_self_cluster_id.size()));
      std::vector<unsigned char> flag_buf = ECProject::int_to_bytes(1);
      asio::write(socket_, asio::buffer(flag_buf, flag_buf.size()));
      std::vector<unsigned char> int_buf_num_of_blocks = int_to_bytes(parity_num);
      asio::write(socket_,
          asio::buffer(int_buf_num_of_blocks, int_buf_num_of_blocks.size()));
      for (int j = 0; j < parity_num; j++) {
        asio::write(socket_, asio::buffer(coding[j], block_size));
        value_size += block_size;
      }
      std::vector<unsigned char> computing_time_buf = double_to_bytes(computing_time);
      asio::write(socket_, asio::buffer(computing_time_buf, computing_time_buf.size()));
    } else if(!IF_DIRECT_FROM_NODE)  {
      // send to main proxy
      asio::ip::tcp::socket socket_(io_context_);
      asio::ip::tcp::resolver resolver(io_context_);
      asio::error_code con_error;
      if (IF_DEBUG) {
        std::cout << "[Helper Proxy" << self_cluster_id_
                  << "] Try to connect main proxy port "
                  << recal_plan.main_proxy_port << std::endl;
      }
      asio::connect(socket_, resolver.resolve({recal_plan.main_proxy_ip,
            std::to_string(recal_plan.main_proxy_port)}), con_error);
      if (!con_error && IF_DEBUG) {
            std::cout << "[Helper Proxy" << self_cluster_id_
            << "] Connect to " << recal_plan.main_proxy_ip<< ":"
            << recal_plan.main_proxy_port << " success!" << std::endl;
      }
      
      std::vector<unsigned char>
          int_buf_self_cluster_id = ECProject::int_to_bytes(self_cluster_id_);
      asio::write(socket_, asio::buffer(int_buf_self_cluster_id,
          int_buf_self_cluster_id.size()));
      std::vector<unsigned char> flag_buf = ECProject::int_to_bytes(1);
      asio::write(socket_, asio::buffer(flag_buf, flag_buf.size()));
      std::vector<unsigned char>
          int_buf_num_of_blocks = int_to_bytes((int)original_blocks_idx_ptr->size());
      asio::write(socket_,
          asio::buffer(int_buf_num_of_blocks, int_buf_num_of_blocks.size()));

      int j = 0;
      for(auto it = original_blocks_idx_ptr->begin();
              it != original_blocks_idx_ptr->end(); it++, j++) { 
        // send index and value
        
        int block_idx = *it;
        std::vector<unsigned char> byte_block_idx = ECProject::int_to_bytes(block_idx);
        asio::write(socket_, asio::buffer(byte_block_idx, byte_block_idx.size()));
        asio::write(socket_, asio::buffer((*original_blocks_ptr)[j], block_size));
        value_size += block_size;
      }
    }
        
    if (IF_DEBUG) {
       std::cout << "[Helper Proxy" << self_cluster_id_
       << "] Send value to proxy" <<  recal_plan.main_proxy_port 
       << "! With length of " << ". computing time : " << computing_time << std::endl;
    }
  }

  // 增量合并：从两个 RS 条带的校验块计算新的 LRC 全局校验块
  MainRecalResp Proxy::incremental_recal(IncrementalRecalPlan recal_plan)
  {
    struct timeval start_time, end_time, compute_start, compute_end, io_start, io_end;
    gettimeofday(&start_time, NULL);
    
    MainRecalResp response;
    size_t block_size = recal_plan.block_size;
    int rs_k = recal_plan.rs_k;  // 6
    int rs_m = recal_plan.rs_m;  // 4
    double pure_compute_time = 0;
    double read_time = 0;
    double write_time = 0;
    
    // 只读取 P1..P_{m-1}（m-1 个校验块），跳过 P0（已复用为局部校验块）
    int num_parities = (int)recal_plan.stripe1_parity_info.size();  // m-1
    
    if (IF_DEBUG) {
      std::cout << "[Proxy" << self_cluster_id_ << "][Incremental Merge] "
                << "Computing new global parities from RS(" << rs_k << "," << rs_m 
                << ") using P1..P_{m-1} (" << num_parities << " parities per stripe)\n";
    }
    
    // 步骤1: 读取两个 RS 条带的 P1..P_{m-1} 校验块
    gettimeofday(&io_start, NULL);
    std::vector<std::vector<char>> stripe1_parities(num_parities, std::vector<char>(block_size));
    std::vector<std::vector<char>> stripe2_parities(num_parities, std::vector<char>(block_size));
    
    if (recal_plan.num_help_clusters == 0) {
      // 旧模式: 主 proxy 并行读取所有校验块（本地+远程）
      std::vector<std::thread> read_threads;
      read_threads.reserve(num_parities * 2);
      
      for (int i = 0; i < num_parities; i++) {
        read_threads.emplace_back([this, i, &recal_plan, &stripe1_parities, block_size]() {
          std::string block_id_str = std::to_string(recal_plan.stripe1_parity_ids[i]);
          auto& node_info = recal_plan.stripe1_parity_info[i];
          bool res = read_from_datanode(
              block_id_str.c_str(), block_id_str.size(),
              stripe1_parities[i].data(), block_size,
              node_info.first.c_str(), node_info.second);
          if (!res) {
            std::cerr << "[Proxy" << self_cluster_id_ << "][Incremental Merge] "
                      << "Failed to read stripe1 parity P" << (i+1) << std::endl;
          }
        });
      }
      
      for (int i = 0; i < num_parities; i++) {
        read_threads.emplace_back([this, i, &recal_plan, &stripe2_parities, block_size]() {
          std::string block_id_str = std::to_string(recal_plan.stripe2_parity_ids[i]);
          auto& node_info = recal_plan.stripe2_parity_info[i];
          bool res = read_from_datanode(
              block_id_str.c_str(), block_id_str.size(),
              stripe2_parities[i].data(), block_size,
              node_info.first.c_str(), node_info.second);
          if (!res) {
            std::cerr << "[Proxy" << self_cluster_id_ << "][Incremental Merge] "
                      << "Failed to read stripe2 parity P" << (i+1) << std::endl;
          }
        });
      }
      
      for (auto& t : read_threads) {
        t.join();
      }
    } else {
      // 分布式模式: 读本地块 + 通过 TCP 接收远程块
      std::vector<std::thread> read_threads;
      
      // 读取本地 stripe1 校验块
      for (int idx : recal_plan.local_s1_indices) {
        read_threads.emplace_back([this, idx, &recal_plan, &stripe1_parities, block_size]() {
          std::string block_id_str = std::to_string(recal_plan.stripe1_parity_ids[idx]);
          auto& node_info = recal_plan.stripe1_parity_info[idx];
          bool res = read_from_datanode(
              block_id_str.c_str(), block_id_str.size(),
              stripe1_parities[idx].data(), block_size,
              node_info.first.c_str(), node_info.second);
          if (!res) {
            std::cerr << "[Proxy" << self_cluster_id_ << "][Incremental Merge] "
                      << "Failed to read local stripe1 parity P" << (idx+1) << std::endl;
          }
        });
      }
      
      // 读取本地 stripe2 校验块
      for (int idx : recal_plan.local_s2_indices) {
        read_threads.emplace_back([this, idx, &recal_plan, &stripe2_parities, block_size]() {
          std::string block_id_str = std::to_string(recal_plan.stripe2_parity_ids[idx]);
          auto& node_info = recal_plan.stripe2_parity_info[idx];
          bool res = read_from_datanode(
              block_id_str.c_str(), block_id_str.size(),
              stripe2_parities[idx].data(), block_size,
              node_info.first.c_str(), node_info.second);
          if (!res) {
            std::cerr << "[Proxy" << self_cluster_id_ << "][Incremental Merge] "
                      << "Failed to read local stripe2 parity P" << (idx+1) << std::endl;
          }
        });
      }
      
      // 通过 TCP 接收来自 help proxy 的远程校验块
      auto recv_lock = std::make_shared<std::mutex>();
      auto get_from_helper = [this, recv_lock, &stripe1_parities, &stripe2_parities, block_size]
                             (std::shared_ptr<asio::ip::tcp::socket> socket_ptr) mutable
      {
        asio::error_code error;
        // 读取 cluster_id
        std::vector<unsigned char> cid_buf(sizeof(int));
        asio::read(*socket_ptr, asio::buffer(cid_buf, cid_buf.size()), error);
        // 读取 num_blocks
        std::vector<unsigned char> nb_buf(sizeof(int));
        asio::read(*socket_ptr, asio::buffer(nb_buf, nb_buf.size()), error);
        int num_blocks = ECProject::bytes_to_int(nb_buf);
        
        for (int i = 0; i < num_blocks; i++) {
          // 读取 stripe_flag (1=s1, 2=s2)
          std::vector<unsigned char> sf_buf(sizeof(int));
          asio::read(*socket_ptr, asio::buffer(sf_buf, sf_buf.size()), error);
          int stripe_flag = ECProject::bytes_to_int(sf_buf);
          // 读取 parity_index
          std::vector<unsigned char> pi_buf(sizeof(int));
          asio::read(*socket_ptr, asio::buffer(pi_buf, pi_buf.size()), error);
          int parity_index = ECProject::bytes_to_int(pi_buf);
          // 读取 block data
          std::vector<char> tmp(block_size);
          asio::read(*socket_ptr, asio::buffer(tmp.data(), block_size), error);
          
          recv_lock->lock();
          if (stripe_flag == 1) {
            memcpy(stripe1_parities[parity_index].data(), tmp.data(), block_size);
          } else {
            memcpy(stripe2_parities[parity_index].data(), tmp.data(), block_size);
          }
          recv_lock->unlock();
        }
      };
      
      // 接受 num_help_clusters 个 TCP 连接
      for (int i = 0; i < recal_plan.num_help_clusters; i++) {
        std::shared_ptr<asio::ip::tcp::socket>
            socket_ptr = std::make_shared<asio::ip::tcp::socket>(io_context_);
        acceptor_.accept(*socket_ptr);
        read_threads.emplace_back(get_from_helper, socket_ptr);
      }
      
      for (auto& t : read_threads) {
        t.join();
      }
    }
    
    gettimeofday(&io_end, NULL);
    read_time = io_end.tv_sec - io_start.tv_sec +
        (io_end.tv_usec - io_start.tv_usec) / 1000000.0;
    
    if (IF_DEBUG) {
      std::cout << "[Proxy" << self_cluster_id_ << "][Incremental Merge] "
                << "Read " << (num_parities * 2) << " parity blocks (read time: "
                << read_time << " s)\n";
    }
    
    // 步骤2: 增量计算新的全局校验块
    // G_i = S0_P_{i+1} ⊕ (base^k × S1_P_{i+1})  for i=0..m-2
    // 输入已经是 P1..P_{m-1}（跳过了 P0）
    
    gettimeofday(&compute_start, NULL);  // 开始纯计算计时
    
    // 使用 IncrementalMergeLRC 进行增量计算
    IncrementalMergeLRC merge_lrc(rs_k, rs_m);
    int global_parity_count = merge_lrc.g;  // g = m-1
    
    std::vector<std::vector<char>> new_global_parities(global_parity_count, std::vector<char>(block_size));
    
    // 准备指针数组（输入已经是 P1..P_{m-1}，共 num_parities = m-1 个）
    std::vector<char*> s1_ptrs(num_parities);
    std::vector<char*> s2_ptrs(num_parities);
    std::vector<char*> g_ptrs(global_parity_count);
    for (int i = 0; i < num_parities; i++) {
      s1_ptrs[i] = stripe1_parities[i].data();
      s2_ptrs[i] = stripe2_parities[i].data();
    }
    for (int i = 0; i < global_parity_count; i++) {
      g_ptrs[i] = new_global_parities[i].data();
    }
    
    // 调用增量合并函数（输入已是 P1..P_{m-1}）
    merge_lrc.incremental_merge_global_parity(
        s1_ptrs.data(), s2_ptrs.data(), g_ptrs.data(), block_size, recal_plan.keep_g0_g1);
    
    gettimeofday(&compute_end, NULL);  // 结束纯计算计时
    pure_compute_time = compute_end.tv_sec - compute_start.tv_sec +
        (compute_end.tv_usec - compute_start.tv_usec) / 1000000.0;
    
    if (IF_DEBUG) {
      std::cout << "[Proxy" << self_cluster_id_ << "][Incremental Merge] "
                << "Computed " << global_parity_count << " new global parity blocks (pure GF time: " 
                << pure_compute_time << " s)\n";
    }
    
    // 步骤3: 写入新的全局校验块
    gettimeofday(&io_start, NULL);
    for (int i = 0; i < global_parity_count; i++) {
      std::string block_id_str = std::to_string(recal_plan.new_global_parity_ids[i]);
      auto& node_info = recal_plan.new_global_parity_info[i];
      write_to_datanode(
          block_id_str.c_str(), block_id_str.size(),
          new_global_parities[i].data(), block_size,
          node_info.first.c_str(), node_info.second);
    }
    gettimeofday(&io_end, NULL);
    write_time = io_end.tv_sec - io_start.tv_sec +
        (io_end.tv_usec - io_start.tv_usec) / 1000000.0;
    
    if (IF_DEBUG) {
      std::cout << "[Proxy" << self_cluster_id_ << "][Incremental Merge] "
                << "Wrote " << global_parity_count << " new global parity blocks (write time: "
                << write_time << " s)\n";
    }
    
    gettimeofday(&end_time, NULL);
    double total_time = end_time.tv_sec - start_time.tv_sec +
        (end_time.tv_usec - start_time.tv_usec) / 1000000.0;
    // 只返回纯 GF(2^8) 计算时间，不包含读写 IO
    response.computing_time = pure_compute_time;
    
    if (IF_DEBUG) {
      std::cout << "[Proxy" << self_cluster_id_ << "][Incremental Merge] "
                << "Total time: " << total_time << " s "
                << "(read: " << read_time << " s, "
                << "compute: " << pure_compute_time << " s, "
                << "write: " << write_time << " s)\n";
    }
    
    return response;
  }

  // 帮助增量合并: 读取本地校验块并转发给主 proxy
  void Proxy::help_incremental_recal(HelpIncrementalRecalPlan recal_plan)
  {
    size_t block_size = recal_plan.block_size;
    int num_blocks = (int)recal_plan.blocks_info.size();
    
    if (IF_DEBUG) {
      std::cout << "[Helper Proxy" << self_cluster_id_
                << "][Incremental] Reading " << num_blocks
                << " local parity blocks to forward\n";
    }
    
    // 并行读取本地校验块
    std::vector<std::vector<char>> local_blocks(num_blocks, std::vector<char>(block_size));
    {
      std::vector<std::thread> readers;
      for (int i = 0; i < num_blocks; i++) {
        readers.emplace_back([this, i, &recal_plan, &local_blocks, block_size]() {
          std::string block_id_str = std::to_string(recal_plan.block_ids[i]);
          auto& node_info = recal_plan.blocks_info[i];
          bool res = read_from_datanode(
              block_id_str.c_str(), block_id_str.size(),
              local_blocks[i].data(), block_size,
              node_info.first.c_str(), node_info.second);
          if (!res) {
            std::cerr << "[Helper Proxy" << self_cluster_id_
                      << "][Incremental] Failed to read block " << recal_plan.block_ids[i] << std::endl;
          }
        });
      }
      for (auto& t : readers) {
        t.join();
      }
    }
    
    // 通过 TCP 转发给 main proxy
    asio::ip::tcp::socket socket_(io_context_);
    asio::ip::tcp::resolver resolver(io_context_);
    asio::error_code con_error;
    asio::connect(socket_, resolver.resolve({recal_plan.main_proxy_ip,
        std::to_string(recal_plan.main_proxy_port)}), con_error);
    
    if (con_error) {
      std::cerr << "[Helper Proxy" << self_cluster_id_
                << "][Incremental] Failed to connect to main proxy "
                << recal_plan.main_proxy_ip << ":" << recal_plan.main_proxy_port << std::endl;
      return;
    }
    
    // 发送: cluster_id, num_blocks, then for each: stripe_flag, parity_index, block_data
    std::vector<unsigned char> cid_buf = ECProject::int_to_bytes(self_cluster_id_);
    asio::write(socket_, asio::buffer(cid_buf, cid_buf.size()));
    
    std::vector<unsigned char> nb_buf = ECProject::int_to_bytes(num_blocks);
    asio::write(socket_, asio::buffer(nb_buf, nb_buf.size()));
    
    for (int i = 0; i < num_blocks; i++) {
      std::vector<unsigned char> sf_buf = ECProject::int_to_bytes(recal_plan.stripe_flags[i]);
      asio::write(socket_, asio::buffer(sf_buf, sf_buf.size()));
      
      std::vector<unsigned char> pi_buf = ECProject::int_to_bytes(recal_plan.parity_indices[i]);
      asio::write(socket_, asio::buffer(pi_buf, pi_buf.size()));
      
      asio::write(socket_, asio::buffer(local_blocks[i].data(), block_size));
    }
    
    if (IF_DEBUG) {
      std::cout << "[Helper Proxy" << self_cluster_id_
                << "][Incremental] Forwarded " << num_blocks
                << " parity blocks to main proxy\n";
    }
  }

  // RS → RS 增量合并：从两个 RS 条带的校验块增量计算新的 RS 校验块
  MainRecalResp Proxy::incremental_rs_merge_parity(IncrementalRSRecalPlan recal_plan)
  {
    struct timeval start_time, end_time, compute_start, compute_end, io_start, io_end;
    gettimeofday(&start_time, NULL);
    
    MainRecalResp response;
    size_t block_size = recal_plan.block_size;
    int rs_k = recal_plan.rs_k;  // 原始条带数据块数
    int rs_m = recal_plan.rs_m;  // 校验块数
    double pure_compute_time = 0;
    double read_time = 0;
    double write_time = 0;
    
    if (IF_DEBUG) {
      std::cout << "[Proxy" << self_cluster_id_ << "][Incremental RS Merge] "
                << "Computing " << rs_m << " new parity blocks from RS(" << rs_k << "," << rs_m << ") parities\n";
    }
    
    // 步骤1: 读取两个 RS 条带的所有校验块
    gettimeofday(&io_start, NULL);
    std::vector<std::vector<char>> stripe1_parities(rs_m, std::vector<char>(block_size));
    std::vector<std::vector<char>> stripe2_parities(rs_m, std::vector<char>(block_size));
    
    // 读取 stripe1 的校验块 (p0, p1, ..., p_{m-1})
    for (int i = 0; i < rs_m; i++) {
      std::string block_id_str = std::to_string(recal_plan.stripe1_parity_ids[i]);
      auto& node_info = recal_plan.stripe1_parity_info[i];
      bool res = read_from_datanode(
          block_id_str.c_str(), block_id_str.size(),
          stripe1_parities[i].data(), block_size,
          node_info.first.c_str(), node_info.second);
      if (!res) {
        std::cerr << "[Proxy" << self_cluster_id_ << "][Incremental RS Merge] "
                  << "Failed to read stripe1 parity " << i << std::endl;
      }
    }
    
    // 读取 stripe2 的校验块 (p0, p1, ..., p_{m-1})
    for (int i = 0; i < rs_m; i++) {
      std::string block_id_str = std::to_string(recal_plan.stripe2_parity_ids[i]);
      auto& node_info = recal_plan.stripe2_parity_info[i];
      bool res = read_from_datanode(
          block_id_str.c_str(), block_id_str.size(),
          stripe2_parities[i].data(), block_size,
          node_info.first.c_str(), node_info.second);
      if (!res) {
        std::cerr << "[Proxy" << self_cluster_id_ << "][Incremental RS Merge] "
                  << "Failed to read stripe2 parity " << i << std::endl;
      }
    }
    
    gettimeofday(&io_end, NULL);
    read_time = io_end.tv_sec - io_start.tv_sec +
        (io_end.tv_usec - io_start.tv_usec) / 1000000.0;
    
    if (IF_DEBUG) {
      std::cout << "[Proxy" << self_cluster_id_ << "][Incremental RS Merge] "
                << "Read " << (rs_m * 2) << " parity blocks (read time: "
                << read_time << " s)\n";
    }
    
    // 步骤2: 增量计算新的校验块
    // 基于 Vandermonde 矩阵的增量计算公式：
    // p'_i = s1_p_i ⊕ (base^k × s2_p_i)  for i = 0 to m-1
    // 其中 base = i + 1
    
    gettimeofday(&compute_start, NULL);  // 开始纯计算计时
    
    std::vector<std::vector<char>> new_parities(rs_m, std::vector<char>(block_size));
    int w = 8;  // GF(2^8)
    
    for (int i = 0; i < rs_m; i++) {
      int base = i + 1;  // Vandermonde 矩阵行索引: 1, 2, 3, 4, ...
      
      if (i == 0) {
        // p'_0 = s1_p0 ⊕ s2_p0 (系数为 1^k = 1)
        memcpy(new_parities[i].data(), stripe1_parities[i].data(), block_size);
        for (size_t j = 0; j < block_size; j++) {
          ((uint8_t*)new_parities[i].data())[j] ^= ((uint8_t*)stripe2_parities[i].data())[j];
        }
        
        if (IF_DEBUG) {
          std::cout << "  p'_" << i << " = s1_p" << i << " ⊕ s2_p" << i << std::endl;
        }
      } else {
        // p'_i = s1_p_i ⊕ (base^k × s2_p_i)
        // 计算 base^k 在 GF(2^8) 中的值
        uint8_t coef = 1;
        uint8_t current = base;
        int exponent = rs_k;
        
        // 快速幂算法计算 base^k
        while (exponent > 0) {
          if (exponent & 1) {
            coef = galois_single_multiply(coef, current, w);
          }
          current = galois_single_multiply(current, current, w);
          exponent >>= 1;
        }
        
        // p'_i = s1_p_i ⊕ (coef × s2_p_i)
        memcpy(new_parities[i].data(), stripe1_parities[i].data(), block_size);
        
        // 对 s2_p_i 的每个字节乘以系数后 XOR 到结果中
        for (size_t j = 0; j < block_size; j++) {
          uint8_t product = galois_single_multiply(coef, 
                              ((uint8_t*)stripe2_parities[i].data())[j], w);
          ((uint8_t*)new_parities[i].data())[j] ^= product;
        }
        
        if (IF_DEBUG) {
          std::cout << "  p'_" << i << " = s1_p" << i << " ⊕ (" << base << "^" << rs_k 
                    << " × s2_p" << i << "), coef=" << (int)coef << std::endl;
        }
      }
    }
    
    gettimeofday(&compute_end, NULL);  // 结束纯计算计时
    pure_compute_time = compute_end.tv_sec - compute_start.tv_sec +
        (compute_end.tv_usec - compute_start.tv_usec) / 1000000.0;
    
    if (IF_DEBUG) {
      std::cout << "[Proxy" << self_cluster_id_ << "][Incremental RS Merge] "
                << "Computed " << rs_m << " new parity blocks (pure GF time: " 
                << pure_compute_time << " s)\n";
    }
    
    // 步骤3: 写入新的校验块
    gettimeofday(&io_start, NULL);
    for (int i = 0; i < rs_m; i++) {
      std::string block_id_str = std::to_string(recal_plan.new_parity_ids[i]);
      auto& node_info = recal_plan.new_parity_info[i];
      write_to_datanode(
          block_id_str.c_str(), block_id_str.size(),
          new_parities[i].data(), block_size,
          node_info.first.c_str(), node_info.second);
    }
    gettimeofday(&io_end, NULL);
    write_time = io_end.tv_sec - io_start.tv_sec +
        (io_end.tv_usec - io_start.tv_usec) / 1000000.0;
    
    if (IF_DEBUG) {
      std::cout << "[Proxy" << self_cluster_id_ << "][Incremental RS Merge] "
                << "Wrote " << rs_m << " new parity blocks (write time: "
                << write_time << " s)\n";
    }
    
    gettimeofday(&end_time, NULL);
    response.computing_time = end_time.tv_sec - start_time.tv_sec +
        (end_time.tv_usec - start_time.tv_usec) / 1000000.0;
    
    if (IF_DEBUG) {
      std::cout << "[Proxy" << self_cluster_id_ << "][Incremental RS Merge] "
                << "Total time: " << response.computing_time << " s "
                << "(read: " << read_time << " s, "
                << "compute: " << pure_compute_time << " s, "
                << "write: " << write_time << " s)\n";
    }
    
    return response;
  }
}