#include "incremental_merge_lrc.h"
#include "metadata.h"
#include <iostream>
#include <fstream>
#include <iomanip>
#include <cstring>

extern "C" {
  #include "jerasure.h"
  #include "reed_sol.h"
  #include "galois.h"
}

using namespace ECProject;

IncrementalMergeLRC::IncrementalMergeLRC() 
    : Azu_LRC(12, 2, 3), rs_k(6), rs_m(4)
{
}

IncrementalMergeLRC::IncrementalMergeLRC(int rs_k, int rs_m)
    : Azu_LRC(rs_k * 2, 2, rs_m - 1), rs_k(rs_k), rs_m(rs_m)
{
  // 验证参数：k > m, m ≥ 2 (保证 g = m-1 ≥ 1)
  my_assert(rs_k > rs_m);
  my_assert(rs_m >= 2);
  my_assert(rs_m - 1 >= 1);  // g ≥ 1
}

uint8_t IncrementalMergeLRC::gf_pow(uint8_t base, int exponent)
{
  if (exponent == 0) return 1;
  if (base == 0) return 0;
  if (base == 1) return 1;
  
  uint8_t result = 1;
  uint8_t current = base;
  
  while (exponent > 0) {
    if (exponent & 1) {
      result = galois_single_multiply(result, current, w);
    }
    current = galois_single_multiply(current, current, w);
    exponent >>= 1;
  }
  
  return result;
}

void IncrementalMergeLRC::gf_vector_mad(int size, uint8_t coef, 
                                         uint8_t *vector, uint8_t *result)
{
  // result = result ⊕ (coef × vector)
  // 使用 jerasure 的 galois_w08_region_multiply SIMD 批量运算
  // 参数: region=source, multby=coef, nbytes=size, r2=dest, add=1(XOR into dest)
  galois_w08_region_multiply((char*)vector, (int)coef, size, (char*)result, 1);
}

void IncrementalMergeLRC::incremental_merge_global_parity(
    char **old_parity_s1,
    char **old_parity_s2,
    char **new_global_parity,
    int block_size,
    bool keep_g0_g1)
{
  if (IF_DEBUG) {
    std::cout << "[Incremental Merge] Computing " << g << " global parity blocks (using P1..P_{m-1})..." << std::endl;
  }
  
  // 全局校验块增量计算公式（跳过 P0，只使用 P1..P_{m-1}）：
  // G_i = S0_P_{i+1} ⊕ (base^k × S1_P_{i+1})  for i = 0..g-1 (g = m-1)
  // 其中 base = i+2（P_{i+1} 对应 Vandermonde 矩阵第 i+1 行，生成元为 i+2）
  // 输入 old_parity_s1[i] = S0_P_{i+1}, old_parity_s2[i] = S1_P_{i+1}
  
  for (int i = 0; i < g; i++) {
    int base = i + 2;  // P_{i+1} 对应 Vandermonde 矩阵行 i+1，生成元 = i+2
    
    // G_i = S0_P_{i+1} ⊕ (base^k × S1_P_{i+1})
    uint8_t coef = gf_pow(base, rs_k);
    memcpy(new_global_parity[i], old_parity_s1[i], block_size);
    gf_vector_mad(block_size, coef,
                  (uint8_t*)old_parity_s2[i],
                  (uint8_t*)new_global_parity[i]);
    if (IF_DEBUG) {
      std::cout << "  g" << i << " = s1_p" << (i+1) << " ⊕ (" << base << "^" << rs_k 
                << " × s2_p" << (i+1) << "), coef=" << (int)coef << std::endl;
    }
  }
  
  if (IF_DEBUG) {
    std::cout << "[Incremental Merge] Global parity computation completed!" << std::endl;
  }
}

bool IncrementalMergeLRC::check_which_global_parity_to_keep(
    char **stripe1_parity,
    char **stripe2_parity,
    int block_size)
{
  // 简化策略: 默认保留g0和g1,因为它们的计算系数更简单
  // 在实际应用中,可以根据校验块的可用性来决定
  
  // 检查p0和p1是否可用
  bool p0_p1_available = true;
  // 这里可以添加实际的可用性检查逻辑
  
  if (p0_p1_available) {
    std::cout << "[Check] Keeping g0 and g1 (simpler coefficients)" << std::endl;
    return true;  // 保留g0和g1
  } else {
    std::cout << "[Check] Keeping g2 and g3 (p0/p1 unavailable)" << std::endl;
    return false;  // 保留g2和g3
  }
}

IncrementalMergeLRC::MergedStripeInfo 
IncrementalMergeLRC::create_merged_stripe_info(
    unsigned int stripe1_id,
    unsigned int stripe2_id,
    unsigned int new_stripe_id)
{
  MergedStripeInfo info;
  info.merged_stripe_id = new_stripe_id;
  
  // 数据块: 12个 (6个来自s1, 6个来自s2)
  // 这些ID需要从stripe元数据中获取,这里只是框架
  
  // 局部校验块: 2个
  // l1 = s1_p0 (复用)
  // l2 = s2_p0 (复用)
  
  // 全局校验块: 2个 (新生成)
  
  // 需要删除的校验块: 
  // s1: p1, p2, p3 (p0被复用为l1)
  // s2: p1, p2, p3 (p0被复用为l2)
  // 另外还有2个计算但不保留的全局校验块
  
  info.keep_g0_g1 = true;  // 默认保留g0和g1
  
  return info;
}

std::string IncrementalMergeLRC::self_information()
{
  return "IncrementalMergeLRC(k=" + std::to_string(k) + 
         ",l=" + std::to_string(l) + 
         ",g=" + std::to_string(g) + 
         "|rs_k=" + std::to_string(rs_k) + 
         ",rs_m=" + std::to_string(rs_m) + ")";
}

void MergePerformanceStats::print() const
{
  std::cout << "\n========== Merge Performance Statistics ==========\n";
  
  std::cout << "\n[Pre-Merge Statistics]\n";
  std::cout << "  Single block repair time: " 
            << std::fixed << std::setprecision(4) 
            << pre_merge_single_block_repair_time << " s\n";
  std::cout << "  Multi-block repair time: " 
            << pre_merge_multi_block_repair_time << " s\n";
  
  std::cout << "\n[Merge Process Statistics]\n";
  std::cout << "  Number of stripes merged: " << num_stripes_merged << "\n";
  std::cout << "  Merge bandwidth overhead: " 
            << std::fixed << std::setprecision(2) 
            << merge_bandwidth << " MB\n";
  std::cout << "  Merge computation time: " 
            << std::fixed << std::setprecision(4) 
            << merge_compute_time << " s\n";
  std::cout << "  Merge total time: " 
            << merge_total_time << " s\n";
  std::cout << "  Cross-cluster transfers: " 
            << merge_cross_cluster_count << " times\n";
  std::cout << "  Cross-cluster blocks transferred: " 
            << merge_cross_cluster_blocks << " blocks\n";
  std::cout << "  Deleted blocks: " << num_deleted_blocks << "\n";
  
  std::cout << "\n[Post-Merge Statistics]\n";
  std::cout << "  Single block repair time: " 
            << std::fixed << std::setprecision(4) 
            << post_merge_single_block_repair_time << " s\n";
  std::cout << "  Multi-block repair time: " 
            << post_merge_multi_block_repair_time << " s\n";
  
  std::cout << "\n[Improvement]\n";
  std::cout << "  Single block repair speedup: " 
            << std::fixed << std::setprecision(2) 
            << (pre_merge_single_block_repair_time / post_merge_single_block_repair_time) 
            << "x\n";
  std::cout << "  Multi-block repair speedup: " 
            << (pre_merge_multi_block_repair_time / post_merge_multi_block_repair_time) 
            << "x\n";
  
  std::cout << "\n==================================================\n\n";
}

void MergePerformanceStats::save_to_file(const std::string& filename) const
{
  std::ofstream file(filename);
  if (!file.is_open()) {
    std::cerr << "Failed to open file: " << filename << std::endl;
    return;
  }
  
  file << "Merge Performance Statistics\n";
  file << "============================\n\n";
  
  file << "Pre-Merge Statistics:\n";
  file << "  Single block repair time: " << pre_merge_single_block_repair_time << " s\n";
  file << "  Multi-block repair time: " << pre_merge_multi_block_repair_time << " s\n\n";
  
  file << "Merge Process Statistics:\n";
  file << "  Number of stripes merged: " << num_stripes_merged << "\n";
  file << "  Merge bandwidth overhead: " << merge_bandwidth << " MB\n";
  file << "  Merge computation time: " << merge_compute_time << " s\n";
  file << "  Merge total time: " << merge_total_time << " s\n";
  file << "  Cross-cluster transfers: " << merge_cross_cluster_count << " times\n";
  file << "  Cross-cluster blocks transferred: " << merge_cross_cluster_blocks << " blocks\n";
  file << "  Deleted blocks: " << num_deleted_blocks << "\n\n";
  
  file << "Post-Merge Statistics:\n";
  file << "  Single block repair time: " << post_merge_single_block_repair_time << " s\n";
  file << "  Multi-block repair time: " << post_merge_multi_block_repair_time << " s\n\n";
  
  file << "Improvement:\n";
  file << "  Single block repair speedup: " 
       << (pre_merge_single_block_repair_time / post_merge_single_block_repair_time) << "x\n";
  file << "  Multi-block repair speedup: " 
       << (pre_merge_multi_block_repair_time / post_merge_multi_block_repair_time) << "x\n";
  
  file.close();
  std::cout << "Performance statistics saved to: " << filename << std::endl;
}

/**
 * 重写 bid2gid 以适配 IncrementalMergeLRC 的块布局
 * 块布局: [0, k) 数据块, [k, k+l) 局部校验, [k+l, k+l+g) 全局校验
 */
int IncrementalMergeLRC::bid2gid(int block_id)
{
  int group_id = -1;
  if (block_id < k) {
    // 数据块: 按 r 分组
    group_id = block_id / r;
  } else if (block_id >= k && block_id < k + l) {
    // 局部校验块: 每个局部校验块对应一个组
    group_id = block_id - k;
  } else if (block_id >= k + l && block_id < k + l + g) {
    // 全局校验块: 都属于组 l (最后一个组)
    group_id = l;
  } else {
    std::cerr << "Error: Invalid block_id " << block_id 
              << " in IncrementalMergeLRC::bid2gid" << std::endl;
    group_id = -1;
  }
  return group_id;
}

/**
 * 重写 idxingroup 以适配 IncrementalMergeLRC 的块布局
 */
int IncrementalMergeLRC::idxingroup(int block_id)
{
  if (block_id < k) {
    // 数据块: 在组内的索引
    return block_id % r;
  } else if (block_id >= k && block_id < k + l) {
    // 局部校验块: 在组内的索引是 r (最后一个位置)
    if (block_id - k < l - 1) {
      return r;
    } else {
      // 最后一个局部校验块可能对应不完整的组
      return k % r == 0 ? r : k % r;
    }
  } else if (block_id >= k + l && block_id < k + l + g) {
    // 全局校验块: 在全局组内的索引
    return block_id - k - l;
  } else {
    std::cerr << "Error: Invalid block_id " << block_id 
              << " in IncrementalMergeLRC::idxingroup" << std::endl;
    return -1;
  }
}

/**
 * 重写单块修复的辅助块选择
 * 关键修改：全局修复时只选择数据块，不选择局部校验块
 */
void IncrementalMergeLRC::help_blocks_for_single_block_repair_oneoff(
    int failure_idx, std::vector<std::vector<int>>& help_blocks)
{
  int parition_num = (int)partition_plan.size();
  if (!parition_num) {
    return;
  }

  if (local_or_column) {
    // 局部修复：使用同一组内的其他块
    int gid = bid2gid(failure_idx);
    for (int i = 0; i < parition_num; i++) {
      std::vector<int> help_block;
      int cnt = 0;
      for (auto bid : partition_plan[i]) {
        if (bid2gid(bid) == gid && bid != failure_idx) {
          help_block.push_back(bid);
          cnt++;
        }
      }
      if (cnt > 0) {
        help_blocks.push_back(help_block);
      }
    }
  } else {
    // 全局修复：优先使用数据块和局部校验块
    // 这样可以减少跨集群传输（局部校验块和数据块在同一集群）
    int main_par_idx = 0;
    std::vector<std::pair<int, int>> partition_idx_to_num;
    
    for (int i = 0; i < parition_num; i++) {
      int cnt = 0;
      for (auto bid : partition_plan[i]) {
        // 修改：选择数据块和局部校验块 (bid < k + l)
        // 不选择全局校验块 [k+l, k+l+g)
        if (bid < k + l && bid != failure_idx) {
          cnt++;
        }
        if (bid == failure_idx) {
          main_par_idx = i;
          cnt = 0;
          break;
        }
      }
      if (cnt > 0) {
        partition_idx_to_num.push_back(std::make_pair(i, cnt));
      }
    }
    
    // 按块数降序排序
    std::sort(partition_idx_to_num.begin(), partition_idx_to_num.end(),
              [](const std::pair<int, int>& a, const std::pair<int, int>& b) {
                return a.second > b.second;
              });
    
    // 从主分区选择数据块和局部校验块
    int cnt = 0;
    std::vector<int> main_help_block;
    for (auto idx : partition_plan[main_par_idx]) {
      if (idx != failure_idx && idx < k + l) {  // 选择数据块和局部校验块
        if (cnt < k) {
          main_help_block.push_back(idx);
          cnt++;
        } else {
          break;
        }
      }
    }
    if (cnt > 0) {
      help_blocks.push_back(main_help_block);
    }
    
    // 从其他分区选择数据块和局部校验块
    for (auto& pair : partition_idx_to_num) {
      if (cnt >= k) {
        break;
      }
      int par_idx = pair.first;
      std::vector<int> help_block;
      for (auto idx : partition_plan[par_idx]) {
        if (idx < k + l) {  // 选择数据块和局部校验块
          help_block.push_back(idx);
          cnt++;
          if (cnt >= k) {
            break;
          }
        }
      }
      if (help_block.size() > 0) {
        help_blocks.push_back(help_block);
      }
    }
  }
}
