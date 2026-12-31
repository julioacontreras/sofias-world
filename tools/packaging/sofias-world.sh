#!/bin/sh
# Sofia's World launcher: runs the engine next to this script; it finds bin/game on its own.
# Saves go to ${XDG_DATA_HOME:-~/.local/share}/Sofia's World/saves.
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
exec "$here/bin/engine" "$@"
