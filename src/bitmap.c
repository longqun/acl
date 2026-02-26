#include "bitmap.h"
#include <stdlib.h>
#include <string.h>

// 创建bitmap
struct bitmap* bitmap_create(uint32_t max_bits) {
    struct bitmap *bm = (struct bitmap*)malloc(sizeof(struct bitmap));
    if (!bm) return NULL;

    // 计算需要的块数（每块16bit）
    uint32_t num_blocks = (max_bits + 15) / 16;

    // 计算一级位图大小（每个uint64覆盖64个块）
    bm->idx_num = (num_blocks + 63) / 64;

    // 分配一级位图内存（初始化为0）
    bm->idxs = (uint64_t*)calloc(bm->idx_num, sizeof(uint64_t));
    if (!bm->idxs) {
        free(bm);
        return NULL;
    }

    // 二级位图按需分配
    bm->bits = NULL;
    bm->bits_count = 0;

    // 【优化C1】分配popcount前缀和数组
    bm->popcount_prefix = (uint32_t*)calloc(bm->idx_num + 1, sizeof(uint32_t));
    if (!bm->popcount_prefix) {
        free(bm->idxs);
        free(bm);
        return NULL;
    }

    return bm;
}

// 创建完全预分配的bitmap（用于查询缓冲区）
struct bitmap* bitmap_create_preallocated(uint32_t max_bits) {
    struct bitmap *bm = (struct bitmap*)malloc(sizeof(struct bitmap));
    if (!bm) return NULL;

    // 计算需要的块数（每块16bit）
    uint32_t num_blocks = (max_bits + 15) / 16;

    // 计算一级位图大小（每个uint64覆盖64个块）
    bm->idx_num = (num_blocks + 63) / 64;

    // 分配一级位图内存（初始化为0）
    bm->idxs = (uint64_t*)calloc(bm->idx_num, sizeof(uint64_t));
    if (!bm->idxs) {
        free(bm);
        return NULL;
    }

    // 预分配二级位图的最大可能空间（所有块都存在的情况）
    bm->bits_count = num_blocks;
    bm->bits = (uint16_t*)calloc(bm->bits_count, sizeof(uint16_t));
    if (!bm->bits) {
        free(bm->idxs);
        free(bm);
        return NULL;
    }

    // 【优化C1】分配popcount前缀和数组
    bm->popcount_prefix = (uint32_t*)calloc(bm->idx_num + 1, sizeof(uint32_t));
    if (!bm->popcount_prefix) {
        free(bm->bits);
        free(bm->idxs);
        free(bm);
        return NULL;
    }

    return bm;
}

// 创建空bitmap
struct bitmap* bitmap_create_empty(void) {
    struct bitmap *bm = (struct bitmap*)malloc(sizeof(struct bitmap));
    if (!bm) return NULL;

    bm->idx_num = 0;
    bm->bits_count = 0;
    bm->idxs = NULL;
    bm->bits = NULL;
    bm->popcount_prefix = NULL;

    return bm;
}

// 销毁bitmap
void bitmap_destroy(struct bitmap *bm) {
    if (bm) {
        free(bm->idxs);
        free(bm->bits);
        free(bm->popcount_prefix);
        free(bm);
    }
}

// 辅助函数：计算范围内1的个数
int popcount_range(const uint64_t *idxs, int start, int end) {
    int count = 0;
    for (int i = start; i < end; i++) {
        count += __builtin_popcountll(idxs[i]);
    }
    return count;
}

// 辅助函数：计算bit之前1的个数
int popcount_bits_before(uint64_t value, int bit_pos) {
    uint64_t mask = (1ULL << bit_pos) - 1;
    return __builtin_popcountll(value & mask);
}

// 设置bit
void bitmap_set_bit(struct bitmap *bm, uint32_t bit_pos) {
    if (!bm) return;

    uint32_t block_id = bit_pos / 16;       // 属于哪个块
    uint32_t bit_in_block = bit_pos % 16;   // 块内偏移

    uint32_t idx_id = block_id / 64;        // 一级位图索引
    uint32_t idx_bit = block_id % 64;       // 一级位图内偏移

    // 扩展idxs数组（如果需要）
    if (idx_id >= bm->idx_num) {
        uint16_t new_idx_num = idx_id + 1;
        uint64_t *new_idxs = (uint64_t*)realloc(bm->idxs,
                                                 new_idx_num * sizeof(uint64_t));
        if (!new_idxs) return;

        // 初始化新分配的部分为0
        memset(new_idxs + bm->idx_num, 0,
               (new_idx_num - bm->idx_num) * sizeof(uint64_t));

        bm->idxs = new_idxs;

        // 【优化C1】同时扩展popcount_prefix数组
        uint32_t *new_prefix = (uint32_t*)realloc(bm->popcount_prefix,
                                                   (new_idx_num + 1) * sizeof(uint32_t));
        if (!new_prefix) return;

        // 初始化新的前缀和（继承最后一个值）
        uint32_t last_val = bm->popcount_prefix[bm->idx_num];
        for (int i = bm->idx_num + 1; i <= new_idx_num; i++) {
            new_prefix[i] = last_val;
        }

        bm->popcount_prefix = new_prefix;
        bm->idx_num = new_idx_num;
    }

    // 检查该块是否已存在
    if (!(bm->idxs[idx_id] & (1ULL << idx_bit))) {
        // 块不存在，需要添加
        bm->idxs[idx_id] |= (1ULL << idx_bit);

        // 计算插入位置（保持有序）
        int insert_pos = popcount_range(bm->idxs, 0, idx_id) +
                        popcount_bits_before(bm->idxs[idx_id], idx_bit);

        // 扩展bits数组
        bm->bits_count++;
        uint16_t *new_bits = (uint16_t*)realloc(bm->bits,
                                                 bm->bits_count * sizeof(uint16_t));
        if (!new_bits) {
            // 回滚
            bm->idxs[idx_id] &= ~(1ULL << idx_bit);
            bm->bits_count--;
            return;
        }
        bm->bits = new_bits;

        // 移动后续元素，腾出空间
        if (insert_pos < (int)(bm->bits_count - 1)) {
            memmove(&bm->bits[insert_pos + 1],
                    &bm->bits[insert_pos],
                    (bm->bits_count - insert_pos - 1) * sizeof(uint16_t));
        }

        // 初始化新块为0
        bm->bits[insert_pos] = 0;

        // 【优化C1】更新popcount_prefix数组（从idx_id+1开始，所有后续值+1）
        for (int i = idx_id + 1; i <= (int)bm->idx_num; i++) {
            bm->popcount_prefix[i]++;
        }
    }

    // 找到bits数组中的位置
    int bits_index = popcount_range(bm->idxs, 0, idx_id) +
                     popcount_bits_before(bm->idxs[idx_id], idx_bit);

    // 设置bit
    bm->bits[bits_index] |= (1 << bit_in_block);
}

// 清除bit
void bitmap_clear_bit(struct bitmap *bm, uint32_t bit_pos) {
    if (!bm || !bm->idxs) return;

    uint32_t block_id = bit_pos / 16;
    uint32_t bit_in_block = bit_pos % 16;

    uint32_t idx_id = block_id / 64;
    uint32_t idx_bit = block_id % 64;

    // 检查idx_id是否越界
    if (idx_id >= bm->idx_num) return;

    // 检查该块是否存在
    if (!(bm->idxs[idx_id] & (1ULL << idx_bit))) {
        return;  // 块不存在，无需清除
    }

    // 找到bits数组中的位置
    int bits_index = popcount_range(bm->idxs, 0, idx_id) +
                     popcount_bits_before(bm->idxs[idx_id], idx_bit);

    // 清除bit
    bm->bits[bits_index] &= ~(1 << bit_in_block);
}

// 测试bit
bool bitmap_test_bit(const struct bitmap *bm, uint32_t bit_pos) {
    if (!bm || !bm->idxs) return false;

    uint32_t block_id = bit_pos / 16;
    uint32_t bit_in_block = bit_pos % 16;

    uint32_t idx_id = block_id / 64;
    uint32_t idx_bit = block_id % 64;

    // 检查idx_id是否越界
    if (idx_id >= bm->idx_num) return false;

    // 检查该块是否存在
    if (!(bm->idxs[idx_id] & (1ULL << idx_bit))) {
        return false;
    }

    // 找到bits数组中的位置
    int bits_index = popcount_range(bm->idxs, 0, idx_id) +
                     popcount_bits_before(bm->idxs[idx_id], idx_bit);

    // 测试bit
    return (bm->bits[bits_index] & (1 << bit_in_block)) != 0;
}

// 复制bitmap
void bitmap_copy(struct bitmap *dst, const struct bitmap *src) {
    if (!dst || !src) return;

    // 复制一级位图
    // 注意：为了支持零分配查询，检查实际分配的空间
    // 即使idx_num可能因为clear而保持较大值，只要内存足够就不realloc
    if (!dst->idxs || dst->idx_num < src->idx_num) {
        uint64_t *new_idxs = (uint64_t*)realloc(dst->idxs,
                                                 src->idx_num * sizeof(uint64_t));
        if (!new_idxs) return;
        dst->idxs = new_idxs;
        dst->idx_num = src->idx_num;
    }
    // 只复制src实际使用的部分
    memcpy(dst->idxs, src->idxs, src->idx_num * sizeof(uint64_t));

    // 复制二级位图
    if (!dst->bits || dst->bits_count < src->bits_count) {
        uint16_t *new_bits = (uint16_t*)realloc(dst->bits,
                                                 src->bits_count * sizeof(uint16_t));
        if (!new_bits) return;
        dst->bits = new_bits;
        dst->bits_count = src->bits_count;
    }
    // 只复制src实际使用的部分
    memcpy(dst->bits, src->bits, src->bits_count * sizeof(uint16_t));

    // 【BUG FIX】复制popcount_prefix数组
    // 这是O(1)查询的关键优化，必须与idxs保持同步
    if (!dst->popcount_prefix || dst->idx_num < src->idx_num) {
        uint32_t *new_prefix = (uint32_t*)realloc(dst->popcount_prefix,
                                                    (src->idx_num + 1) * sizeof(uint32_t));
        if (!new_prefix) return;
        dst->popcount_prefix = new_prefix;
    }
    // 复制完整的prefix数组（包括idx_num+1个元素）
    memcpy(dst->popcount_prefix, src->popcount_prefix, (src->idx_num + 1) * sizeof(uint32_t));
}

// AND操作
void bitmap_and_inplace(struct bitmap *dst, const struct bitmap *src) {
    if (!dst || !src || !src->idxs) return;

    // 临时记录需要删除的块
    int write_pos = 0;

    // 遍历dst的所有一级位图块
    for (int i = 0; i < (int)dst->idx_num; i++) {
        if (dst->idxs[i] == 0) continue;

        // src是否有这个块
        uint64_t src_idx = (i < (int)src->idx_num) ? src->idxs[i] : 0;

        // 一级位图AND
        uint64_t and_idx = dst->idxs[i] & src_idx;

        if (and_idx == 0) {
            // 整个块都没有交集，清零
            dst->idxs[i] = 0;
            continue;
        }

        // 处理二级位图
        int dst_bits_base = popcount_range(dst->idxs, 0, i);
        int src_bits_base = (i < (int)src->idx_num) ?
                            popcount_range(src->idxs, 0, i) : 0;

        uint64_t orig_dst_idx = dst->idxs[i];

        // 遍历所有块
        for (int bit = 0; bit < 64; bit++) {
            if (!((orig_dst_idx >> bit) & 1)) continue;

            bool src_has = (src_idx >> bit) & 1;
            int dst_offset = popcount_bits_before(orig_dst_idx, bit);

            if (src_has) {
                // 两边都有，做AND
                int src_offset = popcount_bits_before(src_idx, bit);
                uint16_t and_bits = dst->bits[dst_bits_base + dst_offset] &
                                   src->bits[src_bits_base + src_offset];

                if (and_bits == 0) {
                    // AND后为0，清除标记
                    dst->idxs[i] &= ~(1ULL << bit);
                } else {
                    // 保留结果
                    dst->bits[write_pos++] = and_bits;
                }
            } else {
                // 只有dst有，清除
                dst->idxs[i] &= ~(1ULL << bit);
            }
        }
    }

    // 更新bits_count
    dst->bits_count = write_pos;
}

// OR操作
void bitmap_or_inplace(struct bitmap *dst, const struct bitmap *src) {
    if (!dst || !src || !src->idxs) return;

    // 扩展dst的idxs数组（如果需要）
    if (dst->idx_num < src->idx_num) {
        uint64_t *new_idxs = (uint64_t*)realloc(dst->idxs,
                                                 src->idx_num * sizeof(uint64_t));
        if (!new_idxs) return;

        // 初始化新分配的部分为0
        memset(new_idxs + dst->idx_num, 0,
               (src->idx_num - dst->idx_num) * sizeof(uint64_t));

        dst->idxs = new_idxs;
        dst->idx_num = src->idx_num;
    }

    // 遍历src的所有块
    for (int i = 0; i < (int)src->idx_num; i++) {
        if (src->idxs[i] == 0) continue;

        int src_bits_base = popcount_range(src->idxs, 0, i);

        // 遍历该uint64中的所有块
        uint64_t src_idx = src->idxs[i];
        for (int bit = 0; bit < 64; bit++) {
            if (!((src_idx >> bit) & 1)) continue;

            uint32_t global_block = i * 64 + bit;
            uint32_t bit_pos_base = global_block * 16;

            int src_offset = popcount_bits_before(src_idx, bit);
            uint16_t src_bits = src->bits[src_bits_base + src_offset];

            // 将src_bits中的每个bit设置到dst
            for (int b = 0; b < 16; b++) {
                if ((src_bits >> b) & 1) {
                    bitmap_set_bit(dst, bit_pos_base + b);
                }
            }
        }
    }
}

// 快速OR操作（查询专用，无内存分配）
void bitmap_or_inplace_fast(struct bitmap *dst, const struct bitmap *src) {
    if (!dst || !src || !src->idxs || !dst->idxs) return;

    // 要求dst已经预分配了足够的空间
    // 直接合并一级位图和二级位图，不做任何内存分配

    // 处理每个一级位图块
    for (int i = 0; i < (int)src->idx_num && i < (int)dst->idx_num; i++) {
        if (src->idxs[i] == 0) continue;

        uint64_t src_idx = src->idxs[i];
        uint64_t orig_dst_idx = dst->idxs[i];
        uint64_t new_bits = src_idx & ~orig_dst_idx;  // src有但dst没有的块

        if (new_bits == 0 && (src_idx & orig_dst_idx) == 0) {
            // 完全没有交集，跳过
            continue;
        }

        int src_bits_base = popcount_range(src->idxs, 0, i);
        int dst_bits_base = popcount_range(dst->idxs, 0, i);

        // 处理src和dst都有的块（OR操作）
        uint64_t common = src_idx & orig_dst_idx;
        for (int bit = 0; bit < 64; bit++) {
            if (!((common >> bit) & 1)) continue;

            int src_offset = popcount_bits_before(src_idx, bit);
            int dst_offset = popcount_bits_before(orig_dst_idx, bit);

            dst->bits[dst_bits_base + dst_offset] |= src->bits[src_bits_base + src_offset];
        }

        // 处理src有但dst没有的块（直接复制）
        for (int bit = 0; bit < 64; bit++) {
            if (!((new_bits >> bit) & 1)) continue;

            // 标记dst的一级位图
            dst->idxs[i] |= (1ULL << bit);

            // 计算在dst bits数组中应该插入的位置
            int insert_pos = popcount_range(dst->idxs, 0, i) +
                            popcount_bits_before(dst->idxs[i], bit);

            // 从src复制数据
            int src_offset = popcount_bits_before(src_idx, bit);
            dst->bits[insert_pos] = src->bits[src_bits_base + src_offset];

            // 更新bits_count
            if (insert_pos >= (int)dst->bits_count) {
                dst->bits_count = insert_pos + 1;
            }
        }
    }
}

// 找第一个为1的bit
int bitmap_find_first_set(const struct bitmap *bm) {
    if (!bm || !bm->idxs) return -1;

    // 遍历一级位图
    for (int i = 0; i < (int)bm->idx_num; i++) {
        if (bm->idxs[i] == 0) continue;

        // 找第一个为1的bit（最低位）
        int block_offset = __builtin_ctzll(bm->idxs[i]);
        int global_block = i * 64 + block_offset;

        // 计算在bits数组中的位置
        int bits_index = popcount_range(bm->idxs, 0, i) +
                        popcount_bits_before(bm->idxs[i], block_offset);

        // 在uint16_t中找第一个1
        uint16_t bits = bm->bits[bits_index];
        if (bits != 0) {
            int bit_offset = __builtin_ctz(bits);
            return global_block * 16 + bit_offset;
        }
    }

    return -1;  // 未找到
}

// 检查是否为空
bool bitmap_is_empty(const struct bitmap *bm) {
    if (!bm || !bm->idxs) return true;

    for (int i = 0; i < (int)bm->idx_num; i++) {
        if (bm->idxs[i] != 0) return false;
    }

    return true;
}

// 统计bit数量
uint32_t bitmap_count(const struct bitmap *bm) {
    if (!bm || !bm->bits) return 0;

    uint32_t count = 0;
    for (int i = 0; i < (int)bm->bits_count; i++) {
        count += __builtin_popcount(bm->bits[i]);
    }

    return count;
}

// 清空bitmap（保留已分配的内存）
void bitmap_clear(struct bitmap *bm) {
    if (!bm) return;

    // 清空一级位图
    if (bm->idxs) {
        memset(bm->idxs, 0, bm->idx_num * sizeof(uint64_t));
    }

    // 二级位图也清零（虽然不会被访问，但保持干净）
    if (bm->bits) {
        memset(bm->bits, 0, bm->bits_count * sizeof(uint16_t));
    }

    // 注意：bits_count保持不变，因为内存仍然分配
    // 只有idxs为0才能确保不会访问bits中的数据
}
