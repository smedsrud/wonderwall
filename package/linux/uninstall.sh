#!/bin/sh
# Takes away what install.sh put in place: the program folder
# (/opt/WonderWall) and the "WonderWall" login session.
#
#   sudo ./uninstall.sh
#
# The layouts, pictures and log in ~/.config/wonderwall are kept. A
# WonderWall that is running goes on until it is quit or you log out.
set -eu
prefix=${WW_PREFIX:-/opt/WonderWall}
sessions=${WW_SESSIONS:-/usr/share/xsessions}
session="$sessions/wonderwall.desktop"

if [ "$(id -u)" != 0 ]; then
    echo "Run it with sudo: sudo $0 $*" >&2
    exit 1
fi

# Leave the folder first, in case this is the installed copy.
cd /
rm -f "$session"
rm -rf "$prefix"
echo "Removed $prefix and the WonderWall session. Your layouts in ~/.config/wonderwall are kept."
