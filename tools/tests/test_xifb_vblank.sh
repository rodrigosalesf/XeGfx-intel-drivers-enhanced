#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Run IntelFB's VBL registration and interrupt paths with a synthetic XeGfx
# service. Keep the callbacks and the firmware switch separate in the test.
set -euo pipefail
R=$(cd "$(dirname "$0")/../.." && pwd)
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
D="$R/kexts/XeGfxIntelFB/intelfb.cpp"
sed -n -e '/^#define XIFB_VBL_SLOTS /p' \
       -e '/^    struct Vbl /,/^    \/\/ XeGfx keeps pages/p' \
       -e '/^    bool vblProgram(/,/^    bool vblUpdate(/p' \
       -e '/^    bool vblUpdate(/,/^    }/{ /bool vblUpdate(/!p; }' \
       -e '/^    IOReturn registerForInterruptType(/,/^    IOReturn getTimingInfoForDisplayMode(/{ /getTimingInfoForDisplayMode/!p; }' \
       "$D" > "$T/vbl.inc"
sed '/^#include/d' "$R/xkpi/src/i915/xg_vblank.c" > "$T/irq.inc"
for san in address,undefined thread; do
    clang++ -std=c++17 -O1 -g -pthread -Wall -Wextra -Werror -Wno-unused-function \
        -fsanitize="$san" -fno-sanitize-recover=all -I"$T" \
        "$R/tools/tests/host/xifb_vblank.cpp" -o "$T/vbl"
    perl -e 'alarm 30; exec @ARGV or die' "$T/vbl"
done
