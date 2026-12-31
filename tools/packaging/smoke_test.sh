#!/usr/bin/env bash
# Runs a built package the way a player gets it, headless:
#   tools/packaging/smoke_test.sh <package.dmg|package.tar.gz> <screenshot.png>
# Unpacks it into a fresh folder, makes the game read-only (an installed game cannot write
# beside itself), starts it with no arguments but the headless ones and checks the last frame.
set -euo pipefail

pkg=${1:?package}
shot=${2:?screenshot path}
work=$(mktemp -d)
cleanup() { chmod -R u+w "$work" 2>/dev/null || true; rm -rf "$work"; }
trap cleanup EXIT

case "$pkg" in
*.dmg)
    mnt="$work/mnt"
    mkdir -p "$mnt"
    hdiutil attach -nobrowse -readonly -mountpoint "$mnt" "$pkg" >/dev/null
    cp -R "$mnt/Sofia's World.app" "$work/"
    hdiutil detach "$mnt" >/dev/null
    codesign --verify --deep "$work/Sofia's World.app"
    exe="$work/Sofia's World.app/Contents/MacOS/sofias-world"
    root="$work/Sofia's World.app"
    ;;
*.tar.gz)
    tar -C "$work" -xzf "$pkg"
    exe="$work/SofiasWorld/sofias-world"
    root="$work/SofiasWorld"
    ;;
*) echo "error: unknown package $pkg" >&2; exit 1 ;;
esac

chmod -R a-w "$root"
"$exe" --headless --frames 120 --size 1280x720 --screenshot "$shot"

if [ "$(uname -s)" = Darwin ]; then size=$(stat -f %z "$shot"); else size=$(stat -c %s "$shot"); fi
echo "Screenshot: $size bytes"
if [ "$size" -lt 20000 ]; then
    echo "error: the screenshot is missing or nearly empty ($size bytes)" >&2
    exit 1
fi
