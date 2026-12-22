#!/usr/bin/env bash
# CSF / ISF shader render-regression: load every shader tester into its process
# and render it on every backend of the machine (common/gallery-backends.sh),
# recording whether it compiles and gives a frame without crashing.
#
#   tests/integration/csf-sweep.sh [corpus-dir]     (run from the build root)
#
# Corpus: the directory given, else SCORE_SHADER_LIBRARY_DIR, else the
# csf-testers/ folder of the csf-examples package under SCORE_PACKAGES_DIR; any
# set of .fs/.frag/.glsl/.cs/.comp/.csf shaders. Skips when none is named.
#
# Per file, ObjectGallery --shader is invoked once per backend, isolated in its
# own process so a shader compile-failure or render crash is attributed to that
# file/backend.
#
# Exit 77 (ctest SKIP) when the gallery binary, a display or the corpus is
# unavailable; exit 1 when any shader failed on any backend, or none rendered
# on one of them.
set -u
GALLERY="${OBJECT_GALLERY:-tests/integration/ObjectGallery}"
CORPUS="${1:-${SCORE_SHADER_LIBRARY_DIR:-${SCORE_PACKAGES_DIR:+$SCORE_PACKAGES_DIR/csf-examples/csf-testers}}}"
DISP="${DISPLAY:-:0}"
SECS=1

[ -x "$GALLERY" ] || { echo "SKIP: no ObjectGallery at $GALLERY"; exit 77; }
[ -n "$CORPUS" ] || { echo "SKIP: no shader corpus: pass its directory, or set SCORE_SHADER_LIBRARY_DIR to it, or SCORE_PACKAGES_DIR to the packages directory that holds csf-examples"; exit 77; }
[ -d "$CORPUS" ] || { echo "SKIP: no shader corpus at $CORPUS (set SCORE_SHADER_LIBRARY_DIR)"; exit 77; }
command -v xdpyinfo >/dev/null 2>&1 && ! xdpyinfo -display "$DISP" >/dev/null 2>&1 \
  && { echo "SKIP: no X display at $DISP"; exit 77; }

. "$(cd "$(dirname "$0")" && pwd)/common/hermetic-config.sh"
CFG="$(mktemp -d "${TMPDIR:-/tmp}/csf-sweep.XXXXXX")" || exit 4
trap 'rm -rf "$CFG"' EXIT
write_score_config "$CFG" || { echo "cannot write $CFG/ossia/score.conf"; exit 4; }
export XDG_CONFIG_HOME="$CFG" SCORE_CUSTOM_APP_SETTINGS_PATH="$CFG" \
       SCORE_CUSTOM_APP_LIBRARY_PATH="$CFG/library"

. "$(cd "$(dirname "$0")" && pwd)/common/gallery-backends.sh"

FILES=()
while IFS= read -r f; do FILES+=("$f"); done < <(find "$CORPUS" -type f \
  \( -name '*.fs' -o -name '*.frag' -o -name '*.glsl' \
     -o -name '*.cs' -o -name '*.comp' -o -name '*.csf' \) | sort)

[ "${#FILES[@]}" -gt 0 ] || { echo "SKIP: no shaders found under $CORPUS"; exit 77; }
echo "Rendering ${#FILES[@]} shaders from $CORPUS on ${BACKENDS[*]}..."
# One pass per backend: mixing software (llvmpipe) and the NVIDIA driver on the
# same X server back-to-back leaves GL state that breaks the next context.
total=0
for backend in "${BACKENDS[@]}"; do
  ok=0; skip=0; failed=0
  for f in "${FILES[@]}"; do
    run_gallery "$backend" --shader "$f"
    case "$TAG" in
      OK) ok=$((ok+1)); continue ;;
      skip|unsup) skip=$((skip+1)) ;;
      *) failed=$((failed+1))
         grep -avE 'scan|^$' "$CFG/log" | tail -n 15 ;;
    esac
    printf '%-46s %s=%s\n' "$(basename "$f")" "$backend" "$TAG"
  done
  echo "--- $backend: ok=$ok skipped=$skip failed=$failed (of ${#FILES[@]})"
  total=$((total+failed))
  [ "$ok" -gt 0 ] || { echo "Nothing rendered on $backend"; total=$((total+1)); }
done
[ "$total" = 0 ]
