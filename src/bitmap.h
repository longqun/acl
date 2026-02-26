#ifndef BITMAP_H
#define BITMAP_H

#include <stdint.h>
#include <stdbool.h>

/**
 * 两级稀疏位图结构
 *
 * 设计思想：
 * - 一级位图(idxs)：标记哪些"块"存在数据（每个uint64_t覆盖64个块）
 * - 二级位图(bits)：实际存储策略匹配状态（每个uint16_t代表16个策略）
 *
 * 优化：popcount_prefix缓存前缀和，将O(n)查询优化为O(1)
 *
 * 内存效率：只存储非空的块，大幅减少稀疏场景下的内存占用
 */
struct bitmap {
    uint16_t idx_num;       // 一级位图数量（idxs数组长度）
    uint16_t bits_count;    // 二级位图实际存储的块数

    // 一级位图：idxs[i]的第j位为1表示第(i*64+j)个块存在
    uint64_t *idxs;

    // 二级位图：只存储idxs中标记为1的块
    uint16_t *bits;

    // 【优化C1】popcount前缀和：popcount_prefix[i] = sum(popcount(idxs[0..i-1]))
    // 这样可以将 popcount_range(idxs, 0, idx_i) 从O(n)优化为O(1)
    uint32_t *popcount_prefix;
};

/**
 * 创建bitmap
 * @param max_bits 最大bit数量（策略总数）
 * @return 新创建的bitmap
 */
struct bitmap* bitmap_create(uint32_t max_bits);

/**
 * 创建完全预分配的bitmap（用于查询缓冲区，分配最大可能空间）
 * @param max_bits 最大bit数量（策略总数）
 * @return 完全预分配的bitmap
 */
struct bitmap* bitmap_create_preallocated(uint32_t max_bits);

/**
 * 创建空bitmap（延迟分配内存）
 * @return 空bitmap
 */
struct bitmap* bitmap_create_empty(void);

/**
 * 销毁bitmap
 * @param bm 要销毁的bitmap
 */
void bitmap_destroy(struct bitmap *bm);

/**
 * 设置指定位置的bit为1
 * @param bm bitmap
 * @param bit_pos bit位置（策略ID）
 */
void bitmap_set_bit(struct bitmap *bm, uint32_t bit_pos);

/**
 * 清除指定位置的bit（设为0）
 * @param bm bitmap
 * @param bit_pos bit位置（策略ID）
 */
void bitmap_clear_bit(struct bitmap *bm, uint32_t bit_pos);

/**
 * 测试指定位置的bit是否为1
 * @param bm bitmap
 * @param bit_pos bit位置
 * @return true表示bit为1，false表示bit为0
 */
bool bitmap_test_bit(const struct bitmap *bm, uint32_t bit_pos);

/**
 * 复制bitmap
 * @param dst 目标bitmap
 * @param src 源bitmap
 */
void bitmap_copy(struct bitmap *dst, const struct bitmap *src);

/**
 * 原地AND操作：dst = dst AND src
 * @param dst 目标bitmap（结果存储在这里）
 * @param src 源bitmap
 */
void bitmap_and_inplace(struct bitmap *dst, const struct bitmap *src);

/**
 * 原地OR操作：dst = dst OR src
 * @param dst 目标bitmap（结果存储在这里）
 * @param src 源bitmap
 */
void bitmap_or_inplace(struct bitmap *dst, const struct bitmap *src);

/**
 * 快速原地OR操作（查询专用，无内存分配）
 * 要求：dst必须预先分配足够空间，可以容纳dst和src的并集
 * @param dst 目标bitmap（必须预分配）
 * @param src 源bitmap
 */
void bitmap_or_inplace_fast(struct bitmap *dst, const struct bitmap *src);

/**
 * 找第一个为1的bit（最高优先级策略）
 * @param bm bitmap
 * @return bit位置，-1表示没有找到
 */
int bitmap_find_first_set(const struct bitmap *bm);

/**
 * 检查bitmap是否为空
 * @param bm bitmap
 * @return true表示空
 */
bool bitmap_is_empty(const struct bitmap *bm);

/**
 * 获取bitmap中bit为1的数量
 * @param bm bitmap
 * @return bit数量
 */
uint32_t bitmap_count(const struct bitmap *bm);

/**
 * 清空bitmap（重置所有bit为0，但保留已分配的内存）
 * @param bm bitmap
 */
void bitmap_clear(struct bitmap *bm);

// 内部辅助函数
int popcount_range(const uint64_t *idxs, int start, int end);
int popcount_bits_before(uint64_t value, int bit_pos);

#endif // BITMAP_H
