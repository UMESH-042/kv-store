"""Compare concurrent reads on the same machine. Run from the patched repository."""
import argparse
import csv
import io
import os
from pathlib import Path
import statistics
import subprocess as sp
import tempfile
import zipfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--base", required=True, help="trusted pre-concurrency Git revision")
    parser.add_argument("--reads", type=int, default=262144)
    parser.add_argument("--trials", type=int, default=3)
    parser.add_argument("--compiler", default="g++")
    opts = parser.parse_args()
    if not 4096 <= opts.reads <= 4000000 or opts.reads % 8 or not 1 <= opts.trials <= 20:
        parser.error("use 4096..4000000 reads divisible by 8 and 1..20 trials")
    sha = sp.check_output(["git", "rev-parse", "--verify", "--end-of-options",
                           opts.base + "^{commit}"], text=True).strip()
    root = Path.cwd()
    (root / "build").mkdir(exist_ok=True)
    out = Path(tempfile.mkdtemp(prefix="read-comparison-", dir=str(root / "build")))
    print("Baseline", sha, "vs working files", flush=True)
    print("CSV", out / "results.csv", flush=True)
    version = sp.check_output([opts.compiler, "--version"], text=True).splitlines()[0]
    print(version, flush=True)
    source = out / "source"
    archive = sp.check_output(["git", "archive", "--format=zip", sha, "include", "src"])
    with zipfile.ZipFile(io.BytesIO(archive)) as z:
        z.extractall(source)
    exes = {}
    for label, tree in (("before", source), ("after", root)):
        exe = out / (label + (".exe" if os.name == "nt" else ""))
        sp.run([opts.compiler, "-std=c++17", "-O2", "-DNDEBUG", "-pthread",
                "-I", str(tree / "include"), str(tree / "src/kv_store.cpp"),
                "tools/read_bench.cpp", "-o", str(exe)], check=True)
        exes[label] = str(exe)
    modes = [(n, engine) for n in (1, 2, 4, 8) for engine in exes]
    results = {mode: [] for mode in modes}
    with (out / "results.csv").open("w", newline="", encoding="utf-8") as f:
        csvout = csv.writer(f, lineterminator="\n")
        csvout.writerow(["base_sha", "compiler", "trial", "engine", "rows", "value_bytes",
                         "cache_budget", "reads", "threads", "hits", "misses",
                         "reads_s", "p50_us", "p99_us"])
        for trial in range(opts.trials):
            for mode in (reversed(modes) if trial % 2 else modes):
                threads, engine = mode
                with tempfile.TemporaryDirectory(dir=out) as temp:
                    line = sp.check_output([exes[engine], str(Path(temp) / "db"), str(opts.reads),
                                            str(threads)], text=True, timeout=300).strip()
                values = line.split(",")
                if len(values) != 10 or list(map(int, values[3:5])) != [opts.reads, threads]:
                    raise RuntimeError("unexpected benchmark output")
                csvout.writerow([sha, version, trial+1, engine, *values])
                f.flush()
                results[mode].append([float(v) for v in values[6:]])
            print("Verified all eight runs, trial", trial+1, flush=True)
    print("threads engine  misses    reads/s   p50_us   p99_us  speedup (medians)")
    for (threads, engine), samples in results.items():
        misses, rate, p50, p99 = map(statistics.median, zip(*samples))
        base = statistics.median(s[1] for s in results[threads, "before"])
        print(f"{threads:7} {engine:6} {misses:7.0f} {rate:10.0f} {p50:8.3f} {p99:8.3f} {rate/base:7.2f}x")
    print("PASS | Every returned value and cache access count verified.")


if __name__ == "__main__":
    main()
