#!/bin/bash
# Build the production paths with instrumented CoreVideo/IOSurface and Vulkan consumers.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "$here/../../../.." && pwd)"
build="$(mktemp -d "${TMPDIR:-/tmp}/xe-video.XXXXXXXX")"
trap 'rm -rf "$build"' EXIT
vk=${XEVIDEO_VK_INC:-${XEGFX_DEPS:-$HOME/src/deps}/Vulkan-Headers/include}
for test in vt_output host_import encoder_input pixel_pool; do
    xcrun clang -std=gnu11 -fblocks -O2 -g -fvisibility=hidden -Wall -Wextra -Wno-unused-function -Wno-unused-parameter -Werror -Wno-missing-field-initializers \
      -fsanitize=address,undefined -fno-sanitize-recover=all -I"$root" -I"$vk" "$here/$test.c" -Wl,-dead_strip \
      -framework CoreFoundation -framework CoreVideo -framework IOSurface -o "$build/$test"
    "$build/$test"
done
