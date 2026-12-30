#!/bin/bash
# Low-latency encoding sessions reach the Intel encoder when macOS refuses them, only with the switch on, also from a module that is
# loaded late, whatever way its imports are bound. Needs the Intel GPU with the driver running; says SKIP without it.
#   LIB=<libnmxvt.dylib> uses a library that is already built.
set -euo pipefail
cd "$(dirname "$0")/../.."
T=$(mktemp -d "${TMPDIR:-/tmp}/lowlat.XXXXXX"); trap 'rm -rf "$T"' EXIT; FW="-framework Foundation -framework VideoToolbox -framework CoreMedia -framework CoreVideo"
S=tools/tests/host/lowlat_test.m; CF="-fobjc-arc -O2 -Wall -Wno-unused-parameter"
if [ -z "${LIB:-}" ]; then XEVIDEO_OUT=$T bash video/build.sh >/dev/null 2>&1; LIB=$T/libnmxvt.dylib; fi
clang $CF -o "$T/host" $S $FW &
# bound at first use and found by name in any image, as Discord's module; and bound at load
clang $CF -DMODULE -mmacosx-version-min=10.15 -bundle -undefined dynamic_lookup -o "$T/lazy.node" $S -framework Foundation -framework CoreMedia -framework CoreVideo 2>/dev/null &
clang $CF -DMODULE -mmacosx-version-min=13.0 -bundle -o "$T/now.node" $S $FW &
wait
bad=0
for on in 0 1; do for m in lazy now; do
    echo "== switch $on, module bound: $m"; r=0
    DYLD_INSERT_LIBRARIES=$LIB XEVT_LOWLAT=$on perl -e 'alarm 40; exec @ARGV or die' "$T/host" $on "$T/$m.node" 2>/dev/null || r=$?
    [ $r = 77 ] && exit 0
    [ $r = 0 ] || { bad=1; [ $r = 1 ] || echo "FAIL: ended with $r"; }
done; done
[ $bad = 0 ] && echo "all ok"
exit $bad
