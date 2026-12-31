#!/bin/bash
set -euo pipefail
test "$#" -eq 2 && [ ! -e "$2" ] || exit 64
xcrun clang -arch x86_64 -std=gnu11 -O2 -Wall -Wextra -Werror -Wno-deprecated-declarations \
  -mmacosx-version-min=26.0 -fobjc-arc -fblocks -framework AppKit -framework CoreVideo \
  -framework Metal -framework CoreGraphics -framework QuartzCore "$1" -o "$2"
codesign -fs - "$2"
codesign --verify --strict "$2"
