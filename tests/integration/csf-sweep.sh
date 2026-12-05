#!/usr/bin/env bash
# CSF / ISF shader render-regression: load every shader tester into its process
# and render it on every backend of the machine (on Linux llvmpipe and the GPU
# via X11, elsewhere the platform default), recording whether it compiles and
# renders without crashing.
#
#   tests/integration/csf-sweep.sh [corpus-dir]     (run from the build root)
#
# Default corpus: the csf-testers/ folder of the csf-examples package. Pass a
# directory to sweep any set of .fs/.frag/.glsl/.cs/.comp/.csf shaders.
#
# Per file, ObjectGallery --shader is invoked once per backend, isolated in its
# own process so a shader compile-failure or render crash is attributed to that
# file/backend. Exit 0 = ok, 3 = no texture output (skipped), 5 = unsupported,
# anything else / signal / timeout = failure.
#
# Exit 77 (ctest SKIP) when the gallery binary, a display or the corpus is
# unavailable; exit 1 when any shader failed on either backend.
set -u
GALLERY="${OBJECT_GALLERY:-tests/integration/ObjectGallery}"
CORPUS="${1:-${SCORE_SHADER_LIBRARY_DIR:-${SCORE_PACKAGES_DIR:-$HOME/Documents/ossia/score/packages}/csf-examples/csf-testers}}"
DISP="${DISPLAY:-:0}"
SECS=1

[ -x "$GALLERY" ] || { echo "SKIP: no ObjectGallery at $GALLERY"; exit 77; }
[ -d "$CORPUS" ] || { echo "SKIP: no shader corpus at $CORPUS (set SCORE_SHADER_LIBRARY_DIR)"; exit 77; }
command -v xdpyinfo >/dev/null 2>&1 && ! xdpyinfo -display "$DISP" >/dev/null 2>&1 \
  && { echo "SKIP: no X display at $DISP"; exit 77; }

if command -v timeout >/dev/null 2>&1; then
  with_timeout() { timeout "$@"; }
elif command -v gtimeout >/dev/null 2>&1; then
  with_timeout() { gtimeout "$@"; }
else
  with_timeout() { perl -e 'alarm shift; exec @ARGV or exit 127' "$@"; }
fi

run() { # file backend_env...
  local file="$1"; shift
  with_timeout 40 env DISPLAY="$DISP" SCORE_AUDIO_BACKEND=dummy SCORE_SANITIZE_SKIP_CHECKS=1 "$@" \
    "$GALLERY" --shader "$file" --seconds "$SECS" >/dev/null 2>&1
}

FILES=()
while IFS= read -r f; do FILES+=("$f"); done < <(find "$CORPUS" -type f \
  \( -name '*.fs' -o -name '*.frag' -o -name '*.glsl' \
     -o -name '*.cs' -o -name '*.comp' -o -name '*.csf' \) | sort)

[ "${#FILES[@]}" -gt 0 ] || { echo "SKIP: no shaders found under $CORPUS"; exit 77; }
if [ "$(uname -s)" = Linux ]; then
  SW_NAME=llvmpipe; HW_NAME=nvidia
  echo "Rendering ${#FILES[@]} shaders from $CORPUS on llvmpipe + NVIDIA(X11)..."
else
  SW_NAME=""; HW_NAME=default
  echo "Rendering ${#FILES[@]} shaders from $CORPUS on the default backend..."
fi
# Two separate passes: mixing software (llvmpipe) and the NVIDIA driver on the
# same X server back-to-back leaves GL state that breaks the next context, so
# run every file on one backend, then every file on the other.
SW=(); HW=()
for f in "${FILES[@]}"; do
  if [ -n "$SW_NAME" ]; then run "$f" LIBGL_ALWAYS_SOFTWARE=1 GALLIUM_DRIVER=llvmpipe; SW+=($?); else SW+=(0); fi
done
for f in "${FILES[@]}"; do run "$f"; HW+=($?); done

fail_sw=0; fail_hw=0; ok=0; skip=0
i=0
for f in "${FILES[@]}"; do
  sw=${SW[$i]}; hw=${HW[$i]}; i=$((i+1))
  s=OK; [ "$sw" = 3 ] && s=skip; [ "$sw" = 5 ] && s=unsup
  [ "$sw" != 0 ] && [ "$sw" != 3 ] && [ "$sw" != 5 ] && { s="FAIL($sw)"; fail_sw=$((fail_sw+1)); }
  h=OK; [ "$hw" = 3 ] && h=skip; [ "$hw" = 5 ] && h=unsup
  [ "$hw" != 0 ] && [ "$hw" != 3 ] && [ "$hw" != 5 ] && { h="FAIL($hw)"; fail_hw=$((fail_hw+1)); }
  [ "$sw" = 0 ] && [ "$hw" = 0 ] && ok=$((ok+1))
  { [ "$sw" = 3 ] || [ "$hw" = 3 ]; } && skip=$((skip+1))
  [ "$s" = OK ] && [ "$h" = OK ] && continue
  if [ -n "$SW_NAME" ]; then
    printf "%-46s %s=%-9s %s=%-9s\n" "$(basename "$f")" "$SW_NAME" "$s" "$HW_NAME" "$h"
  else
    printf "%-46s %s=%-9s\n" "$(basename "$f")" "$HW_NAME" "$h"
  fi
done
echo "---"
if [ -n "$SW_NAME" ]; then
  echo "rendered-ok(both)=$ok  skipped=$skip  failures: $SW_NAME=$fail_sw $HW_NAME=$fail_hw  (of ${#FILES[@]})"
else
  echo "rendered-ok=$ok  skipped=$skip  failures: $HW_NAME=$fail_hw  (of ${#FILES[@]})"
fi
[ "$fail_sw" = 0 ] && [ "$fail_hw" = 0 ]
