#include "metadata.h"
#include <fstream>
#include <sstream>

namespace ECProject
{
  static const std::unordered_map<std::string, MultiStripePR> mspr_map = {
    {"RAND", RAND},
    {"DISPERSED", DISPERSED},
    {"AGGREGATED", AGGREGATED},
    {"HORIZONTAL", HORIZONTAL},
    {"VERTICAL", VERTICAL},
    {"OPTIMAL_MERGE", OPTIMAL_MERGE},  // 针对 RS → LRC 增量合并优化的策略
    {"DATA_DISPERSED_PARITY_AGGREGATED", DATA_DISPERSED_PARITY_AGGREGATED},  // 数据块分散+校验块聚集
    {"ECWIDE", ECWIDE},  // ECWide策略：每m个数据块一分区，剩余数据块+P0共享集群cl，其余校验块共享集群c0
    {"STAGED_O", STAGED_O},  // Staged_O策略：数据组分散+剩余组共享cl+校验共享c0（b>0时合并后迁移超限块）
    {"AGG", AGG},            // AGG策略：同组条带所有分区共享集群，合并后迁移超限块
    {"DIS", DIS}             // DIS策略：同组条带所有分区使用不相交集群，合并后无需迁移
  };

  static const std::unordered_map<std::string, MergeStrategy> merge_strategy_map = {
    {"INCREMENTAL", INCREMENTAL},        // RS → LRC 增量合并
    {"TRADITIONAL", TRADITIONAL},        // RS → RS 传统合并（重新编码）
    {"INCREMENTAL_RS", INCREMENTAL_RS},  // RS → RS 增量合并（增量计算）
    {"TRADITIONAL_LRC", TRADITIONAL_LRC} // RS → LRC 传统合并（从数据块重编码LRC校验块）
  };

  static const std::unordered_map<std::string, PlacementRule> pr_map = {
    {"FLAT", FLAT},
    {"RANDOM", RANDOM},
    {"OPTIMAL", OPTIMAL}
  };

  static const std::unordered_map<std::string, ECTYPE> ec_map = {
    {"RS", RS},
    {"EnlargedRS", ERS},
    {"AZURE_LRC", AZURE_LRC},
    {"AZURE_LRC_1", AZURE_LRC_1},
    {"OPTIMAL_LRC", OPTIMAL_LRC},
    {"OPTIMAL_CAUCHY_LRC", OPTIMAL_CAUCHY_LRC},
    {"UNIFORM_CAUCHY_LRC", UNIFORM_CAUCHY_LRC},
    {"PC", PC},
    {"Hierachical_PC", Hierachical_PC},
    {"HV_PC", HV_PC}
  };

  ECFAMILY check_ec_family(ECTYPE ec_type)
  {
    if (ec_type == AZURE_LRC || ec_type == AZURE_LRC_1 ||
        ec_type == OPTIMAL_LRC || ec_type == OPTIMAL_CAUCHY_LRC ||
        ec_type == UNIFORM_CAUCHY_LRC) {
      return LRCs;
    } else if (ec_type == PC || ec_type == Hierachical_PC ||
              ec_type == HV_PC) {
      return PCs;
    } else {
      return RSCodes;
    }
  }

  ErasureCode* ec_factory(ECTYPE ec_type, CodingParameters cp)
  {
    ErasureCode *ec;
    if (ec_type == RS) {
      ec = new RSCode(cp.k, cp.m);
    } else if (ec_type == ERS) {
      ec = new EnlargedRSCode(cp.k, cp.m);
      ec->init_coding_parameters(cp);
    } else if (ec_type == AZURE_LRC) {
      ec = new Azu_LRC(cp.k, cp.l, cp.g);
    } else if (ec_type == AZURE_LRC_1) {
      ec = new Azu_LRC_1(cp.k, cp.l, cp.g);
    } else if (ec_type == OPTIMAL_LRC) {
      ec = new Opt_LRC(cp.k, cp.l, cp.g);
    } else if (ec_type == OPTIMAL_CAUCHY_LRC) {
      ec = new Opt_Cau_LRC(cp.k, cp.l, cp.g);
    } else if (ec_type == UNIFORM_CAUCHY_LRC) {
      ec = new Uni_Cau_LRC(cp.k, cp.l, cp.g);
    } else if (ec_type == PC) {
      ec = new ProductCode(cp.k1, cp.m1, cp.k2, cp.m2);
    } else if (ec_type == Hierachical_PC) {
      ec = new HPC(cp.k1, cp.m1, cp.k2, cp.m2);
      ec->init_coding_parameters(cp);
    } else if (ec_type == HV_PC) {
      ec = new HVPC(cp.k1, cp.m1, cp.k2, cp.m2);
    } else {
      ec = nullptr;
    }
    return ec;
  }

  RSCode* rs_factory(ECTYPE ec_type, CodingParameters cp)
  {
    RSCode *rs;
    if (ec_type == RS) {
      rs = new RSCode(cp.k, cp.m);
    } else if (ec_type == ERS) {
      rs = new EnlargedRSCode(cp.k, cp.m);
      rs->init_coding_parameters(cp);
    } else {
      rs = nullptr;
    }
    return rs;
  }

  LocallyRepairableCode* lrc_factory(ECTYPE ec_type, CodingParameters cp)
  {
    LocallyRepairableCode *lrc;
    if (ec_type == AZURE_LRC) {
      lrc = new Azu_LRC(cp.k, cp.l, cp.g);
    } else if (ec_type == AZURE_LRC_1) {
      lrc = new Azu_LRC_1(cp.k, cp.l, cp.g);
    } else if (ec_type == OPTIMAL_LRC) {
      lrc = new Opt_LRC(cp.k, cp.l, cp.g);
    } else if (ec_type == OPTIMAL_CAUCHY_LRC) {
      lrc = new Opt_Cau_LRC(cp.k, cp.l, cp.g);
    } else if (ec_type == UNIFORM_CAUCHY_LRC) {
      lrc = new Uni_Cau_LRC(cp.k, cp.l, cp.g);
    } else {
      lrc = nullptr;
    }
    return lrc;
  }

  ProductCode* pc_factory(ECTYPE ec_type, CodingParameters cp)
  {
    ProductCode *pc;
    if (ec_type == PC) {
      pc = new ProductCode(cp.k1, cp.m1, cp.k2, cp.m2);
    } else if (ec_type == Hierachical_PC) {
      pc = new HPC(cp.k1, cp.m1, cp.k2, cp.m2);
      pc->init_coding_parameters(cp);
    } else if (ec_type == HV_PC) {
      pc = new HVPC(cp.k1, cp.m1, cp.k2, cp.m2);
    } else {
      pc = nullptr;
    }
    return pc;
  }

  ErasureCode* clone_ec(ECTYPE ec_type, ErasureCode* ec)
  {
    CodingParameters cp;
    ec->get_coding_parameters(cp);
    return ec_factory(ec_type, cp);
  }

  void parse_args(ParametersInfo& paras, std::string config_file)
  {
    std::unordered_map<std::string, std::string> config;
    std::ifstream file(config_file);
    if (file.is_open()) {
      std::string line;
      while (std::getline(file, line)) {
        if (line[0] == '[' || line[0] == '#' || line.empty())
          continue;

        std::stringstream ss(line);
        std::string key, value;
        if (std::getline(ss, key, '=') && std::getline(ss, value)) {
          // remove space around '='
          auto new_key_end = std::remove_if(key.begin(), key.end(),
                  [](unsigned char ch) { return std::isspace(ch); });
          key.erase(new_key_end, key.end());
          auto new_val_end = std::remove_if(value.begin(), value.end(),
              [](unsigned char ch) { return std::isspace(ch); });
          value.erase(new_val_end, value.end());
          config[key] = value;
        }
      }
      file.close();
    } else {
      std::cerr << "Unable to open " << config_file << std::endl;
      return;
    }

    paras.partial_decoding = (config["partial_decoding"] == "true");
    std::string temp = config["ec_type"];
    if (ec_map.find(temp) == ec_map.end()) {
      std::cerr << "Unknown ec_type: " << temp << std::endl;
      exit(0);
    } else {
      paras.ec_type = ec_map.at(temp);
    }
    temp = config["placement_rule"];
    if (pr_map.find(temp) == pr_map.end()) {
      std::cerr << "Unknown placement_rule: " << temp << std::endl;
      exit(0);
    } else {
      paras.placement_rule = pr_map.at(temp);
    }
    temp = config["multistripe_placement_rule"];
    if (mspr_map.find(temp) == mspr_map.end()) {
      std::cerr << "Unknown multistripe_placement_rule: " << temp << std::endl;
      exit(0);
    } else {
      paras.multistripe_placement_rule = mspr_map.at(temp);
    }
    
    // 解析 merge_strategy，如果未配置则默认为 INCREMENTAL
    temp = config.count("merge_strategy") > 0 ? config["merge_strategy"] : "INCREMENTAL";
    if (merge_strategy_map.find(temp) == merge_strategy_map.end()) {
      std::cerr << "Unknown merge_strategy: " << temp << std::endl;
      exit(0);
    } else {
      paras.merge_strategy = merge_strategy_map.at(temp);
    }
    
    paras.block_size = std::stoul(config["block_size"]) * 1024;
    paras.cp.x = std::stoi(config["x"]);
    paras.cp.k = std::stoi(config["k"]);
    paras.cp.m = std::stoi(config["m"]);
    paras.cp.l = std::stoi(config["l"]);
    paras.cp.g = std::stoi(config["g"]);
    paras.cp.k1 = std::stoi(config["k1"]);
    paras.cp.m1 = std::stoi(config["m1"]);
    paras.cp.k2 = std::stoi(config["k2"]);
    paras.cp.m2 = std::stoi(config["m2"]);

    if (check_ec_family(paras.ec_type) == LRCs) {
      paras.cp.m = paras.cp.l + paras.cp.g;
    } else if (check_ec_family(paras.ec_type) == PCs) {
      if (paras.ec_type == HV_PC) {
        paras.cp.m = paras.cp.k1 * paras.cp.m2 + paras.cp.k2 * paras.cp.m1;
      } else {
        paras.cp.m = paras.cp.k1 * paras.cp.m2 + paras.cp.k2 * paras.cp.m1
            + paras.cp.m1 * paras.cp.m2;
      }
    }

    std::cout << "*-*-*-*-*-*-*-EC-Info-*-*-*-*-*-*-*" << std::endl;
    std::cout << config["ec_type"] << " " << config["placement_rule"] << "(s) "
              << config["multistripe_placement_rule"] << "(m)" << std::endl;
    if (check_ec_family(paras.ec_type) == LRCs) {
      std::cout << "(" << paras.cp.k << "," << paras.cp.l
                << "," << paras.cp.g << ") ";
    } else if (check_ec_family(paras.ec_type) == PCs) {
      std::cout << "(" << paras.cp.k1 << "," << paras.cp.m1
                << "," << paras.cp.k2 << "," << paras.cp.m2 << ") ";
    } else {
      std::cout << "(" << paras.cp.k << "," << paras.cp.m << ") ";
    }
    std::cout << paras.cp.x << "(x) "
              << paras.block_size << "(bytes)\n";
    std::cout << "*-*-*-*-*-*-*-EC-Info-*-*-*-*-*-*-*" << std::endl;
  }

  int stripe_wide_after_merge(ParametersInfo paras, int step_size)
  {
     ECFAMILY ec_family = check_ec_family(paras.ec_type);
    if (ec_family == RSCodes) {
      // 根据 merge_strategy 计算合并后的块数
      if (paras.merge_strategy == INCREMENTAL || paras.merge_strategy == TRADITIONAL_LRC) {
        // RS → LRC(k*step_size, 2, m-1)
        int lrc_k = paras.cp.k * step_size;
        int lrc_l = 2;  // 局部校验
        int lrc_g = paras.cp.m - 1;  // 全局校验
        return lrc_k + lrc_l + lrc_g;
      } else {
        // 传统合并：RS → RS(k*step_size, m)
        paras.cp.k *= step_size;
        return paras.cp.k + paras.cp.m;
      }
    } else if (ec_family == LRCs) {
      paras.cp.k *= step_size;
      paras.cp.l *= step_size;
      return paras.cp.k + paras.cp.l + paras.cp.g;
    } else {
      if (paras.multistripe_placement_rule == VERTICAL) {
        paras.cp.k2 *= step_size;
      } else {
        paras.cp.k1 *= step_size;
      }
      if (paras.ec_type == HV_PC) {
        return (paras.cp.k1 + paras.cp.m1) * (paras.cp.k2 + paras.cp.m2)
            - paras.cp.m1 * paras.cp.m2;
      }
      return (paras.cp.k1 + paras.cp.m1) * (paras.cp.k2 * paras.cp.m2);
    }
  }
}
