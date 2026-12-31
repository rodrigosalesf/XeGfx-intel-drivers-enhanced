#!/bin/bash
# The whole of XeGfxIntelFB, run as an ordinary program on six simulated laptops (display 12 and 13, with their own registers and
# panels), through what macOS does with it: start, cursor and flips, every mode, brightness, the panel off and on, display sleep, a
# sleep that keeps the power, a dark wake, S3 with the power cut. After each step there must be a picture on the panel, nothing the
# hardware forbids, and the settings as before. Then bugs we had are put back one by one, and each must be noticed.
#   tools/tests/test_xifb_sim.sh            all of it
#   tools/tests/test_xifb_sim.sh <machine> <scenario> [-v] [boot-arg=value ...]     one run, to look into (KEXT=<folder>: another version of the kext)
cd "$(dirname "$0")/../.." || exit 1
K=${KEXT:-kexts/XeGfxIntelFB}; S=tools/tests/host/fbsim; T=$(mktemp -d "${TMPDIR:-/tmp}/xifbsim.XXXXXX") || exit 1; trap 'rm -rf "$T"' EXIT
# macOS's kernel headers, empty: kernel.h has what the kext uses of them
for h in IOKit/{IOBufferMemoryDescriptor,IODeviceTreeSupport,IOLib,IOLocks,IORegistryEntry,IOService}.h IOKit/acpi/IOACPIPlatformDevice.h IOKit/ndrvsupport/IONDRVFramebuffer.h IOKit/pci/IOPCIDevice.h \
         kern/{clock,thread_call,sched_prim}.h libkern/c++/{OSData,OSString}.h libkern/libkern.h mach/kmod.h pexpert/pexpert.h; do
    mkdir -p "$T/inc/$(dirname "$h")"; echo '#pragma once' > "$T/inc/$h"
done
# the four functions through which the kext reaches the registers; nothing else is changed
cat > "$T/regs.sed" <<'S'
s/^(static uint32_t xr\(uint32_t o\)) \{ .*\}$/\1 { return hwRead(o); }/
s/^(static void xw\(uint32_t o, uint32_t v\)) \{ .*\}$/\1 { hwWrite(o, v); }/
s/^(    uint32_t rd\(uint32_t o\)) \{ .*\}$/\1 { return hwRead(o); }/
s/^(    void wr\(uint32_t o, uint32_t v\)) \{ .*\}$/\1 { hwWrite(o, v); }/
S
build() {                                                              # build <folder> <sed or nothing> <flags>
    mkdir -p "$1"; cp "$K"/*.h "$1/"; sed -E -f "$T/regs.sed" "$K/intelfb.cpp" > "$1/intelfb.sim.cpp"
    [ "$(diff "$K/intelfb.cpp" "$1/intelfb.sim.cpp" | grep -c '^>')" = 4 ] || { echo "the register functions of intelfb.cpp are not where they were"; return 1; }
    if [ -n "$2" ]; then
        cat "$1"/intelfb.sim.cpp "$1"/*.h > "$1/was"
        for f in "$1"/intelfb.sim.cpp "$1"/*.h; do sed -E "$2" "$f" > "$1/x" && mv "$1/x" "$f"; done
        cat "$1"/intelfb.sim.cpp "$1"/*.h | cmp -s - "$1/was" && { echo "the mistake changes nothing"; return 1; }
    fi
    /usr/bin/clang++ -std=c++17 -O1 -g $3 -w -DMODULE_VERSION='"sim"' -I "$1" -I "$T/inc" -I "$S" -I "$K" -I "$K/dmc" -o "$1/sim" "$S/sim.cpp" > "$1/log" 2>&1 ||
        { echo "does not build: $(grep -m1 error "$1/log")"; return 1; }
}
run() { perl -e 'alarm 90; exec @ARGV or die' "$@"; }
# Exercise the actual worker and the framebuffer in one process. Only
# the main image needs the worker. Keep the FB-only mutations independent.
A=kexts/XeGfxAccel/accel
cp "$A/xe_panel_timing.h" "$T/inc/" || exit 1
sed -nE '/^static (void|IOReturn|bool|int) (nvXeTimeNote|nvXeFlipCall|nvXeFlipArm|nvXeFlipLive|nvXeFlipHome|nvXeFlipFrame|nvXeEnsureSource|nvXeSwapRun|nvXeSwapStart|nvXeStartDirect)\([^;]*$/,/^}/p' \
    "$A/nvrm-accel.cpp" > "$T/inc/worker.inc" || exit 1
[ "$(grep -c '^static ' "$T/inc/worker.inc")" = 10 ] || { echo "unexpected Intel swap functions"; exit 1; }
build "$T/main" "" "-DXIFB_TEST_SWAP -fsanitize=address,undefined -fno-sanitize-recover=undefined" || exit 1
if [ $# -gt 0 ]; then run "$T/main/sim" "$@"; exit; fi

P=xeintelfbpower; ALL=$P=0x38000; bad=0; N=0
one() { local o="$T/o.$N"; run "$T/main/sim" "$@" > "$o" 2>&1 || echo "$*" > "$o.bad"; }
for m in g15 acer46a3 xps9320 lat7430 legion46a6 lat3450; do
    for c in start modes light panel sleep; do one $m $c & N=$((N + 1)); done; wait
    for v in 0x8000 0x18000 0x38000; do for c in sleep light; do one $m $c $P=$v & N=$((N + 1)); done; done; wait
    one $m s3 $ALL & N=$((N + 1)); one $m modes $ALL +modesleep=3 & N=$((N + 1)); one $m modes $ALL +modesleep=2 & N=$((N + 1)); one $m modes $P=0x8000 +modesleep=1 & N=$((N + 1)); wait
done
# The stock boot policy must remain inactive. Check the real start, modes, WSAA and S3 paths.
for a in "" "xegfxaci=1 xeintelfbpipemisc=0" "-xegfx-adlp-visual +corrupt=1" "-xegfx-adlp-visual -xegfx-adlp-visual-round -xegfx-adlp-visual-st1"; do
    one acer46a3 start +expect_misc=0x01000050 $a & N=$((N + 1))
done; wait
for c in start sleep s3 "modes xeintelfbhidpi=1 +modesleep=2"; do
    one acer46a3 $c $ALL -xegfx-adlp-visual +expect_misc=0x01800150 & N=$((N + 1))
done; wait
for a in "" "+late=1" "-xegfx_nodither" "-xegfx_nodither +late=1"; do
    one acer46a3 panelresume -xegfx-adlp-visual $a & N=$((N + 1))
done; wait
one acer46a3 panelresume xegfxaci=1 +late=1 +exhaust=1 & N=$((N + 1))
one acer46a3 start -xegfx_nodither +expect_misc=0x01000050 & N=$((N + 1))
one acer46a3 start xegfxaci=1 -xegfx-adlp-visual-st1 +expect_misc=0x01800154 & N=$((N + 1))
one lat7430 start -xegfx-adlp-visual +expect_misc=0 & N=$((N + 1))
wait
# The real platform function at the negotiated mode and under IRQ loss.
one acer46a3 worker60 -xegfx_vsync_tune +acer=1 & N=$((N + 1))
one acer46a3 pace60 -xegfx_vsync_tune +acer=1 & N=$((N + 1))
one acer46a3 pace60 +vlab=1 +acer=1 & N=$((N + 1))
one acer46a3 worker60 +vlab=1 +acer=1 & N=$((N + 1))
one acer46a3 pace60 +vlab=2 +acer=1 +decline=1 & N=$((N + 1))
one acer46a3 pace60 +vlab=1 +acer=3 +decline=1 & N=$((N + 1))
one acer46a3 pace60 +vlab=1 +acer=1 +corrupt=1 +decline=1 & N=$((N + 1))
one acer46a3 pace60 +vlab=1 +acer=1 -xeintelfbnovbl +decline=1 & N=$((N + 1))
wait
for a in "+acer=1" "+acer=1 -xegfx_vsync_tune +corrupt=1" "+acer=3 -xegfx_vsync_tune" "+acer=1 -xegfx_vsync_tune -xeintelfbnovbl"; do
    one acer46a3 pace60 +decline=1 $a & N=$((N + 1))
done; wait
# One EDID cache per built-in panel, across valid and corrupt extensions.
for args in "" "+extension=1" "+corrupt=1" "+extension=1 +corrupt=1"; do
    one acer46a3 ddc $args & N=$((N + 1))
done
wait
# VBT describes wiring, never presence. No direct DDC transfer is started.
one acer46a3 start +wire=1 +cap=3 & N=$((N + 1))
one acer46a3 start xeintelfbhdmiinfo=1 +wire=1 +cap=3 +expect_wire=1 +expect_cap=594000 & N=$((N + 1))
one acer46a3 start xeintelfbhdmiinfo=1 +wire=1 +rvda=1 +cap=1 +expect_wire=1 +expect_cap=297000 & N=$((N + 1))
one acer46a3 start xeintelfbhdmiinfo=1 +wire=1 +expect_wire=1 & N=$((N + 1))
wait
for kind in 0 2 3 4 5; do
    one acer46a3 start xeintelfbhdmiinfo=1 +wire=$kind & N=$((N + 1))
done
one acer46a3 start xeintelfbhdmiinfo=1 +wire=1 +cap=7 & N=$((N + 1))
one xps9320 start xeintelfbhdmiinfo=1 +wire=1 +expect_wire=1 & N=$((N + 1))
one g15 start xeintelfbhdmiinfo=1 +wire=1 & N=$((N + 1))
wait
# South-display HDMI. No access at boot or on other boards. The accepted
# path has a real framebuffer and an independently modelled E-DDC wire.
HD=xeintelfbhdmiprobe=1
MIRROR=xeintelfbhdmimirror=1
one acer46a3 mirror +lab=1 +wire=1 +acer=1 +level=4 +panelpll1=1 +short=1 & N=$((N + 1))
one acer46a3 mirror +lab=2 +wire=1 +acer=1 +absent=1 & N=$((N + 1))
one acer46a3 mirror +lab=1 xeintelfbhdmimirror=0 +wire=1 +acer=1 +absent=1 & N=$((N + 1))
one acer46a3 mirror +lab=1 +wire=1 +acer=3 +absent=1 & N=$((N + 1))
wait
one acer46a3 mirror $HD +wire=1 +acer=1 +absent=1 & N=$((N + 1))
one acer46a3 mirror $MIRROR +wire=1 +acer=3 +absent=1 & N=$((N + 1))
one acer46a3 mirror $MIRROR +wire=1 +acer=1 +level=4 +panelpll1=1 & N=$((N + 1))
one acer46a3 mirror $MIRROR +wire=1 +acer=1 +level=6 +short=1 & N=$((N + 1))
wait
one acer46a3 mirror $MIRROR +wire=1 +acer=1 +level=7 +badlevel=1 & N=$((N + 1))
one acer46a3 mirror $MIRROR +wire=1 +acer=1 +unclaimed=1 +rejected=1 & N=$((N + 1))
one acer46a3 mirror $MIRROR +wire=1 +acer=1 +early=1 +rejected=1 & N=$((N + 1))
one acer46a3 mirror $MIRROR +wire=1 +acer=1 +shortBar=1 +rejected=1 & N=$((N + 1))
one acer46a3 mirror $MIRROR +wire=2 +acer=1 +rejected=1 & N=$((N + 1))
one acer46a3 mirror xeintelfbhdmimirror=2 +wire=1 +acer=1 +absent=1 & N=$((N + 1))
wait
one acer46a3 hdmi +wire=1 +acer=1 +absent=1 & N=$((N + 1))
one acer46a3 hdmi xeintelfbhdmiprobe=2 +wire=1 +acer=1 +absent=1 & N=$((N + 1))
one acer46a3 hdmi xeintelfbhdmiinfo=1 +wire=6 +acer=1 +absent=1 & N=$((N + 1))
one xps9320 hdmi $HD +wire=1 +acer=1 +absent=1 & N=$((N + 1))
one g15 hdmi $HD +wire=1 +acer=1 +absent=1 & N=$((N + 1))
wait
for board in 0 2 3; do
    one acer46a3 hdmi $HD +wire=1 +acer=$board +absent=1 & N=$((N + 1))
done
wait
for arg in +unclaimed=1 +early=1 +shortBar=1 +invalidClock=1 $P=0x8000 -xefbsleep; do
    one acer46a3 hdmi $HD +wire=1 +acer=1 +rejected=1 "$arg" & N=$((N + 1))
done
wait
for wire in 0 2 3 4 5 6 7 8 9; do
    one acer46a3 hdmi $HD +wire=$wire +acer=1 +badroute=1 & N=$((N + 1))
    if [ "$wire" = 5 ]; then wait; fi
done
wait
one acer46a3 hdmi $HD +wire=1 +acer=1 +cap=3 +panelpll1=1 -xegfx-adlp-visual +expect_misc=0x01800150 & N=$((N + 1))
one acer46a3 hdmi $HD +wire=1 +acer=1 +rvda=1 +cap=2 & N=$((N + 1))
wait
# Display 13 never raises the firmware clock. Test both new sizes, rollback,
# level 0 and separate SAGV settings before and after panel / system sleep.
one acer46a3 modes +expect_maxw=1920 & N=$((N + 1))
one acer46a3 modes xeintelfbhidpi=1 +invalidClock=1 +expect_maxw=1920 & N=$((N + 1))
one acer46a3 modes xeintelfbhidpi=1 +transition=1 +expect_maxw=1920 & N=$((N + 1))
wait
for v in 1 3; do
    one acer46a3 modes "$ALL" xeintelfbhidpi=1 -xegfx-adlp-visual +check13=1 +expect_maxw=2880 +expect_misc=0x01800150 +modesleep=$v &
    N=$((N + 1))
done
one xps9320 modes "$ALL" xeintelfbhidpi=1 +expect_maxw=2880 & N=$((N + 1))
wait
# this project's own laptop, as it runs: self refresh, DC6, DC9, 4K scaled down
G=$P=0x3d019
for c in sleep light s3 panel "modes xeintelfbhidpi=1" "modes xeintelfbhidpi=1 +modesleep=2" "modes +modesleep=1" "sleep -xefbsleep xeintelfbhidpi=1"; do one g15 $c $G & N=$((N + 1)); done; wait
for b in "$T"/o.*.bad; do [ -e "$b" ] || continue; bad=$((bad + 1)); echo "FAIL $(cat "$b")"; head -4 "${b%.bad}"; done
echo "$((N - bad)) of $N runs without a fault"

plant() {                                                              # plant <name> <sed> <machine> <scenario> [args]: must be noticed
    local n=$1 e=$2 d="$T/p.$1" w; shift 2
    w=$(build "$d" "$e" "") || { echo "FAIL $n: $w"; touch "$d.bad"; return; }
    run "$d/sim" "$@" > "$d/out" 2>&1; [ $? = 1 ] && echo "ok   caught: $n:$(head -1 "$d/out" | cut -c1-120)" || { echo "FAIL not caught: $n"; touch "$d.bad"; }
}
plant cmtg-left-on 's/if \(const uint32_t c2 = xifbCmtgLeave\(io\)\)/if (const uint32_t c2 = 0)/' xps9320 s3 $ALL &                         # issue 39
plant coding-read-back 's/b = 1; xifbDpcd\(0x108/b = fPnlDpcd[3]; xifbDpcd(0x108/' legion46a6 panel &                                    # 46
plant level-asleep 's/blLevel\(fBlDark \? fBlSaved\[2\] : fPanelOff \? fPnl\.blduty : blNow\(\)\)/blLevel(blNow())/' xps9320 light $P=0x8000 &   # 41
plant tiles-on-13 's/return isDisplay12\(\) && !isMtl\(\);/return true;/' xps9320 start &
plant dark-wake 's/if \(!d\.owed\) for/for/' xps9320 sleep $ALL &                                                                         # 17
plant nothing-given-back 's/gRestore = 15/gRestore = 0/' xps9320 s3 $ALL & wait                                                         # 15
plant scaler 's/xifbScalerRestore\(lost, s\.sc\)/0u/' g15 modes +modesleep=2 $ALL &                                                       # 6
plant bus-credits 's/gRestore & 8 \?/false ?/' g15 sleep $ALL &
plant power-cycle-delay 's/if \(off < 500\) IOSleep\(500 - off\);//' xps9320 sleep $P=0x8000 &
plant aux-in-dc6 's/if \(fPower & XIFB_PW_DC\) dcSet\(0\); +\/\/ out of DC5.*$//' g15 sleep $G &
plant pll-choice 's/if \(\(rd\(0x164280\) & 3u\) != s\.dpll\).*$//' lat7430 s3 $ALL &
plant cursor 's/const bool cur = \(gRestore/const bool cur = cut \&\& (gRestore/' legion46a6 sleep $ALL & wait
plant wells-at-once 's/for \(unsigned i = 4; i > 0; i--\) \{/for (unsigned i = 0; i > 0; i--) {/' g15 sleep $ALL &
plant no-training 's/const bool trained = linkTrain\(\);/const bool trained = true;/' g15 panel &
plant pwm-period 's/xifbPwmRestore\(lost, fSeqKept, fBlCtl\)/0u/' xps9320 s3 $ALL &
plant no-backlight 's/wr\(0xc7204, rd\(0xc7204\) \| 4u\);$/;/' xps9320 sleep $P=0x8000 & wait
plant hdmi-foreign-board 's/subsystem==0x1616/true/' acer46a3 hdmi $HD +wire=1 +acer=3 +absent=1 &
plant hdmi-wrong-segment 's/io.write\(G3,segment\)/io.write(G3,segment+1)/' acer46a3 hdmi $HD +wire=1 +acer=1 &
plant hdmi-stale-extension 's/const bool verifyAll=selection_==Selection::Fhd60 .+;/const bool verifyAll=false;/' acer46a3 hdmi $HD +wire=1 +acer=1 &
plant hdmi-lost-edge 's/now==initial/true/' acer46a3 hdmi $HD +wire=1 +acer=1 & wait
BMODE="$MIRROR +wire=1 +acer=1 +level=4 +panelpll1=1 +short=1"
plant mirror-live-slot 's/return armed==base \? base\+Slot : base;/return armed;/' acer46a3 mirror $BMODE &
plant mirror-short-row 's/src\+y\*f.pitch,Mirror::Pitch/src+y*f.pitch,Mirror::Pitch-4/' acer46a3 mirror $BMODE &
plant mirror-csc 's/black=16u<<4/black=15u<<4/' acer46a3 mirror $BMODE &
plant mirror-training 's/\(e.post1<<12\)/\(e.post1<<13\)/' acer46a3 mirror $BMODE & wait
plant wrong-hdmi-limit 's/route.pin, route.limitKHz/route.pin, 0/' acer46a3 start xeintelfbhdmiinfo=1 +wire=1 +cap=3 +expect_wire=1 +expect_cap=594000 &
plant wrong-connector 's/ci != 0 \|\| isInactive\(\) \|\| fMux.offline/isInactive() || fMux.offline/' acer46a3 ddc &
plant stale-edid 's/ci != 0 \|\| isInactive\(\) \|\| fMux.offline/ci != 0 || fMux.offline/' acer46a3 ddc &
plant no-sagv 's/wr\(XIFB_P1_SAGV, plan.sagv.plane\);/;/' acer46a3 modes xeintelfbhidpi=1 +check13=1 &
plant no-cursor-restore 's/wr\(XIFB_CUR_SAGV, fSagvWas.cursor\);/;/' acer46a3 modes xeintelfbhidpi=1 +check13=1 &
plant fixed-clock-drift 's/!fPlan13\[m >> 4\].count \|\| !fixedLayout13\(\)/!fPlan13[m >> 4].count/' acer46a3 modes xeintelfbhidpi=1 +check13=1 & wait
ls "$T"/p.*.bad > /dev/null 2>&1 && bad=$((bad + 1))
[ $bad = 0 ] && echo "all ok" || { echo FAILED; exit 1; }
