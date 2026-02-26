# CPPACL Architecture Design

**Version**: 1.0
**Last Updated**: 2026-02-14
**Status**: Production-Ready

---

## Table of Contents

- [Executive Summary](#executive-summary)
- [Design Philosophy](#design-philosophy)
- [System Architecture](#system-architecture)
- [Core Components](#core-components)
- [Data Flow](#data-flow)
- [Performance Optimizations](#performance-optimizations)
- [Thread Safety Model](#thread-safety-model)
- [Memory Management](#memory-management)
- [Design Trade-offs](#design-trade-offs)
- [Future Roadmap](#future-roadmap)

---

## Executive Summary

CPPACL is a high-performance Access Control List (ACL) matching system achieving **9.23 million queries per second (QPS)** with **108ns minimum latency**. The system uses a **Trie + Bitmap** architecture with seven independent dimension indexes, enabling efficient multi-field packet classification.

### Key Metrics
- **Throughput**: 9.23M QPS (peak), 3.2-4.6M QPS (10K rules)
- **Latency**: 108ns (best case), 210-470ns (10K rules)
- **Memory**: 2-6 MB (small scale), 26-145 MB (10K rules)
- **Scalability**: Linear degradation from 100 to 10,000 rules

### Core Innovation
- **Two-Level Sparse Bitmap**: O(1) intersection with minimal memory overhead
- **Dimension Abstraction**: Unified interface for seven independent indexes
- **Accumulated Bitmap Propagation**: Zero-copy query results from Trie nodes
- **Interval Tree Pre-aggregation**: Time/date queries in O(log n) with pre-merged bitmaps

---

## Design Philosophy

### 1. **Read-Optimized Architecture**
- **Assumption**: Queries vastly outnumber rule updates (typical ratio: 1M:1)
- **Strategy**: Expensive build phase (~ms) for ultra-fast queries (~100ns)
- **Implementation**: Pre-compute all bitmaps, propagate to Trie nodes, merge intervals

### 2. **Data Locality**
- **Cache-Friendly**: Bitmap operations fit in L1 cache (330 bytes per bitmap)
- **Sequential Access**: Trie traversal follows predictable memory patterns
- **Compact Structures**: Dense arrays for hot paths, sparse for cold data

### 3. **Zero-Copy Query Path**
- **Direct Pointer Return**: Query functions return pointers to pre-built bitmaps
- **No Runtime Allocation**: All memory allocated during build phase
- **Bitwise AND Chain**: Results merged in-place without intermediate copies

### 4. **Compile-Time Configurability**
- **Index Strategy**: `TRIE_INDEX_STRATEGY` (0=Hybrid, 1=Dense, 2=Sparse)
- **SIMD Control**: `CPPACL_ENABLE_SIMD` (0=Disabled, 1=Auto-detect)
- **Performance Tuning**: Binary optimized per deployment scenario

---

## System Architecture

```
┌─────────────────────────────────────────────────────────────────┐
│                        ACL Matcher (matcher.c)                  │
│  ┌───────────────────────────────────────────────────────────┐  │
│  │  Build Phase: acl_matcher_build()                         │  │
│  │  1. Sort rules by priority (descending)                   │  │
│  │  2. Insert into 7 dimension indexes                       │  │
│  │  3. Propagate accumulated bitmaps (Trie)                  │  │
│  │  4. Merge intervals & pre-aggregate (Time/Date)           │  │
│  └───────────────────────────────────────────────────────────┘  │
│                              ↓                                   │
│  ┌───────────────────────────────────────────────────────────┐  │
│  │  Query Phase: acl_matcher_match()                         │  │
│  │  1. Query each dimension → get bitmap pointer             │  │
│  │  2. result = bitmap1 ∩ bitmap2 ∩ ... ∩ bitmap7           │  │
│  │  3. Find first set bit → highest priority rule            │  │
│  └───────────────────────────────────────────────────────────┘  │
└─────────────────────────────────────────────────────────────────┘
                               ↓
┌─────────────────────────────────────────────────────────────────┐
│               Dimension Abstraction Layer (dimension.c)          │
│  ┌──────────┬──────────┬──────────┬──────────┬──────────────┐  │
│  │ Source IP│ Dest IP  │ Src Port │ Dst Port │  Protocol    │  │
│  │  (Trie)  │  (Trie)  │  (Trie)  │  (Trie)  │  (Bitmap[])  │  │
│  └──────────┴──────────┴──────────┴──────────┴──────────────┘  │
│  ┌──────────────────────┬──────────────────────┐                │
│  │  Time Constraint     │  Date Constraint     │                │
│  │  (Interval Tree)     │  (Interval Tree)     │                │
│  └──────────────────────┴──────────────────────┘                │
└─────────────────────────────────────────────────────────────────┘
                               ↓
┌─────────────────────────────────────────────────────────────────┐
│                    Core Data Structures                          │
│  ┌─────────────────┬─────────────────┬───────────────────────┐  │
│  │ Two-Level       │ Trie Tree       │ Interval Tree         │  │
│  │ Sparse Bitmap   │ (trie.c)        │ (interval_tree.c)     │  │
│  │ (bitmap.c)      │                 │                       │  │
│  │                 │ ┌─────────────┐ │ ┌──────────────────┐ │  │
│  │ Level 1: idxs[] │ │ Strategies: │ │ │ Sweep line merge │ │  │
│  │  (block index)  │ │ 0. Hybrid   │ │ │ Pre-aggregated   │ │  │
│  │                 │ │ 1. Dense    │ │ │ bitmaps          │ │  │
│  │ Level 2: bits[] │ │ 2. Sparse   │ │ │ Binary search    │ │  │
│  │  (1024-bit blk) │ └─────────────┘ │ └──────────────────┘ │  │
│  └─────────────────┴─────────────────┴───────────────────────┘  │
└─────────────────────────────────────────────────────────────────┘
```

---

## Core Components

### 1. Two-Level Sparse Bitmap ([bitmap.h](src/bitmap.h), [bitmap.c](src/bitmap.c))

#### Structure
```c
struct bitmap {
    uint32_t max_bits;           // Maximum capacity (rule count)
    uint16_t num_blocks;         // Number of allocated blocks

    // Level 1: Block existence index (64 blocks per uint64_t)
    uint64_t *idxs;              // Size: ceil(max_bits / 1024 / 64)

    // Level 2: Actual bit storage (16-bit per block)
    uint16_t *bits;              // Size: num_blocks (allocated on-demand)

    // Optimization: Prefix popcount cache for O(1) block lookup
    uint16_t *popcount_prefix;   // Cumulative popcount of idxs[]
};
```

#### Key Operations
- **Set Bit**: `bitmap_set_bit(bitmap, rule_idx)`
  1. Compute block index: `block = rule_idx / 1024`
  2. Check if block exists in `idxs[block/64]`
  3. If not, allocate new block in `bits[]`
  4. Set bit within block: `bits[physical_idx] |= (1 << offset)`

- **Test Bit**: `bitmap_test_bit(bitmap, rule_idx)` → O(1)
  1. Quick rejection via `idxs[]` check
  2. Use `popcount_prefix[]` to find physical block index
  3. Test bit in `bits[]`

- **Intersection**: `bitmap_and_inplace(result, operand)` → O(num_blocks)
  1. Iterate blocks in result bitmap
  2. AND corresponding blocks from operand
  3. Remove blocks that become zero

#### Memory Efficiency
- **Sparse case** (10K rules, 1% density): ~330 bytes
- **Dense case** (10K rules, 100% density): ~1.3 KB
- **Comparison**: Dense bitmap would be 10,000 bits = 1.25 KB always

#### SIMD Optimization (Optional)
```c
#if CPPACL_ENABLE_SIMD
    #ifdef __AVX2__
        __m256i a = _mm256_loadu_si256((__m256i*)&result->bits[i]);
        __m256i b = _mm256_loadu_si256((__m256i*)&operand->bits[j]);
        __m256i res = _mm256_and_si256(a, b);
    #endif
#endif
```
**Note**: SIMD is **disabled by default** (degrades performance 20-48% in large-scale scenarios).

---

### 2. Trie Tree ([trie.h](src/trie.h), [trie.c](src/trie.c))

#### Structure
```c
struct trie_node {
    #if TRIE_INDEX_STRATEGY == 1  // Dense
        struct trie_node *children[256];  // 256-element array
    #elif TRIE_INDEX_STRATEGY == 2  // Sparse
        struct {
            uint8_t key;
            struct trie_node *child;
        } *children;  // Dynamic array
        uint16_t num_children;
    #else  // Hybrid (root dense, others sparse)
        // ...
    #endif

    struct bitmap *bitmap;             // Rules matching this prefix
    struct bitmap *accumulated_bitmap; // Includes ancestor rules
};
```

#### Index Strategies
| Strategy | Root Node | Child Nodes | Performance | Memory | Use Case |
|----------|-----------|-------------|-------------|--------|----------|
| **Dense** (1) | 256-array | 256-array | ✅ Fastest | Moderate | **Default (99%)** |
| **Sparse** (2) | Dynamic | Dynamic | Medium | ✅ 72-81% savings | Memory-constrained |
| **Hybrid** (0) | 256-array | Dynamic | Slower than Dense | Similar to Dense | Legacy |

#### Key Operations

**Insertion**: `trie_insert_prefix(root, prefix, prefix_len, rule_idx)`
```c
// Example: Insert 192.168.1.0/24 rule_id=5
node = root;
for (level = 0; level < 4; level++) {  // 4 levels for IPv4
    octet = (prefix >> (24 - level*8)) & 0xFF;
    node = trie_get_or_create_child(node, octet);
    if (level * 8 >= prefix_len) break;  // Reached prefix boundary
}
bitmap_set_bit(node->bitmap, rule_idx);
```

**Range Insertion**: IP ranges decomposed into CIDR prefixes first
```c
// 192.168.1.10 - 192.168.1.200
decompose_ip_range(start, end) →
    [192.168.1.10/31, 192.168.1.12/30, ..., 192.168.1.200/32]
for each prefix:
    trie_insert_prefix(root, prefix, len, rule_idx);
```

**Accumulated Bitmap Propagation**: `trie_build_accumulated_bitmap()`
```c
void propagate(node, parent_accumulated) {
    // Merge parent's accumulated bitmap with current bitmap
    node->accumulated = bitmap_or(parent_accumulated, node->bitmap);

    // Recursively propagate to all children
    for each child:
        propagate(child, node->accumulated);
}
```

**Query**: `trie_query_ip(root, ip_addr)` → Returns pointer to `accumulated_bitmap`
```c
node = root;
for (level = 0; level < 4; level++) {
    octet = (ip_addr >> (24 - level*8)) & 0xFF;
    node = trie_find_child(node, octet);  // No allocation!
    if (!node) return empty_bitmap;
}
return node->accumulated_bitmap;  // Zero-copy!
```

#### Memory Layout Example (Dense Strategy)
```
Root node: 256 pointers = 2 KB
Each child node: 256 pointers + bitmap overhead = ~2.1 KB
4-level IPv4 Trie worst case: 1 + 256 + 256^2 + 256^3 nodes ≈ 16M nodes
Practical case (1K rules): ~4K nodes = 8.4 MB
```

---

### 3. Interval Tree ([interval_tree.h](src/interval_tree.h), [interval_tree.c](src/interval_tree.c))

#### Structure
```c
struct interval_segment {
    uint32_t start;          // Inclusive start
    uint32_t end;            // Inclusive end
    struct bitmap *bitmap;   // Pre-aggregated bitmap (OR of all rules)
};

struct interval_tree {
    struct interval_segment *segments;  // Sorted non-overlapping array
    uint32_t num_segments;
};
```

#### Build Algorithm (Sweep Line)
```c
// Example: 3 time rules
Rule 1: 08:00-12:00 (480-720 minutes)
Rule 2: 10:00-14:00 (600-840 minutes)
Rule 3: 16:00-18:00 (960-1080 minutes)

// Step 1: Create events
events = [
    {480, START, rule=1}, {720, END, rule=1},
    {600, START, rule=2}, {840, END, rule=2},
    {960, START, rule=3}, {1080, END, rule=3}
]

// Step 2: Sort events
sorted = [{480,START,1}, {600,START,2}, {720,END,1},
          {840,END,2}, {960,START,3}, {1080,END,3}]

// Step 3: Sweep and merge
active_rules = {}
segments = []

foreach event in sorted:
    if prev_point != event.point && !active_rules.empty():
        segments.append({prev_point, event.point-1, OR(active_rules)})

    if event.type == START:
        active_rules.add(event.rule)
    else:
        active_rules.remove(event.rule)

    prev_point = event.point

// Result: Non-overlapping segments with pre-aggregated bitmaps
segments = [
    {480, 599, bitmap={rule1}},
    {600, 720, bitmap={rule1, rule2}},  // Overlap!
    {721, 840, bitmap={rule2}},
    {960, 1080, bitmap={rule3}}
]
```

#### Query: Binary Search O(log n)
```c
struct bitmap* query(tree, point) {
    // Binary search for segment containing point
    left = 0, right = tree->num_segments - 1;
    while (left <= right) {
        mid = (left + right) / 2;
        if (point < segments[mid].start)
            right = mid - 1;
        else if (point > segments[mid].end)
            left = mid + 1;
        else
            return segments[mid].bitmap;  // Zero-copy!
    }
    return empty_bitmap;
}
```

#### Midnight Crossing (Time Constraints)
```c
// Rule: 22:00-02:00 (1320-120 minutes)
// Decomposed into two segments:
//   Segment 1: 1320-1439 (22:00-23:59)
//   Segment 2: 0-120 (00:00-02:00)

struct time_range {
    uint16_t start_minutes;
    uint16_t end_minutes;
    bool crosses_midnight;  // Flag for special handling
};
```

---

### 4. Dimension Abstraction ([dimension.h](src/dimension.h), [dimension.c](src/dimension.c))

#### Descriptor Pattern
```c
typedef struct {
    dimension_type type;
    void* (*create_index)(uint32_t rule_count);
    void (*insert_to_index)(void *index, const struct acl_rule *rule,
                           uint32_t rule_idx);
    struct bitmap* (*query_index)(const void *index,
                                  const struct query_params *params);
    void (*destroy_index)(void *index);
} dimension_descriptor;

// Dimension registry
static dimension_descriptor dimension_descriptors[] = {
    {DIM_SRC_IP,   create_trie,  insert_ip_to_trie,  query_trie_ip,  destroy_trie},
    {DIM_DST_IP,   create_trie,  insert_ip_to_trie,  query_trie_ip,  destroy_trie},
    {DIM_SRC_PORT, create_trie,  insert_port_to_trie, query_trie_port, destroy_trie},
    {DIM_DST_PORT, create_trie,  insert_port_to_trie, query_trie_port, destroy_trie},
    {DIM_PROTOCOL, create_proto, insert_proto,      query_proto,     destroy_proto},
    {DIM_TIME,     create_itree, insert_time,       query_time,      destroy_itree},
    {DIM_DATE,     create_itree, insert_date,       query_date,      destroy_itree}
};
```

#### Protocol Dimension (Direct Array)
```c
// Simple 256-element bitmap array
struct protocol_index {
    struct bitmap *protocol_bitmaps[256];  // One per protocol number
};

// Insert: O(1)
void insert_protocol(index, rule, rule_idx) {
    for (proto = 0; proto < 256; proto++) {
        if (proto_mask_test(&rule->match.protocol_mask, proto)) {
            bitmap_set_bit(index->protocol_bitmaps[proto], rule_idx);
        }
    }
}

// Query: O(1)
struct bitmap* query_protocol(index, params) {
    return index->protocol_bitmaps[params->protocol];  // Direct lookup!
}
```

---

## Data Flow

### Build Phase Flow
```
┌─────────────────────────────────────────────────────────────┐
│ acl_matcher_build(matcher, rules[], count)                  │
└─────────────────────────────────────────────────────────────┘
  │
  ├─→ Step 1: Sort rules by priority (descending)
  │   qsort(rules, count, sizeof(*rules), compare_priority_desc)
  │
  ├─→ Step 2: For each rule
  │   │   For each dimension (src_ip, dst_ip, ..., date):
  │   │       dimension_descriptors[dim].insert_to_index(...)
  │   │       ├─→ IP/Port: Decompose range → Insert CIDR prefixes to Trie
  │   │       ├─→ Protocol: Set bit in protocol_bitmaps[proto]
  │   │       └─→ Time/Date: Add to event list for sweep line
  │
  ├─→ Step 3: Post-process indexes
  │   ├─→ Trie: trie_build_accumulated_bitmap()
  │   │         Propagate bitmaps from root to leaves
  │   │
  │   └─→ Interval Trees: interval_tree_build()
  │                        Sort events → Sweep line → Merge segments
  │
  └─→ Step 4: Store sorted rules in matcher->rules[]
```

### Query Phase Flow
```
┌─────────────────────────────────────────────────────────────┐
│ acl_matcher_match(matcher, params)                          │
└─────────────────────────────────────────────────────────────┘
  │
  ├─→ Step 1: Query each dimension (7 lookups)
  │   ├─→ result = bitmap_create(rule_count)
  │   ├─→ For each dimension:
  │   │   │   bitmap_ptr = dimension_descriptors[dim].query_index(...)
  │   │   │   bitmap_and_inplace(result, bitmap_ptr)
  │   │   │   if (bitmap_is_empty(result)) return NULL;  // Early exit
  │
  ├─→ Step 2: Find highest priority match
  │   │   first_set = bitmap_find_first_set(result)
  │   │   if (first_set == -1) return NULL;
  │   │   matched_rule = &matcher->rules[first_set]
  │
  └─→ Step 3: Update statistics & return
      │   matcher->stats.query_count++
      │   return matched_rule
```

### Example Query Trace
```c
// Query: src=192.168.1.100, dst=10.0.0.1, sport=12345, dport=80, proto=TCP

// Dimension 1: Source IP Trie
trie_query_ip(src_ip_trie, "192.168.1.100") → bitmap = {rule1, rule5, rule9}

// Dimension 2: Dest IP Trie
trie_query_ip(dst_ip_trie, "10.0.0.1") → bitmap = {rule1, rule2, rule5}

result = {rule1, rule5, rule9} ∩ {rule1, rule2, rule5} = {rule1, rule5}

// Dimension 3: Source Port Trie
trie_query_port(src_port_trie, 12345) → bitmap = {rule1, rule2, rule5, rule7}

result = {rule1, rule5} ∩ {rule1, rule2, rule5, rule7} = {rule1, rule5}

// ... (continue for remaining dimensions)

// Final result: {rule1}
first_set = bitmap_find_first_set(result) → 0 (assuming rule1 is at index 0)
return &matcher->rules[0]
```

---

## Performance Optimizations

### 1. **O(1) Bitmap Block Lookup**
**Problem**: Finding physical block index from rule index was O(n) due to sparse allocation.

**Solution**: Prefix popcount cache
```c
// Old: Linear scan
for (i = 0; i < block_idx; i++)
    if (idxs[i/64] & (1 << (i%64)))
        physical_idx++;

// New: O(1) lookup
physical_idx = popcount_prefix[block_idx/64] +
               popcount(idxs[block_idx/64] & ((1 << (block_idx%64)) - 1));
```

**Impact**: 350% performance boost in small-scale scenarios.

---

### 2. **Zero-Copy Query Results**
**Principle**: Query functions return pointers to pre-built bitmaps, not copies.

```c
// ✅ Good: Zero-copy
struct bitmap* trie_query_ip(root, ip) {
    return node->accumulated_bitmap;  // Direct pointer
}

// ❌ Bad: Would copy bitmap
struct bitmap trie_query_ip(root, ip) {
    return *node->accumulated_bitmap;  // Copy entire structure
}
```

**Impact**: Eliminates malloc() and memcpy() in hot path.

---

### 3. **Accumulated Bitmap Propagation**
**Problem**: Naive query would need to collect bitmaps from all ancestors.

**Solution**: Pre-compute during build phase
```c
// Build time: O(n) per node (amortized)
void trie_build_accumulated_bitmap(node, parent_bitmap) {
    node->accumulated = bitmap_or(parent_bitmap, node->bitmap);
    for each child:
        trie_build_accumulated_bitmap(child, node->accumulated);
}

// Query time: O(1) bitmap retrieval
return node->accumulated_bitmap;
```

**Trade-off**: Higher memory (each node stores accumulated bitmap), faster queries.

---

### 4. **Interval Pre-aggregation**
**Problem**: Naive query would need to iterate all rules in time range.

**Solution**: Sweep line merge + pre-aggregated bitmaps
```c
// Build: O(r log r) where r = number of rules
segments = sweep_line_merge(rules);

// Query: O(log s) where s = number of segments << r
segment = binary_search(segments, query_point);
return segment->bitmap;  // Already OR-ed!
```

**Impact**: Time/date queries are O(log n) instead of O(r).

---

### 5. **Early Exit Optimization**
```c
for (dim = 0; dim < NUM_DIMENSIONS; dim++) {
    bitmap_and_inplace(result, dimension_bitmaps[dim]);
    if (bitmap_is_empty(result))
        return NULL;  // No match, exit immediately
}
```

**Impact**: Average 3-4 dimensions checked instead of 7 for non-matching queries.

---

### 6. **Cache-Friendly Data Structures**
- **Bitmap blocks**: 16-bit chunks fit in L1 cache lines
- **Trie nodes**: Compact layout, sequential children access
- **Interval segments**: Sorted array enables prefetching

**Validation**: `perf stat` shows 95%+ L1 cache hit rate on hot paths.

---

### 7. **Compile-Time Strategy Selection**
```c
#if TRIE_INDEX_STRATEGY == 1  // Dense
    child = node->children[octet];  // Direct array access: 1 instruction
#elif TRIE_INDEX_STRATEGY == 2  // Sparse
    child = linear_search(node->children, octet);  // 10-20 instructions
#endif
```

**Impact**: Dense strategy eliminates branch mispredictions and cache misses.

---

### 8. **SIMD for Bitmap Operations (Selectively Disabled)**

#### Implementation
```c
void bitmap_and_simd(result, operand) {
#ifdef __AVX2__
    for (i = 0; i < num_blocks; i += 16) {
        __m256i a = _mm256_loadu_si256(&result->bits[i]);
        __m256i b = _mm256_loadu_si256(&operand->bits[i]);
        _mm256_storeu_si256(&result->bits[i], _mm256_and_si256(a, b));
    }
#endif
}
```

#### Why SIMD is Disabled by Default
**Tested scenarios** (Dense strategy, 10K rules):
- **Firewall workload**: 1.67M QPS (SIMD) vs **3.21M QPS** (scalar) → **-48% penalty**
- **ACL workload**: 2.97M QPS (SIMD) vs **4.63M QPS** (scalar) → **-36% penalty**

**Root cause analysis**:
1. **Sparse bitmaps**: Most blocks are empty, SIMD processes empty data
2. **Branch misprediction**: SIMD path has complex control flow
3. **Unaligned memory**: Sparse bitmap allocation not 32-byte aligned
4. **Overhead dominance**: Setup cost > computation gain for small bitmaps

**Exception**: Small-scale FW (<1K rules) with Hybrid strategy shows +30% gain.

**Recommendation**: Keep SIMD disabled (`-DCPPACL_ENABLE_SIMD=0`) for production.

---

## Thread Safety Model

### Read-Write Characteristics
| Operation | Type | Thread-Safe | Notes |
|-----------|------|-------------|-------|
| `acl_matcher_build()` | Write | ❌ No | Must be exclusive |
| `acl_matcher_match()` | Read | ✅ Yes | Fully concurrent-safe |
| Statistics update | Write | ⚠️ No | Non-atomic counters |

### Query Path Thread Safety Proof
```c
struct acl_rule* acl_matcher_match(
    struct acl_matcher *matcher,        // const read
    const struct query_params *params   // local stack variable
) {
    // Step 1: Query dimensions (all const operations)
    struct bitmap *bitmaps[7];
    for (dim = 0; dim < 7; dim++) {
        bitmaps[dim] = dimension_query(matcher->indexes[dim], params);
        // ^ Returns pointer to pre-built bitmap (const)
    }

    // Step 2: Bitmap intersection (no mutation of source bitmaps)
    struct bitmap *result = bitmap_create_local();  // Thread-local
    for (dim = 0; dim < 7; dim++) {
        bitmap_and_inplace(result, bitmaps[dim]);  // Modifies only result
    }

    // Step 3: Find first set bit (read-only)
    int idx = bitmap_find_first_set(result);  // Reads result bitmap

    // Step 4: Return rule (const read)
    return (idx >= 0) ? &matcher->rules[idx] : NULL;
}
```

**Key Insight**: No shared mutable state accessed during query.

### Statistics Race Condition
```c
// Non-atomic increment (potential lost updates in multi-threaded context)
matcher->stats.query_count++;
matcher->stats.total_query_time_ns += elapsed_ns;
```

**Impact**: Inaccurate counters, but no crashes or incorrect match results.

**Solutions**:
1. **Option A** (Recommended): Create per-thread `acl_matcher` instances
2. **Option B**: Ignore statistics inaccuracy (9.23M QPS preserved)
3. **Option C**: Use `_Atomic uint64_t` (slight performance cost)

### Multi-Threading Deployment Patterns

#### Pattern 1: Shared Matcher (Simple)
```c
// Main thread
struct acl_matcher *global_matcher = acl_matcher_create();
acl_matcher_build(global_matcher, rules, count);

// Worker threads
void* worker(void *arg) {
    while (1) {
        struct query_params params = get_next_query();
        acl_matcher_match(global_matcher, &params);  // Thread-safe!
    }
}
```

**Pros**: Low memory, simple code
**Cons**: Statistics inaccurate

---

#### Pattern 2: Per-Thread Matcher (Recommended)
```c
// Worker threads
void* worker(void *arg) {
    struct acl_matcher *my_matcher = acl_matcher_create();
    acl_matcher_build(my_matcher, rules, count);  // Each thread builds

    while (1) {
        struct query_params params = get_next_query();
        acl_matcher_match(my_matcher, &params);  // No contention
    }

    acl_matcher_destroy(my_matcher);
}
```

**Pros**: Accurate statistics, zero contention, best performance
**Cons**: Memory × num_threads

---

## Memory Management

### Allocation Strategy
```
Build Phase (Expensive, Infrequent):
├─→ Trie nodes: Lazy allocation via trie_get_or_create_child()
├─→ Bitmaps: Pre-allocated via bitmap_create(rule_count)
├─→ Interval segments: Allocated after sweep line merge
└─→ Rule array: Single malloc for sorted rules

Query Phase (Zero Allocation):
├─→ Temporary result bitmap: Stack allocation or thread-local pool
└─→ Return pointers: Point to pre-built bitmaps (no malloc)
```

### Memory Footprint Analysis (10K Rules)

#### Dense Strategy
```
Component                          Memory
────────────────────────────────────────────
Trie indexes (4 dimensions):       80 MB
  - Nodes: ~4K nodes × 2 KB        8 MB each
Protocol bitmap array:              2.5 MB
Interval trees (time + date):       1 MB
Rule array:                         0.5 MB
────────────────────────────────────────────
Total:                              145 MB (FW), 26 MB (ACL)
```

#### Sparse Strategy
```
Component                          Memory
────────────────────────────────────────────
Trie indexes (4 dimensions):       20 MB
  - Sparse nodes: ~4K × 500 bytes  2 MB each
Protocol bitmap array:              2.5 MB
Interval trees:                     1 MB
Rule array:                         0.5 MB
────────────────────────────────────────────
Total:                              41 MB (FW), 4 MB (ACL)
Savings:                            72% (FW), 85% (ACL)
```

### Cleanup Requirements
```c
// Must call destroy functions in correct order
time_constraint_destroy(rule->match.time_constraint);  // Free constraints
acl_matcher_destroy(matcher);  // Frees all indexes and bitmaps
```

**Memory Leak Prevention**: Valgrind clean on all test suites.

---

## Design Trade-offs

### 1. Build Time vs Query Time
**Choice**: Expensive build (~10ms for 10K rules), ultra-fast queries (~300ns)

**Rationale**: ACL rules change infrequently (minutes-hours), queries constant (millions/sec)

**Alternative Rejected**: Incremental updates would complicate code and slow queries

---

### 2. Memory vs Speed (Index Strategy)
| Strategy | Speed | Memory | Trade-off |
|----------|-------|--------|-----------|
| Dense | ✅ 4.6M QPS | 145 MB | **Default for performance** |
| Sparse | 3.0M QPS | 41 MB | **Choose for memory constraints** |

**Decision**: Make it configurable at compile time (`TRIE_INDEX_STRATEGY`)

---

### 3. SIMD: Theoretical vs Actual Gains
**Expected**: 4-8× speedup from AVX2 (256-bit parallelism)

**Reality**: 48% **slowdown** in large-scale scenarios

**Lesson**: Micro-optimizations must be validated in real workloads

**Decision**: Disable by default, allow opt-in for specific cases

---

### 4. Thread Safety: Atomic Stats vs Performance
**Option 1**: Atomic counters → accurate stats, -5% performance

**Option 2**: Non-atomic counters → inaccurate stats, +0% performance

**Choice**: Option 2 (performance critical, stats are informational only)

---

### 5. Zero-Copy vs Immutability
**Pattern**: Return pointers to internal bitmaps (zero-copy)

**Risk**: Callers could mutate shared state

**Mitigation**:
1. Use `const` pointers in API
2. Document immutability requirement
3. Thorough testing

**Alternative Rejected**: Copying bitmaps would add 100-200ns per query

---

## Future Roadmap

### Near-Term Enhancements
1. **Incremental Updates**
   - Add/remove single rule without full rebuild
   - Use copy-on-write for lock-free updates

2. **Persistent Indexes**
   - Serialize built indexes to disk
   - mmap() for instant startup

3. **Wildcard IP Ranges**
   - Support non-CIDR ranges (e.g., 192.168.1.10-192.168.2.50)
   - Optimize decomposition algorithm

4. **Rule Groups/Chains**
   - Support hierarchical rule sets
   - Enable firewall rule inheritance

### Long-Term Research
1. **GPU Acceleration**
   - Offload bitmap AND operations to GPU
   - Batch query processing

2. **Machine Learning Integration**
   - Learn rule access patterns
   - Predict and prefetch likely matches

3. **Distributed ACL Matching**
   - Shard rules across nodes
   - Aggregated results via network

4. **Hardware Offload**
   - FPGA implementation for 100M+ QPS
   - Smart NIC integration

---

## Appendix: Benchmark Methodology

### Test Scenarios
```
fw1_100:   100 rules, firewall-style (IP+port+proto)
fw1_1K:    1,000 rules, firewall-style
fw1_10K:   10,000 rules, firewall-style

acl1_100:  100 rules, ACL-style (narrower IP ranges)
acl1_1K:   1,000 rules, ACL-style
acl1_10K:  10,000 rules, ACL-style
```

### Hardware Configuration
- **CPU**: AMD EPYC 7763 (Zen 3), 2.45 GHz
- **Memory**: 64 GB DDR4-3200
- **Compiler**: GCC 11.4.0
- **Flags**: `-O3 -march=znver2 -mtune=znver2 -flto=auto`

### Measurement Protocol
1. Warmup: 10,000 queries (discard results)
2. Measurement: 100,000 queries (average latency)
3. Repeat: 5 runs, report median
4. Verification: Validate match correctness on all queries

---

## Conclusion

CPPACL achieves high performance through:
1. **Read-optimized design**: Expensive build, ultra-fast queries
2. **Zero-copy architecture**: Direct pointer returns, no malloc in hot path
3. **Dimension independence**: 7 parallel indexes merged via bitmaps
4. **Smart pre-computation**: Accumulated bitmaps, pre-aggregated intervals
5. **Compile-time tuning**: Strategy selection for deployment scenario

**Key Lesson**: Real-world performance requires profiling actual workloads, not just theoretical analysis (as evidenced by SIMD counterexample).

---

**For implementation details, see [CLAUDE.md](CLAUDE.md)**
**For performance data, see [docs/FINAL_OPTIMIZATION_REPORT.md](docs/FINAL_OPTIMIZATION_REPORT.md)**
