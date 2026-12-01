#!/usr/bin/env python3
"""Fetch the pinned HyperSplit ClassBench rules and traces used by the benchmark."""
import argparse
import hashlib
import io
from pathlib import Path
import tarfile
from concurrent.futures import ThreadPoolExecutor
from urllib.request import urlopen

MIRROR = ("https://raw.githubusercontent.com/ehzuf/HyperSplit/"
          "e10fc55371cc50f9e4181f7f3b29749e44e806e7/test")
OFFICIAL = "https://tsinghua-nslab.org/assets/files/hs.tar-66308ee237535484026dcc757f7cef0c.gz"
ARCHIVE_SHA = "7e1c6cc1d99d0187b05ce7aa61a14979f94401ae9022a519c8ebdfefaf44e3c0"
CASES = [f"{family}_{size}" for family in ("acl1", "fw1", "ipc1")
         for size in ("100", "1K", "5K", "10K")]


def download(url):
    with urlopen(url, timeout=30) as response:
        return response.read()


def store(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = path.with_suffix(".tmp")
    temporary.write_bytes(data)
    temporary.replace(path)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cases", nargs="*", metavar="CASE", help=", ".join(CASES))
    parser.add_argument("--output", type=Path,
                        default=Path(__file__).resolve().parents[1] / "benchmarks" / "hypersplit")
    args = parser.parse_args()
    if any(case not in CASES for case in args.cases):
        parser.error("unknown case (see --help)")
    cases = list(dict.fromkeys(args.cases or CASES))

    archive = download(OFFICIAL)
    if hashlib.sha256(archive).hexdigest() != ARCHIVE_SHA:
        raise ValueError("unexpected SHA-256 for the official HyperSplit archive")
    with tarfile.open(fileobj=io.BytesIO(archive), mode="r:gz") as tar:
        with tar.extractfile("acl1") as rules:
            store(args.output / "rules" / "acl1", rules.read())

    files = ["traces/acl1_trace"]
    for case in cases:
        files.extend((f"rules/{case}", f"traces/{case}_trace"))

    def fetch(name):
        store(args.output / name, download(f"{MIRROR}/{name}"))

    with ThreadPoolExecutor(max_workers=4) as workers:
        list(workers.map(fetch, files))
    print(f"Downloaded HyperSplit ClassBench data to {args.output}")


if __name__ == "__main__":
    main()
