#!/usr/bin/env bash
# End-to-end test of WonderWall for Ubuntu (X11) in a virtual X server (Xvfb).
# Needs: Xvfb, xterm, xwininfo, xdotool. No physical test machine required.
set -euo pipefail

SPIKE=${1:?usage: x11_test.sh path/to/wonderwall}
SPIKE=$(readlink -f "$SPIKE")
HERE=$(cd "$(dirname "$0")" && pwd)
WORK=$(mktemp -d)
DISPLAY_NUM=${DISPLAY_NUM:-97}
export DISPLAY=":$DISPLAY_NUM"
CONTROL="$WORK/control"
STATUS="$CONTROL.status"
FAILURES=0

cleanup() {
    local code=$?
    if (( code != 0 || FAILURES > 0 )); then
        # The end of every WonderWall log and the last status, so a failure on CI can be read.
        for f in "$WORK"/*.log "$WORK"/*/*.log "$STATUS"; do
            [[ -f "$f" ]] && { echo "=== ${f#"$WORK"/}"; tail -n 40 "$f"; }
        done
    fi
    [[ -p "$CONTROL" ]] && echo quit > "$CONTROL" 2>/dev/null || true
    sleep 0.5
    kill "${SPIKE_PID:-}" "${XVFB_PID:-}" 2>/dev/null || true
    wait 2>/dev/null || true
    rm -rf "$WORK"
}
trap cleanup EXIT

pass() { echo "PASS: $1"; }
fail() { echo "FAIL: $1"; FAILURES=$((FAILURES + 1)); }

# wait_for DESCRIPTION COMMAND...: poll for up to 10 s.
wait_for() {
    local what=$1; shift
    local tries=100
    if [[ $# -ge 2 && ${*: -1} =~ ^[0-9]+$ && $1 == grep ]]; then
        tries=$(( ${*: -1} * 10 )); set -- "${@:1:$#-1}"
    fi
    for _ in $(seq "$tries"); do
        if "$@" >/dev/null 2>&1; then return 0; fi
        sleep 0.1
    done
    echo "timeout waiting for: $what"
    return 1
}

geometry() { # prints "x y w h" of the window with the given title
    # A missing window is a failed check, not the end of the whole test (set -e).
    { xwininfo -name "$1" || true; } | awk '
        /Absolute upper-left X/ {x=$NF} /Absolute upper-left Y/ {y=$NF}
        /Width:/ {w=$NF} /Height:/ {h=$NF} END {print x, y, w, h}'
}

expect_geometry() { # title "x y w h" description
    local actual
    actual=$(geometry "$1")
    if [[ "$actual" == "$2" ]]; then pass "$3"; else fail "$3 (expected '$2', got '$actual')"; fi
}

is_viewable() { xwininfo -name "$1" 2>/dev/null | grep -q "Map State: IsViewable"; }
status_has() { grep -q "$1" "$STATUS"; }
cell_pid() { sed -n "s/^cell $1 [a-z]* pid=\([0-9]*\).*/\1/p" "$STATUS"; }

Xvfb "$DISPLAY" -screen 0 1280x800x24 -nolisten tcp >/dev/null 2>&1 &
XVFB_PID=$!
wait_for "Xvfb" xwininfo -root

cat > "$WORK/two-windows.sh" <<'EOF'
#!/bin/sh
# Launcher-style app: the window comes from a child process, plus a second window.
xterm -T cell3 -e sleep 600 &
setsid sleep 901 &   # escapes the process group, like a daemonizing helper
sleep 1
xterm -T cell3-extra -geometry 40x10 -e sleep 600 &
wait
EOF
chmod +x "$WORK/two-windows.sh"

cat > "$WORK/profile.json" <<PROFILE
{
  "version": 1,
  "restart": true,
  "layout": {
    "version": 1,
    "rowWeights": [1, 1],
    "columnWeights": [1, 1],
    "cells": [
      {"id": 1, "row": 0, "column": 0, "rowSpan": 2, "columnSpan": 1},
      {"id": 2, "row": 0, "column": 1, "rowSpan": 1, "columnSpan": 1},
      {"id": 3, "row": 1, "column": 1, "rowSpan": 1, "columnSpan": 1}
    ]
  },
  "apps": [
    {"cell": 1, "name": "Terminal 1", "command": ["xterm", "-T", "cell1", "-e", "sleep", "600"]},
    {"cell": 2, "name": "Terminal 2", "command": ["xterm", "-T", "cell2", "-e", "sleep", "600"]},
    {"cell": 3, "name": "Launcher", "command": ["$WORK/two-windows.sh"]}
  ]
}
PROFILE

echo "--- invalid profile: safe default, never a black screen"
printf '{"version":1,"layout":{"version":1,"rowWeights":[1],"columnWeights":[1],"cells":[{"id":1,"row":0,"column":0,"rowSpan":1,"columnSpan":1}]},"apps":[{"cell":7,"command":["xterm"]}]}' > "$WORK/bad.json"
"$SPIKE" --profile "$WORK/bad.json" --control "$CONTROL" 2> "$WORK/bad.log" &
BAD_PID=$!
if wait_for "default profile" grep -q '^profile default error=.*does not exist' "$STATUS"; then
    pass "invalid profile falls back to the safe default and says why"
else
    fail "invalid profile falls back to the safe default ($(cat "$STATUS" 2>/dev/null))"
fi
sleep 0.5
pgrep -x xterm >/dev/null && fail "safe default starts no applications" || pass "safe default starts no applications"
kill -0 "$BAD_PID" 2>/dev/null && pass "WonderWall keeps running with a broken profile" || fail "WonderWall keeps running with a broken profile"
echo quit > "$CONTROL"
wait_for "exit" bash -c "! kill -0 $BAD_PID"
[[ -e "$WORK/bad.json.last-good" ]] && fail "a broken profile is never stored as last-good" \
    || pass "a broken profile is never stored as last-good"
rm -f "$STATUS"

"$SPIKE" --profile "$WORK/profile.json" --control "$CONTROL" 2> "$WORK/spike.log" &
SPIKE_PID=$!

wait_for "three windows" bash -c "is_viewable() { xwininfo -name \"\$1\" 2>/dev/null | grep -q IsViewable; };
    is_viewable cell1 && is_viewable cell2 && is_viewable cell3 && is_viewable cell3-extra"
sleep 0.5

echo "--- placement"
expect_geometry cell1 "0 0 640 800" "cell 1 fills the left half"
expect_geometry cell2 "640 0 640 400" "cell 2 fills the top right"
expect_geometry cell3 "640 400 640 400" "cell 3 window from a child process lands in cell 3"
read -r ex ey ew eh <<< "$(geometry cell3-extra)"
if (( ex >= 640 && ey >= 400 && ex + ew <= 1280 && ey + eh <= 800 && ew < 640 )); then
    pass "second window of cell 3 floats inside cell 3"
else
    fail "second window of cell 3 floats inside cell 3 (got $ex $ey $ew $eh)"
fi

echo "--- containment"
xdotool search --name '^cell2$' windowmove 10 10 windowsize 1200 700
sleep 0.5
expect_geometry cell2 "640 0 640 400" "client move/resize request is overridden"
cc -o "$WORK/send_fullscreen" "$HERE/x11_send_fullscreen.c" -lX11
"$WORK/send_fullscreen" "$(xdotool search --name '^cell1$')"
sleep 0.5
expect_geometry cell1 "0 0 640 800" "fullscreen request stays inside the cell"

echo "--- STOY and F10"
cc -o "$WORK/x11_stoy_probe" "$HERE/x11_stoy_probe.c" -lX11
echo "stoy on" > "$CONTROL"
wait_for "STOY mapped" is_viewable "WonderWall scramble" && pass "STOY mask is shown" || fail "STOY mask is shown"
sleep 0.3
"$WORK/x11_stoy_probe" noise 0 0 1280 800 && pass "STOY shows moving TV static, not a black screen" \
    || fail "STOY shows moving TV static, not a black screen"
# xwininfo lists children top of the stack first.
top=$(xwininfo -root -children | grep -E '^\s+0x' | head -1)
[[ "$top" == *"WonderWall scramble"* ]] && pass "STOY is topmost" || fail "STOY is topmost (top: $top)"
xdotool search --name '^cell2$' windowmap windowraise >/dev/null 2>&1 || true
sleep 0.3
top=$(xwininfo -root -children | grep -E '^\s+0x' | head -1)
[[ "$top" == *"WonderWall scramble"* ]] && pass "STOY stays on top when a client raises itself" \
    || fail "STOY stays on top when a client raises itself (top: $top)"
echo "--- STOY hardening"
"$WORK/x11_stoy_probe" popup 3 &
POPUP_PID=$!
sleep 1.5
top=$(xwininfo -root -children | grep -E '^\s+0x' | head -1)
[[ "$top" == *"WonderWall scramble"* ]] && pass "STOY stays above a popup that keeps raising itself" \
    || fail "STOY stays above a popup that keeps raising itself (top: $top)"
wait "$POPUP_PID" 2>/dev/null || true
"$WORK/x11_stoy_probe" grabbed && pass "keyboard is held by WonderWall while STOY is on (keys never reach hidden apps)" \
    || fail "keyboard is held by WonderWall while STOY is on"
xdotool key 4
wait_for "scramble v4" grep -q "^scramble on v4" "$STATUS" && pass "the key 4 shows the text crawl while scrambled" || fail "the key 4 shows the text crawl while scrambled"
sleep 0.5
is_viewable "WonderWall scramble" && pass "the crawl covers the screen" || fail "the crawl covers the screen"
xdotool key 7 0
wait_for "scramble static" grep -q "^scramble on static" "$STATUS" && pass "the key 0 is TV static again; 7 does nothing" || fail "the key 0 is TV static again"
xdotool key F10
wait_for "STOY hidden" bash -c "! xwininfo -name 'WonderWall scramble' | grep -q IsViewable" \
    && pass "F10 removes STOY (recovery path)" || fail "F10 removes STOY (recovery path)"
wait_for "admin open" grep -q '^admin open' "$STATUS" && pass "F10 opens Admin View" || fail "F10 opens Admin View"
xdotool key Escape # opened while scrambled: Esc keeps it scrambled
wait_for "admin closed" grep -q '^admin closed' "$STATUS"
wait_for "scrambled again" grep -q '^scramble on' "$STATUS" && "$WORK/x11_stoy_probe" grabbed \
    && pass "Esc in Admin View opened while scrambled returns to the scrambled screen" \
    || fail "Esc returns to the scrambled screen ($(grep '^scramble \|^admin' "$STATUS" | tr '\n' ' '))"
xdotool key F9
wait_for "unscrambled" grep -q '^scramble off' "$STATUS"
"$WORK/x11_stoy_probe" grabbed && fail "keyboard is released again after STOY and Admin View" \
    || pass "keyboard is released again after STOY and Admin View"

echo "--- stop / start"
pid2=$(cell_pid 2)
echo "stop 2" > "$CONTROL"
wait_for "cell 2 stopped" status_has "^cell 2 stopped" && pass "stop marks cell 2 stopped" || fail "stop marks cell 2 stopped"
wait_for "cell 2 window gone" bash -c "! xwininfo -name cell2" && pass "cell 2 window is gone" || fail "cell 2 window is gone"
kill -0 "$pid2" 2>/dev/null && fail "cell 2 process is gone" || pass "cell 2 process is gone"
echo "start 2" > "$CONTROL"
wait_for "cell 2 back" is_viewable cell2 && sleep 0.3
expect_geometry cell2 "640 0 640 400" "restarted cell 2 returns to its cell"

echo "--- restart command"
pid2=$(cell_pid 2)
echo "restart 2" > "$CONTROL"
wait_for "cell 2 new pid" bash -c "p=\$(sed -n 's/^cell 2 running pid=\\([0-9]*\\).*/\\1/p' '$STATUS'); [[ -n \$p && \$p != $pid2 && \$p != 0 ]]" \
    && pass "restart replaces the process of cell 2" || fail "restart replaces the process of cell 2 ($(grep '^cell 2' "$STATUS"))"
wait_for "cell 2 window" is_viewable cell2 && sleep 0.3
expect_geometry cell2 "640 0 640 400" "restarted cell 2 is back in its cell"

echo "--- crash restart"
pid1=$(cell_pid 1)
kill -9 "$pid1"
wait_for "cell 1 restarted" bash -c "grep -q '^cell 1 running.*restarts=1' '$STATUS'" \
    && pass "crashed cell 1 restarts automatically" || fail "crashed cell 1 restarts automatically"
wait_for "cell 1 window" is_viewable cell1 && sleep 0.3
expect_geometry cell1 "0 0 640 800" "restarted cell 1 returns to its cell"

echo "--- process tree stop"
helper_children=$(pgrep -f -- '^(/bin/sh .*two-windows|xterm -T cell3|sleep 901)' | wc -l)
echo "stop 3" > "$CONTROL"
wait_for "cell 3 stopped" status_has "^cell 3 stopped"
wait_for "cell 3 tree gone" bash -c "! pgrep -f -- '^(/bin/sh .*two-windows|xterm -T cell3|sleep 901)'" || pgrep -af -- '^(/bin/sh .*two-windows|xterm -T cell3|sleep 901)'
left=$(pgrep -f -- '^(/bin/sh .*two-windows|xterm -T cell3|sleep 901)' | wc -l || true)
if (( helper_children >= 2 && left == 0 )); then
    pass "stopping cell 3 kills the whole process tree, including a setsid() escapee ($helper_children processes)"
else
    fail "stopping cell 3 kills the whole process tree, including a setsid() escapee (before $helper_children, after $left)"
fi

echo "--- shutdown"
echo quit > "$CONTROL"
wait_for "spike exit" bash -c "! kill -0 $SPIKE_PID"
remaining=$(pgrep -c xterm || true)
(( remaining == 0 )) && pass "shutdown stops all applications" || fail "shutdown stops all applications ($remaining left)"

echo "--- broken profile falls back to last-good"
if cmp -s "$WORK/profile.json" "$WORK/profile.json.last-good"; then
    pass "a profile that loads is kept as last-good"
else
    fail "a profile that loads is kept as last-good"
fi
echo '{"version": 1, "layout": {' > "$WORK/profile.json"   # truncated, like a bad edit
rm -f "$STATUS"
"$SPIKE" --profile "$WORK/profile.json" --control "$CONTROL" 2> "$WORK/lastgood.log" &
LG_PID=$!
wait_for "last-good in status" grep -q '^profile last-good error=.*JSON error' "$STATUS" \
    && pass "broken profile falls back to last-good and says why" \
    || fail "broken profile falls back to last-good ($(head -1 "$STATUS" 2>/dev/null))"
wait_for "cell1 from last-good" is_viewable cell1 && sleep 0.3
expect_geometry cell1 "0 0 640 800" "last-good layout and apps are restored"
echo quit > "$CONTROL"
wait_for "exit" bash -c "! kill -0 $LG_PID"
grep -q '"layout": {$' "$WORK/profile.json" && pass "the broken file is left for the operator, not overwritten" \
    || fail "the broken file is left for the operator"
rm -f "$STATUS"

echo "--- app catalog and allowlist"
mkdir -p "$WORK/catalog"
cat > "$WORK/catalog/settings.json" <<SETTINGS
{"version": 1, "allowCustomCommands": false,
 "apps": [{"id": "term", "name": "Terminal", "command": ["xterm", "-T", "catalog1", "-e", "sleep", "600"]}]}
SETTINGS
cat > "$WORK/catalog/profile.json" <<PROFILE
{"version": 1, "restart": true,
 "layout": {"version": 1, "rowWeights": [1, 1], "columnWeights": [1, 1],
   "cells": [{"id": 1, "row": 0, "column": 0, "rowSpan": 2, "columnSpan": 1},
             {"id": 2, "row": 0, "column": 1, "rowSpan": 1, "columnSpan": 1},
             {"id": 3, "row": 1, "column": 1, "rowSpan": 1, "columnSpan": 1}]},
 "apps": [{"cell": 1, "app": "term"},
          {"cell": 2, "command": ["xterm", "-T", "sneaky", "-e", "sleep", "600"]},
          {"cell": 3, "app": "ghost"}]}
PROFILE
"$SPIKE" --profile "$WORK/catalog/profile.json" --control "$CONTROL" 2> "$WORK/catalog.log" &
CAT_PID=$!
wait_for "catalog app" is_viewable catalog1 && sleep 0.3
expect_geometry catalog1 "0 0 640 800" "catalog app (settings.json next to the profile) starts in its cell"
grep -q '^settings ok apps=1 custom=denied' "$STATUS" && pass "settings are reported in the status" \
    || fail "settings are reported in the status ($(grep '^settings' "$STATUS"))"
grep -q '^cell 2 failed.*not allowed' "$STATUS" && pass "custom command is refused under the allowlist" \
    || fail "custom command is refused under the allowlist ($(grep '^cell 2' "$STATUS"))"
xwininfo -name sneaky >/dev/null 2>&1 && fail "the refused program never starts" || pass "the refused program never starts"
grep -q '^cell 3 failed.*not in the catalog' "$STATUS" && pass "unknown catalog id is reported" \
    || fail "unknown catalog id is reported ($(grep '^cell 3' "$STATUS"))"
echo quit > "$CONTROL"
wait_for "exit" bash -c "! kill -0 $CAT_PID"

echo '{"version": 1, "apps": [' > "$WORK/catalog/settings.json"
rm -f "$STATUS"
"$SPIKE" --profile "$WORK/catalog/profile.json" --control "$CONTROL" 2> "$WORK/catalog2.log" &
CAT_PID=$!
wait_for "broken settings" grep -q '^settings broken' "$STATUS" && sleep 0.5
if grep -q '^settings broken' "$STATUS" && ! pgrep -x xterm >/dev/null; then
    pass "broken settings fail closed: nothing starts"
else
    fail "broken settings fail closed ($(cat "$STATUS"))"
fi
echo quit > "$CONTROL"
wait_for "exit" bash -c "! kill -0 $CAT_PID"
rm -f "$STATUS"

echo "--- missing program"
cat > "$WORK/missing.json" <<PROFILE
{"version": 1, "restart": true,
 "layout": {"version": 1, "rowWeights": [1], "columnWeights": [1],
            "cells": [{"id": 1, "row": 0, "column": 0, "rowSpan": 1, "columnSpan": 1}]},
 "apps": [{"cell": 1, "command": ["/opt/does-not-exist/app"]}]}
PROFILE
"$SPIKE" --profile "$WORK/missing.json" --control "$CONTROL" 2> "$WORK/missing.log" &
MISSING_PID=$!
wait_for "error in status" grep -q 'No such file' "$STATUS" \
    && pass "a missing program is reported in the status ($(grep '^cell 1' "$STATUS" | cut -c1-60)...)" \
    || fail "a missing program is reported in the status ($(cat "$STATUS" 2>/dev/null))"
wait_for "failed state" grep -q '^cell 1 failed' "$STATUS" 20 \
    && pass "a program that never starts ends as failed (crash-loop guard)" \
    || fail "a program that never starts ends as failed ($(grep '^cell 1' "$STATUS"))"
echo quit > "$CONTROL"
wait_for "exit" bash -c "! kill -0 $MISSING_PID"

echo "--- remote configuration: wonderwall config (as over SSH, no display)"
mkdir -p "$WORK/remote"
cat > "$WORK/remote/settings.json" <<SETTINGS
{"version": 1, "allowCustomCommands": false,
 "apps": [{"id": "term-a", "name": "A", "command": ["xterm", "-T", "remoteA", "-e", "sleep", "600"]},
          {"id": "term-b", "name": "B", "command": ["xterm", "-T", "remoteB", "-e", "sleep", "600"]}]}
SETTINGS
cat > "$WORK/remote/profile.json" <<PROFILE
{"version": 1, "restart": true,
 "layout": {"version": 1, "rowWeights": [1], "columnWeights": [1],
            "cells": [{"id": 1, "row": 0, "column": 0, "rowSpan": 1, "columnSpan": 1}]},
 "apps": [{"cell": 1, "app": "term-a"}]}
PROFILE
RP="$WORK/remote/profile.json"
rm -f "$STATUS"
"$SPIKE" --profile "$RP" --control "$CONTROL" 2> "$WORK/remote.log" &
REMOTE_PID=$!
wait_for "remote A" is_viewable remoteA && sleep 0.3
expect_geometry remoteA "0 0 1280 800" "one cell fills the screen"
show=$(env -u DISPLAY "$SPIKE" --profile "$RP" config show)
[[ "$show" == *"1 row x 1 column"* && "$show" == *"A (term-a)"* ]] && pass "config show describes the running layout" \
    || fail "config show describes the running layout ($show)"
env -u DISPLAY "$SPIKE" --profile "$RP" config split 1 side-by-side > /dev/null \
    && env -u DISPLAY "$SPIKE" --profile "$RP" config set-app 2 term-b > /dev/null \
    && pass "config split and set-app succeed without a display" || fail "config split and set-app succeed without a display"
wait_for "remote B" is_viewable remoteB && sleep 0.5
expect_geometry remoteA "0 0 640 800" "the running WonderWall applies the new layout: cell 1 is the left half"
expect_geometry remoteB "640 0 640 800" "the new cell 2 runs the chosen app in the right half"
kill -0 "$REMOTE_PID" 2>/dev/null && pass "WonderWall keeps running (restarted in place)" || fail "WonderWall keeps running"
before=$(cat "$RP")
if env -u DISPLAY "$SPIKE" --profile "$RP" config set-app 2 nope > /dev/null 2>&1; then
    fail "an unknown app is refused"
else
    [[ "$(cat "$RP")" == "$before" ]] && pass "an unknown app is refused and nothing is written" \
        || fail "a refused change must not touch the profile"
fi
env -u DISPLAY "$SPIKE" --profile "$RP" config check > /dev/null && pass "config check accepts the result" \
    || fail "config check accepts the result"
# A cell scrambled in the profile is covered all the time, with its own look.
env -u DISPLAY "$SPIKE" --profile "$RP" config scramble 2 v4 > /dev/null
wait_for "cell 2 scrambled" bash -c "grep -q '^scrambled cells 2:v4' '$STATUS' && xwininfo -name 'WonderWall scramble cell' 2>/dev/null | grep -q IsViewable" \
    && pass "config scramble 2 v4 covers cell 2 with the text crawl" || fail "config scramble 2 v4 covers cell 2"
env -u DISPLAY "$SPIKE" --profile "$RP" config scramble 2 off > /dev/null
wait_for "cell 2 shown" bash -c "grep -q '^scrambled cells none' '$STATUS' && ! xwininfo -name 'WonderWall scramble cell' >/dev/null 2>&1" \
    && pass "config scramble 2 off shows cell 2 again" || fail "config scramble 2 off shows cell 2 again"
wait_for "remote B again" is_viewable remoteB
env -u DISPLAY "$SPIKE" --profile "$RP" --send "stop 2" > /dev/null \
    && wait_for "stop by --send" grep -q '^cell 2 stopped' "$STATUS" \
    && pass "--send (no display, as over SSH) reaches the running WonderWall" \
    || fail "--send (no display, as over SSH) reaches the running WonderWall"
[[ ! -e "$RP.commands" ]] && pass "the inbox is emptied" || fail "the inbox is emptied"
env -u DISPLAY "$SPIKE" --profile "$RP" --send "nonsense" > /dev/null 2>&1 \
    && fail "--send refuses an unknown command" || pass "--send refuses an unknown command"
echo quit > "$CONTROL"
wait_for "exit" bash -c "! kill -0 $REMOTE_PID"

echo "--- the wall: the clock app and logo.png in empty cells; --log"
mkdir -p "$WORK/wall"
cp "$HERE/../../package/common/logo.png" "$WORK/wall/logo.png"
cat > "$WORK/wall/settings.json" <<SETTINGS
{"version": 1, "allowCustomCommands": false,
 "apps": [{"id": "clock", "name": "Clock", "command": ["wonderwall:clock"]}]}
SETTINGS
cat > "$WORK/wall/profile.json" <<PROFILE
{"version": 1, "restart": false,
 "layout": {"version": 1, "rowWeights": [1], "columnWeights": [1, 1],
            "cells": [{"id": 1, "row": 0, "column": 0, "rowSpan": 1, "columnSpan": 1},
                      {"id": 2, "row": 0, "column": 1, "rowSpan": 1, "columnSpan": 1}]},
 "apps": [{"cell": 1, "app": "clock"}]}
PROFILE
rm -f "$STATUS"
"$SPIKE" --profile "$WORK/wall/profile.json" --control "$CONTROL" --log "$WORK/wall/ww.log" 2> "$WORK/wall.log" &
WALL_PID=$!
wait_for "clock running" grep -q '^cell 1 running' "$STATUS" && pass "the clock cell runs without a process" \
    || fail "the clock cell runs without a process"
sleep 1
green=$("$WORK/x11_stoy_probe" near 0 0 640 800 230 232 236 30)
(( green > 300 )) && pass "the clock is drawn in its cell ($green white pixels)" || fail "the clock is drawn in its cell ($green)"
logo=$("$WORK/x11_stoy_probe" far 640 0 640 800 24 26 30 60)
(( logo > 2000 )) && pass "the empty cell shows logo.png ($logo pixels)" || fail "the empty cell shows logo.png ($logo)"
edge=$("$WORK/x11_stoy_probe" far 640 0 640 120 24 26 30 60)
(( edge < 50 )) && pass "the logo is centred, the cell edge is plain" || fail "the logo is centred ($edge pixels at the edge)"
echo "stop 1" > "$CONTROL"
wait_for "clock stopped" grep -q '^cell 1 stopped' "$STATUS" && pass "stop turns the clock off" || fail "stop turns the clock off"
grep -qE '^[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9:]{8}Z cell 1: showing the clock' "$WORK/wall/ww.log" \
    && pass "--log writes time-stamped lines to the file" || fail "--log writes time-stamped lines to the file"
echo quit > "$CONTROL"
wait_for "exit" bash -c "! kill -0 $WALL_PID"

echo "--- the news app: a ticker in a low cell, a carousel in a big one (file:// feed; curl for http)"
mkdir -p "$WORK/news"
cat > "$WORK/news/feed.rss" <<'FEED'
<?xml version="1.0" encoding="UTF-8"?>
<rss version="2.0"><channel><title>Test news</title>
<item><title>First headline on the wall</title><description>A summary of the first story.</description></item>
<item><title>Second headline</title><description>And the second one.</description></item>
</channel></rss>
FEED
cat > "$WORK/news/settings.json" <<SETTINGS
{"version": 1, "allowCustomCommands": false,
 "apps": [{"id": "ticker", "name": "Ticker", "command": ["wonderwall:rss", "file://$WORK/news/feed.rss"]},
          {"id": "news", "name": "News", "command": ["wonderwall:rss", "file://$WORK/news/feed.rss", "http://127.0.0.1:9/feed"]}]}
SETTINGS
cat > "$WORK/news/profile.json" <<PROFILE
{"version": 1, "restart": false,
 "layout": {"version": 1, "rowWeights": [1, 7], "columnWeights": [1],
            "cells": [{"id": 1, "row": 0, "column": 0, "rowSpan": 1, "columnSpan": 1},
                      {"id": 2, "row": 1, "column": 0, "rowSpan": 1, "columnSpan": 1}]},
 "apps": [{"cell": 1, "app": "ticker"}, {"cell": 2, "app": "news"}]}
PROFILE
rm -f "$STATUS"
"$SPIKE" --profile "$WORK/news/profile.json" --control "$CONTROL" --log "$WORK/news/ww.log" 2> "$WORK/news.log" &
NEWS_PID=$!
wait_for "ticker items" grep -q '^ticker 1 items=2' "$STATUS" && pass "the ticker cell reads its feed" \
    || fail "the ticker cell reads its feed ($(grep '^ticker' "$STATUS"))"
wait_for "carousel items" grep -q '^ticker 2 items=2' "$STATUS" && pass "the carousel cell reads its feed" \
    || fail "the carousel cell reads its feed ($(grep '^ticker' "$STATUS"))"
sleep 1
strip=$("$WORK/x11_stoy_probe" far 0 0 1280 100 24 26 30 60)
(( strip > 100 )) && pass "the ticker shows headlines ($strip pixels)" || fail "the ticker shows headlines ($strip)"
big=$("$WORK/x11_stoy_probe" far 0 100 1280 700 24 26 30 60)
(( big > 500 )) && pass "the carousel shows a story ($big pixels)" || fail "the carousel shows a story ($big)"
wait_for "curl answer" grep -q 'feed http://127.0.0.1:9/feed: ' "$WORK/news/ww.log" \
    && pass "an http feed is fetched by curl and a failure is logged" \
    || fail "an http feed is fetched by curl and a failure is logged"
echo "stop 1" > "$CONTROL"
wait_for "ticker stopped" grep -q '^cell 1 stopped' "$STATUS" && ! grep -q '^ticker 1' "$STATUS" \
    && pass "stop turns the ticker off" || fail "stop turns the ticker off"
echo quit > "$CONTROL"
wait_for "exit" bash -c "! kill -0 $NEWS_PID"

if (( FAILURES > 0 )); then
    echo "=== $FAILURES check(s) failed. Spike log:"
    cat "$WORK/spike.log"
    exit 1
fi
echo "=== all checks passed"
