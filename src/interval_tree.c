#include "interval_tree.h"
#include <stdlib.h>
#include <string.h>

/* ========== 扫描线算法相关结构 ========== */

/* 时间事件结构（用于扫描线算法） */
struct time_event {
    uint16_t time;      // 时间点
    uint8_t type;       // 0=区间开始, 1=区间结束
    uint32_t rule_id;   // 规则ID
};

/* 日期事件结构 */
struct date_event {
    uint32_t time;      // 日期点
    uint8_t type;       // 0=区间开始, 1=区间结束
    uint32_t rule_id;   // 规则ID
};

/* 事件比较函数（用于qsort） */
static int compare_time_events(const void *a, const void *b) {
    const struct time_event *ea = (const struct time_event *)a;
    const struct time_event *eb = (const struct time_event *)b;

    if (ea->time != eb->time) {
        return (int)ea->time - (int)eb->time;
    }
    // 时间相同时，start事件优先（type=0先于type=1）
    return (int)ea->type - (int)eb->type;
}

static int compare_date_events(const void *a, const void *b) {
    const struct date_event *ea = (const struct date_event *)a;
    const struct date_event *eb = (const struct date_event *)b;

    if (ea->time != eb->time) {
        return (ea->time > eb->time) ? 1 : -1;
    }
    return (int)ea->type - (int)eb->type;
}

/* ========== AVL树辅助函数（uint16_t版本） ========== */

static inline int max_int(int a, int b) {
    return (a > b) ? a : b;
}

static inline int height_u16(const struct interval_node_u16 *node) {
    return node ? node->height : 0;
}

static inline int balance_factor_u16(const struct interval_node_u16 *node) {
    return node ? (height_u16(node->left) - height_u16(node->right)) : 0;
}

static inline void update_height_u16(struct interval_node_u16 *node) {
    if (node) {
        node->height = 1 + max_int(height_u16(node->left), height_u16(node->right));
    }
}

static inline uint16_t max_u16(uint16_t a, uint16_t b) {
    return (a > b) ? a : b;
}

static void update_max_end_u16(struct interval_node_u16 *node) {
    if (!node) return;

    node->max_end = node->end;
    if (node->left && node->left->max_end > node->max_end) {
        node->max_end = node->left->max_end;
    }
    if (node->right && node->right->max_end > node->max_end) {
        node->max_end = node->right->max_end;
    }
}

/* AVL旋转：右旋 */
static struct interval_node_u16* rotate_right_u16(struct interval_node_u16 *y) {
    struct interval_node_u16 *x = y->left;
    struct interval_node_u16 *T2 = x->right;

    x->right = y;
    y->left = T2;

    update_height_u16(y);
    update_height_u16(x);
    update_max_end_u16(y);
    update_max_end_u16(x);

    return x;
}

/* AVL旋转：左旋 */
static struct interval_node_u16* rotate_left_u16(struct interval_node_u16 *x) {
    struct interval_node_u16 *y = x->right;
    struct interval_node_u16 *T2 = y->left;

    y->left = x;
    x->right = T2;

    update_height_u16(x);
    update_height_u16(y);
    update_max_end_u16(x);
    update_max_end_u16(y);

    return y;
}

/* AVL平衡调整 */
static struct interval_node_u16* balance_u16(struct interval_node_u16 *node) {
    if (!node) return NULL;

    update_height_u16(node);
    update_max_end_u16(node);

    int balance = balance_factor_u16(node);

    // Left-Left情况
    if (balance > 1 && balance_factor_u16(node->left) >= 0) {
        return rotate_right_u16(node);
    }

    // Left-Right情况
    if (balance > 1 && balance_factor_u16(node->left) < 0) {
        node->left = rotate_left_u16(node->left);
        return rotate_right_u16(node);
    }

    // Right-Right情况
    if (balance < -1 && balance_factor_u16(node->right) <= 0) {
        return rotate_left_u16(node);
    }

    // Right-Left情况
    if (balance < -1 && balance_factor_u16(node->right) > 0) {
        node->right = rotate_right_u16(node->right);
        return rotate_left_u16(node);
    }

    return node;
}

/* 查找或创建区间节点（uint16_t版本） */
static struct interval_node_u16* find_or_create_interval_u16(
    struct interval_node_u16 *root,
    uint16_t start, uint16_t end,
    uint32_t rule_count,
    int *created) {

    if (!root) {
        struct interval_node_u16 *node = calloc(1, sizeof(struct interval_node_u16));
        if (!node) return NULL;

        node->start = start;
        node->end = end;
        node->max_end = end;
        node->height = 1;
        node->rules_bitmap = bitmap_create(rule_count);
        if (!node->rules_bitmap) {
            free(node);
            return NULL;
        }
        *created = 1;
        return node;
    }

    // 完全匹配：返回现有节点
    if (root->start == start && root->end == end) {
        *created = 0;
        return root;
    }

    // 递归查找/插入
    if (start < root->start || (start == root->start && end < root->end)) {
        struct interval_node_u16 *result = find_or_create_interval_u16(
            root->left, start, end, rule_count, created);
        if (!result) return NULL;
        root->left = result;
    } else {
        struct interval_node_u16 *result = find_or_create_interval_u16(
            root->right, start, end, rule_count, created);
        if (!result) return NULL;
        root->right = result;
    }

    return balance_u16(root);
}

/* 区间树插入（uint16_t版本） */
__attribute__((unused))
static int interval_tree_insert_u16(struct interval_node_u16 **root,
                                    uint16_t start, uint16_t end,
                                    uint32_t rule_id, uint32_t rule_count) {
    int created = 0;
    *root = find_or_create_interval_u16(*root, start, end, rule_count, &created);
    if (!*root) return -1;

    // 在找到的节点中设置规则位
    struct interval_node_u16 *target = *root;

    // 需要再次查找精确匹配的节点
    while (target) {
        if (target->start == start && target->end == end) {
            bitmap_set_bit(target->rules_bitmap, rule_id);
            return 0;
        }
        if (start < target->start || (start == target->start && end < target->end)) {
            target = target->left;
        } else {
            target = target->right;
        }
    }

    return -1;
}

/* 区间树点查询（uint16_t版本） */
__attribute__((unused))
static void interval_tree_query_point_u16(const struct interval_node_u16 *node,
                                         uint16_t point,
                                         struct bitmap *result) {
    if (!node) return;

    // 剪枝：如果子树最大end < point，整个子树不可能包含point
    if (node->max_end < point) return;

    // 检查当前节点区间是否包含查询点
    if (point >= node->start && point <= node->end) {
        bitmap_or_inplace(result, node->rules_bitmap);
    }

    // 递归查询左子树
    if (node->left) {
        interval_tree_query_point_u16(node->left, point, result);
    }

    // 递归查询右子树（只有当point >= node->start时才可能在右子树）
    if (node->right && point >= node->start) {
        interval_tree_query_point_u16(node->right, point, result);
    }
}

/* 递归销毁区间树（uint16_t版本） */
__attribute__((unused))
static void interval_tree_destroy_u16(struct interval_node_u16 *node) {
    if (!node) return;

    interval_tree_destroy_u16(node->left);
    interval_tree_destroy_u16(node->right);

    if (node->rules_bitmap) {
        bitmap_destroy(node->rules_bitmap);
    }
    free(node);
}

/* ========== 扫描线算法实现 ========== */

/* 扫描线算法：构建合并区间（uint16_t版本） */
int build_merged_segments_u16(struct time_index *index,
                               struct time_event *events,
                               int event_count) {
    if (event_count == 0) {
        index->segment_count = 0;
        index->segment_capacity = 0;
        index->segments = NULL;
        return 0;
    }

    // 按时间排序
    qsort(events, event_count, sizeof(struct time_event), compare_time_events);

    // 维护当前活跃规则集
    struct bitmap *active_rules = bitmap_create(index->rule_count);
    if (!active_rules) return -1;

    uint16_t segment_start = 0;
    index->segment_count = 0;
    index->segment_capacity = event_count;  // 预分配：最多event_count个区间
    index->segments = (struct time_segment *)malloc(index->segment_capacity * sizeof(struct time_segment));
    if (!index->segments) {
        bitmap_destroy(active_rules);
        return -1;
    }

    for (int i = 0; i < event_count; i++) {
        uint16_t current_time = events[i].time;

        // 保存当前区间 [segment_start, current_time)
        if (current_time > segment_start && !bitmap_is_empty(active_rules)) {
            struct time_segment *seg = &index->segments[index->segment_count++];
            seg->start = segment_start;
            seg->end = current_time - 1;  // 闭区间

            // 克隆当前活跃规则集
            seg->aggregated_bitmap = bitmap_create(index->rule_count);
            if (!seg->aggregated_bitmap) {
                // 清理已分配的
                for (uint32_t j = 0; j < index->segment_count - 1; j++) {
                    bitmap_destroy(index->segments[j].aggregated_bitmap);
                }
                free(index->segments);
                bitmap_destroy(active_rules);
                return -1;
            }
            bitmap_copy(seg->aggregated_bitmap, active_rules);
        }

        // 更新活跃规则集
        if (events[i].type == 0) {  // start
            bitmap_set_bit(active_rules, events[i].rule_id);
        } else {  // end
            bitmap_clear_bit(active_rules, events[i].rule_id);
        }

        segment_start = current_time;
    }

    bitmap_destroy(active_rules);
    return 0;
}

/* 扫描线算法：构建合并区间（uint32_t版本） */
int build_merged_segments_u32(struct date_index *index,
                               struct date_event *events,
                               int event_count) {
    if (event_count == 0) {
        index->segment_count = 0;
        index->segment_capacity = 0;
        index->segments = NULL;
        return 0;
    }

    // 按时间排序
    qsort(events, event_count, sizeof(struct date_event), compare_date_events);

    // 维护当前活跃规则集
    struct bitmap *active_rules = bitmap_create(index->rule_count);
    if (!active_rules) return -1;

    uint32_t segment_start = 0;
    index->segment_count = 0;
    index->segment_capacity = event_count;
    index->segments = (struct date_segment *)malloc(index->segment_capacity * sizeof(struct date_segment));
    if (!index->segments) {
        bitmap_destroy(active_rules);
        return -1;
    }

    for (int i = 0; i < event_count; i++) {
        uint32_t current_time = events[i].time;

        // 保存当前区间
        if (current_time > segment_start && !bitmap_is_empty(active_rules)) {
            struct date_segment *seg = &index->segments[index->segment_count++];
            seg->start = segment_start;
            seg->end = current_time - 1;

            // 克隆当前活跃规则集
            seg->aggregated_bitmap = bitmap_create(index->rule_count);
            if (!seg->aggregated_bitmap) {
                for (uint32_t j = 0; j < index->segment_count - 1; j++) {
                    bitmap_destroy(index->segments[j].aggregated_bitmap);
                }
                free(index->segments);
                bitmap_destroy(active_rules);
                return -1;
            }
            bitmap_copy(seg->aggregated_bitmap, active_rules);
        }

        // 更新活跃规则集
        if (events[i].type == 0) {
            bitmap_set_bit(active_rules, events[i].rule_id);
        } else {
            bitmap_clear_bit(active_rules, events[i].rule_id);
        }

        segment_start = current_time;
    }

    bitmap_destroy(active_rules);
    return 0;
}

/* ========== 时间索引实现 ========== */

struct time_index* time_index_create(uint32_t rule_count) {
    struct time_index *index = calloc(1, sizeof(struct time_index));
    if (!index) return NULL;

    index->segment_count = 0;
    index->segment_capacity = 0;
    index->segments = NULL;
    index->rule_count = rule_count;

    return index;
}

/* 注意：time_index_insert 不再使用，改为批量构建（由 dimension.c 调用 build_merged_segments_u16） */
int time_index_insert(struct time_index *index,
                      uint16_t start, uint16_t end,
                      uint32_t rule_id) {
    (void)index;
    (void)start;
    (void)end;
    (void)rule_id;
    // 废弃：现在使用扫描线算法批量构建
    return -1;
}

struct bitmap* time_index_query(const struct time_index *index,
                                uint16_t current_minutes) {
    if (!index) return NULL;

    // 二分查找定位匹配区间
    int left = 0, right = (int)index->segment_count - 1;

    while (left <= right) {
        int mid = left + (right - left) / 2;
        struct time_segment *seg = &index->segments[mid];

        if (current_minutes < seg->start) {
            right = mid - 1;
        } else if (current_minutes > seg->end) {
            left = mid + 1;
        } else {
            // 命中：直接返回预聚合的 bitmap（零拷贝）
            return seg->aggregated_bitmap;
        }
    }

    // 没找到匹配区间
    return NULL;
}

void time_index_destroy(struct time_index *index) {
    if (!index) return;

    // 销毁所有合并区间的 bitmap
    for (uint32_t i = 0; i < index->segment_count; i++) {
        if (index->segments[i].aggregated_bitmap) {
            bitmap_destroy(index->segments[i].aggregated_bitmap);
        }
    }
    free(index->segments);
    free(index);
}

/* ========== AVL树辅助函数（uint32_t版本） ========== */

static inline int height_u32(const struct interval_node_u32 *node) {
    return node ? node->height : 0;
}

static inline int balance_factor_u32(const struct interval_node_u32 *node) {
    return node ? (height_u32(node->left) - height_u32(node->right)) : 0;
}

static inline void update_height_u32(struct interval_node_u32 *node) {
    if (node) {
        node->height = 1 + max_int(height_u32(node->left), height_u32(node->right));
    }
}

static inline uint32_t max_u32(uint32_t a, uint32_t b) {
    return (a > b) ? a : b;
}

static void update_max_end_u32(struct interval_node_u32 *node) {
    if (!node) return;

    node->max_end = node->end;
    if (node->left && node->left->max_end > node->max_end) {
        node->max_end = node->left->max_end;
    }
    if (node->right && node->right->max_end > node->max_end) {
        node->max_end = node->right->max_end;
    }
}

/* AVL旋转：右旋（uint32_t版本） */
static struct interval_node_u32* rotate_right_u32(struct interval_node_u32 *y) {
    struct interval_node_u32 *x = y->left;
    struct interval_node_u32 *T2 = x->right;

    x->right = y;
    y->left = T2;

    update_height_u32(y);
    update_height_u32(x);
    update_max_end_u32(y);
    update_max_end_u32(x);

    return x;
}

/* AVL旋转：左旋（uint32_t版本） */
static struct interval_node_u32* rotate_left_u32(struct interval_node_u32 *x) {
    struct interval_node_u32 *y = x->right;
    struct interval_node_u32 *T2 = y->left;

    y->left = x;
    x->right = T2;

    update_height_u32(x);
    update_height_u32(y);
    update_max_end_u32(x);
    update_max_end_u32(y);

    return y;
}

/* AVL平衡调整（uint32_t版本） */
static struct interval_node_u32* balance_u32(struct interval_node_u32 *node) {
    if (!node) return NULL;

    update_height_u32(node);
    update_max_end_u32(node);

    int balance = balance_factor_u32(node);

    if (balance > 1 && balance_factor_u32(node->left) >= 0) {
        return rotate_right_u32(node);
    }

    if (balance > 1 && balance_factor_u32(node->left) < 0) {
        node->left = rotate_left_u32(node->left);
        return rotate_right_u32(node);
    }

    if (balance < -1 && balance_factor_u32(node->right) <= 0) {
        return rotate_left_u32(node);
    }

    if (balance < -1 && balance_factor_u32(node->right) > 0) {
        node->right = rotate_right_u32(node->right);
        return rotate_left_u32(node);
    }

    return node;
}

/* 查找或创建区间节点（uint32_t版本） */
static struct interval_node_u32* find_or_create_interval_u32(
    struct interval_node_u32 *root,
    uint32_t start, uint32_t end,
    uint32_t rule_count,
    int *created) {

    if (!root) {
        struct interval_node_u32 *node = calloc(1, sizeof(struct interval_node_u32));
        if (!node) return NULL;

        node->start = start;
        node->end = end;
        node->max_end = end;
        node->height = 1;
        node->rules_bitmap = bitmap_create(rule_count);
        if (!node->rules_bitmap) {
            free(node);
            return NULL;
        }
        *created = 1;
        return node;
    }

    if (root->start == start && root->end == end) {
        *created = 0;
        return root;
    }

    if (start < root->start || (start == root->start && end < root->end)) {
        struct interval_node_u32 *result = find_or_create_interval_u32(
            root->left, start, end, rule_count, created);
        if (!result) return NULL;
        root->left = result;
    } else {
        struct interval_node_u32 *result = find_or_create_interval_u32(
            root->right, start, end, rule_count, created);
        if (!result) return NULL;
        root->right = result;
    }

    return balance_u32(root);
}

/* 区间树插入（uint32_t版本） */
__attribute__((unused))
static int interval_tree_insert_u32(struct interval_node_u32 **root,
                                    uint32_t start, uint32_t end,
                                    uint32_t rule_id, uint32_t rule_count) {
    int created = 0;
    *root = find_or_create_interval_u32(*root, start, end, rule_count, &created);
    if (!*root) return -1;

    struct interval_node_u32 *target = *root;
    while (target) {
        if (target->start == start && target->end == end) {
            bitmap_set_bit(target->rules_bitmap, rule_id);
            return 0;
        }
        if (start < target->start || (start == target->start && end < target->end)) {
            target = target->left;
        } else {
            target = target->right;
        }
    }

    return -1;
}

/* 区间树点查询（uint32_t版本） */
__attribute__((unused))
static void interval_tree_query_point_u32(const struct interval_node_u32 *node,
                                         uint32_t point,
                                         struct bitmap *result) {
    if (!node) return;

    if (node->max_end < point) return;

    if (point >= node->start && point <= node->end) {
        bitmap_or_inplace(result, node->rules_bitmap);
    }

    if (node->left) {
        interval_tree_query_point_u32(node->left, point, result);
    }

    if (node->right && point >= node->start) {
        interval_tree_query_point_u32(node->right, point, result);
    }
}

/* 递归销毁区间树（uint32_t版本） */
__attribute__((unused))
static void interval_tree_destroy_u32(struct interval_node_u32 *node) {
    if (!node) return;

    interval_tree_destroy_u32(node->left);
    interval_tree_destroy_u32(node->right);

    if (node->rules_bitmap) {
        bitmap_destroy(node->rules_bitmap);
    }
    free(node);
}

/* ========== 日期索引实现 ========== */

struct date_index* date_index_create(uint32_t rule_count) {
    struct date_index *index = calloc(1, sizeof(struct date_index));
    if (!index) return NULL;

    index->segment_count = 0;
    index->segment_capacity = 0;
    index->segments = NULL;
    index->rule_count = rule_count;

    return index;
}

/* 注意：date_index_insert 不再使用，改为批量构建 */
int date_index_insert(struct date_index *index,
                      uint32_t start, uint32_t end,
                      uint32_t rule_id) {
    (void)index;
    (void)start;
    (void)end;
    (void)rule_id;
    // 废弃：现在使用扫描线算法批量构建
    return -1;
}

struct bitmap* date_index_query(const struct date_index *index,
                                uint32_t current_date_timestamp) {
    if (!index) return NULL;

    // 二分查找定位匹配区间
    int left = 0, right = (int)index->segment_count - 1;

    while (left <= right) {
        int mid = left + (right - left) / 2;
        struct date_segment *seg = &index->segments[mid];

        if (current_date_timestamp < seg->start) {
            right = mid - 1;
        } else if (current_date_timestamp > seg->end) {
            left = mid + 1;
        } else {
            // 命中：直接返回预聚合的 bitmap（零拷贝）
            return seg->aggregated_bitmap;
        }
    }

    // 没找到匹配区间
    return NULL;
}

void date_index_destroy(struct date_index *index) {
    if (!index) return;

    // 销毁所有合并区间的 bitmap
    for (uint32_t i = 0; i < index->segment_count; i++) {
        if (index->segments[i].aggregated_bitmap) {
            bitmap_destroy(index->segments[i].aggregated_bitmap);
        }
    }
    free(index->segments);
    free(index);
}

/* ========== 内存统计函数 ========== */

size_t time_index_memory_usage(const struct time_index *index) {
    if (!index) return 0;

    size_t total = sizeof(struct time_index);

    // segments 数组
    total += index->segment_capacity * sizeof(struct time_segment);

    // 每个 segment 的 aggregated_bitmap
    for (uint32_t i = 0; i < index->segment_count; i++) {
        if (index->segments[i].aggregated_bitmap) {
            struct bitmap *bm = index->segments[i].aggregated_bitmap;
            total += sizeof(struct bitmap);
            total += bm->idx_num * sizeof(uint64_t);
            total += bm->bits_count * sizeof(uint16_t);
        }
    }

    return total;
}

size_t date_index_memory_usage(const struct date_index *index) {
    if (!index) return 0;

    size_t total = sizeof(struct date_index);

    // segments 数组
    total += index->segment_capacity * sizeof(struct date_segment);

    // 每个 segment 的 aggregated_bitmap
    for (uint32_t i = 0; i < index->segment_count; i++) {
        if (index->segments[i].aggregated_bitmap) {
            struct bitmap *bm = index->segments[i].aggregated_bitmap;
            total += sizeof(struct bitmap);
            total += bm->idx_num * sizeof(uint64_t);
            total += bm->bits_count * sizeof(uint16_t);
        }
    }

    return total;
}
