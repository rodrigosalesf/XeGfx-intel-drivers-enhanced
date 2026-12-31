#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
set -euo pipefail
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
awk '/^xg_i915_idle\(/{print prev; p=1} p{print} p&&/^}/{exit} {prev=$0}' \
    xkpi/src/i915/xg_i915_pm.c > "$tmp/idle.inc"
test -s "$tmp/idle.inc" || { echo 'missing i915 idle bridge'; exit 1; }
clang -std=gnu11 -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I"$tmp" -Ishim/src/xnu -Ishim/include tools/tests/host/xg_idle.c -o "$tmp/test"
"$tmp/test"
