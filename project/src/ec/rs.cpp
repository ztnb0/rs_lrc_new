#include "rs.h"
#include "metadata.h"

using namespace ECProject;

void RSCode::make_encoding_matrix(int *final_matrix)
{
	// 自定义 Vandermonde 风格编码矩阵 (m x k)
	// 行 0: [1, 1, 1, ..., 1]
	// 行 1: [1, 2, 2^2, ..., 2^{k-1}]
	// 行 2: [1, 3, 3^2, ..., 3^{k-1}]
	// 行 3: [1, 4, 4^2, ..., 4^{k-1}]
	// 在 GF(2^w) 上通过 galois_single_multiply 计算幂次
	bzero(final_matrix, sizeof(int) * k * m);

	for (int row = 0; row < m; row++) {
		int generator = row + 1;   // 1,2,3,4,...
		int value = 1;             // generator^0
		for (int col = 0; col < k; col++) {
			final_matrix[row * k + col] = value;
			value = galois_single_multiply(value, generator, w);
		}
	}
}

void RSCode::encode(char **data_ptrs, char **coding_ptrs, int block_size)
{
	std::vector<int> rs_matrix(k * m, 0);
	make_encoding_matrix(rs_matrix.data());
	jerasure_matrix_encode(k, m, w, rs_matrix.data(), data_ptrs, coding_ptrs, block_size);
}

void RSCode::decode(char **data_ptrs, char **coding_ptrs, int block_size,
										int *erasures, int failed_num)
{
	if (failed_num > m) {
		std::cout << "[Decode] Undecodable!" << std::endl;
		return;
	}
	std::vector<int> rs_matrix(k * m, 0);
	make_encoding_matrix(rs_matrix.data());
	int ret = jerasure_matrix_decode(k, m, w, rs_matrix.data(), failed_num, erasures,
															 data_ptrs, coding_ptrs, block_size);
	if (ret == -1) {
		std::cout << "[Decode] Failed!" << std::endl;
		return;
	}
}

void RSCode::encode_partial_blocks_for_encoding(
		char **data_ptrs, char **coding_ptrs, int block_size,
		std::vector<int> data_idxs, std::vector<int> parity_idxs)
{
	std::vector<int> rs_matrix((k + m) * k, 0);
	get_full_matrix(rs_matrix.data(), k);
	make_encoding_matrix(&(rs_matrix.data())[k * k]);
	encode_partial_blocks_for_encoding_(k, rs_matrix.data(), data_ptrs, coding_ptrs,
																			block_size, data_idxs, parity_idxs);
}

void RSCode::encode_partial_blocks_for_decoding(
		char **data_ptrs, char **coding_ptrs, int block_size,
		std::vector<int> local_survivor_idxs, std::vector<int> survivor_idxs,
		std::vector<int> failure_idxs)
{
	std::vector<int> rs_matrix((k + m) * k, 0);
	get_full_matrix(rs_matrix.data(), k);
	make_encoding_matrix(&(rs_matrix.data())[k * k]);
	encode_partial_blocks_for_decoding_(k, rs_matrix.data(), data_ptrs, coding_ptrs,
																			block_size, local_survivor_idxs,
																			survivor_idxs, failure_idxs);
}

bool RSCode::check_if_decodable(std::vector<int> failure_idxs)
{
	int failed_num = (int)failure_idxs.size();
	if (m >= failed_num) {
		return true;
	} else {
		return false;
	}
}

void RSCode::partition_random()
{
	int n = k + m;
	std::vector<int> blocks;
	for (int i = 0; i < n; i++) {
		blocks.push_back(i);
	}

	int cnt = 0;
	int cnt_left = n;
	while (cnt < n) {
		// at least subject to single-region fault tolerance
		int random_partition_size = random_range(1, m);
		int partition_size = std::min(random_partition_size, n - cnt);
		std::vector<int> partition;
		for (int i = 0; i < partition_size; i++, cnt++) {
			int ran_idx = random_index(n - cnt);
			int block_idx = blocks[ran_idx];
			partition.push_back(block_idx);
			auto it = std::find(blocks.begin(), blocks.end(), block_idx);
			blocks.erase(it);
		}
		partition_plan.push_back(partition);
	}
}
//***1、自己设计的新的放置策略
void RSCode::partition_optimal()
{
	// 针对 RS → LRC(2k,2,m-1) 增量合并优化的放置策略：
	// 
	// 策略：
	// 1) 数据块分区：每个分区大小为 m（称为数据组）
	//    - 一个集群最多放置一个条带的 m 个块
	// 2) 校验块分区：
	//    - 如果 b = k mod m == 0，则所有 m 个校验块聚合在一个分区（校验集群）
	//    - 如果 b = k mod m > 0，则 b 个剩余数据块和 P0 组成剩余组放到另一个集群，
	//      剩余 m-1 个校验块 P1..P_{m-1} 聚合在校验分区（校验集群）
	//    - 这样合并时全局校验块只用 P1..P_{m-1}（都在校验集群），避免跨集群读取 P0
	// 
	// 集群需求：对于 x=2 的 merge group：
	//   b > 0 时需要 2×(⌊k/m⌋+1) + 1 个集群
	//   b == 0 时需要 2×(k/m) + 1 个集群

	// 数据块分区：每 m 个数据块一组
	int data_idx = 0;
	int last_data_partition_size = 0;
	while (data_idx < k) {
		int remaining_data = k - data_idx;
		int partition_size = std::min(m, remaining_data);
		std::vector<int> partition;
		for (int i = 0; i < partition_size; i++, data_idx++) {
			partition.push_back(data_idx);
		}
		partition_plan.push_back(partition);
		last_data_partition_size = partition_size;
	}

	// 校验块分区
	if (last_data_partition_size == m) {
		// 情况 1：b = k mod m == 0，所有校验块聚合在一个分区（校验集群）
		std::vector<int> parity_partition;
		for (int i = 0; i < m; i++) {
			parity_partition.push_back(k + i);
		}
		partition_plan.push_back(parity_partition);
	} else {
		// 情况 2：b = k mod m > 0，将 P0 分配给最后一个数据分区（剩余组）
		// 剩余 m-1 个校验块 P1..P_{m-1} 聚合在校验分区（校验集群）
		partition_plan.back().push_back(k);  // P0 加入最后一个数据分区（剩余组）
		
		std::vector<int> parity_partition;
		for (int i = 1; i < m; i++) {
			parity_partition.push_back(k + i);
		}
		partition_plan.push_back(parity_partition);
	}
}

// ECWide策略分区：每m个数据块一分区，剩余数据块+P0共享集群cl，其余校验块共享集群c0
void RSCode::partition_ecwide()
{
	// 策略说明：
	// 1) 每 m 个数据块为一个分区，放到不同集群
	// 2) 剩余数据块（不足m个）+ 第一个校验块P0 作为一个分区，放到共享集群 cl
	// 3) 剩余 m-1 个校验块放到共享校验集群 c0
	//
	// 例如 RS(8,3):
	//   分区0: [D0, D1, D2]     → 集群 s1c1/s2c1
	//   分区1: [D3, D4, D5]     → 集群 s1c2/s2c2
	//   分区2: [D6, D7, P0]     → 共享集群 cl
	//   分区3: [P1, P2]         → 共享校验集群 c0

	// 数据块分区：每 m 个数据块一组
	int data_idx = 0;
	while (data_idx + m <= k) {
		std::vector<int> partition;
		for (int i = 0; i < m; i++, data_idx++) {
			partition.push_back(data_idx);
		}
		partition_plan.push_back(partition);
	}

	// 剩余数据块 + P0 作为一个分区（共享集群 cl）
	std::vector<int> cl_partition;
	while (data_idx < k) {
		cl_partition.push_back(data_idx++);
	}
	cl_partition.push_back(k);  // P0
	partition_plan.push_back(cl_partition);

	// 剩余 m-1 个校验块作为一个分区（共享校验集群 c0）
	if (m > 1) {
		std::vector<int> c0_partition;
		for (int i = 1; i < m; i++) {
			c0_partition.push_back(k + i);
		}
		partition_plan.push_back(c0_partition);
	}
}

std::string RSCode::self_information()
{
	return "RS(" + std::to_string(k) + "," + std::to_string(m) + ")";
}

void RSCode::help_blocks_for_single_block_repair_oneoff(
								int failure_idx, std::vector<std::vector<int>>& help_blocks)
{
	int parition_num = (int)partition_plan.size();
	if (!parition_num) {
    return;
  }

	int main_parition_idx = -1;
	std::vector<std::pair<int, int>> partition_idx_to_num;
	for (int i = 0; i < parition_num; i++) {
		auto it = std::find(partition_plan[i].begin(), partition_plan[i].end(),
												failure_idx);
		if (it != partition_plan[i].end()) {
			main_parition_idx = i;
		} else {
			int partition_size = (int)partition_plan[i].size();
			partition_idx_to_num.push_back(std::make_pair(i, partition_size));
		}
	}
	// 改为升序排序，优先选择多个小分区，增加跨集群传输次数以更准确反映网络开销
	std::sort(partition_idx_to_num.begin(), partition_idx_to_num.end(),
						[](const std::pair<int, int>& a, const std::pair<int, int>& b) {
							return a.second < b.second;  // 升序：小的在前
						});

	int cnt = 0;
	std::vector<int> main_help_block;
	for (auto idx : partition_plan[main_parition_idx]) {
		if (idx != failure_idx) {
			if (cnt < k) {
				main_help_block.push_back(idx);
				cnt++;
			} else {
				break;
			}
		}
	}
	if (cnt > 0) {
		if (IF_DEBUG) {
			std::cout << "[DEBUG RS] Adding help_block group (LOCAL) with " << main_help_block.size() 
			          << " blocks from partition " << main_parition_idx << "\n";
		}
		help_blocks.push_back(main_help_block);
	}
	if (cnt == k) {
		if (IF_DEBUG) {
			std::cout << "[DEBUG RS] Total help_blocks groups: " << help_blocks.size() << "\n";
		}
		return;
	}
	for (auto& pair : partition_idx_to_num) {
		std::vector<int> help_block;
		for (auto idx : partition_plan[pair.first]) {
			if (cnt < k) {
				help_block.push_back(idx);
				cnt++;
			} else {
				break;
			}
		}
		if (cnt > 0 && cnt <= k) {
			if (IF_DEBUG) {
				std::cout << "[DEBUG RS] Adding help_block group with " << help_block.size() 
				          << " blocks from partition " << pair.first << "\n";
			}
			help_blocks.push_back(help_block);
		} 
		if (cnt == k) {
			if (IF_DEBUG) {
				std::cout << "[DEBUG RS] Total help_blocks groups: " << help_blocks.size() << "\n";
			}
			return;
		}
	}
}

void RSCode::help_blocks_for_multi_blocks_repair_oneoff(
							std::vector<int> failure_idxs, std::vector<std::vector<int>>& help_blocks)
{
	int parition_num = (int)partition_plan.size();
	if (!parition_num) {
    return;
  }

	std::vector<std::vector<int>> copy_partition;
	for (int i = 0; i < parition_num; i++) {
		std::vector<int> partition;
		for (auto idx : partition_plan[i]) {
			partition.push_back(idx);
		}
		copy_partition.push_back(partition);
	}

	int failures_cnt[parition_num] = {0};
	for (auto failure_idx : failure_idxs) {
		for (int i = 0; i < parition_num; i++) {
			auto it = std::find(copy_partition[i].begin(), copy_partition[i].end(),
													failure_idx);
			if (it != copy_partition[i].end()) {
				failures_cnt[i]++;
				copy_partition[i].erase(it);	// remove the failures
				break;
			}			
		}
	}
	std::vector<std::pair<int, int>> main_partition_idx_to_num;
	std::vector<std::pair<int, int>> partition_idx_to_num;
	for (int i = 0; i < parition_num; i++) {
		int partition_size = (int)copy_partition[i].size();
		if (failures_cnt[i]) {
			main_partition_idx_to_num.push_back(std::make_pair(i, partition_size));
		} else {
			partition_idx_to_num.push_back(std::make_pair(i, partition_size));
		}
	}
	std::sort(main_partition_idx_to_num.begin(), main_partition_idx_to_num.end(),
						cmp_descending);
	std::sort(partition_idx_to_num.begin(), partition_idx_to_num.end(),
						cmp_descending);

	int cnt = 0;
	for (auto& pair : main_partition_idx_to_num) {
		std::vector<int> main_help_block;
		for (auto idx : copy_partition[pair.first]) {
			if (cnt < k) {
				main_help_block.push_back(idx);
				cnt++;
			} else {
				break;
			}
		}
		if (cnt > 0 && cnt <= k && main_help_block.size() > 0) {
			help_blocks.push_back(main_help_block);
		}
		if (cnt == k) {
			return;
		}
	}
	for (auto& pair : partition_idx_to_num) {
		std::vector<int> help_block;
		for (auto idx : copy_partition[pair.first]) {
			if (cnt < k) {
				help_block.push_back(idx);
				cnt++;
			} else {
				break;
			}
		}
		if (cnt > 0 && cnt <= k && help_block.size() > 0) {
				help_blocks.push_back(help_block);
		} 
		if (cnt == k) {
			return;
		}
	}
}

bool RSCode::generate_repair_plan(std::vector<int> failure_idxs,
																	std::vector<RepairPlan>& plans)
{
	int failed_num = (int)failure_idxs.size();
	RepairPlan plan;
	for (auto idx : failure_idxs) {
		plan.failure_idxs.push_back(idx);
	}
	if (failed_num == 1) {
		help_blocks_for_single_block_repair_oneoff(failure_idxs[0], plan.help_blocks);
	} else {
		help_blocks_for_multi_blocks_repair_oneoff(failure_idxs, plan.help_blocks);
	}
	plans.push_back(plan);
	return true;
}

void EnlargedRSCode::init_coding_parameters(CodingParameters cp)
{
	k = cp.k;
	m = cp.m;
	x = cp.x;
	seri_num = cp.seri_num;
}

void EnlargedRSCode::make_encoding_matrix(int *final_matrix)
{
	if (seri_num >= x)
	{
		std::cout << "Invalid argurments!" << std::endl;
		return;
	}
	int *rs_matrix = reed_sol_vandermonde_coding_matrix(x * k, m, w);
	int index = 0;
	for (int i = 0; i < m; i++)
	{
		memcpy(&final_matrix[index], &rs_matrix[i * k * x + seri_num * k], k * sizeof(int));
		index += k;
	}
	free(rs_matrix);
}

std::string EnlargedRSCode::self_information()
{
	return "EnlargedRS(" + std::to_string(k) + "," + std::to_string(m) +
				 "|" + std::to_string(x) + "," + std::to_string(seri_num) + ")";
}
