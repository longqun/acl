#include "matcher.h"
#include "simd_utils.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <stdio.h>

// 获取当前时间（纳秒）
static uint64_t get_time_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + ts.tv_nsec;
}

/**
 * SIMD优化：计算7个64位维度位图的AND操作
 * 这是查询热路径的核心优化（matcher.c:203-206行）
 *
 * @param dim_idxs 7个维度的一级位图索引
 * @return 所有维度AND后的结果
 */
SIMD_INLINE uint64_t compute_candidate_bitmap_simd(const uint64_t dim_idxs[DIM_COUNT]) {
#if CPPACL_ENABLE_SIMD && defined(CPPACL_SIMD_AVX2)
    // AVX2路径：使用256位向量（4个64位）
    // dim_idxs[0..3] 加载到v1
    __m256i v1 = _mm256_loadu_si256((const __m256i*)&dim_idxs[0]);

    // dim_idxs[4..6] + padding 加载到v2
    // 注意：DIM_COUNT=7，需要填充第8个元素为0xFFFFFFFFFFFFFFFF（全1）
    uint64_t padded[4] SIMD_ALIGN_32 = {
        dim_idxs[4], dim_idxs[5], dim_idxs[6], ~0ULL
    };
    __m256i v2 = _mm256_load_si256((const __m256i*)padded);

    // 向量AND：一次处理4个64位
    __m256i result_vec = _mm256_and_si256(v1, v2);

    // 水平归约：将4个64位AND到一起
    uint64_t result[4] SIMD_ALIGN_32;
    _mm256_store_si256((__m256i*)result, result_vec);
    return result[0] & result[1] & result[2] & result[3];

#elif CPPACL_ENABLE_SIMD && defined(CPPACL_SIMD_SSE2)
    // SSE2路径：使用128位向量（2个64位）
    __m128i v0_1 = _mm_loadu_si128((const __m128i*)&dim_idxs[0]); // [0,1]
    __m128i v2_3 = _mm_loadu_si128((const __m128i*)&dim_idxs[2]); // [2,3]
    __m128i v4_5 = _mm_loadu_si128((const __m128i*)&dim_idxs[4]); // [4,5]

    // AND操作
    __m128i and_0_1_2_3 = _mm_and_si128(v0_1, v2_3);

    // 处理dim_idxs[6]（第7个元素）
    __m128i v6_pad = _mm_set_epi64x(~0ULL, dim_idxs[6]);
    __m128i and_4_5_6 = _mm_and_si128(v4_5, v6_pad);

    __m128i result_vec = _mm_and_si128(and_0_1_2_3, and_4_5_6);

    // 提取结果
    uint64_t r0 = _mm_extract_epi64(result_vec, 0);
    uint64_t r1 = _mm_extract_epi64(result_vec, 1);
    return r0 & r1;

#else
    // 标量回退路径（无SIMD或SIMD被禁用）
    uint64_t candidate = dim_idxs[0];
    for (int i = 1; i < DIM_COUNT; i++) {
        candidate &= dim_idxs[i];
    }
    return candidate;
#endif
}

/**
 * SIMD优化：计算7个16位二级位图的AND操作
 * 这是查询热路径的次要优化（matcher.c:224-229行）
 *
 * @param dim_bitmaps 7个维度的位图指针数组
 * @param dim_bases 各维度在bits数组中的基址
 * @param dim_idxs 7个维度的一级位图索引
 * @param bit 当前bit位置
 * @return 所有维度AND后的16位结果
 */
SIMD_INLINE uint16_t compute_matched_bits_simd(
    struct bitmap * const *dim_bitmaps,
    const int dim_bases[DIM_COUNT],
    const uint64_t dim_idxs[DIM_COUNT],
    int bit)
{
    // 预加载所有7个16位bits（填充到8个以对齐）
    uint16_t bits_array[8] SIMD_ALIGN_16 = {0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF,
                                            0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF};

    for (int i = 0; i < DIM_COUNT; i++) {
        int offset = dim_bases[i] + popcount_bits_before(dim_idxs[i], bit);
        bits_array[i] = dim_bitmaps[i]->bits[offset];
    }

#if CPPACL_ENABLE_SIMD && defined(CPPACL_SIMD_SSE2)
    // SSE2: 8个16位一次AND
    __m128i vec = _mm_load_si128((const __m128i*)bits_array);

    // 水平AND：将8个16位AND到一起
    // 方法：使用shuffle和AND逐步归约
    __m128i temp = _mm_and_si128(vec, _mm_srli_si128(vec, 8));  // [0&4, 1&5, 2&6, 3&7, ...]
    temp = _mm_and_si128(temp, _mm_srli_si128(temp, 4));        // [0&4&2&6, ...]
    temp = _mm_and_si128(temp, _mm_srli_si128(temp, 2));        // [0&4&2&6&1&5&3&7, ...]

    return (uint16_t)_mm_extract_epi16(temp, 0);

#else
    // 标量回退
    uint16_t matched_bits = bits_array[0];
    for (int i = 1; i < DIM_COUNT; i++) {
        matched_bits &= bits_array[i];
    }
    return matched_bits;
#endif
}

/**
 * 创建ACL匹配器
 */
struct acl_matcher* acl_matcher_create(void) {
    struct acl_matcher *matcher = calloc(1, sizeof(struct acl_matcher));
    if (!matcher) return NULL;

    return matcher;
}

/**
 * 销毁ACL匹配器
 */
void acl_matcher_destroy(struct acl_matcher *matcher) {
    if (!matcher) return;

    // 销毁所有维度
    for (int i = 0; i < DIM_COUNT; i++) {
        dimension_destroy(&matcher->dimensions[i]);
    }

    free(matcher->rules);
    free(matcher);
}


/**
 * 构建索引（批量添加策略）
 */
int acl_matcher_build(struct acl_matcher *matcher,
                      struct acl_rule *rules,
                      uint32_t count) {
    if (!matcher || !rules || count == 0) return -1;

    // 按优先级降序排序
    qsort(rules, count, sizeof(struct acl_rule), acl_rule_compare_priority_desc);

    // 保存排序后的策略
    matcher->rules = malloc(count * sizeof(struct acl_rule));
    if (!matcher->rules) return -1;

    memcpy(matcher->rules, rules, count * sizeof(struct acl_rule));
    matcher->rule_count = count;
    matcher->rule_capacity = count;

    // 初始化所有维度
    for (int dim_type = 0; dim_type < DIM_COUNT; dim_type++) {
        if (dimension_init(&matcher->dimensions[dim_type], dim_type, count) < 0) {
            return -1;
        }
    }

    // 将所有规则插入各维度索引
    for (uint32_t rule_id = 0; rule_id < count; rule_id++) {
        const struct acl_rule *rule = &matcher->rules[rule_id];

        // 遍历所有维度，将规则插入到对应索引
        for (int dim_type = 0; dim_type < DIM_COUNT; dim_type++) {
            struct dimension *dim = &matcher->dimensions[dim_type];

            // 跳过时间/日期维度，稍后批量构建
            if (dim_type == DIM_TIME || dim_type == DIM_DATE) {
                continue;
            }

            void *index_ptr = NULL;
            switch (dim->desc->strategy) {
                case INDEX_TRIE:
                    index_ptr = &dim->index.trie_root;
                    break;
                case INDEX_ARRAY:
                    index_ptr = dim->index.array_bitmaps;
                    break;
                case INDEX_INTERVAL_TREE:
                    if (dim_type == DIM_TIME) {
                        index_ptr = &dim->index.time_index;
                    } else if (dim_type == DIM_DATE) {
                        index_ptr = &dim->index.date_index;
                    }
                    break;
            }

            if (index_ptr && dim->desc->insert_to_index) {
                if (dim->desc->insert_to_index(index_ptr, rule, rule_id, count) < 0) {
                    return -1;
                }
            }
        }
    }

    // 批量构建时间/日期区间树索引
    if (finalize_time_index(&matcher->dimensions[DIM_TIME], matcher->rules, count) < 0) {
        return -1;
    }
    if (finalize_date_index(&matcher->dimensions[DIM_DATE], matcher->rules, count) < 0) {
        return -1;
    }

    // 构建accumulated_bitmap（用于Trie索引的优化查询）
    trie_build_accumulated_bitmap(matcher->dimensions[DIM_SRC_IP].index.trie_root, NULL, count);
    trie_build_accumulated_bitmap(matcher->dimensions[DIM_DST_IP].index.trie_root, NULL, count);
    trie_build_accumulated_bitmap(matcher->dimensions[DIM_SRC_PORT].index.trie_root, NULL, count);
    trie_build_accumulated_bitmap(matcher->dimensions[DIM_DST_PORT].index.trie_root, NULL, count);

    return 0;
}

/**
 * 匹配七元组（五元组 + 时间 + 日期）- 基于维度抽象的优化版本
 *
 * 优化思路：
 * 1. 先在一级位图（idxs）层面找到候选块
 * 2. 对候选块，检查所有维度的一级位图是否都有该块
 * 3. 只有通过一级筛选的块，才去检查二级位图（bits）
 */
struct acl_rule* acl_matcher_match(struct acl_matcher *matcher,
                                   const struct query_params *params) {
    if (!matcher || matcher->rule_count == 0 || !params) return NULL;

    uint64_t start_time = get_time_ns();

    // 阶段1：各维度独立查询，获取bitmap指针数组
    struct bitmap *dim_bitmaps[DIM_COUNT];

    for (int dim_type = 0; dim_type < DIM_COUNT; dim_type++) {
        struct dimension *dim = &matcher->dimensions[dim_type];
        const void *index_ptr = NULL;

        switch (dim->desc->strategy) {
            case INDEX_TRIE:
                index_ptr = &dim->index.trie_root;
                break;
            case INDEX_ARRAY:
                index_ptr = dim->index.array_bitmaps;
                break;
            case INDEX_INTERVAL_TREE:
                if (dim_type == DIM_TIME) {
                    index_ptr = &dim->index.time_index;
                } else if (dim_type == DIM_DATE) {
                    index_ptr = &dim->index.date_index;
                }
                break;
        }

        if (index_ptr && dim->desc->query_index) {
            dim_bitmaps[dim_type] = dim->desc->query_index(index_ptr, params, matcher->rule_count);
        } else {
            dim_bitmaps[dim_type] = NULL;
        }

        // 如果任何维度返回NULL，说明没有匹配的规则
        if (!dim_bitmaps[dim_type]) {
            matcher->stats.query_count++;
            matcher->stats.total_query_time_ns += get_time_ns() - start_time;
            return NULL;
        }
    }

    // 阶段2：基于一级位图快速筛选
    // 遍历一级位图，找到所有维度都有数据的块
    uint32_t min_idx_num = dim_bitmaps[0]->idx_num;
    for (int i = 1; i < DIM_COUNT; i++) {
        if (dim_bitmaps[i]->idx_num < min_idx_num) {
            min_idx_num = dim_bitmaps[i]->idx_num;
        }
    }

    for (uint32_t idx_i = 0; idx_i < min_idx_num; idx_i++) {
        // 优化：预先加载所有维度的一级位图索引，利用CPU流水线
        uint64_t dim_idxs[DIM_COUNT];
        for (int i = 0; i < DIM_COUNT; i++) {
            dim_idxs[i] = dim_bitmaps[i]->idxs[idx_i];
        }

        // 快速筛选：所有维度的一级位图 AND（使用SIMD优化）
        uint64_t candidate = compute_candidate_bitmap_simd(dim_idxs);

        if (candidate == 0) continue;  // 没有候选块，跳过

        // 【优化】有候选块，计算各维度在bits数组中的基址（O(1)查询）
        int dim_bases[DIM_COUNT];
        for (int i = 0; i < DIM_COUNT; i++) {
            dim_bases[i] = dim_bitmaps[i]->popcount_prefix[idx_i];
        }

        // 遍历候选块中的每个bit
        for (int bit = 0; bit < 64; bit++) {
            if (!((candidate >> bit) & 1)) continue;

            // 计算全局规则ID
            uint32_t rule_id = idx_i * 64 * 16 + bit * 16;

            // 计算各维度在bits数组中的偏移并获取二级位图（使用SIMD优化）
            uint16_t matched_bits = compute_matched_bits_simd(dim_bitmaps, dim_bases, dim_idxs, bit);

            if (matched_bits == 0) continue;

            // 找到第一个匹配的bit（最高优先级规则）
            int first_match_bit = __builtin_ctz(matched_bits);
            uint32_t matched_rule_id = rule_id + first_match_bit;

            // 统计
            matcher->stats.query_count++;
            matcher->stats.total_query_time_ns += get_time_ns() - start_time;

            return &matcher->rules[matched_rule_id];
        }
    }

    // 统计
    matcher->stats.query_count++;
    matcher->stats.total_query_time_ns += get_time_ns() - start_time;

    return NULL;  // 无匹配
}

/**
 * 获取统计信息
 */
void acl_matcher_get_stats(struct acl_matcher *matcher,
                           uint64_t *query_count,
                           uint64_t *avg_query_time_ns,
                           size_t *memory_bytes) {
    if (!matcher) return;

    if (query_count) {
        *query_count = matcher->stats.query_count;
    }

    if (avg_query_time_ns) {
        if (matcher->stats.query_count > 0) {
            *avg_query_time_ns = matcher->stats.total_query_time_ns /
                                 matcher->stats.query_count;
        } else {
            *avg_query_time_ns = 0;
        }
    }

    if (memory_bytes) {
        size_t total = 0;

        // 各维度内存统计
        for (int i = 0; i < DIM_COUNT; i++) {
            struct dimension *dim = &matcher->dimensions[i];
            if (!dim->desc) continue;

            switch (dim->desc->strategy) {
                case INDEX_TRIE:
                    total += trie_memory_usage(dim->index.trie_root);
                    break;

                case INDEX_ARRAY:
                    if (dim->index.array_bitmaps) {
                        for (int j = 0; j < (int)dim->desc->direct_size; j++) {
                            if (dim->index.array_bitmaps[j]) {
                                total += sizeof(struct bitmap);
                                total += dim->index.array_bitmaps[j]->idx_num * sizeof(uint64_t);
                                total += dim->index.array_bitmaps[j]->bits_count * sizeof(uint16_t);
                            }
                        }
                        total += dim->desc->direct_size * sizeof(struct bitmap*);
                    }
                    break;

                case INDEX_INTERVAL_TREE:
                    // 区间树内存估算（简化版本）
                    if (i == DIM_TIME && dim->index.time_index) {
                        total += time_index_memory_usage(dim->index.time_index);
                    } else if (i == DIM_DATE && dim->index.date_index) {
                        total += date_index_memory_usage(dim->index.date_index);
                    }
                    break;
            }
        }

        // 规则数组内存
        total += matcher->rule_count * sizeof(struct acl_rule);

        *memory_bytes = total;
    }
}

/**
 * 重置统计信息
 */
void acl_matcher_reset_stats(struct acl_matcher *matcher) {
    if (!matcher) return;

    matcher->stats.query_count = 0;
    matcher->stats.total_query_time_ns = 0;
}
