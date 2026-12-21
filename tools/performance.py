"""Compare two KV-Store workload CSVs. Timing flags are advisory on shared runners."""
import argparse
import csv
import math
from collections import defaultdict
from statistics import median
from pathlib import Path


def read(path):
    groups = defaultdict(dict)
    with path.open(encoding="utf-8-sig", newline="") as source:
        for row in csv.DictReader(source):
            if row["engine"] != "kv":
                continue
            name = row["profile"]
            trial = int(row["trial"])
            if trial in groups[name]:
                raise ValueError(f"Duplicate trial {name}/{trial}")
            size = tuple(int(row[k]) for k in ("keys", "value_bytes", "ops"))
            times = tuple(float(row[k]) for k in ("ops_s", "p99_us"))
            if min(size) <= 0 or not all(math.isfinite(v) and v > 0 for v in times):
                raise ValueError(f"Invalid size or timing in {name}")
            groups[name][trial] = (size, *times)
    if set(groups) != {"sessions", "catalog", "documents", "inventory"}:
        raise ValueError(f"Missing or unexpected workloads in {path}")
    output = {}
    for name, trials in groups.items():
        if set(trials) != {1, 2, 3, 4} or len({r[0] for r in trials.values()}) != 1:
            raise ValueError(f"Inconsistent trials for {name}")
        output[name] = (trials[1][0], median(r[1] for r in trials.values()),
                        median(r[2] for r in trials.values()))
    return output


def report(old, new):
    print("## KV-Store performance comparison\n")
    print("| Workload | Base ops/s | Current ops/s | Change | Base p99 µs | Current p99 µs | Change | Review |")
    print("|---|---:|---:|---:|---:|---:|---:|---|")
    for name, (size, rate, tail) in old.items():
        new_size, new_rate, new_tail = new[name]
        if new_size != size:
            raise ValueError(f"Workload sizes differ for {name}")
        throughput = 100 * (new_rate / rate - 1)
        latency = 100 * (new_tail / tail - 1)
        flag = "Repeat" if throughput <= -15 or latency >= 20 else "—"
        print(f"| {name} | {rate:,.0f} | {new_rate:,.0f} | {throughput:+.1f}% | "
              f"{tail:.3f} | {new_tail:.3f} | {latency:+.1f}% | {flag} |")
    print("\nMedians across four trials per build. Repeat when throughput falls at least "
          "15% or p99 rises at least 20%. Shared runners can vary. These flags are advisory.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("base", type=Path)
    parser.add_argument("current", type=Path)
    opts = parser.parse_args()
    report(read(opts.base), read(opts.current))
