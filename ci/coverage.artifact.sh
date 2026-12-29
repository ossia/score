#!/bin/bash
# Both jobs run in the same container workspace path, not necessarily on the
# same runner. CTest, RPATHs and gcov embed absolute paths. Preserve symlinks,
# executable bits, empty test directories, unity sources and cwk-main files.
set -euo pipefail
archive=${RUNNER_TEMP:?}/coverage.tar.zst
case ${1:?pack or restore} in
  pack)
    test -s build/CTestTestfile.cmake
    pwd -P > build/coverage-root
    echo "${LLVM_VERSION:?}" > build/coverage-llvm
    # Cache no counters from build-time tools. Keep all .gcno files: gcovr
    # also needs the objects which were never executed to report zero hits.
    tar -I 'zstd -T4 -1 --long=27' -cf "$archive" \
      --exclude=.git --exclude='build/*.o' --exclude='build/*.a' \
      --exclude='build/*.pch' --exclude='build/*.gcda' \
      --exclude='build/.ninja_*' build src/addons
    du -h "$archive"
    ;;
  restore)
    tar --zstd -xf "$archive"
    rm "$archive"
    if [[ $(<build/coverage-root) != "$(pwd -P)" ]]; then
      echo '::error::Coverage build and test workspace paths differ' >&2
      exit 1
    fi
    version=$(<build/coverage-llvm)
    [[ $version =~ ^[0-9]+$ ]]
    echo "LLVM_VERSION=$version" >> "${GITHUB_ENV:?}"
    ;;
  *) exit 2 ;;
esac
