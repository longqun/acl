# CPPACL 实现结构

`AclContext` 按字段配置读取原始字节键，`TrieMatcher` 把 IPv4 五元组转换成同一查询内核需要的字节布局。两条路径都把规则编译为 Trie，再压缩为查询时使用的偏移表、转移表和匹配记录。[接口文档](docs/API.md) · [真实规则图解](ACL_MATCHING_FLOW.md)

| 文件 | 职责 |
| --- | --- |
| `src/acl_context.h` 和 `src/acl_context.cpp` | 通用字段配置、规则生命周期、类别和原始字节查询 |
| `src/acl_build.cpp` | 输入组裁剪、规则排序、mini-Trie、bitmap 交集合并、构建内存池 |
| `src/acl_index.cpp` | 统计 Trie 节点类型，分配索引，解析子节点并写入转移 |
| `src/acl_memory.cpp` | Linux NUMA 绑定、运行时索引的透明大页和常规分配 |
| `src/acl_scalar.cpp` | 两个查询槽位、按偏移取数、状态转移和跨 Trie 优先级归并 |
| `src/acl_vector_x86.cpp` | CPU 能力检测、算法和批量宽度分派 |
| `src/acl_vector_refill_x86.cpp` 和 `src/acl_vector_avx512.h` | AVX-512 补槽、转移地址计算及分块结果归并 |
| `src/acl_vector_small_refill_x86.cpp` 和 `src/acl_vector_small_x86.h` | AVX2 和 SSE4.1 补槽、转移地址计算及逐报文归并 |
| `src/acl_vector_match.h` | AVX-512 临时匹配下标和单类别归并辅助函数 |
| `src/trie_matcher.cpp` | IPv4 键打包、规则编译、选序和快照生命周期 |

## 构建

通用接口把内部上下文和规则记录放在同一块对齐内存中。规则区接在上下文头后，按固定的记录宽度批量复制规则。构建器只加载与已配置类别相交的规则，把规则描述和通配度放进同一块构建池内存。每棵 Trie 先统计各字段的通配度分布和尾部通配深度，再压紧字段列表，保留首字段和受约束的输入组。随后从第二字段开始比较通配度，以稳定的链表归并排序将通配度较高的规则排在前面。同通配度的规则保留逆序加入链表的顺序。每条规则从首字段开始，逐字段把 mini-Trie 接到上一个末端。范围和掩码直接生成 32 位字组成的 bitmap。[DPDK 上下文](https://github.com/DPDK/dpdk/blob/v25.11/lib/acl/rte_acl.c#L390-L425) · [DPDK 构建](https://github.com/DPDK/dpdk/blob/v25.11/lib/acl/acl_bld.c)

对 8 字节 `Mask` 字段，裁剪还能按 Trie 省掉全通配的低 4 字节。当该 Trie 中最长前缀至多为 32 位，mini-Trie 只生成规则值的高 32 位，偏移表只记录高 4 字节的偏移。[DPDK 宽字段布局](https://doc.dpdk.org/guides-25.11/prog_guide/packet_classif_access_ctrl.html#rule-definition)

根节点原地合并，合并完成后回收右侧临时根。下层合并先沿交集递归。只有子节点需要替换或右侧有新增字节时，才复制原节点的边并更新转移。指向节点的边控制它的引用计数。同目标边在全部现有边中查找并合并 bitmap。交集处理后，先裁掉两侧边数组的尾部空槽，再从各自的 `min_add` 压紧。完全被一侧覆盖时复用该侧的节点。节点回收时释放子节点引用、匹配记录和边数组，再接入空闲链表。构建内存池从至少 8 MiB 的清零块分配节点、边数组和匹配记录，从空闲链表取出的对象会重新清零。边数组在 32 个槽以内按实际需要分配，超过 32 个槽后向上取整到 32 的倍数，并按容量复用。

构建期的边将连续字节区间的端点直接存入槽内。离散位图从构建池分配，节点复制时共享，修改时按引用计数复用或复制。索引生成直接填充连续区间，离散位图按置位展开。

索引规划遍历可达节点，计算运行时索引大小和压紧副本的空间。Linux 构建池使用可独立解除映射的内存块，从第二块起以及单块超过 8 MiB 时向内核提示使用透明大页。如果压紧副本比旧池已用空间和运行时索引都至少小 8 MiB，就按实际边数复制可达节点，用旧节点上的转发指针保留子树共享，再解除旧池映射并写出索引。其余构建在写出索引后释放构建池。

默认在一次合并净增量超过 2,048 个节点时切分 Trie。指定运行时索引上限后，先尝试 16,384，每次遇到索引或构建池超限便对半降低阈值，最低 2,048。索引超限时，如果下一档阈值仍覆盖本轮所有未触发分裂的插入净增量，分裂位置和索引大小就相同，可直接跳过该档。每个索引最多包含八棵 Trie。切分后，两部分继承当前已裁剪的字段配置，剩余规则指向一份独立副本。遇到首次约束全通配字段的规则时保存旧根。该规则触发切分后，恢复旧根并压掉保留部分中全覆盖的字节层。其他切分继续按新规则边界裁剪和重建。切分完成后遍历活树标记构建块。当空块容量足以抵消保留块中的已用空间时，清空全局空闲链表并归还空块。 [DPDK 切分](https://github.com/DPDK/dpdk/blob/v25.11/lib/acl/acl_bld.c#L1349-L1420) · [DPDK EAL 整页回收](https://github.com/DPDK/dpdk/blob/v25.11/lib/eal/common/malloc_heap.c#L859-L938)

构建池预算覆盖一次尝试内的块分配。新块按剩余预算收缩，无法满足请求时中止本次尝试。如果压紧副本在剩余预算内放不下，就通过原池写出索引。

启用 `IndexDeduplication::Enabled` 时，在最后一次切分结束后从叶子向根识别等价节点。指纹由每个字节的目标节点决定。指纹相同时逐项确认转移或各类别的结果和优先级，再让入边引用代表节点。容量统计只遍历可达节点。临时字典优先使用构建池尾部，额外分配计入剩余构建预算。

### IPv4 选序和构建

`choose_field_order()` 把源 IP、目的 IP 和端口对作为三组，固定协议字节在首位。最多抽 256 条有效规则构建候选 Trie，直接以同一组探测键统计所有 Trie 平均读取的字节数，再加上计划索引大小的对数项。首字节计 1 字节，后续每组计 4 字节。大规则集按样本分数复评全量 Trie，通常复评三个可行候选，并在需要时尝试不同首组。选序完成后，`build()` 为应用选定的顺序分配并写出索引。应用可将相同的预算和去重策略传给选序和构建。[选序实例](ACL_MATCHING_FLOW.md#为什么先选字段顺序)

`TrieMatcher::build()` 按指定字段顺序构建。它将协议集合转成首字节位图，将适合用前缀表示的地址区间编成 Mask，其余地址和端口编成 Range。规则以优先级降序、同优先级按 ID 升序映射到唯一内部优先级。新索引和规则副本构建成功后整份替换旧快照。通用 `AclContext::build()` 在布局校验之后清空旧索引，再从待构建规则重新编译。

## 索引和查询

索引先统计 DFA、QRANGE、SINGLE 和 MATCH 需要的容量，再在一块 64 字节对齐的内存里直接生成偏移表、转移表和匹配记录。DFA 根表有 256 项，内部 DFA 对 64 项分组去重。QRANGE 直接从边的区间、位图和未覆盖字节提取最多五段转移，按有符号字节顺序写出。构建期匹配记录为每个配置类别分配一组 8 字节的结果和优先级。写入运行时索引时，单类别 MATCH 记录使用 8 字节布局。多类别索引使用 128 字节记录，未配置的类别填零。节点类型通过按 32 位字统计 bitmap 中的连续区间决定，区间数超过五段就选 DFA。展开 DFA 转移时，只枚举 bitmap 的置位，并整块填充全部置位的字。索引生成先为父节点预留表项，解析子节点后一次写入转移。DFA 按 64 项分组复制到索引。Linux 上可按指定 NUMA 节点分配运行时内存，也支持调用方提供的内存资源。索引写入器直接填充规划好的转移和匹配表项，并初始化保留项、未用偏移、未配置类别及对齐区。普通页和调用方提供的内存可直接用于写出索引。[DPDK 索引生成](https://github.com/DPDK/dpdk/blob/v25.11/lib/acl/acl_gen.c) · [DPDK 按需清零](https://github.com/DPDK/dpdk/blob/v25.11/lib/eal/common/rte_malloc.c#L129-L155) · [DPDK FIB 宽度分派](https://github.com/DPDK/dpdk/blob/v25.11/lib/fib/dir24_8.c#L34-L95)

`PreferHugePages` 从 Linux 读取透明大页尺寸，达到该尺寸的索引可用大页对齐的匿名映射。索引初始化前应用所需的 NUMA 策略和 `MADV_HUGEPAGE`，随后释放为对齐预留的地址空间。索引所有者释放此映射。遇到平台不支持、小于大页尺寸或映射申请失败，仍由原分配资源供给索引。[Linux 透明大页](https://docs.kernel.org/admin-guide/mm/transhuge.html)

标量批量查询交错推进两个槽位，两个转移状态独立于槽位的输入指针和完成记录。单类别索引的单条查询在只有一棵 Trie 时直接遍历该 Trie。每个槽位先读取首字节，再以固定四字节的 `memcpy` 加载本机字节序的 32 位字，从低位起逐字节推进。该顺序在小端主机上与报文地址顺序一致。检测到 `MATCH` 标志后，内核用状态低 29 位作为匹配记录表的下标，读出候选结果并补入下一次 Trie 查找。第一个完成的 Trie 按四个类别一组写入多类别结果，后续 Trie 按优先级更新。同一报文的所有 Trie 完成后，各类别留下最高优先级规则。通用接口可直接读取报文字节。IPv4 适配器按调用方提供的字段顺序准备索引，并为同一内核准备网络字节序查询键。[DPDK scalar 查询](https://github.com/DPDK/dpdk/blob/v25.11/lib/acl/acl_run_scalar.c)

### 批量分派

x86-64 向量路径由 GCC 或 Clang 构建。进程首次选择向量内核时探测 CPU 能力，通用上下文和 IPv4 快照在初始化时各保存默认入口。`Automatic` 优先选 AVX-512，其次 AVX2、SSE4.1 和标量。显式算法不可用时使用标量。每种向量路径均处理 1、4、8、12 和 16 个类别。

| 已选入口 | 实际批量查询 |
| --- | --- |
| `Avx512` | 以 256 条分块。完整块用 32 路。最后一块至少 32 条用 32 路，16–31 条用 16 路 |
| `Avx512X32Pair` | 沿用 `Avx512` 的批量分派，X32 单类别每轮归并两组结果 |
| `Avx512X32FirstGather` | 沿用 `Avx512` 的批量分派，X32 从首字段读取 4 字节并使用最低字节 |
| `Avx512X32QwordGather` | 沿用 `Avx512` 的批量分派，X32 主循环每个活跃槽读取一条 64 位转移 |
| `Avx512X16` | 以 256 条分块。完整块以及至少 16 条的最后一块用 16 路 |
| `Avx512Idle` / `Avx512X16Idle` | 分别沿用 `Avx512` / `Avx512X16` 的批量宽度，使用无掩码的转移表 gather |
| `Avx2` | 至少 16 条用 16 路 AVX2，较小批次转入 SSE4.1 分派 |
| `Sse` | 至少 8 条用 8 路，4–7 条用 4 路，小于 4 条用标量 |
| `Scalar` | 标量双槽位 |

AVX-512 的最后一块小于 16 条时使用 SSE4.1 分派，SSE4.1 不可用时使用标量。向量内核接手一个块后会补槽直到该块完成。`Avx512Refill`、`Avx2Refill`、`SseRefill` 是对应入口的别名。[分派代码](src/acl_vector_x86.cpp)

### 向量遍历与归并

x86 批量查询用向量计算 DFA 和 QRANGE 的转移地址，在首字节及后续每个四字节输入组末尾检查 `MATCH`。组内提前未命中会停留在保留的未命中转移区。AVX-512 每次遍历一棵 Trie，写回整块的 MATCH 下标，最后批量归并优先级。单类别尾部用掩码读写结果。显式选择 X32 双组归并时，一轮处理两组 16 条完整结果，再按实际条数处理尾部。 [DPDK 双组归并](https://github.com/DPDK/dpdk/blob/v25.11/lib/acl/acl_run_avx512_common.h#L465-L500) · [DPDK 算法选择](https://github.com/DPDK/dpdk/blob/v25.11/lib/acl/rte_acl.c#L235-L310) · [DPDK 批次分派](https://github.com/DPDK/dpdk/blob/v25.11/lib/acl/acl_run_avx512.c#L112-L163)

32 路和 16 路 AVX-512 都交错推进两组向量。内核用掩码把 MATCH 索引写回原报文位置，补入待查报文指针。同组槽位齐步推进时广播同一个偏移。槽位进度不一致时，按各自游标加载 32 位偏移，再用带掩码的置换将它们填入 64 位槽位的低半部并清零高半部。X16 用 128 位向量每次归并四个类别。X32 查 4 或 8 类时同样每次归并四个类别，查 12 或 16 类时用 512 位向量。比较优先级得到的掩码同时选择结果和优先级。 [DPDK 偏移计算](https://github.com/DPDK/dpdk/blob/v25.11/lib/acl/acl_run_avx512_common.h#L134-L173) · [DPDK 向量补槽](https://github.com/DPDK/dpdk/blob/v25.11/lib/acl/acl_run_avx512_common.h#L183-L303) · [DPDK X16 归并](https://github.com/DPDK/dpdk/blob/v25.11/lib/acl/acl_run_avx512x8.h#L203-L235) · [DPDK X32 归并](https://github.com/DPDK/dpdk/blob/v25.11/lib/acl/acl_run_avx512x16.h#L290-L320)

默认 AVX-512 入口只为活跃槽读取转移表。显式选择 `Avx512Idle` 或 `Avx512X16Idle` 时，空闲槽从保留的自循环转移读取，四字节主循环可以执行全槽 gather。报文读取和结果写入仍按活跃槽位掩码执行。[DPDK 全槽转移](https://github.com/DPDK/dpdk/blob/v25.11/lib/acl/acl_run_avx512_common.h#L73-L93) · [DPDK 空闲转移](https://github.com/DPDK/dpdk/blob/v25.11/lib/acl/acl_run_avx512_common.h#L230-L255)

`Avx512X32QwordGather` 在四字节主循环中用两次掩码 gather 分别读取每组 16 个槽的上下半组。两次置换再从完整转移条目中拆出低 32 位状态和高 32 位辅助数据。首字段仍只读取一个报文字节。[DPDK FIB 64 位表项读取](https://github.com/DPDK/dpdk/blob/v25.11/lib/fib/dir24_8_avx512.c#L95-L130)

AVX2 和 SSE4.1 的每个槽位负责一次报文与 Trie 的查找。QRANGE 地址计算用 `psignb` 将边界比较结果转成 0 或 1，再用乘加指令求出转移偏移。在完成时，内核将当前 Trie 的匹配值归并到该报文的完成记录，再为槽位启动下一次查找。多类别归并按四个类别一组比较优先级。完成记录在该报文的全部 Trie 都处理完后可复用。 [DPDK 转移地址计算](https://github.com/DPDK/dpdk/blob/v25.11/lib/acl/acl_vect.h#L62-L75) · [DPDK 补槽和完成记录](https://github.com/DPDK/dpdk/blob/v25.11/lib/acl/acl_run.h#L127-L169)
