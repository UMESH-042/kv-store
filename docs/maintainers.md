# Optional GitHub workflows

A normal push runs tests. Dashboard changes on main also publish automatically. The workflows below support manual dispatch. The repository owner controls visibility and publication. The commands assume a GitHub CLI login with access to this repository. Use PowerShell from the root after pushing the workflow files to the default branch.

## Publish the dashboard when ready

1. Review `docs/benchmark.html` locally. The file embeds the Linux CSVs and historical Windows trials. Keep these copies in sync with the source CSVs. A Pages site can be public even when its repository is private. Confirm that the repository is eligible and that you intend to publish the dashboard.
2. On GitHub, open **Settings → Pages → Build and deployment → Source** and select **GitHub Actions**.
3. Open **Actions → Publish benchmark dashboard → Run workflow** and choose `main`, or run the command below.

```powershell
gh workflow run pages.yml --ref main
gh run list --workflow pages.yml --limit 1
```

Open the workflow run. Follow the deployment URL shown by the publish job. Check the controls and CSV download, then add the verified URL to the README. Running this job replaces the repository's Pages site. The job copies only `docs/benchmark.html` to `index.html`. Merging changes to `docs/benchmark.html` into main publishes automatically. Use manual dispatch for a repeat deployment.

[GitHub Pages configuration](https://docs.github.com/en/pages/getting-started-with-github-pages/configuring-a-publishing-source-for-your-github-pages-site) · [Workflow](../.github/workflows/pages.yml)

## Prepare downloadable binaries

Pick an unused `vMAJOR.MINOR.PATCH` version. The example uses `v1.2.0`. Start on a clean, tested main branch. Confirm that the local commit matches the remote and inspect the tags first.

```powershell
git fetch origin --tags
git status --short --branch
git log -1 --oneline
git tag --list
```

When you are ready to create a new remote tag, run this block. It leaves existing tags intact. The build uses the tag so that source and binaries come from the same revision.

```powershell
$tag = "v1.2.0"
if ((git rev-parse HEAD) -ne (git rev-parse origin/main)) { throw 'Check the current commit' }
if (git tag --list $tag) { throw 'Pick a new tag' }
git tag -a $tag -m "KV-Store $tag"
if ($LASTEXITCODE -ne 0) { throw 'Tag creation failed' }
git push origin $tag
if ($LASTEXITCODE -ne 0) { throw 'Tag push failed' }
gh workflow run release.yml --ref $tag
gh run list --workflow release.yml --limit 1
```

The [release job](../.github/workflows/release.yml) runs CTest on Windows x64 and Ubuntu 24.04 x64. It packages the CLI, server, Node example, Postman collections, startup instructions, Windows launcher, dashboard, guides and licence notices. Each platform tests the extracted HTTP server and runs the example and collection requests. The Windows job also starts a server with PowerShell. The collection smoke test substitutes the generated ID and token without launching Postman. It runs the extracted CLI through write, flush, compaction and read commands, checks SHA-256 files, then creates an **unpublished draft**. The Linux binary needs compatible system libraries. It is not a universal static build.

Open **Releases**, review the draft, download the appropriate archive and compare its SHA-256 with the accompanying file. For example, from the Windows download folder use `Get-FileHash .\kv-store-windows-x64.zip`. Extract into a new folder and follow `START-HERE.txt`. Edit the release notes and publish only after review. The existing `v1.0.0` tag predates these workflows.

### Verify a download

Use the appropriate command in the folder containing both files. Compare against the release digest as well. Stop if verification fails.

~~~powershell
$archive = 'kv-store-windows-x64.zip'
$expected = ((Get-Content "$archive.sha256" -Raw).Trim() -split '\s+')[0]
if ((Get-FileHash $archive -Algorithm SHA256).Hash -ne $expected) { throw 'Checksum mismatch' }
~~~

~~~bash
sha256sum --check kv-store-linux-x64.tar.gz.sha256
~~~

### Test packaging without publishing

From the source root with Python 3.9+, Node 20+ and CMake, run the following on Linux.
On Windows use the Visual Studio x64 generator with `-A x64 -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded`
at configure time. Package with `python tools/package_cli.py build/kit/Release/kv.exe windows-x64`.

~~~bash
cmake -S . -B build/kit -DKVSTORE_HTTP=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build/kit --config Release --parallel 1
ctest --test-dir build/kit -C Release --output-on-failure
python3 tools/package_cli.py build/kit/kv linux-x64
~~~

For an early review, download the preview artifact from an Engine tests run. The artifact wrapper contains the actual kit and checksum. The workflow requests seven days of retention.

The CLI and server must be siblings. The archive and digest go to `build/packages`.
The Windows launcher test needs port 4080 free. Use CI if your local demo is running.

## Track regressions

The [performance job](../.github/workflows/performance.yml) builds the same current driver against two versions of the engine on one Linux runner. Supply a trusted commit or tag in this repository that has the same public API. The default `e818928` is the documentation revision before these workflows. Change the baseline as the project evolves.

```powershell
gh workflow run performance.yml --ref main -f base=e818928
gh run list --workflow performance.yml --limit 1
```

Read the job summary and download the artifact for the CSVs and environment details. It compares four trial medians for each workload. A throughput drop of at least 15% or a p99 increase of at least 20% triggers a **Repeat** note. These are review thresholds, not statistical tests. Correctness failures fail the job. Timing differences alone do not. Runs are sequential with the baseline first. Repeat suspicious results on a quiet machine and alternate build order before attributing a change to code.

To compare two locally recorded files, use `python tools/performance.py before.csv after.csv`. Use the same driver, build flags and environment for both. The script checks workload dimensions and trial counts. It cannot infer hardware, compiler flags or workload semantics from a CSV.
