#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Run the production resume and gate code against a virtual clock and two fake GTs.
set -euo pipefail
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
src=xkpi/src/i915/xg_i915_pm.c
sed -n '/^\/\* --- the gates --- /,/^\/\* --- the GGTT entries in use --- /p' "$src" >"$tmp/gates.inc"
sed -n '/^\/\* --- up --- /,/^\/\* --- a GPU that i915 gave up on --- /p' "$src" >"$tmp/up.inc"
grep -q '^xg_exec_enter(' "$tmp/gates.inc"
grep -q '^xg_i915_pm_resume(' "$tmp/up.inc"
clang -std=gnu11 -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I"$tmp" tools/tests/host/xg_pm_up.c -o "$tmp/check"
"$tmp/check"
