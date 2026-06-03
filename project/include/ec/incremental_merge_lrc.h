#pragma once

#include "lrc.h"
#include "rs.h"
#include <vector>
#include <unordered_map>

namespace ECProject
{
  /**
   * Incremental Merge LRC: 将两个RS(k,m)条带合并成LRC(2k,2,m-1)
   * 
   * 合并策略:
   * - 局部校验块: l0=s1_p0, l1=s2_p0 (直接复用，不参与全局校验计算)
   * - 全局校验块: 增量计算，只使用 P1..P_{m-1}（跳过 P0，避免跨集群开销）
   *   g0 = s1_p1 ⊕ (2^k × s2_p1)
   *   g1 = s1_p2 ⊕ (3^k × s2_p2)
   *   ...
   *   g_{m-2} = s1_p_{m-1} ⊕ (m^k × s2_p_{m-1})
   * - 共 m-1 个全局校验块，保证容错能力
   */
  class IncrementalMergeLRC : public Azu_LRC
  {
  public:
    // 原始RS参数
    int rs_k;  // RS数据块数 (6)
    int rs_m;  // RS校验块数 (4)
    
    // 合并后LRC参数  
    // k = rs_k * 2
    // l = 2 (局部校验块: 复用 s1_p0, s2_p0)
    // g = rs_m - 1 (全局校验块: 由 P1..P_{m-1} 增量计算)
    
    IncrementalMergeLRC();
    IncrementalMergeLRC(int rs_k, int rs_m);
    ~IncrementalMergeLRC() override {}

    /**
     * 增量计算全局校验块（只使用 P1..P_{m-1}，跳过 P0）
     * @param old_parity_s1 第一条带的 P1..P_{m-1} 校验块（m-1个）
     * @param old_parity_s2 第二条带的 P1..P_{m-1} 校验块（m-1个）
     * @param new_global_parity 新生成的全局校验块（m-1个）
     * @param block_size 块大小
     * @param keep_g0_g1 保留（不再使用，保持接口兼容）
     */
    void incremental_merge_global_parity(
        char **old_parity_s1,  // s1的 P1..P_{m-1} 校验块（m-1个）
        char **old_parity_s2,  // s2的 P1..P_{m-1} 校验块（m-1个）
        char **new_global_parity,  // 新的 m-1 个全局校验块
        int block_size,
        bool keep_g0_g1 = true);

    /**
     * 检查应该保留哪两个全局校验块以保证最大容错能力
     * @param stripe1_parity s1的校验块
     * @param stripe2_parity s2的校验块
     * @return true保留g0和g1,false保留g2和g3
     */
    bool check_which_global_parity_to_keep(
        char **stripe1_parity,
        char **stripe2_parity,
        int block_size);

    /**
     * 计算GF(2^8)中的幂次: base^exponent
     */
    uint8_t gf_pow(uint8_t base, int exponent);

    /**
     * GF(2^8)向量乘加: result = result ⊕ (coef × vector)
     */
    void gf_vector_mad(int size, uint8_t coef, uint8_t *vector, uint8_t *result);

    std::string self_information() override;

    /**
     * 重写块ID到组ID的映射，适配新的块布局
     * 块布局: [0, k) 数据块, [k, k+l) 局部校验, [k+l, k+l+g) 全局校验
     */
    int bid2gid(int block_id) override;
    int idxingroup(int block_id) override;
    
    /**
     * 重写单块修复的辅助块选择，正确处理新的块布局
     */
    void help_blocks_for_single_block_repair_oneoff(
        int failure_idx, 
        std::vector<std::vector<int>>& help_blocks) override;

    /**
     * 从两个RS条带创建合并后的LRC条带
     * @param stripe1_id 第一条带ID
     * @param stripe2_id 第二条带ID
     * @return 合并后的条带信息
     */
    struct MergedStripeInfo {
      unsigned int merged_stripe_id;
      std::vector<unsigned int> data_block_ids;  // 12个数据块ID
      std::vector<unsigned int> local_parity_ids;  // 2个局部校验块ID (复用旧的)
      std::vector<unsigned int> global_parity_ids;  // 2个全局校验块ID (新生成)
      std::vector<unsigned int> deleted_parity_ids;  // 需要删除的旧校验块ID
      bool keep_g0_g1;  // 保留哪两个全局校验块
    };

    MergedStripeInfo create_merged_stripe_info(
        unsigned int stripe1_id,
        unsigned int stripe2_id,
        unsigned int new_stripe_id);
  };

  /**
   * 合并性能统计
   */
  struct MergePerformanceStats {
    // 合并前统计
    double pre_merge_single_block_repair_time;  // 单块修复时间
    double pre_merge_multi_block_repair_time;   // 多块修复时间
    
    // 合并过程统计
    double merge_bandwidth;  // 合并带宽开销(MB)
    double merge_compute_time;  // 合并计算时间(s)
    double merge_total_time;  // 合并总时间(s)
    int merge_cross_cluster_count;  // 跨集群传输次数
    int merge_cross_cluster_blocks;  // 跨集群传输块数
    
    // 合并后统计
    double post_merge_single_block_repair_time;  // 单块修复时间
    double post_merge_multi_block_repair_time;   // 多块修复时间
    
    // 额外信息
    int num_stripes_merged;  // 合并的条带数
    int num_deleted_blocks;  // 删除的块数
    
    void print() const;
    void save_to_file(const std::string& filename) const;
  };
  
} // namespace ECProject
