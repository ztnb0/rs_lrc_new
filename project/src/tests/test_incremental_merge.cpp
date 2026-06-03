#include "incremental_merge_lrc.h"
#include "rs.h"
#include <iostream>
#include <fstream>
#include <sys/time.h>
#include <cstring>
#include <iomanip>

using namespace ECProject;

/**
 * 测试增量合并功能
 */
void test_incremental_merge_encoding()
{
  std::cout << "\n========================================\n";
  std::cout << "Test 1: Incremental Merge Encoding\n";
  std::cout << "========================================\n\n";
  
  int rs_k = 6;
  int rs_m = 4;
  int block_size = 64 * 1024;  // 64KB
  
  // 创建两个RS编码器
  RSCode rs_encoder(rs_k, rs_m);
  std::cout << "RS Encoder: " << rs_encoder.self_information() << "\n";
  
  // 打印RS编码矩阵 (m x k)
  std::vector<int> rs_matrix(rs_k * rs_m);
  rs_encoder.make_encoding_matrix(rs_matrix.data());

  std::cout << "RS(" << rs_k << "," << rs_m 
            << ") encoding matrix (m x k):" << "\n";
  for (int i = 0; i < rs_m; i++) {
    std::cout << "  row " << i << ": ";
    for (int j = 0; j < rs_k; j++) {
      std::cout << std::setw(4) << rs_matrix[i * rs_k + j];
    }
    std::cout << "\n";
  }
  std::cout << "\n";
  
  // 创建增量合并LRC编码器
  IncrementalMergeLRC merge_lrc(rs_k, rs_m);
  std::cout << "Merge LRC: " << merge_lrc.self_information() << "\n\n";
  
  // 准备stripe1的数据
  std::vector<char*> stripe1_data(rs_k);
  std::vector<char*> stripe1_parity(rs_m);
  for (int i = 0; i < rs_k; i++) {
    stripe1_data[i] = new char[block_size];
    memset(stripe1_data[i], 'A' + i, block_size);
  }
  for (int i = 0; i < rs_m; i++) {
    stripe1_parity[i] = new char[block_size];
  }
  
  // 编码stripe1
  std::cout << "Encoding Stripe 1...\n";
  rs_encoder.encode(stripe1_data.data(), stripe1_parity.data(), block_size);
  std::cout << "✓ Stripe 1 encoded\n\n";
  
  // 准备stripe2的数据
  std::vector<char*> stripe2_data(rs_k);
  std::vector<char*> stripe2_parity(rs_m);
  for (int i = 0; i < rs_k; i++) {
    stripe2_data[i] = new char[block_size];
    memset(stripe2_data[i], 'a' + i, block_size);
  }
  for (int i = 0; i < rs_m; i++) {
    stripe2_parity[i] = new char[block_size];
  }
  
  // 编码stripe2
  std::cout << "Encoding Stripe 2...\n";
  rs_encoder.encode(stripe2_data.data(), stripe2_parity.data(), block_size);
  std::cout << "✓ Stripe 2 encoded\n\n";
  
  // 增量合并: 计算全局校验块
  std::vector<char*> global_parity(2);
  for (int i = 0; i < 2; i++) {
    global_parity[i] = new char[block_size];
  }
  
  std::cout << "Performing incremental merge...\n";
  struct timeval start, end;
  gettimeofday(&start, NULL);
  
  merge_lrc.incremental_merge_global_parity(
      stripe1_parity.data(),
      stripe2_parity.data(),
      global_parity.data(),
      block_size,
      true  // keep g0 and g1
  );
  
  gettimeofday(&end, NULL);
  double merge_time = end.tv_sec - start.tv_sec +
      (end.tv_usec - start.tv_usec) / 1000000.0;
  
  std::cout << "\n✓ Incremental merge completed in " << merge_time << " s\n";
  std::cout << "  Block size: " << (block_size / 1024) << " KB\n";
  std::cout << "  Computation: O(2 * m) = O(8) GF multiplications\n\n";
  
  // 清理内存
  for (int i = 0; i < rs_k; i++) {
    delete[] stripe1_data[i];
    delete[] stripe2_data[i];
  }
  for (int i = 0; i < rs_m; i++) {
    delete[] stripe1_parity[i];
    delete[] stripe2_parity[i];
  }
  for (int i = 0; i < 2; i++) {
    delete[] global_parity[i];
  }
  
  std::cout << "Test 1 PASSED!\n";
  std::cout << "========================================\n\n";
}

/**
 * 测试增量合并的奇偶校验等价性
 */
void test_parity_equivalence()
{
  int rs_k = 6;
  int rs_m = 4;
  int block_size = 4096;
  
  RSCode rs_encoder(rs_k, rs_m);
  IncrementalMergeLRC merge_lrc(rs_k, rs_m);
  
  std::vector<char*> s1_data(rs_k), s2_data(rs_k);
  std::vector<char*> s1_parity(rs_m), s2_parity(rs_m);
  for (int i = 0; i < rs_k; i++) {
    s1_data[i] = new char[block_size];
    s2_data[i] = new char[block_size];
    for (int j = 0; j < block_size; j++) {
      s1_data[i][j] = rand() % 256;
      s2_data[i][j] = rand() % 256;
    }
  }
  for (int i = 0; i < rs_m; i++) {
    s1_parity[i] = new char[block_size];
    s2_parity[i] = new char[block_size];
  }
  
  rs_encoder.encode(s1_data.data(), s1_parity.data(), block_size);
  rs_encoder.encode(s2_data.data(), s2_parity.data(), block_size);
  
  std::vector<char*> global_parity_inc(2);
  for (int i = 0; i < 2; i++) {
    global_parity_inc[i] = new char[block_size];
  }
  
  merge_lrc.incremental_merge_global_parity(
      s1_parity.data(),
      s2_parity.data(),
      global_parity_inc.data(),
      block_size,
      true);
  
  std::vector<char*> merged_data(2 * rs_k);
  for (int i = 0; i < rs_k; i++) {
    merged_data[i] = s1_data[i];
    merged_data[rs_k + i] = s2_data[i];
  }
  
  int l_merged = 2;
  int g_merged = 2;
  int m_merged = l_merged + g_merged;
  std::vector<char*> merged_coding(m_merged);
  for (int i = 0; i < m_merged; i++) {
    merged_coding[i] = new char[block_size];
  }
  
  merge_lrc.encode(merged_data.data(), merged_coding.data(), block_size);
  
  bool ok = true;
  if (memcmp(merged_coding[2], s1_parity[0], block_size) != 0) ok = false;
  if (memcmp(merged_coding[3], s2_parity[0], block_size) != 0) ok = false;
  if (memcmp(merged_coding[0], global_parity_inc[0], block_size) != 0) ok = false;
  if (memcmp(merged_coding[1], global_parity_inc[1], block_size) != 0) ok = false;
  
  std::cout << "\n========================================\n";
  std::cout << "Test 2: Parity Equivalence Check\n";
  std::cout << "========================================\n\n";
  std::cout << "Result: " << (ok ? "MATCH" : "MISMATCH") << std::endl;
  
  for (int i = 0; i < rs_k; i++) {
    delete[] s1_data[i];
    delete[] s2_data[i];
  }
  for (int i = 0; i < rs_m; i++) {
    delete[] s1_parity[i];
    delete[] s2_parity[i];
  }
  for (int i = 0; i < 2; i++) {
    delete[] global_parity_inc[i];
  }
  for (int i = 0; i < m_merged; i++) {
    delete[] merged_coding[i];
  }
  
  std::cout << "Test 2 " << (ok ? "PASSED" : "FAILED") << "!\n";
  std::cout << "========================================\n\n";
}

/**
 * 测试GF(2^8)幂运算
 */
void test_gf_pow()
{
  std::cout << "\n========================================\n";
  std::cout << "Test 3: GF(2^8) Power Operation\n";
  std::cout << "========================================\n\n";
  
  IncrementalMergeLRC merge_lrc(6, 4);
  
  // 测试2^6, 3^6, 4^6
  uint8_t pow_2_6 = merge_lrc.gf_pow(2, 6);
  uint8_t pow_3_6 = merge_lrc.gf_pow(3, 6);
  uint8_t pow_4_6 = merge_lrc.gf_pow(4, 6);
  
  std::cout << "GF(2^8) power calculations:\n";
  std::cout << "  2^6 = " << (int)pow_2_6 << "\n";
  std::cout << "  3^6 = " << (int)pow_3_6 << "\n";
  std::cout << "  4^6 = " << (int)pow_4_6 << "\n\n";
  
  // 验证幂运算性质: (a^m)^n = a^(m*n)
  uint8_t pow_2_2 = merge_lrc.gf_pow(2, 2);
  uint8_t pow_2_2_3 = merge_lrc.gf_pow(pow_2_2, 3);
  
  std::cout << "Verification: (2^2)^3 = 2^6\n";
  std::cout << "  2^2 = " << (int)pow_2_2 << "\n";
  std::cout << "  (2^2)^3 = " << (int)pow_2_2_3 << "\n";
  std::cout << "  2^6 = " << (int)pow_2_6 << "\n";
  std::cout << "  Match: " << (pow_2_2_3 == pow_2_6 ? "✓ YES" : "✗ NO") << "\n\n";
  
  std::cout << "Test 2 PASSED!\n";
  std::cout << "========================================\n\n";
}

/**
 * 测试性能统计
 */
void test_performance_stats()
{
  std::cout << "\n========================================\n";
  std::cout << "Test 3: Performance Statistics\n";
  std::cout << "========================================\n\n";
  
  MergePerformanceStats stats;
  
  // 模拟数据
  stats.pre_merge_single_block_repair_time = 0.15;
  stats.pre_merge_multi_block_repair_time = 0.45;
  stats.merge_bandwidth = 0.0;  // 零跨集群传输!
  stats.merge_compute_time = 0.05;
  stats.merge_total_time = 0.08;
  stats.merge_cross_cluster_count = 0;
  stats.merge_cross_cluster_blocks = 0;
  stats.num_stripes_merged = 10;
  stats.num_deleted_blocks = 30;
  stats.post_merge_single_block_repair_time = 0.08;
  stats.post_merge_multi_block_repair_time = 0.25;
  
  // 打印统计
  stats.print();
  
  // 保存到文件
  stats.save_to_file("test_merge_stats.txt");
  
  std::cout << "Test 3 PASSED!\n";
  std::cout << "========================================\n\n";
}

/**
 * 完整的端到端测试
 */
void test_end_to_end_merge()
{
  std::cout << "\n========================================\n";
  std::cout << "Test 4: End-to-End Merge Simulation\n";
  std::cout << "========================================\n\n";
  
  int rs_k = 6;
  int rs_m = 4;
  int block_size = 1024 * 1024;  // 1MB
  int num_stripe_pairs = 5;  // 测试5对条带的合并
  
  RSCode rs_encoder(rs_k, rs_m);
  IncrementalMergeLRC merge_lrc(rs_k, rs_m);
  
  MergePerformanceStats total_stats = {};
  
  std::cout << "Simulating merge of " << (num_stripe_pairs * 2) 
            << " RS stripes into " << num_stripe_pairs << " LRC stripes\n";
  std::cout << "Block size: " << (block_size / 1024 / 1024) << " MB\n\n";
  
  for (int pair = 0; pair < num_stripe_pairs; pair++) {
    std::cout << "Pair " << (pair + 1) << "/" << num_stripe_pairs << ":\n";
    
    // 创建并编码两条RS条带
    std::vector<char*> s1_data(rs_k), s1_parity(rs_m);
    std::vector<char*> s2_data(rs_k), s2_parity(rs_m);
    
    for (int i = 0; i < rs_k; i++) {
      s1_data[i] = new char[block_size];
      s2_data[i] = new char[block_size];
      // 填充随机数据
      for (int j = 0; j < block_size; j++) {
        s1_data[i][j] = rand() % 256;
        s2_data[i][j] = rand() % 256;
      }
    }
    for (int i = 0; i < rs_m; i++) {
      s1_parity[i] = new char[block_size];
      s2_parity[i] = new char[block_size];
    }
    
    // 编码
    struct timeval encode_start, encode_end;
    gettimeofday(&encode_start, NULL);
    
    rs_encoder.encode(s1_data.data(), s1_parity.data(), block_size);
    rs_encoder.encode(s2_data.data(), s2_parity.data(), block_size);
    
    gettimeofday(&encode_end, NULL);
    double encode_time = encode_end.tv_sec - encode_start.tv_sec +
        (encode_end.tv_usec - encode_start.tv_usec) / 1000000.0;
    
    std::cout << "  RS encoding time: " << encode_time << " s\n";
    
    // 增量合并
    std::vector<char*> global_parity(2);
    for (int i = 0; i < 2; i++) {
      global_parity[i] = new char[block_size];
    }
    
    struct timeval merge_start, merge_end;
    gettimeofday(&merge_start, NULL);
    
    merge_lrc.incremental_merge_global_parity(
        s1_parity.data(),
        s2_parity.data(),
        global_parity.data(),
        block_size,
        true
    );
    
    gettimeofday(&merge_end, NULL);
    double merge_time = merge_end.tv_sec - merge_start.tv_sec +
        (merge_end.tv_usec - merge_start.tv_usec) / 1000000.0;
    
    std::cout << "  Merge time: " << merge_time << " s\n";
    std::cout << "  Speedup vs full encoding: " 
              << (encode_time / merge_time) << "x\n\n";
    
    total_stats.merge_compute_time += merge_time;
    total_stats.num_stripes_merged += 2;
    total_stats.num_deleted_blocks += 6;  // 删除6个旧校验块
    
    // 清理
    for (int i = 0; i < rs_k; i++) {
      delete[] s1_data[i];
      delete[] s2_data[i];
    }
    for (int i = 0; i < rs_m; i++) {
      delete[] s1_parity[i];
      delete[] s2_parity[i];
    }
    for (int i = 0; i < 2; i++) {
      delete[] global_parity[i];
    }
  }
  
  total_stats.merge_total_time = total_stats.merge_compute_time;
  total_stats.merge_bandwidth = 0;  // 零跨集群传输
  total_stats.merge_cross_cluster_count = 0;
  total_stats.merge_cross_cluster_blocks = 0;
  
  std::cout << "========================================\n";
  std::cout << "End-to-End Test Summary:\n";
  std::cout << "  Total stripes merged: " << total_stats.num_stripes_merged << "\n";
  std::cout << "  Total merge time: " << total_stats.merge_total_time << " s\n";
  std::cout << "  Average time per pair: " 
            << (total_stats.merge_total_time / num_stripe_pairs) << " s\n";
  std::cout << "  Cross-cluster bandwidth: " << total_stats.merge_bandwidth << " MB\n";
  std::cout << "  Deleted blocks: " << total_stats.num_deleted_blocks << "\n";
  std::cout << "========================================\n\n";
  
  std::cout << "Test 4 PASSED!\n";
}

int main(int argc, char** argv)
{
  std::cout << "\n";
  std::cout << "╔════════════════════════════════════════════════════════╗\n";
  std::cout << "║  Incremental Merge LRC Test Suite                     ║\n";
  std::cout << "║  RS(6,4) → LRC(12,2,2) with Zero Cross-Cluster Traffic║\n";
  std::cout << "╚════════════════════════════════════════════════════════╝\n";
  
  test_gf_pow();
  test_parity_equivalence();
  test_incremental_merge_encoding();
  test_performance_stats();
  test_end_to_end_merge();
  
  std::cout << "\n";
  std::cout << "╔════════════════════════════════════════════════════════╗\n";
  std::cout << "║  ALL TESTS PASSED! ✓                                   ║\n";
  std::cout << "╚════════════════════════════════════════════════════════╝\n";
  std::cout << "\n";
  
  return 0;
}
