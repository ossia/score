"""Run with python3 ci/test_coverage_scheduling.py; no compiler required."""
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import patch
import csv
import os
import runpy
import unittest


scheduler = runpy.run_path(str(Path(__file__).with_name('coverage.ninja.py')))
profiler = runpy.run_path(str(Path(__file__).with_name('coverage.profile.py')))


class Scheduling(unittest.TestCase):
    def test_feedback(self):
        with TemporaryDirectory() as tmp:
            stage = Path(tmp)
            seed, cache = stage/'seed.csv', stage/'history.csv'
            seed.write_text('object,cpu_ms\npinned.o,42\n')
            with patch.dict(os.environ, CWK_BATCH_PROFILE=str(seed), CWK_BATCH_HISTORY=str(cache)):
                def profile():
                    return Path(scheduler['scheduler_env'](stage)['CWK_BATCH_PROFILE'])

                self.assertEqual(profile(), seed)
                workers = [dict(object=obj, cpu_ms=cost, header_layer=layer, shared_symbols=shared)
                           for obj, cost, layer, shared in [('pinned.o', 5, 1, False),
                                                            ('new.o', 13, 1, False),
                                                            ('no-layer.o', 9, 0, False),
                                                            ('dso.o', 4, 1, True)]]
                profiler['update_costs'](cache, workers)
                with profile().open() as f:
                    costs = {r['object']: float(r['cpu_ms']) for r in csv.DictReader(f)}
                self.assertEqual(costs, {'pinned.o': 42, 'new.o': 13})
                for bad in ('x.o,nan', 'x.o,1\nx.o,2', 'x.o,1,extra', 'x.o', 'x.o,-2'):
                    cache.write_text('object,cpu_ms\n'+bad+'\n')
                    self.assertEqual(profile(), seed)

    def test_partial_batch_hits(self):
        with TemporaryDirectory() as tmp:
            path = Path(tmp)/'costs.csv'
            path.write_text('object,cpu_ms\nold.o,1\nhit.o,42\nmiss.o,27\n')
            profiler['update_costs'](path, [dict(object='miss.o', cpu_ms=19, header_layer=1,
                                                shared_symbols=False)], {'hit.o'})
            self.assertEqual(scheduler['read_costs'](path), {'miss.o': 19, 'hit.o': 42})

    def test_link_ownership(self):
        rules = ('rule CXX_COMPILER__x\n  depfile = $DEP_FILE\n  deps = gcc\n'
                 '  command = ${LAUNCHER}/tool/clang++ $DEFINES $INCLUDES $FLAGS '
                 '-MD -MT $out -MF $DEP_FILE -o $out -c $in\n')
        graph = '\n\n'.join(
            f'build tools/{x}.cc.o: CXX_COMPILER__x /project/common.cc || cmake_object_order_depends_target_{x}\n'
            '  LAUNCHER = /tool/cwk-coverage\n  FLAGS = --coverage\n\n'
            f'build {x}: CXX_EXECUTABLE_LINKER__{x} tools/{x}.cc.o\n  FLAGS = -g0' for x in 'ab')
        reuse = scheduler['share_objects']
        shared = reuse(graph, rules)
        self.assertIn('build b: CXX_EXECUTABLE_LINKER__b tools/a.cc.o', shared)
        self.assertIn('target_a cmake_object_order_depends_target_b', shared)
        for other in (graph.replace('--coverage', '--coverage -DOTHER', 1),
                      graph.replace('EXECUTABLE_LINKER__a', 'STATIC_LIBRARY_LINKER__a'),
                      graph+'\n\nbuild extra: phony tools/b.cc.o'):
            self.assertEqual(reuse(other, rules), other)


if __name__ == '__main__':
    unittest.main()
