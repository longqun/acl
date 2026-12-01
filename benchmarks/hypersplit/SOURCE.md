# HyperSplit ClassBench 数据来源

- `rules/acl1` 取自清华大学网络安全实验室发布的 HyperSplit 原始压缩包，文件保持上游字节不变。原始压缩包的 SHA-256 为 `7e1c6cc1d99d0187b05ce7aa61a14979f94401ae9022a519c8ebdfefaf44e3c0`。[实验室发布页](https://tsinghua-nslab.org/docs/share/index/) · [原始压缩包](https://tsinghua-nslab.org/assets/files/hs.tar-66308ee237535484026dcc757f7cef0c.gz)
- `traces/acl1_trace` 和其余 12 组规则与 trace 取自 HyperSplit 镜像中标明由 ClassBench 生成的数据。镜像固定在提交 `e10fc55371cc50f9e4181f7f3b29749e44e806e7`。[镜像数据目录](https://github.com/ehzuf/HyperSplit/tree/e10fc55371cc50f9e4181f7f3b29749e44e806e7/test)
- 文件以原始文本形式保存。上游归档和镜像未提供单独的数据许可证。出处和文件版本由这里的链接和 `SHA256SUMS` 记录。

仓库内置 13 组规则与 trace，共 26 个数据文件和 455,840 条 trace 记录。ClassBench trace 的规则编号从 1 开始，0 表示无匹配。基准先按文件顺序线性匹配规则，再逐包核对分类器输出。 [基准指南](../../BENCHMARK_GUIDE.md) · [数据解析](../../examples/classbench.cpp#L141)

从仓库根目录运行以下命令，校验内置文件的原始字节。

```sh
(cd benchmarks/hypersplit && sha256sum -c SHA256SUMS)
```

需要从上游复取时，可将 `python3 scripts/fetch_classbench.py --output <目录>` 指向单独目录。脚本先验证原始归档的 SHA-256，再按固定镜像提交下载对应文件。省略数据集参数时会下载全部用例。 [下载脚本](../../scripts/fetch_classbench.py) · [文件校验清单](SHA256SUMS)
