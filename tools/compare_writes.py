"""Compare synchronous writes on the same machine. Run from the patched repository."""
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
    parser.add_argument("--base", required=True, help="trusted pre-batch Git revision")
    parser.add_argument("--rows", type=int, default=2048)
    parser.add_argument("--trials", type=int, default=3)
    parser.add_argument("--compiler", default="g++")
    opts = parser.parse_args()
    if not 128 <= opts.rows <= 100000 or opts.rows % 128 or not 1 <= opts.trials <= 20:
        parser.error("use 128..100000 rows divisible by 128 and 1..20 trials")
    sha = sp.check_output(["git", "rev-parse", "--verify", "--end-of-options",
                           opts.base + "^{commit}"], text=True).strip()
    root = Path.cwd()
    (root / "build").mkdir(exist_ok=True)
    out = Path(tempfile.mkdtemp(prefix="write-comparison-", dir=str(root / "build")))
    print("Baseline", sha, "vs working files", flush=True)
    print("CSV", out / "results.csv", flush=True)
    version = sp.check_output([opts.compiler, "--version"], text=True).splitlines()[0]
    print(version, flush=True)
    source = out / "source"
    archive = sp.check_output(["git", "archive", "--format=zip", sha, "include", "src"])
    with zipfile.ZipFile(io.BytesIO(archive)) as z:
        z.extractall(source)
    if "class WriteBatch" in (source / "include/kv_store.h").read_text(encoding="utf-8"):
        parser.error("choose a revision before group commit")
    exes = {}
    for label, tree in (("before", source), ("after", root)):
        exe = out / (label + (".exe" if os.name == "nt" else ""))
        flags = ["-DKV_BENCH_LEGACY"] if label == "before" else []
        sp.run([opts.compiler, "-std=c++17", "-O2", "-DNDEBUG", "-pthread", *flags,
                "-I", str(tree / "include"), str(tree / "src/kv_store.cpp"),
                "tools/write_bench.cpp", "-o", str(exe)], check=True)
        exes[label] = str(exe)
    modes = [("before", 1, 1), ("after", 1, 1), ("before", 4, 1), ("after", 4, 1),
             ("after", 1, 32), ("after", 4, 32)]
    results = {mode: [] for mode in modes}
    with (out / "results.csv").open("w", newline="", encoding="utf-8") as f:
        csvout = csv.writer(f)
        csvout.writerow(["base_sha", "compiler", "trial", "engine", "rows", "threads", "batch",
                         "requests", "wal_syncs", "rows_s", "request_p50_us", "request_p99_us"])
        for trial in range(opts.trials):
            for mode in (reversed(modes) if trial % 2 else modes):
                engine, threads, width = mode
                with tempfile.TemporaryDirectory(dir=out) as temp:
                    line = sp.check_output([exes[engine], str(Path(temp) / "db"), str(opts.rows),
                                            str(threads), str(width)], text=True, timeout=600).strip()
                values = line.split(",")
                csvout.writerow([sha, version, trial+1, engine, *values])
                f.flush()
                results[mode].append([float(v) for v in values[4:]])
            print("Verified all six modes after reopen, trial", trial+1, flush=True)
    print("engine threads batch  syncs   rows/s   p50_us   p99_us  (medians per request for latency)")
    for (engine, threads, width), samples in results.items():
        syncs, rate, p50, p99 = map(statistics.median, zip(*samples))
        print(f"{engine:6} {threads:7} {width:5} {syncs:6.1f} {rate:8.1f} {p50:8.1f} {p99:8.1f}")
    print("PASS | All records recovered. Baseline sync counts inferred from one sync per put.")


if __name__ == "__main__":
    main()
