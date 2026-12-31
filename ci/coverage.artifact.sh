#!/bin/bash
# Both jobs run in the same container workspace path, not necessarily on the
# same runner. CTest, RPATHs and gcov embed absolute paths. Preserve symlinks,
# executable bits, empty test directories, unity sources and cwk-main files.
set -euo pipefail
archive=${RUNNER_TEMP:?}/coverage.tar.zst
# The build-tree JIT header stores absolute include paths. Boost downloaded
# by libossia lives outside build/ and is not a checked-out submodule.
jit_boost() {
    boost=()
    local version header
    version=$(sed -n 's/^BOOST_VERSION:INTERNAL=//p' build/CMakeCache.txt)
    if [[ -n $version ]]; then
      [[ $version =~ ^boost_1_[0-9]+_0$ ]] || return 1
      boost=("3rdparty/libossia/3rdparty/$version")
      for header in mp11/algorithm.hpp variant2.hpp; do
        if [[ ! -s ${boost[0]}/boost/$header ]]; then
          echo "::error::Build-tree JIT missing $version/boost/$header" >&2
          return 1
        fi
      done
    fi
}
case ${1:?pack or restore} in
  pack)
    test -s build/CTestTestfile.cmake
    jit_boost
    pwd -P > build/coverage-root
    echo "${LLVM_VERSION:?}" > build/coverage-llvm
    # Cache no counters from build-time tools. Keep all .gcno files: gcovr
    # also needs the objects which were never executed to report zero hits.
    # FetchContent's *-subbuild trees are download jobs (including the
    # archives), not the populated sources. ONNX copies its NuGet runtimes
    # into lib/; keep that directory, which is on the test RPATH.
    # Match repeated code across nearby test binaries in parallel 32 MiB
    # blocks rather than running a serial long-distance match over the tar.
    tar -I 'zstd -T8 -1 -B32M --zstd=wlog=25,hlog=19' -cf "$archive" \
      --exclude='build/_deps/*-subbuild' --exclude=build/_deps/onnxruntime-src/runtimes \
      --exclude=.git --exclude='build/*.o' --exclude='build/*.a' \
      --exclude='build/*.pch' --exclude='build/*.gcda' \
      --exclude='*.cwk/*.headers' --exclude='*.driver-times' --exclude='*.cwk/*-times' \
      --exclude='*.cwk/cache-key.json' --exclude=build/cwk-inventory.json \
      --exclude='*.cwk/inputs.json' --exclude='build/.ninja_*' build src/addons "${boost[@]}"
    du -h "$archive"
    ;;
  restore)
    tar --zstd -xf "$archive"
    rm "$archive"
    if [[ $(<build/coverage-root) != "$(pwd -P)" ]]; then
      echo '::error::Coverage build and test workspace paths differ' >&2
      exit 1
    fi
    jit_boost
    version=$(<build/coverage-llvm)
    [[ $version =~ ^[0-9]+$ ]]
    echo "LLVM_VERSION=$version" >> "${GITHUB_ENV:?}"
    ;;
  *) exit 2 ;;
esac
