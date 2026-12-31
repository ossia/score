#!/bin/bash -eux
# Dependencies of the coverage job (.github/workflows/coverage.yml), which runs
# in an ubuntu:26.10 container.
#
# - LLVM / clang from apt.llvm.org: the JIT plug-in builds against it, so the
#   process sweeps also run the JIT, Avendish and C++ texture generator
#   processes. apt.llvm.org has no 26.10 repository; its 26.04 one installs
#   cleanly on 26.10, which only carries newer versions of the libraries it
#   links to. The newest release branch it carries is taken (LLVM_VERSION
#   overrides it), not the unversioned snapshot repository, which follows LLVM's
#   main branch. It is the only LLVM development package set installed: the
#   CMake directories of the build step come from it, through $GITHUB_ENV.
# - The score-trained Clangwerk build. Its launcher compiles instrumented
#   C/C++ objects; its Clang driver handles configuration and linking. The
#   matching compiler-rt and llvm-cov come from apt.llvm.org.
# - Qt, Mesa and the rest from the distribution, through ci/ubuntu.2604.deps.sh,
#   whose package names 26.10 shares.
# - CMake and gcovr from PyPI, where their releases land first, at the versions
#   and hashes of ci/coverage.requirements.txt.

source ci/common.setup.sh

LLVM_APT_URL=https://apt.llvm.org/resolute
LLVM_KEY_FINGERPRINT=6084F3CF814B57C1CF12EFD515CF4D18AF4F7421

# The hash is the "digest" GitHub gives for the asset of the release.
CLANG_RELEASE=23.1.8-ossia.8
CLANG_MAJOR=${CLANG_RELEASE%%.*}
CLANG_RELEASE_SHA256=ee99ff8916a87a40a895cd41f73f3563f2b92efb7c78cf9348155eed9af043dc

# Git and its CA certificates are installed before checkout. Fetch the add-ons
# while apt installs the toolchain, never in the test job (artifact sources).
# Join on error too: no background checkouts may outlive the dependency step.
addons_pid=
if [[ ${COVERAGE_PHASE:-} == test ]]; then
  export SCORE_SKIP_ADDONS=1
elif [[ ${GITHUB_ACTIONS:-} == true && ${SCORE_SKIP_ADDONS:-0} != 1 ]]; then
  ./ci/common.deps.sh LINUX &
  addons_pid=$!
  trap 'wait "$addons_pid" || :' EXIT
  export SCORE_SKIP_ADDONS=1
fi

echo 'debconf debconf/frontend select Noninteractive' | $SUDO debconf-set-selections

$SUDO apt-get update -qq
$SUDO apt-get install -y --no-install-recommends ca-certificates curl gpg python3-venv xz-utils

# >>> LLVM
keyring=/etc/apt/keyrings/apt.llvm.org.asc
$SUDO install -d -m 0755 /etc/apt/keyrings
curl -fsSL --retry 3 https://apt.llvm.org/llvm-snapshot.gpg.key | $SUDO tee "$keyring" >/dev/null
if ! gpg --show-keys --with-colons "$keyring" | grep -q "^fpr:::::::::${LLVM_KEY_FINGERPRINT}:"; then
  echo "apt.llvm.org key does not have the fingerprint ${LLVM_KEY_FINGERPRINT}" >&2
  exit 1
fi
if [ -z "${LLVM_VERSION:-}" ]; then
  LLVM_VERSION=$(./ci/coverage.llvm-version.sh "$LLVM_APT_URL")
fi
echo "LLVM ${LLVM_VERSION} from ${LLVM_APT_URL}"
$SUDO tee /etc/apt/sources.list.d/apt.llvm.org.sources >/dev/null <<EOF
Types: deb
URIs: ${LLVM_APT_URL}/
Suites: llvm-toolchain-resolute-${LLVM_VERSION}
Components: main
Signed-By: ${keyring}
EOF
# <<< LLVM

# libclang-rt holds the ORC runtime the JIT uses for its native platform.
PKGS="clang-${LLVM_VERSION} lld-${LLVM_VERSION} llvm-${LLVM_VERSION} \
      llvm-${LLVM_VERSION}-dev libclang-${LLVM_VERSION}-dev \
      libclang-rt-${LLVM_VERSION}-dev" \
  ./ci/ubuntu.2604.deps.sh

if [[ -n $addons_pid ]]; then
  trap - EXIT
  wait "$addons_pid"
fi

# Software OpenGL (llvmpipe) and a virtual X display (xvfb) so the SCORE_TESTING
# ctest suite, GUI-labelled tests included, can run.
$SUDO apt-get install -y --no-install-recommends \
  libgl1-mesa-dri libglx-mesa0 mesa-utils xvfb \
  qml6-module-qtqml-workerscript qml6-module-qtquick3d

# V4L2 loader tests dlopen libv4l2.so.0, including with no capture hardware.
$SUDO apt-get install -y --no-install-recommends libv4l-0t64

# >>> software Vulkan (lavapipe)
# So that the gfx tests run on Vulkan as well as on OpenGL, and the ones
# comparing two backends run at all. vulkan-tools is for the device summary
# coverage.build.sh logs.
$SUDO apt-get install -y --no-install-recommends \
  mesa-vulkan-drivers libvulkan1 vulkan-tools
# <<< software Vulkan (lavapipe)

# >>> media stack
# What tests/hardware/with-virtual-media.sh requires for the Media_* tests, and
# ci/with-pipewire.sh to give them a session.
$SUDO apt-get install -y --no-install-recommends \
  dbus-daemon ffmpeg pipewire pipewire-bin wireplumber \
  gstreamer1.0-tools gstreamer1.0-libav gstreamer1.0-pipewire \
  gstreamer1.0-plugins-base gstreamer1.0-plugins-good \
  gstreamer1.0-plugins-bad gstreamer1.0-plugins-ugly
# <<< media stack

# >>> validation audio plug-ins
# The process sweeps (tests/nodes/{Processes,ProcessViews}.cpp) run the CLAP,
# LV2, VST 2 and VST 3 hosts with DPF-Plugins' MaFreeverb and Kars, and LV2's
# eg-amp and eg-midigate (tests/nodes/ValidationPlugins.hpp). Pinned so that a
# plug-in update cannot change what the sweeps test without a commit here: these
# are the versions of the release pocket of 26.10, which is never rewritten, and
# moves to old-releases.ubuntu.com with the rest of the release (see the first
# step of .github/workflows/coverage.yml). Should a version not be there, the
# archive's own is installed, and its version and checksums are printed as a
# warning so that a change in what the sweeps ran is visible.
VALIDATION_PLUGINS="dpf-plugins-clap=1.7+ds-3build2 dpf-plugins-lv2=1.7+ds-3build2 \
  dpf-plugins-vst=1.7+ds-3build2 dpf-plugins-vst3=1.7+ds-3build2 \
  lv2-examples=1.18.10-3"
# shellcheck disable=SC2086
if ! $SUDO apt-get install -y --no-install-recommends $VALIDATION_PLUGINS; then
  unpinned=$(for p in $VALIDATION_PLUGINS; do echo "${p%%=*}"; done)
  # shellcheck disable=SC2086
  $SUDO apt-get install -y --no-install-recommends $unpinned
  for p in $VALIDATION_PLUGINS; do
    installed=$(dpkg-query -W -f='${Version}' "${p%%=*}")
    [ "$installed" = "${p#*=}" ] && continue
    echo "::warning::${p%%=*} ${installed} is installed instead of ${p#*=}; the process sweeps run it."
    dpkg-query -L "${p%%=*}" | grep -E '\.(so|clap)$' | xargs -r sha256sum
  done
fi
# <<< validation audio plug-ins

# >>> Clangwerk
# The JIT may move ahead of the compiler. Only install the coverage reader
# and runtime for the pinned major, never a second set of JIT headers.
if [ "$LLVM_VERSION" != "$CLANG_MAJOR" ]; then
  $SUDO sed "s/resolute-${LLVM_VERSION}$/resolute-${CLANG_MAJOR}/" \
    /etc/apt/sources.list.d/apt.llvm.org.sources \
    | $SUDO tee /etc/apt/sources.list.d/coverage-llvm.sources >/dev/null
  $SUDO apt-get update -qq
  $SUDO apt-get install -y --no-install-recommends "llvm-${CLANG_MAJOR}" "libclang-rt-${CLANG_MAJOR}-dev"
fi

# >>> CMake and gcovr
# /usr/local/bin comes before /usr/bin, where ubuntu.2604.deps.sh puts the
# distribution's CMake.
$SUDO python3 -m venv /opt/coverage-tools
$SUDO /opt/coverage-tools/bin/pip install --no-cache-dir --require-hashes \
  -r ci/coverage.requirements.txt
for tool in cmake ctest cpack gcovr; do
  $SUDO ln -sf "/opt/coverage-tools/bin/$tool" "/usr/local/bin/$tool"
done
# <<< CMake and gcovr

clang_archive=clangwerk-${CLANG_RELEASE}-linux-x86_64-v3.tar.xz
clang_cache=${RUNNER_TOOL_CACHE:-/tmp}/score-coverage
clang_prefix=/opt/clangwerk-${CLANG_RELEASE}
clang_archive_ok() {
  echo "${CLANG_RELEASE_SHA256}  ${clang_cache}/${clang_archive}" | sha256sum -c --status
}
$SUDO mkdir -p "$clang_cache" "$clang_prefix"
if ! clang_archive_ok; then
  $SUDO curl -fsSL --retry 3 -o "${clang_cache}/${clang_archive}" \
    "https://github.com/ossia/clangwerk/releases/download/v${CLANG_RELEASE}/${clang_archive}"
  clang_archive_ok || { echo "::error::${clang_archive} does not have the expected SHA-256"; exit 1; }
fi
$SUDO tar -xJf "${clang_cache}/${clang_archive}" -C "$clang_prefix" --strip-components=1 --no-same-owner
clang_bin=$clang_prefix/lib/cwk/bin
resource_dir=$("$clang_bin/clang" -print-resource-dir)
$SUDO ln -sfn "/usr/lib/llvm-${CLANG_MAJOR}/lib/clang/${CLANG_MAJOR}/lib" "$resource_dir/lib"
# test_cmake_avnd_shared_pch invokes the configured driver by its absolute
# path. Keep that driver but skip the build launcher and compiler checks.
if [[ ${COVERAGE_PHASE:-} == test ]]; then
  echo "GCOV=llvm-cov-${CLANG_MAJOR} gcov" >> "$GITHUB_ENV"
  exit 0
fi

# Only the build job needs ccache. Bind its entries to both the driver
# and the Clangwerk backend from the verified archive.
$SUDO apt-get install -y --no-install-recommends ccache
ccache --version

# The .8 compiler stays pinned. Its optional scheduler uses only object paths
# and CPU milliseconds from test batches in score run 52709471758. No live
# artifact lookup: groups missing any cost retain their normal batching.
scheduler=cwk-ninja-3dc2c40-score-52709471758.tar.xz
scheduler_sha256=5e45fa5a1d5f6dab03337434ae0c893da698eb4fd7f6e15440aa848c7184a922
bundle=$(mktemp)
curl -fsSL --retry 3 -o "$bundle" \
  "https://github.com/ossia/clangwerk/releases/download/v${CLANG_RELEASE}/${scheduler}"
echo "${scheduler_sha256}  ${bundle}" | sha256sum -c -
$SUDO tar -xJf "$bundle" -C "$clang_prefix" --no-same-owner
rm -f "$bundle"

launcher=$clang_prefix/bin/cwk-coverage
# Check the extracted driver, profile runtime and exact execution counts before building.
CXX="$clang_bin/clang++" LLVM_COV="llvm-cov-${CLANG_MAJOR}" "$clang_prefix/bench/ossia-gcov.sh" "$clang_prefix"
CXX="$clang_bin/clang++" LLVM_COV="llvm-cov-${CLANG_MAJOR}" "$clang_prefix/bench/ossia-batch.sh" "$clang_prefix"
"$clang_prefix/bench/ossia-backend.sh" "$clang_prefix"
# <<< Clangwerk

# >>> LLVM
# The distribution's LLVM must not be installed beside it: CMake could find
# its Clang or Polly packages, and the JIT would link two LLVMs.
llvm_prefix=/usr/lib/llvm-${LLVM_VERSION}
others=$(dpkg-query -W -f='${db:Status-Abbrev} ${Package}\n' \
           'llvm-*-dev' 'libclang-*-dev' 'libpolly-*-dev' 2>/dev/null \
         | awk -v v="$LLVM_VERSION" '$1 ~ /^ii/ && $2 !~ /^libclang-rt-/ && $2 !~ ("-" v "-dev$") { print $2 }' | tr '\n' ' ')
if [ -n "$others" ]; then
  echo "::error::LLVM development packages of another version are installed: ${others}"
  exit 1
fi
cmake_dirs="-DLLVM_DIR=${llvm_prefix}/lib/cmake/llvm -DClang_DIR=${llvm_prefix}/lib/cmake/clang"
if [ -d "${llvm_prefix}/lib/cmake/polly" ]; then
  cmake_dirs="$cmake_dirs -DPolly_DIR=${llvm_prefix}/lib/cmake/polly"
fi
if [ -n "${GITHUB_ENV:-}" ]; then
  {
    echo "LLVM_VERSION=${LLVM_VERSION}"
    echo "CC=${clang_bin}/clang"
    echo "CXX=${clang_bin}/clang++"
    echo "GCOV=llvm-cov-${CLANG_MAJOR} gcov"
    echo "CCACHE_NAMESPACE=score-gcov-${CLANG_RELEASE_SHA256}"
    echo "CWK_NINJA=$clang_prefix/bin/cwk-ninja-profile"
    echo "CWK_GCOV_LAUNCHER=$clang_prefix/bin/cwk-coverage-batch"
    echo "CWK_BATCH_PROFILE=$clang_prefix/share/score-coverage.csv"
    echo "CWK_BATCH_TARGET_MS=30000"
    # Also isolate one shared fixture in fully profiled batches below the CPU target.
    echo "CWK_BATCH_AFFINITY=2"
    echo "CMAKE_C_COMPILER_LAUNCHER=$launcher"
    echo "CMAKE_CXX_COMPILER_LAUNCHER=$launcher"
    echo "CMAKEFLAGS=${CMAKEFLAGS:+$CMAKEFLAGS }${cmake_dirs}"
  } >> "$GITHUB_ENV"
fi

# apt.llvm.org's packages are not pinned: what this run built and measured with
# is printed here.
apt-cache policy "clang-${LLVM_VERSION}" "llvm-${LLVM_VERSION}-dev" \
  "libclang-${LLVM_VERSION}-dev" "libclang-rt-${LLVM_VERSION}-dev" "lld-${LLVM_VERSION}"
"${clang_bin}/clang++" --version
"llvm-config-${LLVM_VERSION}" --version
# <<< LLVM

cmake --version
gcovr --version
