#!/bin/bash
# Save and wake code, run against an instrumented MMIO array, never the live GGTT.
set -euo pipefail
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
s=xkpi/src/i915/xg_i915_pm.c
sed -n '/^struct xg_pte_save {/,/^static u64 xg_pte_pages;/p' "$s" > "$tmp/ggtt.inc"
sed -n '/^\/\* --- the GGTT entries in use ---/,/^\/\* --- down ---/p' "$s" >> "$tmp/ggtt.inc"
grep -q '^xg_ggtt_restore(' "$tmp/ggtt.inc"
clang -std=gnu11 -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I"$tmp" tools/tests/host/xg_ggtt.c -o "$tmp/test"
"$tmp/test"
