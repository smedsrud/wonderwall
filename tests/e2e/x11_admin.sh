#!/usr/bin/env bash
# Admin View on Ubuntu (X11), driven like an operator would: real mouse
# clicks and key presses in Xvfb. Set SCREENSHOT_DIR to keep screenshots.
set -euo pipefail

WW=${1:?usage: x11_admin.sh path/to/wonderwall}
WW=$(readlink -f "$WW")
HERE=$(cd "$(dirname "$0")" && pwd)
WORK=$(mktemp -d)
export DISPLAY=":${DISPLAY_NUM:-95}"
CONTROL="$WORK/control"
STATUS="$CONTROL.status"
SHOTS=${SCREENSHOT_DIR:-$WORK/shots}
mkdir -p "$SHOTS"
FAILURES=0

cleanup() {
    [[ -p "$CONTROL" ]] && echo quit > "$CONTROL" 2>/dev/null || true
    sleep 1
    pkill -f "$WW --profile $WORK" 2>/dev/null || true
    kill "${XVFB_PID:-}" 2>/dev/null || true
    pkill -f "xterm -T term" 2>/dev/null || true
    wait 2>/dev/null || true
    rm -rf "$WORK"
}
trap cleanup EXIT

pass() { echo "PASS: $1"; }
fail() { echo "FAIL: $1"; FAILURES=$((FAILURES + 1)); }
wait_for() {
    local what=$1 seconds=$2; shift 2
    for _ in $(seq $((seconds * 10))); do
        if "$@" >/dev/null 2>&1; then return 0; fi
        sleep 0.1
    done
    echo "timeout waiting for: $what"
    return 1
}
geometry() {
    xwininfo -name "$1" | awk '/Absolute upper-left X/ {x=$NF} /Absolute upper-left Y/ {y=$NF}
        /Width:/ {w=$NF} /Height:/ {h=$NF} END {print x, y, w, h}'
}
is_viewable() { xwininfo -name "$1" 2>/dev/null | grep -q IsViewable; }
status_has() { grep -q "$1" "$STATUS" 2>/dev/null; }
# Centre of an Admin View control or preview cell, from the status file.
centre() { awk -v kind="$1" -v id="$2" '$1 == kind && $2 == id {print int($3 + $5 / 2), int($4 + $6 / 2)}' "$STATUS"; }
click_at() { xdotool mousemove "$1" "$2" click 1; sleep 0.3; }
click() { # kind id
    local pos
    pos=$(centre "$1" "$2")
    [[ -n $pos ]] || { fail "Admin View shows $1 '$2'"; return 1; }
    click_at $pos
}
shot() {
    "$WORK/x11_screenshot" "$SHOTS/$1.ppm" &&
        python3 -c "import sys; from PIL import Image; Image.open(sys.argv[1]).save(sys.argv[2])" \
            "$SHOTS/$1.ppm" "$SHOTS/$1.png" 2>/dev/null && rm -f "$SHOTS/$1.ppm" || true
}
start_ww() {
    rm -f "$STATUS"
    "$WW" --profile "$1" --control "$CONTROL" 2>> "$WORK/ww.log" &
}

cc -o "$WORK/x11_screenshot" "$HERE/x11_screenshot.c" -lX11
Xvfb "$DISPLAY" -screen 0 1280x800x24 -nolisten tcp >/dev/null 2>&1 &
XVFB_PID=$!
wait_for Xvfb 10 xwininfo -root

cat > "$WORK/settings.json" <<JSON
{"version": 1, "allowCustomCommands": false, "allowCatalogEdit": true, "adminPin": false, "apps": [
  {"id": "term1", "name": "Terminal one", "command": ["xterm", "-T", "termOne", "-e", "sleep", "600"]},
  {"id": "term2", "name": "Terminal two", "command": ["xterm", "-T", "termTwo", "-e", "sleep", "600"]}$(
  for i in $(seq 1 25); do printf ',\n  {"id": "filler-%d", "name": "Filler %d", "command": ["true"]}' "$i" "$i"; done)]}
JSON
cat > "$WORK/profile.json" <<JSON
{"version": 1, "restart": true,
 "layout": {"version": 1, "rowWeights": [1, 1], "columnWeights": [1, 1],
   "cells": [{"id": 1, "row": 0, "column": 0, "rowSpan": 2, "columnSpan": 1},
             {"id": 2, "row": 0, "column": 1, "rowSpan": 1, "columnSpan": 1},
             {"id": 3, "row": 1, "column": 1, "rowSpan": 1, "columnSpan": 1}]},
 "apps": [{"cell": 1, "app": "term1"}]}
JSON
start_ww "$WORK/profile.json"
wait_for "termOne" 15 is_viewable termOne

echo "--- F10 opens Admin View"
xdotool key F10
wait_for "admin open" 10 status_has '^admin open' && pass "F10 opens Admin View" || fail "F10 opens Admin View"
sleep 0.5
shot 01-admin-opened
is_viewable "WonderWall Admin View" && pass "Admin View is on screen" || fail "Admin View is on screen"

echo "--- the mouse wheel scrolls a long app list"
LIST_AT=$(centre button app:term1) # a point on the app list
wheel() { # notches (> 0: down) over the app list
    local button=5 n=$1
    (( n < 0 )) && { button=4; n=$(( -n )); }
    xdotool mousemove $LIST_AT click --repeat "$n" --delay 50 "$button"
    sleep 0.3
}
status_has '^button app:term1 ' && ! status_has '^button app:filler-25 ' && pass "a long app list shows its top" \
    || fail "a long app list shows its top"
wheel 3
! status_has '^button app: ' && ! status_has '^button app:term1 ' && status_has '^button app:filler-1 ' && pass "the wheel scrolls the list down" \
    || fail "the wheel scrolls the list down ($(grep -c '^button app:' "$STATUS") app rows)"
wheel 40
status_has '^button app:filler-25 ' && pass "the last app can be scrolled to" || fail "the last app can be scrolled to"
wheel -40
status_has '^button app: ' && pass "the wheel scrolls back to the top" || fail "the wheel scrolls back to the top"

echo "--- choose an app for cell 2 and save"
click cellrect 2
click button app:term2
status_has '^message Cell 2 will run Terminal two' && pass "clicking a catalog app assigns it to the selected cell" \
    || fail "clicking a catalog app assigns it ($(grep '^message' "$STATUS"))"
shot 02-app-chosen
click button save
wait_for "restart with new layout" 20 is_viewable termTwo && sleep 0.5
[[ "$(geometry termTwo)" == "640 0 640 400" ]] && pass "after Save the new app runs in cell 2" \
    || fail "after Save the new app runs in cell 2 (got '$(geometry termTwo 2>/dev/null)')"
grep -q '"cell": 2' "$WORK/profile.json" && grep -q '"app": "term2"' "$WORK/profile.json" \
    && pass "the profile on disk refers to the catalog app" || fail "the profile on disk refers to the catalog app"
cmp -s "$WORK/profile.json" "$WORK/profile.json.last-good" && pass "the saved profile is also the last-good copy" \
    || fail "the saved profile is also the last-good copy"
wait_for "admin closed" 10 status_has '^admin closed' && pass "Admin View is closed after the restart" \
    || fail "Admin View is closed after the restart"

echo "--- drag the grid line to resize"
xdotool key F10
wait_for "admin open" 10 status_has '^admin open'
read -r x1 y1 w1 h1 <<< "$(awk '$1 == "cellrect" && $2 == 1 {print $3, $4, $5, $6}' "$STATUS")"
line_x=$((x1 + w1)); line_y=$((y1 + h1 / 2))
xdotool mousemove "$line_x" "$line_y" mousedown 1 mousemove $((line_x + 60)) "$line_y" \
    mousemove $((line_x + 120)) "$line_y" mouseup 1
sleep 0.5
read -r _ _ w1b _ <<< "$(awk '$1 == "cellrect" && $2 == 1 {print $3, $4, $5, $6}' "$STATUS")"
(( w1b > w1 + 100 )) && pass "dragging the grid line widens cell 1 in the preview ($w1 -> $w1b)" \
    || fail "dragging the grid line widens cell 1 ($w1 -> $w1b)"
shot 03-resized
click button save
wait_for "restart" 20 bash -c "xwininfo -name termOne 2>/dev/null | grep -q 'Width: [0-9]*' && [[ \$(xwininfo -name termOne | awk '/Width:/ {print \$NF}') -gt 700 ]]" \
    && pass "after Save cell 1 is wider on the real screen ($(geometry termOne))" \
    || fail "after Save cell 1 is wider ($(geometry termOne 2>/dev/null))"

echo "--- unsaved changes are not lost by accident"
wait_for "admin closed" 10 status_has '^admin closed'
xdotool key F10
wait_for "admin open" 10 status_has '^admin open'
click cellrect 1
click button app:
xdotool key Escape
sleep 0.3
status_has '^admin open' && status_has '^message Unsaved changes' && pass "Esc with unsaved changes asks first" \
    || fail "Esc with unsaved changes asks first ($(grep '^message\|^admin' "$STATUS"))"
xdotool key Escape
wait_for "admin closed" 5 status_has '^admin closed' && pass "a second Esc closes without saving" \
    || fail "a second Esc closes without saving"
is_viewable termOne && grep -q '"app": "term1"' "$WORK/profile.json" && pass "the discarded change did not touch the profile or cell 1" \
    || fail "the discarded change did not touch the profile or cell 1"

echo "--- Admin View while scrambled"
xdotool key F9
wait_for "scrambled" 5 status_has '^scramble on' || fail "F9 scrambles"
xdotool key F10
wait_for "admin open" 5 status_has '^admin open'
shot 05-scrambled-question
xdotool key Escape
if wait_for "admin closed" 5 status_has '^admin closed' && status_has '^scramble on'; then
    pass "Admin View opened while scrambled asks first; Esc keeps it scrambled"
else
    fail "Esc keeps it scrambled ($(grep '^admin\|^scramble ' "$STATUS" | tr '\n' ' '))"
fi
xdotool key F10
wait_for "admin open" 5 status_has '^admin open'
xdotool key Return
sleep 0.3
status_has '^scramble off' && pass "Enter opens Admin View, unscrambled while it is open" || fail "Enter opens Admin View unscrambled"
xdotool key Escape
wait_for "admin closed" 5 status_has '^admin closed'
status_has '^scramble on' && pass "closing Admin View scrambles again" || fail "closing Admin View scrambles again ($(grep '^scramble ' "$STATUS"))"
xdotool key F9
wait_for "unscrambled" 5 status_has '^scramble off'
echo quit > "$CONTROL"
sleep 2

echo "--- a broken profile opens Admin View by itself"
mkdir -p "$WORK/broken"
cp "$WORK/settings.json" "$WORK/broken/settings.json"
echo '{"version": 1, "layout": ' > "$WORK/broken/profile.json"
start_ww "$WORK/broken/profile.json"
wait_for "admin open" 10 status_has '^admin open' && pass "Admin View opens automatically for a broken profile" \
    || fail "Admin View opens automatically for a broken profile"
sleep 0.5
shot 04-broken-profile
click button app:term1
click button save
wait_for "repaired" 20 is_viewable termOne && pass "the operator repairs the profile from Admin View" \
    || fail "the operator repairs the profile from Admin View"
grep -q '"app": "term1"' "$WORK/broken/profile.json" && pass "the repaired profile is saved" || fail "the repaired profile is saved"

echo "--- edit the sources (settings.json) in Admin View, one at a time"
wait_for "admin closed" 10 status_has '^admin closed'
xdotool key F10
wait_for "admin open" 10 status_has '^admin open'
click button sources
wait_for "source editor" 5 status_has '^field address' && pass "Edit sources opens the selected cell's source over the preview" \
    || fail "Edit sources opens the selected cell's source"
grep -q '^button src-new' "$STATUS" && pass "while editing, the app list starts with + New source" \
    || fail "while editing, the app list starts with + New source"
click button src-new
xdotool type --delay 20 "Klokke tre"           # Name; the ID comes from it
click button src-kind                          # Type: Web page -> News feed -> Clock
click button src-kind
click field group
xdotool type --delay 20 "Klokker"              # Group: a new tab
sleep 0.3
shot 05-source-editor
click button src-save
wait_for "source saved" 5 status_has '^message Source saved' && pass "Save source writes settings.json" \
    || fail "Save source writes settings.json ($(grep '^message' "$STATUS"))"
grep -q '"id": "klokke-tre"' "$WORK/broken/settings.json" && grep -q '"group": "Klokker"' "$WORK/broken/settings.json" \
    && grep -q '"wonderwall:clock"' "$WORK/broken/settings.json" \
    && pass "the new source, its ID made from its name, is in settings.json" || fail "the new source is in settings.json"
grep -q '^button tab:Klokker' "$STATUS" && grep -q '^button app:klokke-tre' "$STATUS" \
    && pass "its group is a tab now, open on the new source" || fail "its group is a tab now"
sleep 1.5
status_has '^admin open' && is_viewable termOne && pass "saving a source does not restart the wall" \
    || fail "saving a source does not restart the wall"
xdotool key Escape
wait_for "edit mode left" 5 bash -c "grep -q '^button app: ' '$STATUS'" && pass "Esc leaves edit mode, not Admin View" \
    || fail "Esc leaves edit mode, not Admin View"
status_has '^admin open' || fail "Admin View stays open after edit mode"
xdotool key Escape
wait_for "admin closed" 5 status_has '^admin closed'
echo quit > "$CONTROL"
sleep 1

echo "--- the PIN"
mkdir -p "$WORK/pin"
cp "$WORK/profile.json" "$WORK/pin/profile.json"
sed 's/"adminPin": false, //' "$WORK/settings.json" > "$WORK/pin/settings.json"
echo 1234 | "$WW" --profile "$WORK/pin/profile.json" config pin >/dev/null 2>&1 && [[ $(stat -c %a "$WORK/pin/admin.pin") == 600 ]] \
    && ! grep -q 1234 "$WORK/pin/admin.pin" && pass "config pin sets the PIN" || fail "config pin sets the PIN"
start_ww "$WORK/pin/profile.json"
wait_for "termOne" 15 is_viewable termOne
xdotool key F10
wait_for "asks for the PIN" 10 status_has '^button gate-back' && ! status_has '^button save' \
    && pass "F10 asks for the PIN" || fail "F10 asks for the PIN"
xdotool type --delay 50 9999
sleep 0.5
status_has '^button save' && fail "a wrong PIN keeps Admin View closed" || pass "a wrong PIN keeps Admin View closed"
xdotool type --delay 50 1234
wait_for "opened" 5 status_has '^button save' && pass "the PIN opens Admin View" || fail "the PIN opens Admin View"
echo quit > "$CONTROL"
sleep 1

echo "screenshots: $SHOTS"
if (( FAILURES > 0 )); then
    echo "=== $FAILURES Admin View check(s) failed"; tail -30 "$WORK/ww.log"; exit 1
fi
echo "=== all Admin View checks passed"
