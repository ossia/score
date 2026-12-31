#!/bin/bash
set -euo pipefail
# Run after extracting the Clangwerk .8 package and scheduler bundle:
#   ci/test_coverage_ccache.sh /opt/clangwerk-23.1.8-ossia.8
C=$(realpath "$(dirname "$0")/..")
p=$(realpath "${1:?pass the Clangwerk installation prefix}")
R=$(mktemp -d)
trap 'rm -rf "$R"' EXIT
cd "$R"
unset CCACHE_DISABLE CWK_BATCH_HISTORY CWK_BATCH_PROFILE
export CWK_GCOV_PROFILE=1
export CC=$p/lib/cwk/bin/clang CXX=$p/lib/cwk/bin/clang++ CMAKE_C_COMPILER_LAUNCHER=$p/bin/cwk-coverage CMAKE_CXX_COMPILER_LAUNCHER=$p/bin/cwk-coverage
export CCACHE_DIR=$R/ci-cache CCACHE_NAMESPACE=ci-test SCORE_COVERAGE_CCACHE=1
if [[ -x $p/bin/cwk-coverage-batch ]]; then
  export CWK_GCOV_CACHE=$R/batches CWK_GCOV_LAUNCHER=$p/bin/cwk-coverage-batch
fi
mkdir -p fixture/{src,tests,3rdparty}; cd fixture
cat > CMakeLists.txt <<'CMAKE'
cmake_minimum_required(VERSION 3.20)
project(sanity C CXX)
add_compile_options(-O0 -g0 --coverage)
add_link_options(--coverage)
add_executable(one one.cpp part.cpp)
target_precompile_headers(one PRIVATE common.hpp)
set_target_properties(one PROPERTIES UNITY_BUILD TRUE)
add_executable(two two.c)
add_executable(three three.cpp)
add_executable(four four.cpp)
CMAKE
cat >one.cpp <<'CPP'
int part();
int main(int argc,char**) {
  if (argc==1) return part()+foo();
  return 3;
}
CPP
echo 'int part() {return 0;}' >part.cpp
printf '#pragma once\ninline int foo(){return 0;}\n' >common.hpp
echo 'int main(void){return 0;}' > two.c
echo 'int main(){return 0;}' > three.cpp
cp three.cpp four.cpp
for name in cold warm;do
 rm -rf build
 export CCACHE_STATSLOG=$PWD/$name.stats; rm -f "$CCACHE_STATSLOG"
 touch common.hpp part.cpp
 cmake -S . -B build -GNinja -DCMAKE_BUILD_TYPE=Debug
 cd build
 python3 "$C/ci/coverage.ninja.py" "$p/bin/cwk-ninja-profile"
 grep -q ': CWK_GCOV ' cwk.ninja
 if [[ -n ${CWK_GCOV_LAUNCHER:-} ]]; then
   if [[ $name == warm ]]; then touch ../src/unrelated.h; fi
   CWK_GCOV_INVENTORY=$(python3 "$C/ci/coverage.inventory.py")
   export CWK_GCOV_INVENTORY
 fi
 python3 "$C/ci/coverage.profile.py" --jobs 2 "../profile-$name"
 if [[ -n ${CWK_GCOV_LAUNCHER:-} ]]; then
   result=miss; if [[ $name == warm ]]; then result=hit; fi
   grep -q ",2,$result" "../profile-$name/batch-cache.csv"
 fi
 test "$(find . -name '*.gcda'|wc -l)" -eq 0
 for app in one two three four;do ./"$app"; done
 test "$(find . -name '*.gcda'|wc -l)" -eq 4
 test "$(find . -name '*.gcno'|wc -l)" -eq 4
 find . \( -name '*.o' -o -name '*.gcno' -o -name 'cwk-main.*' -o -name '*.gcda' \) -type f|sort|xargs sha256sum > ../$name.hash
 "${LLVM_COV:-llvm-cov-23}" gcov -bc "$(find CMakeFiles/one.dir -name '*.gcno')" >../$name.gcov.log
 cp one.cpp.gcov ../$name.gcov
 ninja -f cwk.ninja|grep 'no work to do'
 ccache --show-log-stats
 cd ..
done
if [[ -n ${CWK_GCOV_LAUNCHER:-} ]]; then
  grep -q ',2,hit,revalidated' profile-warm/batch-cache.csv
  python3 - <<'PY'
import json
from pathlib import Path
diff = json.loads(Path('profile-warm/batch-diff.json').read_text())
assert diff['changed_directories'] == ['../src'], diff
assert not diff['changed_components'], diff
PY
fi
diff -u cold.hash warm.hash;diff -u cold.gcov warm.gcov
test "$(grep -c '^direct_cache_hit$' warm.stats)" = 2
cd build
obj=$(find CMakeFiles/one.dir -name '*.o'|head -1); rm "$obj"
ninja -f cwk.ninja one
[[ $(find . -name '*.gcda'|wc -l) == 3 ]]; ./one
echo 'int part(){return 2;}' >../part.cpp
ninja -f cwk.ninja one
rc=0; ./one || rc=$?; test "$rc" = 2
printf '#pragma once\ninline int foo(){return 3;}\n' >../common.hpp
ninja -f cwk.ninja one
rc=0; ./one || rc=$?; test "$rc" = 5
ninja -f cwk.ninja |grep 'no work to do'
echo 'Unity, PCH, batches, coverage counters, invalidation passed'
