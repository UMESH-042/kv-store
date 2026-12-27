"""Run the Linux comparison serially. Retain databases for inspection."""
import csv
import subprocess
import sys
from pathlib import Path

exe, root = Path(sys.argv[1]).resolve(), Path(sys.argv[2])
root.mkdir()
engines = ['kv', 'leveldb']


def run(engine, path, rows, trial, workers, batch, mode):
    args = [exe, engine, path, rows, trial, workers, batch, mode]
    return subprocess.check_output(list(map(str, args)), text=True).strip()


with (root / 'scale.csv').open('x', newline='') as out:
    csvout = csv.writer(out, lineterminator='\n')
    csvout.writerow('engine,mode,rows,trial,threads,batch,open_us,wall_us,rows_s,p50_us,p95_us,p99_us,peak_rss_kib,db_bytes'.split(','))
    for n in [100000, 1000000]:
        for e in engines:
            path = root / f'{e}-{n}'
            for mode in ['seed', 'verify']:
                run(e, path, n, 1, 1, 1, mode)
        for t in range(1, 5):
            for mode, w in [('random', i) for i in [1, 2, 4, 8]] + [('hot', 1), ('miss', 1)]:
                for e in engines if t % 2 else engines[::-1]:
                    data = run(e, root / f'{e}-{n}', n, t, w, 1, mode)
                    csvout.writerow([e, mode, n, t, w, 1, *data.split(',')])
                    out.flush()
            print(n, t, flush=True)
    for t in range(1, 5):
        for w, b in [(i, 1) for i in [1, 2, 4, 8]] + [(1, i) for i in [16, 32, 128]]:
            n = 512 if b == 1 else 8192
            for e in engines if t % 2 else engines[::-1]:
                path = root / f'write-{e}-{t}-{w}-{b}'
                data = run(e, path, n, t, w, b, 'write')
                run(e, path, n, t, 1, 1, 'verify')
                csvout.writerow([e, 'write', n, t, w, b, *data.split(',')])
                out.flush()
        print('writes', t, flush=True)
