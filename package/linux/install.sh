#!/bin/sh
# Installs WonderWall as a login session, next to the desktop:
#
#   sudo ./install.sh            program in /opt/WonderWall, session "WonderWall"
#   sudo ./install.sh --remove   takes both away again (your ~/.config/wonderwall stays)
#
# Then log out, pick "WonderWall" under the cog on the login screen, log in.
# Nothing is downloaded or installed from the internet: the login screen and
# the X server that come with Ubuntu start WonderWall instead of the desktop.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
prefix=${WW_PREFIX:-/opt/WonderWall}
sessions=${WW_SESSIONS:-/usr/share/xsessions}
session="$sessions/wonderwall.desktop"

if [ "$(id -u)" != 0 ]; then
    echo "Run it with sudo: sudo $0 $*" >&2
    exit 1
fi

if [ "${1:-}" = "--remove" ]; then
    rm -f "$session"
    rm -rf "$prefix"
    echo "Removed $prefix and the WonderWall session. Your layouts in ~/.config/wonderwall are kept."
    exit 0
fi

if [ ! -x "$here/wonderwall" ]; then
    echo "No wonderwall program next to this script ($here)." >&2
    exit 1
fi

mkdir -p "$prefix"
if [ "$here" != "$prefix" ]; then
    for f in "$here"/*; do
        [ -f "$f" ] || continue
        name=$(basename "$f")
        if [ "$name" = "settings.json" ] && [ -e "$prefix/settings.json" ] && ! cmp -s "$f" "$prefix/settings.json"; then
            # The app catalog may have been changed for this machine: keep it.
            cp "$f" "$prefix/settings.json.new"
            echo "Kept your $prefix/settings.json; the delivered one is settings.json.new."
            continue
        fi
        # Via a new name and a rename: the program may be running.
        cp "$f" "$prefix/.$name.new"
        mv -f "$prefix/.$name.new" "$prefix/$name"
    done
fi
chown -R root:root "$prefix"
chmod 755 "$prefix"
find "$prefix" -maxdepth 1 -type f -exec chmod 644 {} +
chmod 755 "$prefix/wonderwall" "$prefix"/*.sh

mkdir -p "$sessions"
cat > "$session" <<SESSION
[Desktop Entry]
Name=WonderWall
Comment=The WonderWall screen wall instead of the desktop
Exec=$prefix/session.sh
TryExec=$prefix/wonderwall
Type=Application
DesktopNames=WonderWall
SESSION
chmod 644 "$session"

echo "Installed in $prefix, with the login session \"WonderWall\" ($session)."
echo "Log out, choose WonderWall under the cog on the login screen and log in."
echo "F10 opens Admin View; the layout and log are in ~/.config/wonderwall."
