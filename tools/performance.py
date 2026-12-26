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


def inventory(path):
    with path.open(encoding="utf-8-sig", newline="") as source:
        rows = list(csv.DictReader(source))
    if len(rows) not in (800, 4000):
        raise ValueError(f"Incomplete inventory in {path}")
    n = len(rows) // 4
    samples = {"Read": [], "Put or delete": []}
    for i, row in enumerate(rows):
        t, j = divmod(i, n)
        k = "DWWRRRRRRR"[j % 10]
        if (int(row["trial"]), int(row["operation"]), row["kind"]) != (t+1, j+1, k):
            raise ValueError(f"Unexpected event at row {i+2} of {path}")
        duration = float(row["op_us"])
        if not math.isfinite(duration) or duration < 0:
            raise ValueError(f"Invalid call time in {path}")
        samples["Read" if k == "R" else "Put or delete"].append(duration)
    return samples


def inventory_report(base, current):
    if len(base["Read"]) != len(current["Read"]):
        raise ValueError("Inventory sizes differ")
    print("\n### Inventory call latency in microseconds\n")
    print("| Build | Operation | Count | p50 | p99 | p99.9 | Max | ≥10 ms |")
    print("|---|---|---:|---:|---:|---:|---:|---:|")
    for name, groups in (("Base", base), ("Current", current)):
        for kind, values in groups.items():
            v = sorted(values)
            # Nearest rank, pooled across all four trials in this pass.
            quantiles = [v[(len(v)*q-1)//1000] for q in (500, 990, 999, 1000)]
            text = " | ".join(f"{x:.3f}" for x in quantiles)
            print(f"| {name} | {kind} | {len(v)} | {text} | {sum(x >= 10000 for x in v)} |")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("base", type=Path)
    parser.add_argument("current", type=Path)
    parser.add_argument("--inventory", nargs=2, type=Path, metavar=("BASE_EVENTS", "CURRENT_EVENTS"))
    opts = parser.parse_args()
    report(read(opts.base), read(opts.current))
    if opts.inventory:
        inventory_report(*(inventory(p) for p in opts.inventory))
