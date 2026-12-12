#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Starts LibrePaint once with the waylandcheck plugin
# (scripts/perf/ui-check/waylandcheck) and captures the screen at every state
# the plugin records: the main window, a stroke drawn with a virtual pen
# tablet (virtual_tablet.py), the brush preset popup, the floating Layers
# docker, a second main window, the popup palette and the selection actions
# panel. check_ui.py judges the result.
#
# Usage: [UI_CHECK_SESSION=gnome|xorg|kwin] run-ui-check.sh OUT_DIR -- COMMAND [ARGS...]
#   gnome (default) uses the logged-in GNOME session of this Linux host and
#   its screencast. xorg starts an Xorg server in a container
#   (xorg-server.sh) with an openbox window manager, so the application runs
#   on a real X server, and captures with xwd. kwin starts KWin, the KDE
#   Plasma compositor, in a container (kwin-server.sh), so the application
#   runs on KWin's Wayland socket, captures through KWin's ScreenShot2 and
#   clicks through KWin's fake input. KWin's virtual output reads no input
#   device, so the kwin session has no pen stroke; judge it with
#   check_ui.py --no-pen. The COMMAND should maximize the window
#   (LIBREPAINT_L1_MAXIMIZE_WINDOW=1) so that the click at KWIN_CLICK
#   (default 60,1070, logical pixels) lands on the status bar.
#   COMMAND receives the canvas path as its last argument. OUT_DIR receives
#   states.jsonl, <state>.png for every state and app.log. STATUS_BAR_CLICK
#   (default 700,948, captured pixels of a 1920x1080 screen) is the harmless
#   spot clicked after the start state in the GNOME session.
set -euo pipefail

if [ "$#" -lt 3 ] || [ "$2" != "--" ]; then
  sed -n '10,18p' "$0" >&2
  exit 2
fi
out=$1
shift 2
here=$(cd "$(dirname "$0")" && pwd)
pen=$(cd "$here/../pen-latency" && pwd)
session=${UI_CHECK_SESSION:-gnome}
case "$session" in gnome | xorg | kwin) ;; *) echo "UI_CHECK_SESSION is gnome, xorg or kwin" >&2; exit 2 ;; esac
uid=$(id -u)
export XDG_RUNTIME_DIR=/run/user/$uid DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/$uid/bus
if [ "$session" = gnome ]; then
  eval "$(systemctl --user show-environment | grep -E '^(DISPLAY|WAYLAND_DISPLAY|XAUTHORITY|XDG_SESSION_TYPE)=' | sed 's/^/export /')"
fi

rm -rf "$out"
mkdir -p "$out"
out=$(cd "$out" && pwd)
work=$out/work
mkdir -p "$work/home/config" "$work/data/krita/pykrita"
cp -r "$here/waylandcheck" "$here/kritapykrita_waylandcheck.desktop" "$work/data/krita/pykrita/"
printf 'newCursorStyle=0\nnewOutlineStyle=2\nhideScrollbars=true\n\n[python]\nenable_waylandcheck=true\n' > "$work/home/config/kritarc"
python3 -I "$pen/canvas.py" "$work/canvas.png"
states=$out/states.jsonl
: > "$states"

# The virtual tablet exists before the application starts, as a plugged-in
# tablet does, and draws when the plugin reaches the tablet state.
tablet=
if [ "$session" != kwin ]; then
  python3 -I "$here/virtual_tablet.py" --wait-for "$out/draw" --device-file "$out/tablet.device" > "$out/tablet.log" 2>&1 &
  tablet=$!
  sleep 2
fi
wm=
cleanup() {
  [ -n "${app:-}" ] && { kill -TERM -- "-$app" 2> /dev/null || true; }
  [ -n "$tablet" ] && { kill "$tablet" 2> /dev/null || true; }
  [ -n "$wm" ] && { kill "$wm" 2> /dev/null || true; }
  sleep 2
  [ -n "${app:-}" ] && { kill -KILL -- "-$app" 2> /dev/null || true; }
  [ "$session" = xorg ] && "$here/xorg-server.sh" stop
  if [ "$session" = kwin ]; then
    docker logs librepaint-kwin > "$out/kwin/kwin.log" 2>&1 || true
    "$here/kwin-server.sh" stop
  fi
  return 0
}
trap cleanup EXIT

[ "$session" != xorg ] || [ -f "$out/tablet.device" ] || { echo "the virtual tablet failed: $(cat "$out/tablet.log")" >&2; exit 1; }
if [ "$session" = xorg ]; then
  "$here/xorg-server.sh" start "$out/xorg" "$(cat "$out/tablet.device")"
  xenv=$(realpath "$here/../../../build/perf/xorg-env")
  export DISPLAY=:${XORG_DISPLAY:-99} XAUTHORITY=$out/xorg/xauth XDG_SESSION_TYPE=x11
  unset WAYLAND_DISPLAY
  XDG_CONFIG_DIRS=$xenv/etc/xdg "$xenv/bin/openbox" > "$out/openbox.log" 2>&1 &
  wm=$!
  sleep 1
elif [ "$session" = kwin ]; then
  "$here/kwin-server.sh" start "$out/kwin"
  kenv=$(realpath "$here/../../../build/perf/kwin-env")
  export WAYLAND_DISPLAY=$out/kwin/runtime/wayland-lp XDG_SESSION_TYPE=wayland
  unset DISPLAY
fi

snapshot() {
  local state=$1 click=
  if [ "$session" = xorg ]; then
    "$xenv/bin/xwd" -root -silent | "$xenv/bin/magick" xwd:- "$out/$state.png" || true
    return
  fi
  if [ "$session" = kwin ]; then
    # The plugin records rectangles in the window's own coordinates on
    # Wayland. The start capture locates the client area in the workspace and
    # writes its origin next to the image for check_ui.py.
    # Write the client origin for every state: resizing the window can move it
    # in the workspace, so each capture can have a different origin.
    DBUS_SESSION_BUS_ADDRESS=unix:path=$out/kwin/runtime/bus GI_TYPELIB_PATH=$kenv/lib/girepository-1.0 \
      "$kenv/bin/python3" -I "$here/kwin_screenshot.py" "$out/$state.png" \
      --client-origin "$out/$state.client.json" 2>> "$out/screenshot.log" || true
    # A Wayland compositor opens a popup only for a recent input event.
    if [ "$state" = start ]; then
      "$kenv/bin/python3" -I "$here/kwin_click.py" "${KWIN_CLICK:-60,1070}" "$kenv/fake-input" 2>> "$out/click.log" || true
    fi
    # The plugin records where the check needs real input: the bar background
    # (left click) and the button whose context menu must open (right click).
    if [ "$state" = background ]; then
      click=$("$kenv/bin/python3" -I - "$states" "$out/start.client.json" <<'PY' || true
import json, sys
try:
    state = json.loads(open(sys.argv[1]).read().splitlines()[-1])
    x, y = state["click"]
    if not state.get("absolute"):
        origin = json.load(open(sys.argv[2]))["origin"]
        x, y = x + origin[0], y + origin[1]
    print("%d,%d" % (round(x), round(y)))
except (OSError, KeyError, ValueError, IndexError, TypeError):
    pass
PY
)
      if [ -n "$click" ]; then
        echo "click $state $click" >> "$out/click.log"
        "$kenv/bin/python3" -I "$here/kwin_click.py" "$click" "$kenv/fake-input" 2>> "$out/click.log" || true
      fi
    fi
    return
  fi
  # After the start state, click once on the status bar label below the
  # canvas: a Wayland compositor opens a popup only for a recent input event,
  # which a user always has and the plugin's programmatic click lacks.
  [ "$state" = start ] && click="--click ${STATUS_BAR_CLICK:-700,948}"
  nix-shell "$pen/linux-env.nix" --run \
    "python3 '$pen/mutter_capture.py' --out '$out/$state' --snapshot --keep-pointer --wait 3 $click" > /dev/null 2>&1 || true
  [ -f "$out/$state/first-frame.png" ] && mv "$out/$state/first-frame.png" "$out/$state.png"
  rm -rf "${out:?}/$state"
}

LIBREPAINT_UI_CHECK_OUT=$states HOME=$work/home XDG_CONFIG_HOME=$work/home/config XDG_DATA_HOME=$work/data \
  setsid "$@" "$work/canvas.png" > "$out/app.log" 2>&1 < /dev/null &
app=$!

seen=0
# The plugin holds every state for HOLD_MS and every KWin capture adds a
# screenshot round trip. KWin's container startup and the follow-up states
# (each handle move, input probes and the resize comparison) count against
# this deadline.
deadline=$((SECONDS + 1500))
while [ "$SECONDS" -lt "$deadline" ]; do
  lines=$(wc -l < "$states")
  while [ "$seen" -lt "$lines" ]; do
    seen=$((seen + 1))
    state=$(sed -n "${seen}p" "$states" | python3 -c 'import json,sys; print(json.load(sys.stdin)["state"])')
    [ "$state" = done ] && exit 0
    if [ "$state" = tablet ]; then
      if [ -n "$tablet" ]; then
        touch "$out/draw"
        wait "$tablet" || echo "the virtual tablet failed: $(cat "$out/tablet.log")" >&2
      fi
      continue
    fi
    snapshot "$state"
  done
  kill -0 "$app" 2> /dev/null || { echo "the application exited before the check finished" >&2; exit 1; }
  sleep 0.5
done
echo "the check did not finish within 600 seconds" >&2
exit 1
