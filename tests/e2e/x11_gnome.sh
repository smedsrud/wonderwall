#!/usr/bin/env bash
# WonderWall in a GNOME desktop: mutter (GNOME's window manager and
# compositor) in Xvfb, with GNOME Terminal and Files in the cells, as on
# Ubuntu. Catches what openbox does not: GTK apps waiting for the
# compositor's frame acknowledgements and taking keys only when marked
# focused. Needs: Xvfb, mutter, gnome-terminal, nautilus, dbus, xdotool,
# x11-utils.
set -euo pipefail

WW=${1:?usage: x11_gnome.sh path/to/wonderwall}
WW=$(readlink -f "$WW")
HERE=$(cd "$(dirname "$0")" && pwd)
WORK=$(mktemp -d)
export DISPLAY=":${DISPLAY_NUM:-93}" LANG=C.UTF-8
FAILURES=0

cleanup() {
    local code=$?
    if (( code != 0 || FAILURES > 0 )); then
        for f in "$WORK"/*.log; do [[ -f "$f" ]] && { echo "=== ${f#"$WORK"/}"; tail -n 40 "$f"; }; done
    fi
    [[ -n "${WW_PID:-}" ]] && "$WW" --profile "$WORK/profile.json" --send quit >/dev/null 2>&1 || true
    sleep 2
    kill "${WW_PID:-}" "${MUTTER_PID:-}" "${XVFB_PID:-}" 2>/dev/null || true
    pkill -f "dbus-run-session -- gnome-terminal" 2>/dev/null || true
    pkill -x gnome-terminal-server 2>/dev/null || true
    pkill -x nautilus 2>/dev/null || true
    wait 2>/dev/null || true
    rm -rf "$WORK"
}
trap cleanup EXIT

pass() { echo "PASS: $1"; }
fail() { echo "FAIL: $1"; FAILURES=$((FAILURES + 1)); }
wait_for() { # SECONDS DESCRIPTION COMMAND...
    local seconds=$1 what=$2; shift 2
    for _ in $(seq $((seconds * 10))); do "$@" >/dev/null 2>&1 && return 0; sleep 0.1; done
    echo "timeout waiting for: $what"; return 1
}
cell_window() { sed -n "s/^cell $1 [a-z]* .*window=\(0x[0-9a-f]*\).*/\1/p" "$WORK/control.status"; }

Xvfb "$DISPLAY" -screen 0 1280x800x24 -nolisten tcp +extension GLX >/dev/null 2>&1 &
XVFB_PID=$!
wait_for 10 Xvfb xwininfo -root
dbus-run-session -- mutter --x11 --replace > "$WORK/mutter.log" 2>&1 &
MUTTER_PID=$!
wait_for 20 "mutter" bash -c "xprop -root _NET_SUPPORTING_WM_CHECK | grep -q 'window id'"
sleep 2

cat > "$WORK/settings.json" <<'SETTINGS'
{"version": 1, "allowCustomCommands": false, "apps": [
  {"id": "terminal", "name": "Terminal",
   "command": ["env", "GDK_BACKEND=x11", "dbus-run-session", "--", "TERMINAL_PROGRAM", "--wait"]},
  {"id": "files", "name": "Files",
   "command": ["env", "GDK_BACKEND=x11", "dbus-run-session", "--", "nautilus", "--new-window"]}]}
SETTINGS
cat > "$WORK/profile.json" <<'PROFILE'
{"version": 1, "layout": {"version": 1, "rowWeights": [1], "columnWeights": [1, 1], "cells": [
   {"id": 1, "row": 0, "column": 0, "rowSpan": 1, "columnSpan": 1},
   {"id": 2, "row": 0, "column": 1, "rowSpan": 1, "columnSpan": 1}]},
 "apps": [{"cell": 1, "app": "terminal"}, {"cell": 2, "app": "files"}]}
PROFILE
# gnome-terminal is a small Python launcher on Ubuntu; WW_GNOME_TERMINAL can
# name the program itself (gnome-terminal.real) where that launcher cannot run.
sed -i "s|TERMINAL_PROGRAM|${WW_GNOME_TERMINAL:-gnome-terminal}|" "$WORK/settings.json"

"$WW" --profile "$WORK/profile.json" --control "$WORK/control" --log "$WORK/ww.log" 2> "$WORK/stderr.log" &
WW_PID=$!

echo "--- GNOME apps in their cells"
if wait_for 60 "both windows" bash -c "grep -q '^cell 1 running.*window=0x[1-9a-f]' '$WORK/control.status' &&
                                        grep -q '^cell 2 running.*window=0x[1-9a-f]' '$WORK/control.status'"; then
    pass "GNOME Terminal and Files are taken into their cells"
else
    fail "GNOME Terminal and Files are taken into their cells ($(grep '^cell' "$WORK/control.status" | tr '\n' ' '))"
fi
sleep 2
term=$(cell_window 1)
files=$(cell_window 2)
parent() { xwininfo -id "$1" -tree 2>/dev/null | awk -F'"' '/Parent window id/ {print $2}'; }
[[ "$(parent "$term")" == "WonderWall" && "$(parent "$files")" == "WonderWall" ]] \
    && pass "they stay inside the WonderWall window (GNOME does not take them back)" \
    || fail "they stay inside WonderWall (terminal in '$(parent "$term")', files in '$(parent "$files")')"
xprop -id "$files" _NET_WM_STATE | grep -q MAXIMIZED_HORZ \
    && pass "a GTK window filling its cell is told it is maximized (no shadow margin)" \
    || fail "a GTK window filling its cell is told it is maximized"

echo "--- typing in GNOME Terminal (it must draw and take keys)"
read -r x y w h <<< "$(xwininfo -id "$term" | awk '/Absolute upper-left X/ {x=$NF} /Absolute upper-left Y/ {y=$NF}
    /Width:/ {w=$NF} /Height:/ {h=$NF} END {print x, y, w, h}')"
xdotool mousemove $((x + w / 2)) $((y + h / 2)) click 1
sleep 1
xdotool type --delay 30 "touch $WORK/typed-in-terminal"
xdotool key Return
if wait_for 10 "typed command ran" test -e "$WORK/typed-in-terminal"; then
    pass "a command typed into GNOME Terminal in its cell runs"
else
    fail "a command typed into GNOME Terminal runs (focus: $(xdotool getwindowfocus getwindowname 2>&1 | head -1))"
fi

echo "--- quit"
"$WW" --profile "$WORK/profile.json" --send quit >/dev/null
wait_for 15 "exit" bash -c "! kill -0 $WW_PID" && pass "WonderWall quits" || fail "WonderWall quits"
WW_PID=
sleep 1
pgrep -x gnome-terminal-server >/dev/null && fail "quitting stops GNOME Terminal" || pass "quitting stops GNOME Terminal"

(( FAILURES == 0 )) && echo "=== all GNOME checks passed" || { echo "=== $FAILURES GNOME check(s) failed"; exit 1; }
