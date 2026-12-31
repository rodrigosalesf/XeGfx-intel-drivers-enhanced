#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
set -euo pipefail
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
src=kexts/XeGfxAccel/accel
# Keep the real consumer, timer and counters. Substitute only the IOKit bridge.
sed -n '/^#include "xe_boost.h"/,/^static int nvXeGtMin(/ { /^static int nvXeGtMin(/!p; }
        /^static void nvXeBoostRun(/,/^SYSCTL_INT(_debug, OID_AUTO, xeaccel_boost,/ { /^SYSCTL_INT/!p; }' \
    "$src/nvrm-accel.cpp" > "$tmp/boost.inc"
clang++ -std=c++17 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I"$tmp" -I"$src" tools/tests/host/xe_boost_timer.cpp -o "$tmp/test"
"$tmp/test"
