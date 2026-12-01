#!/bin/bash -eux

# TODO:
# jack2:p   not available on clang?
# lv2 suil lilv


# if c++ --version | grep clang; then
  source ci/common.deps.sh WIN32
#fi

# The MSYS2 build disables FetchContent downloads; stage the pinned source here.
essentia_archive="$(mktemp)"
trap 'rm -f -- "$essentia_archive"' EXIT
curl -fsSL https://codeload.github.com/ossia/essentia/tar.gz/81ad68897f0ff5bd5989c4be83ad222c23de8b85 -o "$essentia_archive"
printf '%s  %s\n' c281ced7d12ce5cca48821a7c7a93ff09755565f7f75ea0b50f5598b9667be49 "$essentia_archive" | sha256sum -c
mkdir -p build/essentia-source
tar -xf "$essentia_archive" --strip-components=1 -C build/essentia-source
