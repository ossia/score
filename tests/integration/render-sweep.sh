#!/usr/bin/env bash
# Render-regression sweep: render each object on every backend of the machine
# and record whether it renders without crashing. Run from the build root.
#
#   tests/integration/render-sweep.sh [name-filter]
#
# For each object (optionally filtered), invokes ObjectGallery --render once per
# backend, isolated in its own process so a render-path crash is attributed to
# that object/backend. Exit codes: 0 = rendered ok, 3 = no texture output
# (skipped), anything else / signal / timeout = render failure.
#
# Exit 77 (ctest SKIP) when the gallery binary or a display is unavailable;
# exit 1 when any object crashed on either backend.
set -u
GALLERY="${OBJECT_GALLERY:-tests/integration/ObjectGallery}"
FILTER="${1:-}"
SECS=1
DISP="${DISPLAY:-:0}"

[ -x "$GALLERY" ] || { echo "SKIP: no ObjectGallery at $GALLERY"; exit 77; }
command -v xdpyinfo >/dev/null 2>&1 && ! xdpyinfo -display "$DISP" >/dev/null 2>&1 \
  && { echo "SKIP: no X display at $DISP"; exit 77; }

. "$(cd "$(dirname "$0")" && pwd)/common/hermetic-config.sh"
CFG="$(mktemp -d "${TMPDIR:-/tmp}/render-sweep.XXXXXX")" || exit 4
trap 'rm -rf "$CFG"' EXIT
write_score_config "$CFG" || { echo "cannot write $CFG/ossia/score.conf"; exit 4; }
export XDG_CONFIG_HOME="$CFG" SCORE_CUSTOM_APP_SETTINGS_PATH="$CFG" \
       SCORE_CUSTOM_APP_LIBRARY_PATH="$CFG/library"

if command -v timeout >/dev/null 2>&1; then
  with_timeout() { timeout "$@"; }
elif command -v gtimeout >/dev/null 2>&1; then
  with_timeout() { gtimeout "$@"; }
else
  with_timeout() { perl -e 'alarm shift; exec @ARGV or exit 127' "$@"; }
fi

# SCORE_SANITIZE_SKIP_CHECKS suppresses the package manager's first-run
# "download the user library?" modal, which is armed by a 1 s single-shot timer
# and so only reaches objects whose render outlives that. Without it the
# resulting QDialog::exec() reads as CRASH(124) against whichever object
# happened to be slow.
#
# Backends: on Linux software (llvmpipe) and the machine's real GPU via X11,
# elsewhere the platform default.
run_one() { # name backend_env...
  local name="$1"; shift
  local out
  # `env` is required: bash decides assignment-prefix status at parse time, so
  # the per-backend VAR=VALUE words coming from "$@" would be taken as the
  # command name (exit 127) rather than as environment.
  out=$(with_timeout 40 env DISPLAY="$DISP" SCORE_AUDIO_BACKEND=dummy SCORE_SANITIZE_SKIP_CHECKS=1 "$@" \
    "$GALLERY" --render "$name" --seconds "$SECS" 2>/dev/null)
  local rc=$?
  printf '%s\n' "$out" | grep '^RENDER'
  return $rc
}

NAMES=()
while IFS= read -r n; do NAMES+=("$n"); done < <(DISPLAY="$DISP" SCORE_AUDIO_BACKEND=dummy SCORE_SANITIZE_SKIP_CHECKS=1 "$GALLERY" --list "$FILTER" 2>/dev/null \
                       | sed -n 's/  *[0-9a-f-]\{36\}$//p' | sed 's/ *$//' | sort -u)
[ "${#NAMES[@]}" -gt 0 ] || { echo "SKIP: --list enumerated no objects (plug-ins not discovered?)"; exit 77; }
if [ "$(uname -s)" = Linux ]; then
  SW_NAME=llvmpipe; HW_NAME=nvidia
  echo "Sweeping ${#NAMES[@]} objects on llvmpipe + NVIDIA(X11)..."
else
  SW_NAME=""; HW_NAME=default
  echo "Sweeping ${#NAMES[@]} objects on the default backend..."
fi
crash_sw=0; crash_hw=0; ok=0; skip=0
for name in "${NAMES[@]}"; do
  [ -z "$name" ] && continue
  sw=0
  [ -n "$SW_NAME" ] && { run_one "$name" LIBGL_ALWAYS_SOFTWARE=1 GALLIUM_DRIVER=llvmpipe >/dev/null; sw=$?; }
  run_one "$name" >/dev/null; hw=$?
  tag_sw=OK; [ "$sw" = 3 ] && tag_sw=skip; [ "$sw" != 0 ] && [ "$sw" != 3 ] && { tag_sw="CRASH($sw)"; crash_sw=$((crash_sw+1)); }
  tag_hw=OK; [ "$hw" = 3 ] && tag_hw=skip; [ "$hw" != 0 ] && [ "$hw" != 3 ] && { tag_hw="CRASH($hw)"; crash_hw=$((crash_hw+1)); }
  [ "$sw" = 0 ] && [ "$hw" = 0 ] && ok=$((ok+1))
  { [ "$sw" = 3 ] || [ "$hw" = 3 ]; } && skip=$((skip+1))
  if [ -n "$SW_NAME" ]; then
    printf "%-42s %s=%-10s %s=%-10s\n" "$name" "$SW_NAME" "$tag_sw" "$HW_NAME" "$tag_hw"
  else
    printf "%-42s %s=%-10s\n" "$name" "$HW_NAME" "$tag_hw"
  fi
done
echo "---"
if [ -n "$SW_NAME" ]; then
  echo "ok=$ok skip=$skip  crashes: $SW_NAME=$crash_sw $HW_NAME=$crash_hw"
else
  echo "ok=$ok skip=$skip  crashes: $HW_NAME=$crash_hw"
fi
[ "$crash_sw" = 0 ] && [ "$crash_hw" = 0 ]
