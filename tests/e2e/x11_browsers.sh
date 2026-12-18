#!/usr/bin/env bash
# Real browsers under WonderWall for Ubuntu (X11), in Xvfb.
#  1. Chrome in two cells with separate --user-data-dir, Firefox in a third:
#     every window must land in its own cell.
#  2. Chrome in two cells sharing one profile: documents the single-instance
#     trap (the second window opens in the first browser process) and checks
#     that WonderWall warns about it.
# Browsers that are not installed are skipped, not failed.
set -euo pipefail

WW=${1:?usage: x11_browsers.sh path/to/wonderwall}
WW=$(readlink -f "$WW")
WORK=$(mktemp -d)
export DISPLAY=":${DISPLAY_NUM:-96}"
CONTROL="$WORK/control"
STATUS="$CONTROL.status"
FAILURES=0

cleanup() {
    [[ -p "$CONTROL" ]] && echo quit > "$CONTROL" 2>/dev/null || true
    sleep 1
    kill "${WW_PID:-}" "${DESKTOP_WM_PID:-}" "${XVFB_PID:-}" 2>/dev/null || true
    pkill -f "$WORK" 2>/dev/null || true
    wait 2>/dev/null || true
    rm -rf "$WORK"
}
trap cleanup EXIT

pass() { echo "PASS: $1"; }
fail() { echo "FAIL: $1"; FAILURES=$((FAILURES + 1)); }
skip() { echo "SKIP: $1"; }

wait_for() {
    local what=$1 seconds=$2; shift 2
    for _ in $(seq $((seconds * 10))); do
        if "$@" >/dev/null 2>&1; then return 0; fi
        sleep 0.1
    done
    echo "timeout waiting for: $what"
    return 1
}

# Geometry "x y w h" of the visible top-level window whose title contains $1.
window_geometry() {
    local id
    id=$(xdotool search --onlyvisible --name "$1" 2>/dev/null | head -1) || return 1
    [[ -n $id ]] || return 1
    xwininfo -id "$id" | awk '
        /Absolute upper-left X/ {x=$NF} /Absolute upper-left Y/ {y=$NF}
        /Width:/ {w=$NF} /Height:/ {h=$NF} END {print x, y, w, h}'
}

expect_in_cell() { # title "x y w h" description
    local actual
    actual=$(window_geometry "$1" || echo none)
    if [[ "$actual" == "$2" ]]; then pass "$3"; else fail "$3 (expected '$2', got '$actual')"; fi
}

start_ww() { # profile log
    rm -f "$STATUS"
    "$WW" --profile "$1" --control "$CONTROL" 2> "$2" &
    WW_PID=$!
}

stop_ww() {
    echo quit > "$CONTROL"
    wait_for "WonderWall exit" 15 bash -c "! kill -0 $WW_PID" || true
}

layout='"layout": {"version": 1, "rowWeights": [1, 1], "columnWeights": [1, 1],
  "cells": [{"id": 1, "row": 0, "column": 0, "rowSpan": 2, "columnSpan": 1},
            {"id": 2, "row": 0, "column": 1, "rowSpan": 1, "columnSpan": 1},
            {"id": 3, "row": 1, "column": 1, "rowSpan": 1, "columnSpan": 1}]}'
CELL1="0 0 640 800"; CELL2="640 0 640 400"; CELL3="640 400 640 400"

CHROME=$(command -v google-chrome || command -v google-chrome-stable || command -v chromium || command -v chromium-browser || true)
FIREFOX=$(command -v firefox || true)
echo "chrome: ${CHROME:-none}; firefox: ${FIREFOX:-none}"
[[ -n $CHROME ]] && "$CHROME" --version || true
[[ -n $FIREFOX ]] && "$FIREFOX" --version || true

Xvfb "$DISPLAY" -screen 0 1280x800x24 -nolisten tcp >/dev/null 2>&1 &
XVFB_PID=$!
wait_for "Xvfb" 10 xwininfo -root
# WW_DESKTOP_WM=openbox: a desktop window manager runs first, so WonderWall
# runs as a window in the desktop (embed mode), as under GNOME.
if [[ -n "${WW_DESKTOP_WM:-}" ]]; then
    "$WW_DESKTOP_WM" >/dev/null 2>&1 &
    DESKTOP_WM_PID=$!
    wait_for "$WW_DESKTOP_WM" 10 bash -c 'xprop -root _NET_SUPPORTING_WM_CHECK 2>/dev/null | grep -q "window id"'
    echo "desktop window manager: $WW_DESKTOP_WM"
fi

page() { echo "data:text/html,<title>$1</title><h1>$1</h1>"; }
# Firefox refuses top-level data: URLs from the command line; use a file.
page_file() {
    printf '<!doctype html><title>%s</title><h1>%s</h1>' "$1" "$1" > "$WORK/$1.html"
    echo "file://$WORK/$1.html"
}
# --no-sandbox: CI runners restrict user namespaces; not for production use.
chrome_args() { # title profile-dir
    printf '"%s", "--no-sandbox", "--no-first-run", "--no-default-browser-check", "--disable-gpu", "--user-data-dir=%s", "--app=%s"' \
        "$CHROME" "$2" "$(page "$1")"
}

if [[ -n $CHROME ]]; then
    echo "--- separate browser profiles: each window in its own cell"
    apps="{\"cell\": 1, \"command\": [$(chrome_args wwChromeA "$WORK/chrome-a")]},
          {\"cell\": 2, \"command\": [$(chrome_args wwChromeB "$WORK/chrome-b")]}"
    if [[ -n $FIREFOX ]]; then
        mkdir -p "$WORK/ff-c"
        apps="$apps, {\"cell\": 3, \"command\": [\"$FIREFOX\", \"--no-remote\", \"--new-instance\", \"--profile\", \"$WORK/ff-c\", \"$(page_file wwFirefoxC)\"]}"
    fi
    echo "{\"version\": 1, \"restart\": true, $layout, \"apps\": [$apps]}" > "$WORK/separate.json"
    start_ww "$WORK/separate.json" "$WORK/separate.log"
    if wait_for "chrome A" 60 window_geometry wwChromeA && wait_for "chrome B" 60 window_geometry wwChromeB; then
        sleep 2 # let the browser finish its own initial sizing
        expect_in_cell wwChromeA "$CELL1" "Chrome (own profile) is placed in cell 1"
        expect_in_cell wwChromeB "$CELL2" "a second Chrome (own profile) is placed in cell 2"
    else
        fail "Chrome windows appear ($(cat "$WORK/separate.log" | tail -5))"
    fi
    if [[ -n $FIREFOX ]]; then
        if wait_for "firefox C" 60 window_geometry wwFirefoxC; then
            sleep 2
            expect_in_cell wwFirefoxC "$CELL3" "Firefox (own profile) is placed in cell 3"
        else
            fail "Firefox window appears ($(tail -5 "$WORK/separate.log"))"
        fi
    else
        skip "Firefox is not installed"
    fi
    grep -q "warning:" "$WORK/separate.log" && fail "no isolation warning for separate profiles" \
        || pass "no isolation warning for separate profiles"

    echo "--- crash restart with a real browser"
    pid1=$(sed -n 's/^cell 1 running pid=\([0-9]*\).*/\1/p' "$STATUS")
    kill -9 "$pid1"
    if wait_for "chrome A back" 60 bash -c "grep -q '^cell 1 running.*restarts=1' '$STATUS'" &&
       wait_for "chrome A window" 60 window_geometry wwChromeA; then
        sleep 2
        expect_in_cell wwChromeA "$CELL1" "crashed Chrome restarts in cell 1"
    else
        fail "crashed Chrome restarts ($(grep '^cell 1' "$STATUS"))"
    fi

    echo "--- stop a real browser"
    echo "stop 2" > "$CONTROL"
    if wait_for "cell 2 stopped" 20 grep -q '^cell 2 stopped' "$STATUS" &&
       wait_for "chrome B gone" 20 bash -c "! xdotool search --onlyvisible --name wwChromeB"; then
        pass "stopping cell 2 closes its Chrome"
    else
        fail "stopping cell 2 closes its Chrome ($(grep '^cell 2' "$STATUS"))"
    fi
    left=$(pgrep -f -- "--user-data-dir=$WORK/chrome-b" | wc -l || true)
    (( left == 0 )) && pass "no Chrome processes of cell 2 are left" || fail "no Chrome processes of cell 2 are left ($left)"
    stop_ww
    sleep 2
    left=$(pgrep -f -- "$WORK" | wc -l || true)
    (( left == 0 )) && pass "shutdown leaves no browser processes" || fail "shutdown leaves no browser processes ($left)"

    echo "--- fullscreen (a video's fullscreen button) fills the cell, not the screen"
    # A click asks for fullscreen; the title says whether the page is fullscreen.
    fs_page="data:text/html,<title>wwFsNo</title><body style='margin:0;height:100vh' onclick='document.documentElement.requestFullscreen()'><script>document.onfullscreenchange=()=>{document.title=document.fullscreenElement?'wwFsYes':'wwFsNo'}</script>"
    printf '{"version": 1, "restart": false, %s, "apps": [{"cell": 2, "command": ["%s", "--no-sandbox", "--no-first-run", "--no-default-browser-check", "--disable-gpu", "--user-data-dir=%s", "--app=%s"]}]}\n' \
        "$layout" "$CHROME" "$WORK/chrome-fs" "$fs_page" > "$WORK/fullscreen.json"
    start_ww "$WORK/fullscreen.json" "$WORK/fullscreen.log"
    if wait_for "chrome fs" 60 window_geometry wwFsNo; then
        sleep 2
        xdotool mousemove 960 200 click 1
        if wait_for "page fullscreen" 10 window_geometry wwFsYes; then
            sleep 2 # a browser the window manager refuses drops out of fullscreen again
            expect_in_cell wwFsYes "$CELL2" "a page in fullscreen stays fullscreen and fills its cell"
        else
            fail "a page can go fullscreen (title: $(xdotool getactivewindow getwindowname 2>/dev/null || echo '?'))"
        fi
        xdotool key Escape
        wait_for "page back" 10 window_geometry wwFsNo && expect_in_cell wwFsNo "$CELL2" "Esc leaves fullscreen, still in the cell" \
            || fail "Esc leaves fullscreen (focus: $(xdotool getwindowfocus getwindowname 2>&1 | head -1); log: $(grep -i fullscreen "$WORK/fullscreen.log" | tr '\n' ' '))"
    else
        fail "Chrome window appears ($(tail -5 "$WORK/fullscreen.log"))"
    fi
    stop_ww

    echo "--- shared browser profile: the single-instance trap"
    apps="{\"cell\": 1, \"command\": [$(chrome_args wwSharedA "$WORK/chrome-shared")]},
          {\"cell\": 2, \"command\": [$(chrome_args wwSharedB "$WORK/chrome-shared")]}"
    echo "{\"version\": 1, \"restart\": false, $layout, \"apps\": [$apps]}" > "$WORK/shared.json"
    start_ww "$WORK/shared.json" "$WORK/shared.log"
    wait_for "lint warning" 10 grep -q "warning: cells 1, 2 run chromium" "$WORK/shared.log" \
        && pass "WonderWall warns that cells 1 and 2 share a browser profile" \
        || fail "WonderWall warns about the shared browser profile ($(grep warning "$WORK/shared.log" || true))"
    if wait_for "shared windows" 60 window_geometry wwSharedA && wait_for "shared B" 60 window_geometry wwSharedB; then
        sleep 2
        b=$(window_geometry wwSharedB)
        if [[ "$b" != "$CELL2" ]]; then
            pass "confirmed: with a shared profile the second window does not land in cell 2 (got '$b')"
        else
            echo "NOTE: the shared-profile window landed in cell 2 this time; the trap did not trigger"
        fi
        grep -q '^cell 2 exited\|^cell 2 stopped' "$STATUS" \
            && pass "confirmed: cell 2's own process exited after handing over to cell 1's browser" \
            || echo "NOTE: cell 2 state: $(grep '^cell 2' "$STATUS")"
    else
        fail "shared-profile windows appear"
    fi
    stop_ww
else
    skip "Chrome/Chromium is not installed"
fi

if (( FAILURES > 0 )); then
    echo "=== $FAILURES browser check(s) failed"
    exit 1
fi
echo "=== all browser checks passed"
