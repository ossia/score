#!/usr/bin/env python3
"""Profile one clean coverage Ninja invocation. No external Python packages."""
from collections import Counter, defaultdict
from functools import lru_cache
from pathlib import Path
import argparse
import csv
import json
import os
import re
import shutil
import subprocess
import sys
import time
import traceback


def save(path, rows):
    with path.open('w', newline='') as f:
        if rows:
            writer = csv.DictWriter(f, rows[0].keys())
            writer.writeheader()
            writer.writerows(rows)


def edges():
    # Ninja emits both file -> rule -> file and labelled file -> file arcs.
    # Use its resolved graph, including phony and order-only prerequisites.
    labels, rules, producers, deps = {}, {}, {}, defaultdict(list)
    graph = subprocess.check_output(['ninja', '-f', 'cwk.ninja', '-t', 'graph'], text=True)
    for line in graph.splitlines():
        ids = line.split('"')
        if len(ids) < 5:
            continue
        a, b = ids[1], ids[3]
        if ids[2] == ' -> ':
            if len(ids) >= 7:
                # Ninja elides the node for one-input/one-output edges.
                rules[b], producers[b] = ids[5].strip(), b
            elif a in rules:
                producers[b] = a
            deps[b].append(a)
        elif 'shape=ellipse' in line:
            rules[a] = b
        else:
            labels[a] = b
    by_file = {labels[k]: value for k, value in producers.items() if k in labels}
    timings, outputs = {}, defaultdict(list)
    logs = [line.split('\t')[:5] for line in Path('.ninja_log').read_text().splitlines()[1:]]
    # 'graph' omits siblings not reachable from the default target. They
    # still have the same start/end/command hash in .ninja_log.
    aliases = {(a,b,h): by_file[name] for a,b,_,name,h in logs if name in by_file}
    for start, end, _, output, command in logs:
        signature = start, end, command
        key = by_file.get(output, aliases.get(signature, signature))
        timings[key] = (int(start), int(end))
        outputs[key].append(output)

    # Longest path weighted by measured edge duration, NOT elapsed time
    # including scheduler contention. Every multi-output edge has one cost.
    sys.setrecursionlimit(10000)
    parent = {}

    @lru_cache(None)
    def distance(node):
        prev = parent[node] = max(deps[node], key=distance, default=None)
        start, end = timings.get(node, (0, 0))
        return end - start + (distance(prev) if prev else 0)

    node = max(timings, key=distance)
    critical = []
    while node:
        if node in timings:
            critical.append(node)
        node = parent[node]
    rank = {key: i for i, key in enumerate(reversed(critical), 1)}
    result, lookup = [], {}
    for key, (begin, end) in timings.items():
        rule = rules.get(key, 'other')
        names = outputs[key]
        if names[0].endswith('.pch'):
            kind = 'pch'
        elif rule == 'CWK_GCOV' or '_COMPILER__' in rule:
            kind = 'compile'
        elif 'STATIC_LIBRARY_LINKER' in rule:
            kind = 'archive'
        elif '_LINKER__' in rule:
            kind = 'link'
        else:
            kind = 'other'
        row = dict(output=names[0], outputs=len(names), kind=kind, rule=rule,
                   start_ms=begin, end_ms=end, wall_ms=end-begin, chain=rank.get(key, 0))
        result.append(row)
        for name in names:
            lookup[name] = row
    return result, lookup


def reason(text):
    if 'asm' in text:
        return 'module asm' if 'module-scope' in text else 'inline asm'
    if 'atomic load' in text:
        return 'atomic load'
    if m := re.search(r'\bllvm\.[\w.]+', text):
        return m[0]
    if 'instruction' in text:
        match = re.search(r'(?:= |instruction\s+)([a-z]+)\b', text)
        return match[1] if match else 'other instruction'
    return text.partition(':')[0][:65]


def objects(lookup):
    records, headers = [], defaultdict(Counter)
    layer_ms = 0
    columns = 'user kernel wall frontend template ir tpde_attempt llvm_backend tpde_write'.split()
    for metrics in sorted(Path('.').rglob('*.cwk/worker-times')):
        root = metrics.parent
        manifest = root / 'inputs.json'
        if not manifest.is_file():  # interrupted build
            continue
        meta = json.loads(manifest.read_text())
        batch = meta['objects'][0]
        edge = lookup.get(batch)
        if not edge:
            continue
        backend = (root / 'backends').read_text().splitlines()
        times = metrics.read_text().splitlines()
        for obj, src, info, fields in zip(meta['objects'], meta['sources'], backend, times, strict=True):
            engine, layer = info.split()
            *values, diagnostic = fields.split('\t')
            ms = {k+'_ms': round(float(v)*1000, 3) for k, v in zip(columns, values, strict=True)}
            target = Path(obj.split('.dir/')[0]).name
            records.append(dict(source=src, object=obj, target=target, batch_id=batch,
                                batch_size=len(times), backend=engine, fallback_reason=reason(diagnostic),
                                diagnostic=diagnostic, header_layer=int(layer), pch=meta['pch'],
                                unity='/Unity/' in obj, shared_symbols=meta['shared'],
                                cpu_ms=round(ms['user_ms']+ms['kernel_ms'], 3), **ms,
                                batch_wall_ms=edge['wall_ms'], chain=edge['chain']))
        layers = root / 'layer-times'
        if layers.exists():
            layer_ms += sum(float(x.split('\t')[1])*1000 for x in layers.read_text().splitlines())
        sources = set(meta['sources'])
        for timing in [root/'header-times', *(root/f'{i}.headers' for i in range(len(times)))]:
            if not timing.exists():
                continue
            part = 'layer_ms' if timing.name == 'header-times' else 'worker_ms'
            for line in timing.read_text().splitlines():
                _, seconds, name = line.split('\t', 2)
                if not name.startswith('/') or name in sources or name.endswith(('cwk-main.cc', 'cwk-main.c')):
                    continue
                headers[name][part] += float(seconds)*1000
                headers[name]['visits'] += 1
    for path in Path('.').rglob('*.driver-times'):
        data = json.loads(path.read_text())
        obj = data['object']
        edge = lookup.get(obj)
        if not edge:
            continue
        ms = {k+'_ms': round(data[k]*1000, 3) if k in data else None for k in columns}
        records.append(dict(source=data['source'], object=obj, target=Path(obj.split('.dir/')[0]).name,
                            batch_id=obj, batch_size=1, backend='driver', fallback_reason='',
                            diagnostic='', header_layer=0, pch=data['pch'], unity='/Unity/' in obj,
                            shared_symbols=False, cpu_ms=round(ms['user_ms']+ms['kernel_ms'], 3),
                            **ms, batch_wall_ms=edge['wall_ms'], chain=edge['chain']))
    costs = [dict(header=name, layer_ms=round(t['layer_ms'], 3), worker_ms=round(t['worker_ms'], 3),
                  total_ms=round(t['layer_ms']+t['worker_ms'], 3), visits=t['visits'])
             for name, t in headers.items()]
    return (sorted(records, key=lambda r: -r['cpu_ms']), sorted(costs, key=lambda r: -r['total_ms']), layer_ms)


def grouped(rows, key):
    totals = defaultdict(Counter)
    for r in rows:
        t = totals[r[key]]
        t.update(objects=1, cpu_ms=r['cpu_ms'], llvm_ms=r['llvm_backend_ms'] or 0,
                 tpde_ms=r['tpde_attempt_ms'] or 0, on_chain=int(bool(r['chain'])))
    return [dict(name=n, **{k: round(v, 3) for k, v in t.items()})
            for n, t in sorted(totals.items(), key=lambda item: -item[1]['cpu_ms'])]


def timeline(edges):
    changes = defaultdict(Counter)
    for e in edges:
        changes[e['start_ms']][e['kind']] += 1
        changes[e['end_ms']][e['kind']] -= 1
    last, active, intervals = 0, Counter(), []
    for t, delta in sorted(changes.items()):
        if t > last:
            intervals.append(dict(start_ms=last, end_ms=t, jobs=active.total(),
                                  **{k: active[k] for k in ('compile','pch','link','archive','other')}))
        active.update(delta)
        last = t
    return intervals


def capacity():
    # Optional container-wide CPU utilization. Do not mistake idle Ninja
    # slots for CPU idle time: generators and linkers may use many threads.
    try:
        cg = Path('/sys/fs/cgroup')
        quota, period = (cg/'cpu.max').read_text().split()
        n = len(os.sched_getaffinity(0))
        if quota != 'max':
            n = min(n, int(quota)/int(period))
        stats = dict(x.split() for x in (cg/'cpu.stat').read_text().splitlines())
        return time.monotonic(), int(stats['usage_usec'])/1e6, n
    except (OSError, ValueError, KeyError):
        return None


def report(out, start, end, jobs):
    out.mkdir(parents=True, exist_ok=True)
    shutil.copyfile('.ninja_log', out/'ninja.log')
    build, lookup = edges()
    rows, headers, layers = objects(lookup)
    groups = grouped(rows, 'target')
    rejected = grouped([r for r in rows if r['backend']=='llvm'], 'fallback_reason')
    chain = sorted((e for e in build if e['chain']), key=lambda e: e['chain'])
    intervals = timeline(build)
    for name, data in [('compile-profile',rows), ('headers',headers), ('targets',groups),
                       ('fallbacks',rejected), ('edges',build), ('critical-path',chain), ('concurrency',intervals)]:
        save(out/(name+'.csv'), data)
    elapsed = max(e['end_ms'] for e in build)
    cost = Counter()
    for e in build:
        cost[e['kind']] += e['wall_ms']
    workers = [r for r in rows if r['backend'] != 'driver']
    n = len(workers)
    tpde = [r for r in rows if r['backend']=='tpde']
    cpu = sum(r['cpu_ms'] for r in workers)
    weighted = sum(r['cpu_ms'] for r in tpde)/max(1,cpu)
    batched = [r for r in rows if r['batch_size']>1]
    used = sum(r['header_layer']>0 for r in batched)
    total = sum(e['wall_ms'] for e in chain)
    summary = ['## Coverage compilation profile', '',
               f'Ninja: {elapsed/1000:.1f}s, {len(build)} edges, {cost.total()/max(1,elapsed):.2f}/{jobs} mean active jobs. '
               f'Longest measured dependency chain: {total/1000:.1f}s (excludes queueing).', '',
               f'Driver edges: {len(rows)-n}. Clangwerk: {n} timed objects ({cpu/1000:.1f} worker CPU s); TPDE {len(tpde)}/{n} '
               f'({weighted:.1%} by worker CPU). Non-base layer: {used}/{len(batched)} batched objects.', '',
               f'Cumulative edge wall: PCH {cost["pch"]/1000:.1f}s, links {cost["link"]/1000:.1f}s, '
               f'archives {cost["archive"]/1000:.1f}s. Shared layer preparation {layers/1000:.1f}s.', '']
    # These are visits timed by Clangwerk, not driver/PCH generation or a
    # count of every textual include (the standard library uses <format> too).
    fmt = [h for h in headers if h['header'].endswith('/format')]
    summary += [f"`<format>`: {sum(h['visits'] for h in fmt)} timed visits, "
                f"{sum(h['total_ms'] for h in fmt)/1000:.2f}s exclusive worker/layer wall "
                "(excludes PCH generation and other driver calls).", '']
    if start and end and end[0] > start[0]:
        budget = (end[0]-start[0])*start[2]
        summary += [f'Container used {end[1]-start[1]:.1f}/{budget:.1f} available CPU s (cgroup v2).', '']

    def table(title, fields, data):
        if not data:
            return
        def cell(value):
            if value is None:
                return '—'
            if isinstance(value, float):
                return f'{value:.1f}'
            return str(value).replace('|','/').replace('`',"'").replace('<','&lt;')[-110:]
        summary.extend(['<details><summary>'+title+'</summary>', '', ' | '.join(fields),
                        ' | '.join('---' for _ in fields)])
        summary.extend(' | '.join('`'+cell(r[k])+'`' for k in fields) for r in data)
        summary.extend(['', '</details>', ''])
    table('Most expensive objects (CPU ms)', ['object','backend','cpu_ms','llvm_backend_ms','chain'], rows[:50])
    table('Precompiled headers', ['object','cpu_ms','wall_ms'],
          [r for r in rows if r['object'].endswith('.pch')])
    table('Headers (exclusive wall ms)', ['header','visits','worker_ms','layer_ms','total_ms'], headers[:30])
    table('Targets (CPU ms)', ['name','objects','cpu_ms','llvm_ms'], groups[:30])
    table('First TPDE rejection (ranked by LLVM backend CPU ms)', ['name','objects','llvm_ms','cpu_ms','on_chain'],
          sorted(rejected, key=lambda r: -r['llvm_ms'])[:30])
    table('Longest dependency chain', ['output','kind','wall_ms'], chain[:60])
    summary += ['Worker times cover final Clangwerk attempts only. Template and IR callbacks overlap the frontend; '
                'LLVM includes object writing. Header/layer wall times and parallel edges are not additive with elapsed time. '
                'Chain marks the whole batch, not each object individually. Fallback CPU is not predicted savings.']
    text = '\n'.join(summary)+'\n'
    (out/'summary.md').write_text(text)
    if 'GITHUB_STEP_SUMMARY' in os.environ:
        with open(os.environ['GITHUB_STEP_SUMMARY'],'a') as f:
            f.write(text)
    print('\n'.join(summary[:8]))


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--jobs', type=int, default=8)
    parser.add_argument('--report-only', action='store_true')
    parser.add_argument('out', type=Path)
    args = parser.parse_args()
    start = capacity()
    status = 0
    if not args.report_only:
        status = subprocess.call(['ninja','-f','cwk.ninja',f'-j{args.jobs}'],
                                 env={**os.environ, 'CWK_GCOV_PROFILE':'1'})
    try:
        report(args.out, start, capacity() if not args.report_only else None, args.jobs)
    except Exception:
        if args.report_only:
            raise
        traceback.print_exc()
        print('::warning::Could not summarize the coverage build profile')
    sys.exit(status)
