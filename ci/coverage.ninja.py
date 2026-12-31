"""Schedule independent coverage objects using exact compile inputs and prior CPU costs."""
from collections import Counter, defaultdict
from pathlib import Path
import csv
import os
import re
import subprocess
import sys
import tempfile


def share_objects(graph, rules):
    # Match only plain Clang rules: the ignored directory fields cannot affect
    # the command. Keep the entire command, flags, PCH and implicit inputs in
    # the key. Changing a test's definitions must split the group again.
    commands = dict(re.findall(
        r'^rule (CXX_COMPILER__\w+)\n  depfile = \$DEP_FILE\n  deps = gcc\n'
        r'  command = (\$\{LAUNCHER\}(?:\$\{CODE_CHECK\})?\S+/clang\+\+ '
        r'\$DEFINES \$INCLUDES \$FLAGS -MD -MT \$out -MF \$DEP_FILE -o \$out -c \$in)$',
        rules, re.M))
    blocks = graph.split('\n\n')
    groups = defaultdict(list)
    links = {}
    for i, block in enumerate(blocks):
        if not block.startswith('build '):
            continue
        line, _, body = block.partition('\n')
        if '$' in line:
            continue
        # Determine consumers by link rule, not target or source directory.
        if re.match(r'build \S+: CXX_EXECUTABLE_LINKER__', line):
            for obj in line.partition(' |')[0].split()[3:]:
                links[obj] = i
            continue
        m = re.fullmatch(r'build (\S+\.o): (\S+) (\S+\.(?:cpp|cc|cxx)(?: \| [^|]+)?)'
                         r' \|\| (cmake_object_order_depends_target_\w+)', line)
        if not m or m[2] not in commands:
            continue
        obj, rule, inputs, order = m.groups()
        settings = re.sub(r'^  (?:DEP_FILE|OBJECT_DIR|OBJECT_FILE_DIR|TARGET_SUPPORT_DIR|TARGET_(?:COMPILE_)?PDB) = .*\n?',
                          '', body, flags=re.M)
        if ('$' in settings or '--coverage' not in settings or
                not re.search(r'^  LAUNCHER = \S+/cwk-coverage *$', settings, re.M)):
            continue
        groups[commands[rule], inputs, settings].append((obj, i, order))

    # Exactly one definition and one executable link. Don't remove an object
    # also referenced by a custom command, another link or a phony target.
    refs = Counter(re.findall(r'(?<!\S)(\S+\.o)(?=[:\s]|\Z)', graph))
    reuse = {}
    for group in groups.values():
        if len(group) < 2 or len({links.get(obj) for obj, _, _ in group}) != len(group):
            continue
        if not all(obj in links and refs[obj] == 2 for obj, _, _ in group):
            continue
        first, index, _ = group[0]
        # Union generated-header dependencies before cwk-ninja forms batches.
        line, body = blocks[index].split('\n', 1)
        orders = ' '.join(order for _, _, order in group)
        blocks[index] = line.partition(' || ')[0] + ' || ' + orders + '\n' + body
        for obj, i, _ in group[1:]:
            blocks[i] = ''
            reuse[obj] = first
    # Preserve link order and one .gcno/.gcda pair per compiled implementation.
    for i in {links[obj] for obj in reuse}:
        line, sep, body = blocks[i].partition('\n')
        blocks[i] = ' '.join(reuse.get(word, word) for word in line.split(' ')) + sep + body
    print(f'Coverage: reusing {len(reuse)} objects across executables', flush=True)
    return '\n\n'.join(blocks)


def read_costs(history):
    try:
        if Path(history).stat().st_size > 4 * 1024 * 1024:
            raise ValueError('oversized profile')
        with open(history, newline='') as f:
            rows = csv.DictReader(f)
            if rows.fieldnames != ['object', 'cpu_ms']:
                raise ValueError('unexpected profile columns')
            learned = {}
            for row in rows:
                obj, cost = row['object'], float(row['cpu_ms'])
                if (not obj or not obj.endswith('.o') or not 0 < cost <= 3600000 or
                        obj in learned or None in row or len(learned) >= 25000):
                    raise ValueError('invalid timing row')
                learned[obj] = cost
    except (OSError, ValueError, TypeError, csv.Error):
        print('Coverage: ignoring invalid timing cache', flush=True)
        return {}
    return learned


def scheduler_env(stage):
    """Augment the verified seed with CPU data, never commands or source paths."""
    env = os.environ.copy()
    history = env.get('CWK_BATCH_HISTORY')
    seed = env.get('CWK_BATCH_PROFILE')
    if not history or not seed or not Path(history).is_file():
        return env
    learned = read_costs(history)
    if not learned:
        return env
    # A cheap worker after sharing a fixture is not a cheap standalone compile.
    # Retain the seed estimates so the next run doesn't undo existing groups.
    with open(seed, newline='') as f:
        pinned = {r['object']: float(r['cpu_ms']) for r in csv.DictReader(f)}
    costs = learned | pinned
    path = stage/'costs.csv'
    with path.open('w', newline='') as f:
        w = csv.writer(f)
        w.writerow(['object', 'cpu_ms'])
        w.writerows(sorted(costs.items()))
    print(f'Coverage: {len(pinned)} pinned + {len(costs)-len(pinned)} learned costs', flush=True)
    env['CWK_BATCH_PROFILE'] = str(path.resolve())
    return env


def cache_singles(graph):
    # Run after batching: ccache only supports one input and one output.
    # Leave all CWK_GCOV edges, compiler checks and custom commands alone.
    wrapper = Path(__file__).resolve().with_name('coverage.ccache.py')
    blocks = graph.split('\n\n')
    count = 0
    for i, block in enumerate(blocks):
        line = block.partition('\n')[0]
        if not re.match(r'^build \S+: (?:C|CXX)_COMPILER__', line):
            continue
        launcher = re.search(r'^  LAUNCHER = (\S+/cwk-coverage) *$', block, re.M)
        flags = re.search(r'^  FLAGS = (.*)$', block, re.M)
        if not launcher or not flags or '  CODE_CHECK = ' in block:
            continue
        args = flags[1].split()
        if '-emit-pch' in args:
            # Rebuild the PCH itself; keep its content stable across checkouts.
            blocks[i] = block[:flags.end()] + ' -Xclang -fno-pch-timestamp' + block[flags.end():]
        elif ('--coverage' in args and line.split()[1].endswith('.o:') and
              next((a for a in reversed(args) if a.startswith('-O')), '-O0') == '-O0'):
            blocks[i] = block[:launcher.start(1)] + str(wrapper) + ' ' + block[launcher.start(1):]
            count += 1
    print(f'Coverage: ccache enabled for {count} single-object commands', flush=True)
    return '\n\n'.join(blocks)


if __name__ == '__main__':
    # The released generator reads build.ninja in its working directory.
    # Never change CMake's original graph, even when generation fails.
    with tempfile.TemporaryDirectory(dir='.') as tmp:
        stage = Path(tmp)
        (stage/'CMakeFiles').symlink_to(Path('CMakeFiles').resolve())
        graph = share_objects(Path('build.ninja').read_text(), Path('CMakeFiles/rules.ninja').read_text())
        (stage/'build.ninja').write_text(graph)
        generator = Path(sys.argv[1]).absolute() if '/' in sys.argv[1] else sys.argv[1]
        subprocess.run([generator], cwd=stage, env=scheduler_env(stage), check=True)
        result = stage/'cwk.ninja'
        if os.environ.get('SCORE_COVERAGE_CCACHE') == '1':
            result.write_text(cache_singles(result.read_text()))
        # The .8 launcher is part of the existing single-object ccache key.
        # Upgrade only the multi-object rule, never that launcher in place.
        batch = os.environ.get('CWK_GCOV_LAUNCHER')
        if batch and os.environ.get('CWK_GCOV_CACHE'):
            graph = result.read_text()
            rule = '  command = ${LAUNCHER}--batch '
            if graph.count(rule) != 1 or not Path(batch).is_file():
                sys.exit('Coverage: unexpected Clangwerk batch rule or missing launcher')
            result.write_text(graph.replace(rule, f'  command = {batch} --batch '))
        result.replace('cwk.ninja')
