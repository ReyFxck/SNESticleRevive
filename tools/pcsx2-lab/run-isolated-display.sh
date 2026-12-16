#!/usr/bin/env bash
# For isolated Linux worker environments where X11 Unix sockets are unavailable.
# For regular Linux desktops/servers prefer the usual xvfb-run.
set -euo pipefail
if [[ "${SNES_ISOLATED_DISPLAY:-}" != 1 || $# == 0 ]]; then
  echo "Use only inside an isolated worker: SNES_ISOLATED_DISPLAY=1 XVFB_BIN=/path/Xvfb $0 <command> ..." >&2
  exit 2
fi
xvfb="${XVFB_BIN:-Xvfb}"
number="${SNES_X_DISPLAY:-98}"
[[ "$number" =~ ^[0-9]+$ ]] && ((number >= 1 && number <= 999)) || exit 2
tmp="$(mktemp -d)"
chmod 700 "$tmp"
xp=""
cleanup() {
  if [[ -n "$xp" ]]; then
    kill "$xp" 2>/dev/null || true
    wait "$xp" 2>/dev/null || true
  fi
  rm -rf -- "$tmp"
}
trap cleanup EXIT
export DISPLAY="127.0.0.1:$number"
export XAUTHORITY="$tmp/authority"
export QT_QPA_PLATFORM=xcb LIBGL_ALWAYS_SOFTWARE=1
touch "$XAUTHORITY"
chmod 600 "$XAUTHORITY"
xauth -f "$XAUTHORITY" add "$DISPLAY" MIT-MAGIC-COOKIE-1 "$(python3 -c 'import secrets; print(secrets.token_hex(16))')"
"$xvfb" ":$number" -screen 0 800x600x24 -noreset -nolisten local -nolisten unix \
  -listen tcp -auth "$XAUTHORITY" >"$tmp/xvfb.log" 2>&1 &
xp=$!
for attempt in {1..30}; do
  if ! kill -0 "$xp" 2>/dev/null; then cat "$tmp/xvfb.log" >&2; exit 1; fi
  if xdpyinfo >/dev/null 2>&1; then "$@"; exit $?; fi
  sleep 0.2
done
cat "$tmp/xvfb.log" >&2
echo "Virtual X display did not become ready" >&2
exit 1
