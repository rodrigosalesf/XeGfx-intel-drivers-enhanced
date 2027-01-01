#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Build to an unused directory. Do not install, activate or edit login items.
set -euo pipefail
[[ "$#" -eq 1 && "$1" == *.app && ! -e "$1" && ! -L "$1" ]] || exit 64
src="$(cd "$(dirname "$0")" && pwd)"
dest="$1/Contents"
mkdir "$1"
mkdir -p "$dest/MacOS" "$dest/Resources"
cp "$src/Info.plist" "$dest/Info.plist"
/usr/bin/plutil -lint "$dest/Info.plist"
xcrun clang -arch x86_64 -O2 -Wall -Wextra -Werror -std=gnu11 -fobjc-arc -fblocks \
    -mmacosx-version-min=26.0 -framework Cocoa -framework ServiceManagement -framework QuartzCore -framework CoreGraphics \
    "$src/main.m" -o "$dest/MacOS/XeGfxRepaint"
/usr/bin/codesign --force -s - "$1"
/usr/bin/codesign --verify --strict "$1"
