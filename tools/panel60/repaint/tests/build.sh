#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Build the two manual visual checks. Do not launch, capture or change settings.
set -euo pipefail
[[ "$#" -eq 1 && ! -e "$1" && ! -L "$1" ]] || exit 64
src="$(cd "$(dirname "$0")" && pwd)"
mkdir "$1"
testapp="$1/XeGfx Video Check.app"
mkdir -p "$testapp/Contents/MacOS" "$1/media"
cp "$src/Info.plist" "$testapp/Contents/Info.plist"
cp "$src/media/index.html" "$1/media/"
/usr/bin/plutil -lint "$testapp/Contents/Info.plist"
flags=(-arch x86_64 -std=gnu11 -O2 -Wall -Wextra -Werror -fobjc-arc -fblocks
    -mmacosx-version-min=26.0 -framework Cocoa -framework ScreenCaptureKit
    -framework QuartzCore -framework CoreGraphics)
xcrun clang "${flags[@]}" -I"$src/.." "$src/bandcheck.m" -o "$1/bandcheck"
# Keep the relative filenames used when recording the fixture's UUID.
# CVDisplayLink counts callbacks only, never delivered frames.
cp "$src/transition.m" "$1/transition.m"
(
    cd "$1"
    xcrun clang -arch x86_64 -std=gnu11 -O2 -Wall -Wextra -Werror -Wno-deprecated-declarations \
        -fobjc-arc -fblocks -mmacosx-version-min=26.0 -framework Cocoa -framework WebKit \
        -framework ScreenCaptureKit -framework QuartzCore -framework CoreVideo -framework CoreGraphics \
        transition.m -o transition-v2
)
mv "$1/transition-v2" "$testapp/Contents/MacOS/transition"
for target in "$testapp" "$1/bandcheck"; do
    /usr/bin/codesign --force -s - "$target"
    /usr/bin/codesign --verify --strict "$target"
done
