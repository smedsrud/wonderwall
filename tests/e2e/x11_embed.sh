#!/usr/bin/env bash
# WonderWall as a window in a desktop (embed mode), in Xvfb with a desktop
# window manager (openbox) already running, as under GNOME.
# Needs: Xvfb, openbox, xterm, xwininfo, xdotool.
set -euo pipefail

WW=${1:?usage: x11_embed.sh path/to/wonderwall}
WW=$(readlink -f "$WW")
WORK=$(mktemp -d)
export DISPLAY=":${DISPLAY_NUM:-95}"
FAILURES=0

cleanup() {
    local code=$?
    if (( code != 0 || FAILURES > 0 )); then
        for f in "$WORK"/*.log; do [[ -f "$f" ]] && { echo "=== ${f#"$WORK"/}"; tail -n 40 "$f"; }; done
    fi
    kill "${WW_PID:-}" "${MINE_PID:-}" "${WM_PID:-}" "${XVFB_PID:-}" 2>/dev/null || true
    wait 2>/dev/null || true
    rm -rf "$WORK"
}
trap cleanup EXIT

pass() { echo "PASS: $1"; }
fail() { echo "FAIL: $1"; FAILURES=$((FAILURES + 1)); }
wait_for() { # DESCRIPTION COMMAND...: up to 10 s
    local what=$1; shift
    for _ in $(seq 100); do "$@" >/dev/null 2>&1 && return 0; sleep 0.1; done
    echo "timeout waiting for: $what"; return 1
}
geometry() {
    { xwininfo -name "$1" || true; } | awk '/Absolute upper-left X/ {x=$NF} /Absolute upper-left Y/ {y=$NF}
        /Width:/ {w=$NF} /Height:/ {h=$NF} END {print x, y, w, h}'
}
parent_name() { xwininfo -name "$1" -tree 2>/dev/null | awk -F'"' '/Parent window id/ {print $2}'; }
viewable() { xwininfo -name "$1" 2>/dev/null | grep -q "Map State: IsViewable"; }

echo "--- help"
help=$("$WW" --help) && [[ "$help" == *"--embed"* && "$help" == *"F10"* && "$help" == *"--send"* ]] \
    && pass "--help explains options, keys and commands" || fail "--help explains options, keys and commands"
"$WW" --version | grep -q "^WonderWall " && pass "--version names the build" || fail "--version names the build"

Xvfb "$DISPLAY" -screen 0 1280x800x24 -nolisten tcp >/dev/null 2>&1 &
XVFB_PID=$!
wait_for "Xvfb" xwininfo -root
openbox >/dev/null 2>&1 &
WM_PID=$!
wait_for "openbox" bash -c 'xprop -root _NET_SUPPORTING_WM_CHECK 2>/dev/null | grep -q "window id"'
xterm -T mine -e sleep 600 &   # the user's own window, not WonderWall's
MINE_PID=$!
wait_for "own window" viewable mine
mine_before=$(geometry mine)

cat > "$WORK/profile.json" <<PROFILE
{"version": 1, "restart": true,
 "layout": {"version": 1, "rowWeights": [1, 1], "columnWeights": [1, 1], "cells": [
   {"id": 1, "row": 0, "column": 0, "rowSpan": 2, "columnSpan": 1},
   {"id": 2, "row": 0, "column": 1, "rowSpan": 1, "columnSpan": 1},
   {"id": 3, "row": 1, "column": 1, "rowSpan": 1, "columnSpan": 1}]},
 "apps": [
   {"cell": 1, "command": ["xterm", "-T", "cell1", "-e", "sleep", "600"]},
   {"cell": 2, "command": ["xterm", "-T", "cell2", "-e", "sleep", "600"]},
   {"cell": 3, "command": ["sh", "-c", "(xterm -T cell3 -e sleep 600 &); sleep 600"]}]}
PROFILE

"$WW" --profile "$WORK/profile.json" --log "$WORK/ww.log" 2> "$WORK/stderr.log" &
WW_PID=$!
wait_for "cells" bash -c "xwininfo -name cell1 -tree 2>/dev/null | grep -q 'Parent window id.*\"WonderWall\"' &&
    xwininfo -name cell2 -tree 2>/dev/null | grep -q 'Parent window id.*\"WonderWall\"'" || true
sleep 0.5

echo "--- a window in the desktop"
grep -Eq "a desktop runs( with [^:]+)?: WonderWall runs as one fullscreen window in the desktop" "$WORK/ww.log" \
    && pass "with a desktop window manager running, WonderWall starts in embed mode" \
    || fail "WonderWall starts in embed mode ($(tail -3 "$WORK/ww.log"))"
kill -0 "$WM_PID" 2>/dev/null && pass "the desktop window manager keeps running" || fail "the desktop window manager keeps running"
[[ "$(parent_name cell1)" == "WonderWall" && "$(parent_name cell2)" == "WonderWall" ]] \
    && pass "the cells' app windows are inside the WonderWall window" \
    || fail "app windows inside WonderWall (cell1 in '$(parent_name cell1)', cell2 in '$(parent_name cell2)')"
[[ "$(geometry cell1)" == "0 0 640 800" ]] && pass "cell 1 fills the left half" || fail "cell 1 fills the left half (got '$(geometry cell1)')"
[[ "$(geometry cell2)" == "640 0 640 400" ]] && pass "cell 2 fills the top right" || fail "cell 2 fills the top right (got '$(geometry cell2)')"
wait_for "cell 3" bash -c "xwininfo -name cell3 -tree 2>/dev/null | grep -q 'Parent window id.*\"WonderWall\"'" || true
sleep 0.5
[[ "$(geometry cell3)" == "640 400 640 400" ]] \
    && pass "a window from a process its parent left behind (D-Bus activation, a daemon) lands in its cell" \
    || fail "a left-behind process's window lands in its cell (got '$(geometry cell3)' in '$(parent_name cell3)')"
[[ "$(parent_name mine)" != "WonderWall" && "$(geometry mine)" == "$mine_before" ]] \
    && pass "the user's own window is left alone" || fail "the user's own window is left alone (in '$(parent_name mine)', at '$(geometry mine)')"

echo "--- a smaller WonderWall window (a desktop that keeps a bar free)"
cc -o "$WORK/send_fullscreen" "$(dirname "$0")/x11_send_fullscreen.c" -lX11
stage=$(xdotool search --name '^WonderWall$' | head -1)
"$WORK/send_fullscreen" "$stage" off
sleep 0.5
xdotool windowsize "$stage" 1000 600
sleep 1
[[ "$(geometry cell2 | cut -d' ' -f3-)" == "500 300" ]] && pass "the cells follow the size the desktop gives WonderWall" \
    || fail "the cells follow the WonderWall window (cell 2: '$(geometry cell2)', window: '$(geometry WonderWall)')"
xdotool search --name '^cell1$' windowfocus --sync 2>/dev/null || true
xdotool key F10
sleep 1
read -r cx cy cw ch <<< "$(geometry 'WonderWall Admin View')"
[[ "$cw $ch" == "1000 600" ]] && pass "Admin View fits the smaller window" || fail "Admin View fits the smaller window (got $cw x $ch)"
xdotool key Escape
sleep 0.5
"$WORK/send_fullscreen" "$stage"
sleep 1

echo "--- an app that crashes comes back in its cell"
pkill -f "xterm -T cell2" || true
if wait_for "cell 2 again" bash -c "[[ \"\$(xwininfo -name cell2 -tree 2>/dev/null | awk -F'\"' '/Parent window id/ {print \$2}')\" == WonderWall ]]" && sleep 3 \
    && [[ "$(parent_name cell2)" == "WonderWall" ]]; then
    sleep 0.5
    [[ "$(geometry cell2)" == "640 0 640 400" ]] && pass "a restarted app is taken in again, in its cell" \
        || fail "a restarted app is in its cell (got '$(geometry cell2)')"
else
    fail "a restarted app is taken in again (in '$(parent_name cell2)')"
fi

echo "--- F10 when WonderWall has the keyboard"
xdotool search --name '^cell1$' windowfocus --sync 2>/dev/null || true
xdotool key F10
wait_for "Admin View" viewable "WonderWall Admin View" && pass "F10 opens Admin View" || fail "F10 opens Admin View"
xdotool key Escape

echo "--- only one WonderWall"
code=0; timeout 5 "$WW" --profile "$WORK/profile.json" 2> "$WORK/twin.log" || code=$?
(( code == 3 )) && pass "a second WonderWall leaves at once (exit 3)" || fail "a second WonderWall leaves at once (exit $code)"

echo "--- quit"
"$WW" --profile "$WORK/profile.json" --send quit >/dev/null
wait_for "exit" bash -c "! kill -0 $WW_PID" && pass "WonderWall quits" || fail "WonderWall quits"
sleep 0.5
pgrep -f "xterm -T cell" >/dev/null && fail "quitting stops the cells' apps" || pass "quitting stops the cells' apps"
viewable mine && pass "the user's own window is still there" || fail "the user's own window is still there"

(( FAILURES == 0 )) && echo "=== all embed checks passed" || { echo "=== $FAILURES embed check(s) failed"; exit 1; }
