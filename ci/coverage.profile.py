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
import runpy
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


def sample(group, start, rss):
    # Counters and PSI are cumulative; sample current usage separately from
    # memory.peak, which also includes the container setup before Ninja.
    def read(name):
        try:
            return (group/name).read_text().strip()
        except OSError:
            return ''

    cpu = dict(line.split() for line in read('cpu.stat').splitlines())
    events = dict(line.split() for line in read('memory.events').splitlines())
    pressure = dict(re.findall(r'^(some|full) .*total=(\d+)', read('memory.pressure'), re.M))
    count = 0
    for pid in read('cgroup.procs').split():
        proc = Path('/proc')/pid
        try:
            if proc.joinpath('comm').read_text().strip().split('-')[0] not in ('cwk', 'clang', 'clang++'):
                continue
            args = (proc/'cmdline').read_bytes().decode(errors='replace').split('\0')
            flag = '-objdir' if '-objdir' in args else '-o'
            output = args[args.index(flag)+1]
            kb = int((proc/'status').read_text().split('VmRSS:')[1].split()[0])
        except (OSError, ValueError, IndexError):  # exited during sampling
            continue
        count += 1
        # Forked Clangwerk workers share pages: never sum their RSS.
        rss[output] = max(rss[output], kb)
    return dict(elapsed_s=round(time.monotonic()-start, 3), compilers=count,
                current_bytes=read('memory.current'), peak_bytes=read('memory.peak'),
                cpu_usec=cpu.get('usage_usec'), throttled_usec=cpu.get('throttled_usec'),
                nr_throttled=cpu.get('nr_throttled'), oom=events.get('oom'),
                oom_kill=events.get('oom_kill'), some_usec=pressure.get('some'),
                full_usec=pressure.get('full'))


def monitor(proc, out):
    helpers = runpy.run_path(str(Path(__file__).with_name('test-resources.py')))
    groups = helpers['cgroups']('/sys/fs/cgroup', '/proc/self/cgroup')
    group = next(Path(g) for g in groups if (Path(g)/'cpu.stat').is_file())
    cpus, _ = helpers['resources'](sorted(os.sched_getaffinity(0)))
    out.mkdir(parents=True, exist_ok=True)
    start, rss, samples = time.monotonic(), Counter(), []
    with (out/'resources.csv').open('w', newline='') as f:
        while True:
            done = proc.poll() is not None
            row = sample(group, start, rss)
            if not samples:
                writer = csv.DictWriter(f, row.keys())
                writer.writeheader()
            samples.append(row)
            writer.writerow(row)
            f.flush()
            if done:
                break
            try:
                proc.wait(timeout=1)
            except subprocess.TimeoutExpired:
                pass
    save(out/'compiler-rss.csv', [dict(output=k, max_process_rss_kib=v) for k,v in rss.most_common()])

    def delta(key, divisor=1):
        if not samples[0][key] or not row[key]:
            return 'n/a'
        return round((int(row[key])-int(samples[0][key]))/divisor, 2)

    peak = max((int(s['current_bytes']) for s in samples if s['current_bytes']), default=None)
    memory = f'{peak/2**30:.2f} GiB' if peak is not None else 'n/a'
    budget = row['elapsed_s'] * len(cpus)
    return (f"Container used {delta('cpu_usec', 1e6)}/{budget:.1f} available CPU s (cgroup v2). "
            f"Throttled: {delta('throttled_usec', 1e6)} s. "
            f"Peak sampled memory: {memory}, up to {max(s['compilers'] for s in samples)} "
            f"compiler processes. Memory stalls (some/full): {delta('some_usec', 1e6)}/"
            f"{delta('full_usec', 1e6)} s. OOM events/kills: {delta('oom')}/{delta('oom_kill')}.")


def compare_keys(out, keys):
    # GitHub replaces the profile artifact on rerun. Keep baseline diagnostics
    # with the immutable snapshot as well. They never participate in lookup.
    inventory = Path('cwk-inventory.json')
    dirs = json.loads(inventory.read_text()) if inventory.exists() else {}
    data = json.dumps({'directories': dirs, 'batches': keys}, sort_keys=True)
    (out/'batch-keys.json').write_text(data)
    if not os.environ.get('CWK_GCOV_CACHE'):
        return
    baseline = Path(os.environ['CWK_GCOV_CACHE'])/'profile.json'
    try:
        if not baseline.exists():
            baseline.write_text(data)
            return
        old = json.loads(baseline.read_text())
        before = old['directories']
        changed = sorted(d for d in before.keys() | dirs.keys() if before.get(d) != dirs.get(d))
        counts = Counter()
        for obj, current in keys.items():
            previous = old['batches'].get(obj)
            if previous is None:
                counts['new batch'] += 1
                continue
            for k in current.keys() | previous.keys():
                if k not in ('reason', 'scan', 'key') and previous.get(k) != current.get(k):
                    counts[k] += 1
        diff = dict(changed_directories=changed, changed_components=counts)
        (out/'batch-diff.json').write_text(json.dumps(diff, indent=2))
        print(f'Coverage: {len(changed)} inventory directories changed; '
              f'changed batch components: {dict(counts)}')
    except (OSError, ValueError, KeyError, TypeError, AttributeError):
        print('::warning::Cannot compare batch cache diagnostics')


def batch_cache(out):
    # Cache hits have no compiler timings. Record them separately and retain
    # their previous independent-layer costs instead of learning zeroes.
    hits, entries, keys = set(), [], {}
    with open('cwk.ninja') as graph:
        for line in graph:
            if not line.startswith('build ') or ': CWK_GCOV ' not in line:
                continue
            names = line.partition(': CWK_GCOV ')[0].split()[1:]
            status = Path(names[0]).with_suffix('.cwk')/'cache-result'
            if not status.is_file():
                continue
            result, count = status.read_text().split()
            if int(count) != len(names):
                continue
            meta = status.with_name('cache-key.json')
            info = json.loads(meta.read_text()) if meta.exists() else {}
            keys[names[0]] = info
            entries.append(dict(batch=names[0], objects=len(names), result=result,
                                reason=info.get('reason', '')))
            if result == 'hit':
                hits.update(names)
    if not entries:
        return hits, []
    save(out/'batch-cache.csv', entries)
    compare_keys(out, keys)
    print('Coverage: batch lookup reasons:', dict(Counter(e['reason'] for e in entries)))
    results = Counter(e['result'] for e in entries)
    total = sum(e['objects'] for e in entries)
    text = (f"Clangwerk batch cache: {results['hit']}/{len(entries)} hits, "
            f"{len(hits)}/{total} objects restored, {results['miss']} misses, "
            f"{results['bypass']} bypassed, {results['error']} write errors.")
    print(text)
    return hits, [text, '']


def report(out, usage, jobs):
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
    hits, stats = batch_cache(out)
    summary.extend(stats)
    # These are visits timed by Clangwerk, not driver/PCH generation or a
    # count of every textual include (the standard library uses <format> too).
    fmt = [h for h in headers if h['header'].endswith('/format')]
    summary += [f"`<format>`: {sum(h['visits'] for h in fmt)} timed visits, "
                f"{sum(h['total_ms'] for h in fmt)/1000:.2f}s exclusive worker/layer wall "
                "(excludes PCH generation and other driver calls).", '']
    if usage:
        summary += [usage, '']
        print(usage)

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
    return workers, hits


def update_costs(path, workers, hits=()):
    # Only learn from existing independent shared layers. Feeding costs from
    # previously unshared batches back into the splitter can introduce new
    # preloaded headers and change static-initializer coverage (Bitfocus).
    # Never cache commands, source paths, counters or build products.
    costs = [dict(object=r['object'], cpu_ms=r['cpu_ms']) for r in workers
             if r['header_layer'] > 0 and not r['shared_symbols'] and 0 < r['cpu_ms'] <= 3600000]
    if hits and path.is_file():
        helpers = runpy.run_path(str(Path(__file__).with_name('coverage.ninja.py')))
        previous = helpers['read_costs'](path)
        costs.extend(dict(object=obj, cpu_ms=cost) for obj, cost in previous.items() if obj in hits)
    if costs:
        temp = path.with_suffix('.tmp')
        save(temp, costs)
        temp.replace(path)
        print(f'Coverage: saved {len(costs)} independent layer costs')


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--jobs', type=int, default=8)
    parser.add_argument('--report-only', action='store_true')
    parser.add_argument('out', type=Path)
    args = parser.parse_args()
    usage = None
    status = 0
    if not args.report_only:
        with subprocess.Popen(['ninja','-f','cwk.ninja',f'-j{args.jobs}'],
                              env={**os.environ, 'CWK_GCOV_PROFILE':'1'}) as proc:
            try:
                usage = monitor(proc, args.out)
            except Exception:
                traceback.print_exc()
                print('::warning::Could not sample coverage build resources')
            status = proc.wait()
    try:
        workers, hits = report(args.out, usage, args.jobs)
        history = os.environ.get('CWK_BATCH_HISTORY')
        if history and not status and not args.report_only:
            update_costs(Path(history), workers, hits)
    except Exception:
        if args.report_only:
            raise
        traceback.print_exc()
        print('::warning::Could not summarize the coverage build profile')
    sys.exit(status)
