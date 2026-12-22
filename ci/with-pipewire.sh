#!/bin/bash
# Runs a command with a D-Bus session, PipeWire and WirePlumber of its own, for
# the tests that need a session manager on a machine that has no user session:
#
#   ci/with-pipewire.sh <command> [args...]
set -u

if [ -z "${WITH_PIPEWIRE_DBUS:-}" ]; then
  export WITH_PIPEWIRE_DBUS=1
  exec dbus-run-session -- "$0" "$@"
fi

dir="$(mktemp -d "${TMPDIR:-/tmp}/with-pipewire.XXXXXX")" || exit 1
chmod 700 "$dir"
export XDG_RUNTIME_DIR="$dir" XDG_CONFIG_HOME="$dir/config" XDG_STATE_HOME="$dir/state"
mkdir -p "$XDG_CONFIG_HOME" "$XDG_STATE_HOME"
unset PIPEWIRE_REMOTE PIPEWIRE_RUNTIME_DIR

pids=()
cleanup() {
  [ "${#pids[@]}" -eq 0 ] || kill "${pids[@]}" 2>/dev/null
  wait
  rm -rf "$dir"
}
trap cleanup EXIT

fail() {
  echo "with-pipewire: $1" >&2
  tail -n 40 "$dir"/*.log >&2
  exit 1
}

pipewire > "$dir/pipewire.log" 2>&1 &
pids+=($!)
for _ in $(seq 50); do [ -S "$dir/pipewire-0" ] && break; sleep 0.1; done
[ -S "$dir/pipewire-0" ] || fail "PipeWire did not start"

wireplumber > "$dir/wireplumber.log" 2>&1 &
pids+=($!)
ready=0
deadline=$((SECONDS + 20))
while [ "$SECONDS" -lt "$deadline" ]; do
  if dump=$(timeout 2 pw-dump 2>/dev/null) \
     && [[ "$dump" == *'"application.name": "WirePlumber"'* ]]; then
    ready=1
    break
  fi
  sleep 0.1
done
[ "$ready" = 1 ] || fail "WirePlumber did not connect"

"$@"
