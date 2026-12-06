# Sourced by the harnesses that run ossia-score.
#
# score reads its settings from $XDG_CONFIG_HOME/ossia/score.conf on Linux,
# from $SCORE_CUSTOM_APP_SETTINGS_PATH/ossia/score.ini wherever that variable
# is set, and its library from the Library/RootPath setting,
# ~/Documents/ossia/score when unset. A harness run must neither read nor
# write those of whoever starts it:
#
#   write_score_config "$OUT/config-home" OpenGL || exit 4
#   env XDG_CONFIG_HOME="$OUT/config-home" ossia-score ...
#
# write_score_config <dir> [GraphicsApi] [LibraryRoot]
#   Generates <dir>/ossia/score.conf and score.ini: the library root (an empty
#   one under <dir> unless given), and the graphics API when one is given.
#   Removes the failsafe marker a killed run left in <dir>.
#   Exports XDG_CACHE_HOME=<dir>/cache: score's pipeline cache and the shader
#   caches of the graphics drivers are under it for every process started
#   afterwards.
write_score_config() {
  local home="$1" api="${2:-}" library="${3:-$1/library}"
  [ -n "$home" ] || { echo "write_score_config: no directory" >&2; return 1; }
  mkdir -p "$home/ossia" "$library" || return 1
  {
    printf '[Library]\nRootPath=%s\n' "$library"
    [ -z "$api" ] || printf '\n[score_plugin_gfx]\nGraphicsApi=%s\n' "$api"
  } > "$home/ossia/score.conf" || return 1
  cp "$home/ossia/score.conf" "$home/ossia/score.ini" || return 1
  rm -f "$home/ossia/failsafe.bit"
  mkdir -p "$home/cache" || return 1
  export XDG_CACHE_HOME="$home/cache"
}
