"""Validate the trial matrix and print paired medians from a run."""
import csv
import sys
from statistics import median

scale, apps = sys.argv[1:]
for filename, metric in [(scale, 'rows_s'), (apps, 'ops_s')]:
    groups = {}
    with open(filename, newline='') as stream:
        for r in csv.DictReader(stream):
            key = ((r['mode'], int(r['rows']), int(r['threads']), int(r['batch']))
                   if metric == 'rows_s' else (r['profile'],))
            identity = (r['engine'], int(r['trial']))
            group = groups.setdefault(key, {})
            if identity in group or float(r[metric]) <= 0:
                raise ValueError(r)
            group[identity] = r
    if len(groups) != (19 if metric == 'rows_s' else 4):
        raise ValueError('Incomplete matrix')
    for key, group in groups.items():
        def pair(field):
            return [median(float(group[e, t][field]) for t in range(1, 5))
                    for e in ('kv', 'leveldb')]
        a, b = pair(metric)
        wins = sum(float(group['kv', t][metric]) > float(group['leveldb', t][metric])
                   for t in range(1, 5))
        extra = ''
        if metric == 'rows_s':
            extra = ' '.join(f'{x / d:.2f}' for k, d in
                             [('open_us', 1000), ('peak_rss_kib', 1024), ('db_bytes', 1048576)]
                             for x in pair(k))
        print(*key, round(a), round(b), f'{a/b:.2f}x', wins, *pair('p99_us'), extra)
