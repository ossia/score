#!/usr/bin/env bash
# Regression test for the render-teardown crash fixes:
#   * ~offscreen_device must synchronously release the output's RenderList and
#     the double-owned node before the QRhi dies.
#   * a queued timer tick must not fire on a freed TimerClock.
#
# Recipe (modeled on csf-sweep.sh): boot the full ossia-score with an offscreen
# window device, render a solid-color ISF shader scene, grab a frame to prove
# rendering actually happened, then /stop + /exit and assert the process exit
# code is 0. A regression shows up as SIGSEGV or an ASAN heap-use-after-free
# (exit 139 / 1).
#
#   tests/integration/offscreen-teardown-regression.sh [build-js] [llvmpipe|nvidia]
#
# The whole app run is serialized through /tmp/score-harness.lock because the
# scene scripts save into /tmp/score-tests-scene and this run into a fixed $OUT.
# Exit codes: 0 = pass, 1 = teardown
# regression (non-zero app exit), 2 = no render happened (cannot conclude),
# 77 = missing prerequisites (skip).
set -u

HERE="$(cd "$(dirname "$0")" && pwd)"
SRCROOT="$(cd "$HERE/../.." && pwd)"
. "$HERE/common/control-ports.sh"
. "$HERE/common/hermetic-config.sh"
BIN="${SCORE_BIN:-${OSSIA_SCORE:-$SRCROOT/build-sanitizers/ossia-score}}"
# The scene must come from the tests-scene builder: a live-edit-style scene
# does not connect to the offscreen device (see the backend note below). The
# corpus is out-of-repo, provisioned like the other sweep scripts here.

# Resolve the tests-scene corpus: an explicit variable wins, then a checkout of
# the csf-examples package next to or inside the repo, then SCORE_PACKAGES_DIR.
# Never the library of whoever runs this: nothing is printed when none of them
# exists, and every caller SKIPs then.
_resolve_scene_scripts() {
  local root="$1" tail="$2" c
  for c in "$root/../csf-examples/$tail" \
           "$root/packages/csf-examples/$tail" \
           "${SCORE_PACKAGES_DIR:+$SCORE_PACKAGES_DIR/csf-examples/$tail}"; do
    [ -n "$c" ] && [ -d "$c" ] && { printf '%s' "$c"; return 0; }
  done
  return 1
}

SCRIPTS="${SCRIPTS:-$(_resolve_scene_scripts "$SRCROOT" "csf-testers/tests-scene/scripts")}"
JS="${1:-${SCRIPTS:+$SCRIPTS/build-isf-solid-color.js}}"
BACKEND="${2:-llvmpipe}"

if [ -z "${DISPLAY:-}" ]; then
  for d in 99 98 97; do
    if command -v Xvfb >/dev/null 2>&1; then Xvfb ":$d" -screen 0 1280x720x24 >/dev/null 2>&1 &
    elif command -v Xephyr >/dev/null 2>&1; then Xephyr ":$d" -screen 1280x720 -ac -noreset >/dev/null 2>&1 &
    else break; fi
    OWN_X=$!; sleep 3
    if DISPLAY=":$d" xdpyinfo >/dev/null 2>&1; then
      export DISPLAY=":$d"; trap 'kill "$OWN_X" 2>/dev/null' EXIT; break
    fi
    kill "$OWN_X" 2>/dev/null
  done
fi
[ -n "${DISPLAY:-}" ] || { echo "SKIP: no X server (offscreen is not a fallback: no GL)"; exit 77; }

command -v oscsend >/dev/null || { echo "SKIP: oscsend not found"; exit 77; }
command -v python3 >/dev/null || { echo "SKIP: python3 not found"; exit 77; }
[ -x "$BIN" ] || { echo "SKIP: $BIN not built"; exit 77; }
[ -n "$JS" ] || { echo "SKIP: no tests-scene corpus: set SCRIPTS to its scripts directory, or SCORE_PACKAGES_DIR to the packages directory that holds csf-examples"; exit 77; }
[ -f "$JS" ] || { echo "SKIP: script $JS not found"; exit 77; }

OUT=/tmp/verify/offscreen-teardown-regression
mkdir -p "$OUT"
PNG="$OUT/frame.png"
LOG="$OUT/run.log"
rm -f "$PNG" "$LOG"

# Its own settings, with the library the scene script belongs to. A previous
# crash leaves the failsafe bit set, which changes startup behavior:
# write_score_config removes the one of this directory.
CFG="$OUT/config-home"
write_score_config "$CFG" "" "${SCORE_LIBRARY_ROOT:-$(cd "$(dirname "$JS")/../../../../.." && pwd)}" \
  || { echo "FAIL: cannot write $CFG/ossia/score.conf"; exit 1; }

COMMON=(XDG_CONFIG_HOME="$CFG" SCORE_AUDIO_BACKEND=dummy SCORE_DISABLE_AUDIOPLUGINS=1
        SCORE_FORCE_OFFSCREEN_WINDOW=Window)
ASAN="detect_leaks=0:abort_on_error=0:halt_on_error=1:handle_segv=1:detect_odr_violation=0:protect_shadow_gap=0"
case "$BACKEND" in
  nvidia) BE=(env DISPLAY="${DISPLAY:-:0}" QT_QPA_PLATFORM=xcb __GLX_VENDOR_LIBRARY_NAME=nvidia) ;;
  # llvmpipe must not see an inherited DISPLAY (e.g. from a ctest run that set
  # one for GUI tests): offscreen+GLX-on-NVIDIA breaks texture creation.
  # A real X server with xcb, not QT_QPA_PLATFORM=offscreen. Offscreen has no
  # GL (Qt's offscreen integration is GLX-only), so QRhi falls back to the Null
  # backend, which draws nothing: the "grab a frame to prove rendering
  # happened" step would pass on a constant colour and the teardown assertion
  # after it would never be reached on a real render.
  #
  # SCORE_FORCE_OFFSCREEN_WINDOW is kept: the offscreen device is what this test
  # is about, and it renders correctly on a real GL context -- the grab comes
  # back magenta, which is what the shader draws. (A scene built the way the
  # live-edit scenarios build theirs does not connect to the offscreen device;
  # that is a separate, unexplained difference between the two scene builders,
  # not a fault in the device.)
  *)      BE=(env QT_QPA_PLATFORM=xcb SCORE_SANITIZE_SKIP_CHECKS=1 LIBGL_ALWAYS_SOFTWARE=1 GALLIUM_DRIVER=llvmpipe) ;;
esac

rc=125
(
  flock -w 240 9 || { echo "LOCK-TIMEOUT on /tmp/score-harness.lock"; exit 4; }
  pick_control_ports || exit 4

  # Helper: poll-grab a frame (ASAN startup time varies), then stop + exit.
  ( for _ in $(seq 1 18); do
      sleep 2
      oscsend 127.0.0.1 "$OSC" /script s "Score.device('Window').grabTo('$PNG')" 2>/dev/null
      [ -s "$PNG" ] && break
    done
    sleep 0.5; oscsend 127.0.0.1 "$OSC" /script s "Score.stop()"; sleep 0.5; oscsend 127.0.0.1 "$OSC" /exit s force ) \
    >/dev/null 2>&1 &

  env "${COMMON[@]}" SCORE_LOCAL_OSC_PORT="$OSC" SCORE_LOCAL_WS_PORT="$WS" \
    ASAN_OPTIONS="$ASAN" "${BE[@]}" \
    timeout 90 "$BIN" --no-gui --no-restore --script "$JS" --wait 1 --autoplay \
    >"$LOG" 2>&1
  rc=$?
  wait 2>/dev/null
  exit $rc
) 9>/tmp/score-harness.lock
rc=$?

if [ ! -s "$PNG" ]; then
  # Every prerequisite was present, so a missing frame is a finding of its
  # own, not a skip: exit 2 as the header promises (ctest maps only 77 to
  # SKIP, so this stays red instead of silently green).
  echo "NORENDER: no frame was grabbed (rc=$rc) — cannot conclude on teardown; see $LOG"
  exit 2
fi

if [ "$rc" -ne 0 ]; then
  echo "FAIL: rendered OK but teardown exited $rc (expected 0; 139 = the"
  echo "      pre-fix offscreen-output / TimerClock use-after-free). Log: $LOG"
  tail -n 30 "$LOG"
  exit 1
fi

echo "PASS: render + /stop + /exit completed with exit code 0 ($PNG)"
exit 0
