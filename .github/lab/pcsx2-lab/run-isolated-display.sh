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
if [[ -n "${XORG_BIN:-}" ]]; then
  # Explicit opt-in for a worker with the Xorg dummy driver but no Xvfb.
  cat >"$tmp/xorg.conf" <<'EOF'
Section "ServerFlags"
    Option "AutoAddDevices" "false"
    Option "DontVTSwitch" "true"
    Option "AllowMouseOpenFail" "true"
EndSection
Section "Device"
    Identifier "LabDummy"
    Driver "dummy"
    VideoRam 192000
EndSection
Section "Monitor"
    Identifier "LabMonitor"
    HorizSync 28-80
    VertRefresh 48-75
    Modeline "800x600" 40.00 800 840 968 1056 600 601 605 628
EndSection
Section "Screen"
    Identifier "LabScreen"
    Device "LabDummy"
    Monitor "LabMonitor"
    DefaultDepth 24
    SubSection "Display"
        Depth 24
        Modes "800x600"
    EndSubSection
EndSection
EOF
  "$XORG_BIN" ":$number" -config "$tmp/xorg.conf" -logfile "$tmp/xorg.log" \
    -noreset -novtswitch -nolisten local -nolisten unix -listen tcp \
    -auth "$XAUTHORITY" >"$tmp/xvfb.log" 2>&1 &
else
  "$xvfb" ":$number" -screen 0 800x600x24 -noreset -nolisten local -nolisten unix \
    -listen tcp -auth "$XAUTHORITY" >"$tmp/xvfb.log" 2>&1 &
fi
xp=$!
for attempt in {1..30}; do
  if ! kill -0 "$xp" 2>/dev/null; then cat "$tmp/xvfb.log" >&2; exit 1; fi
  if xdpyinfo >/dev/null 2>&1; then "$@"; exit $?; fi
  sleep 0.2
done
cat "$tmp/xvfb.log" >&2
echo "Virtual X display did not become ready" >&2
exit 1
