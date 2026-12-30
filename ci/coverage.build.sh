#!/bin/bash
# Instrumented build + headless test run + Coveralls report generation.
# Used by .github/workflows/coverage.yml. Brings back the coverage upload that
# was lost when the project left Travis CI (2021, "Adios Travis").
#
# The whole real test suite runs on dedicated hardware rigs (GPUs, capture
# cards); this job only exercises the CI-runnable subset — the offscreen /
# llvmpipe / Null-backend tests registered with ctest — so the number reflects
# model + logic coverage, not the gfx/interop/video paths (which stay ~0% here).
set -uo pipefail

: "${CC:=clang}"
: "${CXX:=clang++}"
# gcc builds: export GCOV=gcov ; clang builds need the matching llvm-cov gcov.
: "${GCOV:=llvm-cov gcov}"

# With no argument preserve the local build-and-test entry point. CI can
# restore a build instead: do not even run CMake in the test job.
case ${1:-all} in
  build|test|all) ;;
  *) echo "usage: $0 [build|test|all]" >&2; exit 2 ;;
esac

build_coverage() (
  mkdir -p build && cd build || exit 1
  # Keep the gcov notes but don't ship duplicate DWARF in 1,000+ binaries.
  local link_flags=()
  if [[ -n ${LLVM_VERSION:-} ]]; then
    for kind in EXE SHARED MODULE; do
      link_flags+=("-DCMAKE_${kind}_LINKER_FLAGS=--ld-path=/usr/bin/ld.lld-${LLVM_VERSION} -Wl,--strip-debug")
    done
  fi
  # Cap heavy work at two. On the largest runners, let regular compiles
  # fill idle heavy slots: Ninja -j still caps *all* work at ten jobs.
  local jobs=8 regular=6 cpu_list mem_kb
  local -a cpu_ids
  if [[ -n ${CWK_NINJA:-} && -n ${GITHUB_ACTIONS:-} ]] &&
     read -r cpu_list mem_kb < <(python3 ../ci/test-resources.py); then
    IFS=, read -r -a cpu_ids <<< "$cpu_list"
    if (( ${#cpu_ids[@]} >= 10 && mem_kb >= 56 * 1024 * 1024 )); then
      jobs=10
      regular=10
    elif (( ${#cpu_ids[@]} >= 9 && mem_kb >= 48 * 1024 * 1024 )); then
      jobs=9
      regular=7
    fi
    echo "Coverage: ${#cpu_ids[@]} CPUs, $((mem_kb / 1024)) MiB available; $jobs jobs (max $regular regular, 2 heavy)"
  fi
  # Dynamic plugins: the CI environment clones src/addons/*, and in a
  # static-plugin build every test executable would have to link the whole
  # addon set (score_init_static_plugins references them all).
  # shellcheck disable=SC2086 # CMAKEFLAGS is a list of arguments
  cmake .. \
    -GNinja \
    -DCMAKE_BUILD_TYPE=Debug \
    -DCMAKE_C_COMPILER="$CC" \
    -DCMAKE_CXX_COMPILER="$CXX" \
    -DSCORE_TESTING=1 \
    -DSCORE_COVERAGE=1 \
    -DSCORE_TESTING_GPU_LOCK=OFF \
    -DSCORE_PCH=1 \
    -DCMAKE_UNITY_BUILD=1 \
    -DSCORE_COMPILE_JOBS="$regular" \
    -DSCORE_HEAVY_COMPILE_JOBS=2 \
    -DSCORE_DYNAMIC_PLUGINS=1 \
    "${link_flags[@]}" ${CMAKEFLAGS:-} || exit 1

  # Cap all Ninja work, including links and generators outside the compile pools.
  if [[ -n ${CWK_NINJA:-} ]]; then
    # Each batched edge uses one compilation slot. Keep the original graph
    # for local builds and regenerate the batch graph after each configure.
    python3 ../ci/coverage.ninja.py "$CWK_NINJA" || exit 1
    if [[ -n ${CWK_GCOV_CACHE:-} ]]; then
      # Direct hits verify all previously read files, but a *new* header can
      # also affect __has_include or shadow a lower-priority include. Include
      # checkout, add-on, configured header and system path inventories.
      CWK_GCOV_NAMESPACE=$(
        set -o pipefail
        { find ../src ../tests ../3rdparty /usr/include -name .git -prune -o ! -type d -printf '%p:%l\0' &&
          find . -type f -name '*.h*' -print0; } | LC_ALL=C sort -z | sha256sum
      ) || exit 1
      export CWK_GCOV_NAMESPACE
    fi
    local rc=0
    if [[ -n ${GITHUB_ACTIONS:-} ]]; then
      python3 ../ci/coverage.profile.py --jobs "$jobs" "${RUNNER_TEMP:?}/compile-profile" || rc=$?
    else
      ninja -f cwk.ninja -j"$jobs" || rc=$?
    fi
    if [[ ${SCORE_COVERAGE_CCACHE:-} == 1 && -s ${CCACHE_STATSLOG:-} ]]; then
      ccache --show-log-stats | tee "${CCACHE_STATSLOG}.txt" || true
      du -sh "${CCACHE_DIR:?}" || true
      if [[ -n ${GITHUB_ACTIONS:-} ]]; then
        cp "${CCACHE_STATSLOG}.txt" "$RUNNER_TEMP/compile-profile/ccache.txt" || true
      fi
    fi
    if [[ -n ${CWK_GCOV_CACHE:-} && -d $CWK_GCOV_CACHE ]]; then
      du -sh "$CWK_GCOV_CACHE" || true
    fi
    "$CWK_NINJA" --report || exit 1
    exit "$rc"
  fi
  cmake --build . --parallel "$jobs" || exit 1
)

rm -f coverage.json coverage.json.tmp
if [[ ${1:-all} != test ]]; then
  build_coverage || exit 1
  if [[ ${1:-all} == build ]]; then exit 0; fi
fi

# Run the instrumented ctest suite. Software GL (llvmpipe), dummy audio, and a
# virtual X display (xvfb) so the GUI-labelled tests run too; the gfx harnesses
# that need an OSC corpus/oscsend skip themselves (SKIP_RETURN_CODE 77). The
# coverage is collected even if a test fails: the job then fails at the end, once
# the report is written.
export LIBGL_ALWAYS_SOFTWARE=1
export SCORE_AUDIO_BACKEND=dummy
export ASAN_OPTIONS=detect_leaks=0
export SCORE_TEST_NO_SANDBOX=1

failed_passes=()
pass_result() {
  [ "$2" -eq 0 ] || failed_passes+=("$1 (exit code $2)")
}

# >>> software Vulkan (lavapipe)
# The container has no GPU: lavapipe is the one Vulkan driver the loader may
# pick, so it never tries the hardware drivers mesa-vulkan-drivers installs
# next to it, and no implicit layer (Mesa's device-select) wraps the device.
# OpenGL stays on llvmpipe, which is all GLX has under Xvfb.
export VK_LOADER_DRIVERS_SELECT='lvp*'
export VK_LOADER_LAYERS_DISABLE='~implicit~'
export GALLIUM_DRIVER=llvmpipe
vulkaninfo --summary 2>&1 | sed -n '/^Devices:/,$p' || true
# <<< software Vulkan (lavapipe)

# >>> validation audio plug-ins
# Where the process sweeps find the plug-ins they run the CLAP, LV2, VST 2 and
# VST 3 hosts with: <dir>/{clap,lv2,vst,vst3}, as the dpf-plugins-* and
# lv2-examples packages install them (ci/coverage.deps.sh). A missing one is
# skipped by the sweeps, which is what the warning is for.
export SCORE_VALIDATION_PLUGINS="${SCORE_VALIDATION_PLUGINS:-/usr/lib}"
for p in clap/MaFreeverb.clap clap/Kars.clap \
         vst/MaFreeverb-vst.so vst/Kars-vst.so \
         vst3/MaFreeverb.vst3 vst3/Kars.vst3 \
         lv2/MaFreeverb.lv2 lv2/Kars.lv2 lv2/eg-amp.lv2 lv2/eg-midigate.lv2; do
  [ -e "$SCORE_VALIDATION_PLUGINS/$p" ] \
    || echo "::warning::validation plug-in $SCORE_VALIDATION_PLUGINS/$p is missing; the process sweeps skip it."
done
# <<< validation audio plug-ins

# >>> shader sweeps against the user library
# The test_integration_shader_sweep_* harnesses render every shader of the
# library in SCORE_SHADER_LIBRARY_DIR and diff the failures against the
# baseline of the backend they run on,
# tests/testdata/shader_sweep_baseline_<kind>_<api>-<device>.txt. The library
# is the head of its default branch, whose commit is printed: a sweep that
# goes red on a library change is refreshed with the baselines it needs. The
# library has no raster or geometry shader: test_integration_shader_sweep_raster
# and _csfgeometry sweep tests/gfx/corpus instead.
# They run once on OpenGL (llvmpipe) and once on Vulkan (lavapipe), and in a
# ctest pass of their own: test_integration_object_csf_sweep reads
# the same variable as a csf-testers corpus, and handed the whole library it
# would render two thousand shaders twice over, one process each. A sweep is
# one test that renders the whole library on a software rasteriser, hence its
# own timeout.
sweep_library="$PWD/build/score-user-library"
fetch_sweep_library() {
  if [ ! -d "$sweep_library/.git" ]; then
    git clone --depth 1 https://github.com/ossia/score-user-library.git "$sweep_library"
  else
    # A workspace kept from an earlier run: move it to the current head
    git -C "$sweep_library" fetch --depth 1 origin HEAD \
      && git -C "$sweep_library" checkout --detach --force FETCH_HEAD
  fi
}
sweep_library_ready=0
for delay in 10 30 0; do
  fetch_sweep_library && sweep_library_ready=1 && break
  sleep "$delay"
done
git -C "$sweep_library" log -1 --format='score-user-library at %H (%cs, %s)' || true
sweep_tests='^test_integration_shader_sweep_'
# <<< shader sweeps against the user library
media_tests='^(Media_|test_integration_pipewire_(video_output|gst_matrix)$)'

# >>> main tests
# The tests labelled "timing" play or measure real time: they run one by one,
# on CPUs that the others leave to them. A test takes up to 3 GB.
read -r cpu_list mem_kb < <(python3 ci/test-resources.py)
IFS=, read -r -a cpu_ids <<< "${cpu_list:-}"
cpus=${#cpu_ids[@]}
timing_cpus=4
main_cpus=$((cpus - timing_cpus))
test_jobs=$((${mem_kb:-0} / (3 * 1024 * 1024) - 1))
[ "$test_jobs" -le "$main_cpus" ] || test_jobs=$main_cpus
echo "Available to the tests: ${cpus} CPUs, $((${mem_kb:-0} / 1024)) MB"
run_main_tests() {
  cd build && "$@" xvfb-run -a ctest --output-on-failure --no-tests=error --timeout 240 \
    -E "$sweep_tests|$media_tests" "${ctest_args[@]}"
}
if [ "$main_cpus" -ge 4 ] && [ "$test_jobs" -ge 2 ]; then
  echo "Running ${test_jobs} tests at once, and those of timing on ${timing_cpus} CPUs"
  main_ids=$(IFS=,; echo "${cpu_ids[*]:timing_cpus}")
  timing_ids=$(IFS=,; echo "${cpu_ids[*]:0:timing_cpus}")
  timing_log=$(mktemp)
  ( ctest_args=(-L '^timing$'); run_main_tests taskset -c "$timing_ids" ) > "$timing_log" 2>&1 &
  timing_pid=$!
  ( ctest_args=(-LE '^timing$' -j "$test_jobs"); run_main_tests taskset -c "$main_ids" )
  pass_result "main tests" $?
  wait "$timing_pid"
  pass_result "timing tests" $?
  cat "$timing_log"
else
  ( ctest_args=(); run_main_tests env )
  pass_result "main tests" $?
fi
# <<< main tests

# >>> media tests
# The tests that need a PipeWire session, in a pass of their own: the rest of
# the suite does not see it.
(
  with_pipewire="$PWD/ci/with-pipewire.sh"
  cd build || exit 1
  "$with_pipewire" xvfb-run -a ctest --output-on-failure --no-tests=error --timeout 240 -R "$media_tests"
)
pass_result "media tests" $?
# <<< media tests

# >>> shader sweeps against the user library
if [ "$sweep_library_ready" = 1 ] && [ -d "$sweep_library/Presets" ]; then
  for backend in opengl vulkan; do
    (
      cd build || exit 1
      QSG_RHI_BACKEND=$backend SCORE_SHADER_LIBRARY_DIR="$sweep_library" \
        xvfb-run -a ctest --output-on-failure --no-tests=error --timeout 1800 -R "$sweep_tests"
    )
    pass_result "shader sweeps on $backend" $?
  done
else
  echo "score-user-library could not be fetched or has no Presets; the shader sweeps did not run."
  pass_result "fetching the library of the shader sweeps" 1
fi
# <<< shader sweeps against the user library

# gcov data (.gcno/.gcda) live under build/; report source paths relative to the
# repo root so Coveralls can match them against tracked files.
# --filter 'src/' scopes the report to our tree. --exclude drops Catch2 (its
# amalgamated build records 'src/catch2/...' sources with no 3rdparty in the path,
# so it slips past --filter). The two ignore flags let a single unprocessable
# object be skipped instead of aborting the whole run: some vendored objects (e.g.
# score-addon-onnx) emit gcov output gcovr can't execute against or parse.
gcovr \
  -j "$((cpus > 0 ? cpus : 1))" \
  --root . \
  build \
  --filter 'src/' \
  --exclude '.*/3rdparty/.*' \
  --exclude '.*catch2.*' \
  --gcov-ignore-errors=all \
  --gcov-ignore-parse-errors=all \
  --gcov-executable "$GCOV" \
  --exclude-throw-branches \
  --exclude-unreachable-branches \
  --print-summary \
  --coveralls-pretty --output coverage.json.tmp
gcovr_rc=$?
if [ "$gcovr_rc" -ne 0 ] || [ ! -s coverage.json.tmp ]; then
  echo "::error::no coverage report (gcovr returned $gcovr_rc)"
  exit 1
fi
mv coverage.json.tmp coverage.json

if [ "${#failed_passes[@]}" -ne 0 ]; then
  for p in "${failed_passes[@]}"; do
    echo "::error::$p failed"
  done
  exit 1
fi
