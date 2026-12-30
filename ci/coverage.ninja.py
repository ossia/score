"""Share identical hidden plug-in objects across independent coverage tests."""
from collections import Counter, defaultdict
from pathlib import Path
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
        # Add-on test executables can be linked at the build root even
        # when their objects live under src/addons/<name>/Tests/.
        if re.match(r'build \S+: CXX_EXECUTABLE_LINKER__', line):
            for obj in line.partition(' |')[0].split()[3:]:
                links[obj] = i
            continue
        if not re.match(r'build (?:tests/|src/addons/[^/\s]+/[Tt]ests/)', line):
            continue
        m = re.fullmatch(r'build (\S+\.o): (\S+) (\S+/src/(?:plugins|addons)/\S+\.cpp(?: \| [^|]+)?)'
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
    refs = Counter(re.findall(r'\b((?:tests|src/addons)/\S+\.cpp\.o)(?=[:\s])', graph))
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
        line, body = blocks[i].split('\n', 1)
        blocks[i] = ' '.join(reuse.get(word, word) for word in line.split(' ')) + '\n' + body
    print(f'Coverage: reusing {len(reuse)} plug-in objects across test executables', flush=True)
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
        subprocess.run([generator], cwd=stage, check=True)
        (stage/'cwk.ninja').replace('cwk.ninja')
