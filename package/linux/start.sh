#!/bin/sh
# Starts WonderWall with the profile, catalog and pictures in this folder.
# Run it as the X session (for example from ~/.xinitrc: exec /opt/wonderwall/start.sh).
here=$(cd "$(dirname "$0")" && pwd)
exec "$here/wonderwall" --profile "$here/profile.json" --log "$here/wonderwall.log" "$@"
