#!/bin/bash
# Use the monitor loop and i915 call as built, substituting pressure events,
# the device and the final GEM operation. No memory stress on the host.
set -euo pipefail
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
awk '/^xg_i915_reclaim\(/{print prev; p=1} p{print} p&&/^}/{exit} {prev=$0}' \
    xkpi/src/i915/xg_i915_pm.c > "$tmp/reclaim.inc"
test -s "$tmp/reclaim.inc" || { echo 'missing i915 pressure bridge'; exit 1; }
clang++ -std=c++17 -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I"$tmp" -Ishim/src/xnu -Ishim/include tools/tests/host/xg_pressure.cpp -o "$tmp/test"
"$tmp/test"
