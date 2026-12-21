# Contributing to KV-Store

Start with the [user guide](docs/user-guide.md) and [system design](docs/system-design.md). Open an issue before changing the persistent format, compatibility guarantees or recovery order. Include the expected behavior and a small reproduction with synthetic data.

1. Create a branch for one change. Keep generated databases, build products, credentials and personal data out of Git.
2. Add a regression test in `tests/test.cpp`. For storage changes, check the live result, the result after reopening and the result after compaction. Cover deletion markers and an older value in another table when relevant.
3. Run `.\build.cmd` in Windows PowerShell or `make all test` on Linux. Check [CMake and CTest](docs/building.md) if you alter the public API, tests or build files.
4. Run `git diff --check` and inspect `git status --short`. Stage only the intended paths and check `git diff --cached --check`.
5. In the pull request, describe the problem, behavior change, tests, compatibility impact and any remaining risks.

For performance changes, keep before and after results from the same machine. Include the commands, compiler, flags, cache settings, sync policy, dataset and both throughput and tail latency. Keep regressions visible. See the [workload experiments](docs/workloads.md).

For a dashboard edit, keep the embedded Windows CSV in sync with `docs/windows-indexed-reads.csv`. Verify the chart labels, units and download. The Pages job publishes only the standalone HTML file.

The project uses the [MIT licence](LICENSE). Retain attribution for third-party code and document additional dependencies.
