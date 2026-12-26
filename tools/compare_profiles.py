"""Compare the same single-threaded workload driver on two KV-Store revisions."""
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
    parser.add_argument('--base', required=True, help='trusted Git revision')
    parser.add_argument('--compiler', choices=['g++', 'cl'], default='g++')
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    sha = sp.check_output(['git', 'rev-parse', '--verify', '--end-of-options',
                           args.base + '^{commit}'], cwd=root, text=True).strip()
    (root / 'build').mkdir(exist_ok=True)
    out = Path(tempfile.mkdtemp(dir=root / 'build', prefix='profile-comparison-'))
    print('Baseline', sha, 'versus working files\nResults', out, flush=True)
    archive = sp.check_output(['git', 'archive', '--format=zip', sha, 'include', 'src'], cwd=root)
    with zipfile.ZipFile(io.BytesIO(archive)) as source:
        source.extractall(out / 'base')
    exe = {}
    for tag, tree in [('main', out / 'base'), ('revised', root)]:
        exe[tag] = out / (tag + ('.exe' if os.name == 'nt' else ''))
        sources = [tree / 'src/kv_store.cpp', root / 'tools/workloads.cpp']
        if args.compiler == 'cl':
            command = ['cl', '/EHsc', '/std:c++17', '/O2', '/DNDEBUG',
                       '/I' + str(tree / 'include'), *sources, '/Fe' + str(exe[tag])]
        else:
            command = ['g++', '-std=c++17', '-O2', '-DNDEBUG', '-pthread',
                       '-I', tree / 'include', *sources, '-o', exe[tag]]
        sp.run(command, check=True, cwd=out)

    profiles = ['sessions', 'catalog', 'documents', 'inventory']
    rates = {name: {tag: [] for tag in exe} for name in profiles}
    for i, tag in enumerate(('main', 'revised', 'revised', 'main'), 1):
        where = out / f'{i}-{tag}'
        where.mkdir()
        print('Pass', i, tag, flush=True)
        with tempfile.TemporaryDirectory(dir=where) as work:
            db = Path(work) / 'store'
            with (where / 'workloads.csv').open('wb') as f:
                sp.run([exe[tag], db], stdout=f, check=True, cwd=where)
            (db / 'inventory-latency.csv').replace(where / 'events.csv')
        with (where / 'workloads.csv').open(newline='', encoding='ascii') as f:
            rows = list(csv.DictReader(f))
        if len(rows) != 16 or {(r['profile'], int(r['trial'])) for r in rows} != {
                (p, t) for p in profiles for t in range(1, 5)}:
            raise RuntimeError('Incomplete workload trials')
        for row in rows:
            rates[row['profile']][tag].append(float(row['ops_s']))
    print('Pooled ops/s, equal work per trial')
    for p in profiles:
        a, b = (statistics.harmonic_mean(rates[p][tag]) for tag in ('main', 'revised'))
        print(f'{p:12} {a:11.1f} -> {b:11.1f}  {b/a - 1:+.1%}')
    print('Review inventory event tails and individual passes before drawing conclusions.')


if __name__ == '__main__':
    main()
