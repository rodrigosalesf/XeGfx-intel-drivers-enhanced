#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
s=kexts/XeGfxAccel/accel/nvrm-accel.cpp
sed -n '/^static int gSurfGpuOn = /,/^\/\/ GPU clock floor while the desktop/p' "$s" | sed '$d' > "$tmp/surf.inc"
echo '#endif' >> "$tmp/surf.inc"
sed -n '/^static bool nvSurfWaitReady(unsigned int id, unsigned waitMs)$/,/^}/p' "$s" >> "$tmp/surf.inc"
clang++ -std=c++17 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I"$tmp" tools/tests/host/surf.cpp -o "$tmp/kernel"
"$tmp/kernel"
sed -n '/^static const void \*const nvmtl_ws_marks_key/,/^static void nvmtl_surface_finish_writes(/p' \
    plugin/NVMTLEventSync.m | sed '$d' > "$tmp/marks.inc"
sed -n '/^- (BOOL)commitAndWaitUntilSubmitted {$/,/^}/p' plugin/NVMTLObjects.m > "$tmp/present.inc"
clang -std=gnu11 -fobjc-arc -fblocks -framework Foundation -framework IOSurface -O1 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -fno-sanitize-recover=all -I"$tmp" tools/tests/host/surf.m -o "$tmp/plugin"
"$tmp/plugin"
sed -n '/^static pthread_once_t g_xe_mark_protocol_once/,/^uint32_t nvmtl_vk_surface_gpu_mark(/p' \
    plugin/nvmtl_vk.c | sed '$d' > "$tmp/transport.inc"
sed -n '/^uint32_t nvmtl_vk_surface_gpu_mark(/,/^}/p' plugin/nvmtl_vk.c >> "$tmp/transport.inc"
clang -std=gnu11 -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I"$tmp" tools/tests/host/surf_transport.c -o "$tmp/transport"
"$tmp/transport" 0
"$tmp/transport" 1
