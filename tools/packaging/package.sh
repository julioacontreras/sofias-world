#!/usr/bin/env bash
# Builds the downloadable package from a compiled build folder:
#   tools/packaging/package.sh <build-dir> <version> <out-dir>
# macOS: SofiasWorld-<version>-macos-<arch>.dmg (the app and a link to /Applications).
# Linux: SofiasWorld-<version>-linux-<arch>.tar.gz (SofiasWorld/sofias-world starts the game).
# Prints the package path on the last line.
set -euo pipefail

build=${1:?build dir}
version=${2:?version}
out=${3:?out dir}
here=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$out"
out=$(cd "$out" && pwd)
stage=$(mktemp -d)
trap 'rm -rf "$stage"' EXIT

arch=$(uname -m)
[ "$arch" = "aarch64" ] && arch=arm64

cmake --install "$build" --prefix "$stage/root" >/dev/null

case "$(uname -s)" in
Darwin)
    app="$stage/root/Sofia's World.app"
    # Every library but the system's must be linked in statically: nothing from Homebrew or the build.
    if otool -L "$app/Contents/MacOS/sofias-world" | tail -n +2 | grep -Ev '^\s*(/System/Library/|/usr/lib/)'; then
        echo "error: the executable links libraries that a player's Mac does not have (above)" >&2
        exit 1
    fi
    # Ad-hoc signature: Apple silicon refuses to run unsigned code. Not a Developer ID: macOS
    # still asks the player to confirm the first launch (README, "macOS").
    codesign --force --deep --sign - "$app"
    dmg_src="$stage/dmg"
    mkdir -p "$dmg_src"
    mv "$app" "$dmg_src/"
    ln -s /Applications "$dmg_src/Applications"
    pkg="$out/SofiasWorld-$version-macos-$arch.dmg"
    rm -f "$pkg"
    hdiutil create -volname "Sofia's World" -srcfolder "$dmg_src" -fs HFS+ -format UDZO -ov "$pkg" >/dev/null
    ;;
Linux)
    exe="$stage/root/SofiasWorld/bin/engine"
    echo "Shared libraries the game needs on the player's system:"
    ldd "$exe" | awk '{print "  " $1}'
    if ldd "$exe" | grep -q 'not found'; then
        echo "error: missing shared libraries (above)" >&2
        exit 1
    fi
    strip "$exe"
    pkg="$out/SofiasWorld-$version-linux-$arch.tar.gz"
    tar -C "$stage/root" -czf "$pkg" SofiasWorld
    ;;
*)
    echo "error: no package for $(uname -s) yet" >&2
    exit 1
    ;;
esac
echo "$pkg"
