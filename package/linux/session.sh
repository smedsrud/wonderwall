#!/bin/sh
# The WonderWall login session (see install.sh). The program and the app
# catalog (settings.json) stay where they were installed, owned by root, so
# the person at the screen cannot change which apps may run. The layout
# (profile.json), the pictures and the log are the user's own, in
# ~/.config/wonderwall: Admin View saves there.
here=$(cd "$(dirname "$0")" && pwd)
data="${XDG_CONFIG_HOME:-$HOME/.config}/wonderwall"
mkdir -p "$data"
# First start: the delivered layout and pictures. Later: the user's own.
for f in "$here"/profile.json "$here"/*.png "$here"/scramble-*.txt; do
    [ -f "$f" ] && [ ! -e "$data/$(basename "$f")" ] && cp "$f" "$data/"
done
exec "$here/wonderwall" --profile "$data/profile.json" --settings "$here/settings.json" \
    --log "$data/wonderwall.log" "$@"
