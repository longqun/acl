#!/usr/bin/env python3
"""Run the IPv4 benchmark suite and refresh the baseline in AGENTS.md and CLAUDE.md."""
import argparse
import os
from pathlib import Path
import platform
import subprocess

ROOT = Path(__file__).resolve().parents[1]
DATA = ROOT / "benchmarks"
BEGIN = "<!-- classbench-baseline:begin -->"
END = "<!-- classbench-baseline:end -->"


def build_settings(directory):
    settings = {}
    for line in (directory / "CMakeCache.txt").read_text().splitlines():
        if line.startswith(("#", "//")) or "=" not in line or ":" not in line.split("=", 1)[0]:
            continue
        declaration, value = line.split("=", 1)
        settings[declaration.split(":", 1)[0]] = value
    return settings


def cpu_model():
    cpuinfo = Path("/proc/cpuinfo")
    if cpuinfo.is_file():
        for line in cpuinfo.read_text().splitlines():
            name, _, value = line.partition(":")
            if name.strip() == "model name":
                return value.strip()
    return platform.processor() or platform.machine()


def benchmark_cases():
    hypersplit = DATA / "hypersplit"
    names = ["acl1"] + [f"{family}_{size}" for family in ("acl1", "fw1", "ipc1")
                       for size in ("100", "1K", "5K", "10K")]
    cases = {name: (hypersplit / "rules" / name, hypersplit / "traces" / f"{name}_trace")
             for name in names}
    dpdk = DATA / "dpdk"
    dts = dpdk / "dts"
    for number in range(1, 6):
        name = f"acl{number}v4_10k"
        cases[f"dts_{name}"] = ("--dpdk-ipv4", "--burst=64",
                                dts / f"{name}_rule", dts / f"{name}_trace")
    cases["intel_src_4096"] = ("--dpdk-ipv4", "--burst=64",
                               dpdk / "intel_src_4096_rule", dpdk / "intel_src_4096_trace")
    return cases


def run_case(executable, case, arguments, repeats):
    result = subprocess.run([executable, *arguments, str(repeats)],
                            check=True, stdout=subprocess.PIPE, text=True)
    metrics = {}
    for line in result.stdout.splitlines():
        words = line.split()
        metric = words.pop(0) if " " in line and "=" not in words[0] else None
        values = dict(word.split("=", 1) for word in words)
        if metric:
            metrics[metric] = values
        else:
            metrics.update(values)
    single, batch, scalar, native = (metrics[engine] for engine in
                                      ("trie_single", "trie_batch", "acl_scalar", "acl_native"))
    mib = 1024 ** 2
    return (
        f"| {case} | {int(metrics['rules']):,} | {int(metrics['packets']):,} | "
        f"{single['Mqps']} | {batch['Mqps']} | {scalar['Mqps']} | {native['Mqps']} | "
        f"{single['build_ms']} | {native['build_ms']} | "
        f"{int(metrics['trie_index_bytes']) / mib:.2f} | {metrics['tries']} | `{metrics['trie_order']}` |"
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, default=ROOT / "build")
    parser.add_argument("--repeats", type=int, default=25)
    parser.add_argument("--cpu", type=int, help="CPU to pin to (default is the first allowed CPU)")
    args = parser.parse_args()
    if not 1 <= args.repeats <= 2**32 - 1:
        parser.error("--repeats must be between 1 and 4294967295")
    executable = (args.build_dir / "benchmark_classbench").resolve()
    if not executable.is_file():
        parser.error(f"build benchmark_classbench first ({executable})")

    settings = build_settings(args.build_dir)
    if settings.get("CMAKE_BUILD_TYPE") != "Release":
        parser.error("configure a Release build before collecting the baseline")
    compiler = subprocess.check_output([settings["CMAKE_CXX_COMPILER"], "--version"],
                                       text=True).splitlines()[0]
    affinity = "系统调度"
    if hasattr(os, "sched_getaffinity"):
        allowed = os.sched_getaffinity(0)
        cpu = min(allowed) if args.cpu is None else args.cpu
        if cpu not in allowed:
            parser.error("requested CPU is outside the process affinity")
        os.sched_setaffinity(0, {cpu})
        affinity = f"固定 CPU {cpu}"
    elif args.cpu is not None:
        parser.error("--cpu requires OS support for CPU affinity")

    paths = [ROOT / name for name in ("AGENTS.md", "CLAUDE.md")]
    templates = [path.read_text() for path in paths]
    if any(doc.count(BEGIN) != 1 or doc.count(END) != 1 or doc.index(BEGIN) > doc.index(END)
           for doc in templates):
        raise SystemExit("each agent guide must contain exactly one baseline region")
    rows = []
    for case, arguments in benchmark_cases().items():
        print(f"Measuring {case}", flush=True)
        rows.append(run_case(executable, case, arguments, args.repeats))
    table = "\n".join([
        "",
        f"{cpu_model()}（{platform.machine()}），{compiler}，Release，{affinity}，每组 trace 重复 {args.repeats} 轮。",
        "",
        "| 用例 | 规则 | 报文 | C++ 单条百万 QPS | C++ 批量百万 QPS | 原生标量百万 QPS | 原生自动百万 QPS | C++ 构建 ms | 原生构建 ms | C++ 运行时索引 MiB | C++ Trie 数 | 五元组顺序 |",
        "| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- |",
        *rows,
        "",
    ])
    for path, doc in zip(paths, templates):
        start = doc.index(BEGIN) + len(BEGIN)
        finish = doc.index(END)
        path.write_text(doc[:start] + table + doc[finish:])
        print(f"Updated {path.name}")


if __name__ == "__main__":
    main()
