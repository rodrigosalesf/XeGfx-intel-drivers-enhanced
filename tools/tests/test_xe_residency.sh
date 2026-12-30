#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
for san in address,undefined thread; do
  /usr/bin/clang -arch x86_64 -std=gnu11 -fobjc-arc -fblocks -O1 -g -Wall -Wextra -Werror \
      -mmacosx-version-min=15.0 -framework Metal -framework Foundation -Iplugin \
      -fsanitize="$san" -fno-sanitize-recover=all tools/tests/host/residency.m -o "$tmp/test"
  "$tmp/test"
done
