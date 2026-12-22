# Sourced by the sweeps that run ObjectGallery once per case and backend.
# Expects GALLERY, DISP, SECS and CFG, a writable directory.
#
# BACKENDS, on Linux: OpenGL on llvmpipe, OpenGL on the GPU when the machine and
# the display have one, Vulkan. Elsewhere the platform default.
# SCORE_SWEEP_BACKENDS names the ones to run, among "llvmpipe opengl vulkan
# default".
#
# run_gallery <backend> <ObjectGallery arguments...>
#   Sets TAG to OK, skip (no texture output), unsup (unsupported file), NOFRAME,
#   WRONG-API (score rendered with another API than the one asked for) or
#   CRASH(status), and leaves the output in $CFG/log.

if command -v timeout >/dev/null 2>&1; then
  with_timeout() { timeout "$@"; }
elif command -v gtimeout >/dev/null 2>&1; then
  with_timeout() { gtimeout "$@"; }
else
  with_timeout() { perl -e 'alarm shift; exec @ARGV or exit 127' "$@"; }
fi

if [ -n "${SCORE_SWEEP_BACKENDS:-}" ]; then
  read -r -a BACKENDS <<< "$SCORE_SWEEP_BACKENDS"
  [ "${#BACKENDS[@]}" -gt 0 ] || { echo "SCORE_SWEEP_BACKENDS names no backend"; exit 4; }
  for b in "${BACKENDS[@]}"; do
    case "$b" in
      llvmpipe|opengl|vulkan|default) ;;
      *) echo "SCORE_SWEEP_BACKENDS: unknown backend $b"; exit 4 ;;
    esac
  done
elif [ "$(uname -s)" = Linux ]; then
  BACKENDS=(llvmpipe)
  [ "${LIBGL_ALWAYS_SOFTWARE:-0}" != 1 ] && [ "${SCORE_TESTS_SOFTWARE_GL:-0}" != 1 ] \
    && compgen -G '/dev/dri/renderD*' >/dev/null && BACKENDS+=(opengl)
  BACKENDS+=(vulkan)
else
  BACKENDS=(default)
fi

run_gallery() {
  local backend="$1" api="" rc
  shift
  # SCORE_SANITIZE_SKIP_CHECKS suppresses the package manager's first-run
  # "download the user library?" modal, which would hang the slow cases.
  local -a vars=(DISPLAY="$DISP" SCORE_AUDIO_BACKEND=dummy SCORE_SANITIZE_SKIP_CHECKS=1)
  case "$backend" in
    llvmpipe) api=OpenGL; vars+=(QSG_RHI_BACKEND=opengl LIBGL_ALWAYS_SOFTWARE=1 GALLIUM_DRIVER=llvmpipe) ;;
    opengl) api=OpenGL; vars+=(QSG_RHI_BACKEND=opengl) ;;
    vulkan) api=Vulkan; vars+=(QSG_RHI_BACKEND=vulkan) ;;
  esac
  with_timeout 60 env "${vars[@]}" "$GALLERY" "$@" --seconds "$SECS" >"$CFG/log" 2>&1
  rc=$?
  case "$rc" in
    0) TAG=OK
       [ -z "$api" ] || grep -aq "RHI device: backend=$api" "$CFG/log" || TAG=WRONG-API ;;
    3) TAG=skip ;;
    4) TAG=NOFRAME ;;
    5) TAG=unsup ;;
    *) TAG="CRASH($rc)" ;;
  esac
}
