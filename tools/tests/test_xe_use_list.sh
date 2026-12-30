#!/bin/bash
# Exercise the exact ANV memory list builder with either array growth failing.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
sed -n '/^typedef struct { void \*\*m; unsigned char \*how;/,/^static void nvmtl_use_buffer(/{ /^static void nvmtl_use_buffer(/!p; }' "$here/../../plugin/NVMTLEventSync.m" > "$tmp/list.inc"
"${CC:-/usr/bin/clang}" -std=gnu11 -O1 -g -Wall -Wextra -Werror -I"$tmp" \
    -fsanitize=address,undefined -fno-sanitize-recover=all "$here/host/xe_use_list.c" -o "$tmp/check"
"$tmp/check"
