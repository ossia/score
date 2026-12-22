#!/usr/bin/env bash
# Render-regression sweep: render each object on every graphics API of the
# machine and record whether it gives a frame without crashing. Run from the
# build root.
#
#   tests/integration/render-sweep.sh [name-filter]
#
# For each object (optionally filtered), invokes ObjectGallery --render once per
# backend, isolated in its own process so a render-path crash is attributed to
# that object/backend. Exit codes: 0 = rendered ok, 3 = no texture output
# (skipped, unless it failed on another backend), anything else / signal /
# timeout = render failure.
#
# common/gallery-backends.sh chooses the backends: SCORE_SWEEP_BACKENDS.
#
# Exit 77 (ctest SKIP) when the gallery binary or a display is unavailable, or
# the filter selects nothing that renders; exit 1 when any object failed on any
# backend, or a sweep without filter rendered nothing on one of them.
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

. "$(cd "$(dirname "$0")" && pwd)/common/gallery-backends.sh"

DISPLAY="$DISP" SCORE_AUDIO_BACKEND=dummy SCORE_SANITIZE_SKIP_CHECKS=1 \
  with_timeout 120 "$GALLERY" --list "$FILTER" >"$CFG/list" 2>"$CFG/log"
rc=$?
[ "$rc" = 0 ] || { echo "ObjectGallery --list failed ($rc)"; tail -n 15 "$CFG/log"; exit 1; }

NAMES=(); UUIDS=()
while IFS= read -r line; do
  uuid="${line##* }"
  name="${line% *}"
  NAMES+=("${name%"${name##*[! ]}"}"); UUIDS+=("$uuid")
done < <(grep -aE ' [0-9a-f-]{36}$' "$CFG/list")
count="$(sed -nE 's/^([0-9]+) objects\.$/\1/p' "$CFG/list")"
[ "$count" = "${#NAMES[@]}" ] \
  || { echo "ObjectGallery --list announces ${count:-no} objects and names ${#NAMES[@]}"; exit 1; }
if [ "$count" = 0 ]; then
  [ -n "$FILTER" ] && { echo "SKIP: no object matches $FILTER"; exit 77; }
  echo "ObjectGallery --list found no object"
  exit 1
fi

echo "Sweeping ${#NAMES[@]} objects on ${BACKENDS[*]}..."
ok=0; skip=0; failed=0
rendered=" "
for i in "${!NAMES[@]}"; do
  line=""; result=ok
  for backend in "${BACKENDS[@]}"; do
    run_gallery "$backend" --render "${UUIDS[$i]}"
    line+="$(printf ' %s=%-10s' "$backend" "$TAG")"
    case "$TAG" in
      OK) rendered+="$backend " ;;
      skip) [ "$result" = failed ] || result=skip ;;
      *) result=failed
         echo "--- ${NAMES[$i]} on $backend: $TAG"
         grep -avE 'scan|^$' "$CFG/log" | tail -n 15 ;;
    esac
  done
  printf '%-42s%s\n' "${NAMES[$i]}" "$line"
  case "$result" in
    ok) ok=$((ok+1)) ;;
    skip) skip=$((skip+1)) ;;
    failed) failed=$((failed+1)) ;;
  esac
done
echo "---"
echo "ok=$ok skip=$skip failed=$failed"
[ "$failed" = 0 ] || exit 1
for backend in "${BACKENDS[@]}"; do
  case "$rendered" in *" $backend "*) continue ;; esac
  [ -n "$FILTER" ] && { echo "SKIP: nothing rendered on $backend"; exit 77; }
  echo "Nothing rendered on $backend"
  exit 1
done
