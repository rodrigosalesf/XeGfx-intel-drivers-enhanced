// SPDX-License-Identifier: MIT
#include "../../../kexts/XeGfxIntelFB/xifb_hidpi13.h"
#include <cassert>
#include <cstdio>

using namespace XifbHiDPI13;

static void reject(const Panel &p, uint32_t w = 3024, uint32_t h = 2016)
{
    Plan r{};
    r.count = r.sagv.plane = r.levels[0].cursor = 1;
    assert(!plan(p, w, h, r));
    assert(!r.count && !r.minCdclkKHz && !r.sagv.plane && !r.sagv.cursor);
    for (const Pair &v : r.levels) assert(!v.plane && !v.cursor);
}

int main()
{
    // The low ADL-P step uses the CD2X 1.5 divider. A /2-only
    // decoder would overstate the available clock by fifty percent.
    assert(fixedClock(0x40000000, 0xc000000e, 0x00780164) == 179200);
    assert(fixedClock(0x20000000, 0xc000001b, 0x00780158) == 172800);
    assert(fixedClock(0, 0xc0000016, 0x0078015e) == 176000);
    assert(fixedClock(0x40000000, 0xc0000010, 0x00380264) == 307200);
    assert(!fixedClock(0x40000000, 0xc000000e, 0x00380164));
    assert(!fixedClock(0x40000000, 0xc000000e, 0x00780165));
    assert(!fixedClock(0x40000000, 0x8000000e, 0x00780164));
    assert(!fixedClock(0x60000000, 0xc000000e, 0x00780164));
    assert(!fixedClock(0x40000000, 0xc0000010, 0x00b80264));
    assert(knownDevice(0x46a3) && knownDevice(0x46a6) && knownDevice(0x46a8));
    assert(knownDevice(0xa7a0) && knownDevice(0xa7a1) && knownDevice(0x46d1));
    assert(!knownDevice(0x9a49) && !knownDevice(0xa78b) && !knownDevice(0x46ff));
    const Panel acer{1920, 1080, 2250, 152840, 179200, 2012, 36, {3, 54, 83, 102, 147, 147}, 35};
    Plan actual{};
    assert(plan(acer, 2880, 1620, actual) && actual.minCdclkKHz == 171945);
    assert(plan(acer, 2560, 1440, actual) && actual.minCdclkKHz == 135858);
    reject(acer, 3200, 1800);
    reject(acer, 3840, 2160);

    const Panel base{2520, 1680, 2700, 417960, 307200, 1970, 78,
                     {3, 54, 83, 102, 147, 147}, 35};
    Plan r{};
    assert(plan(base, 2880, 1920, r) && r.minCdclkKHz == 272954);
    assert(r.sagv.plane == 0x800200c1 && r.sagv.cursor == 0x80020019);
    assert(plan(base, 3024, 2016, r) && r.minCdclkKHz == 300932);
    assert(r.sagv.plane == 0x800240e2 && r.sagv.cursor == 0x8002401c);
    assert(r.count == 4 && r.levels[0].plane == r.sagv.plane);
    assert(r.levels[1].plane == 0x80034146 && r.levels[1].cursor == 0x80034028);
    assert(!r.levels[4].plane && !r.levels[5].cursor);
    reject(base, 3360, 2240);
    reject(base, 3840, 2560);

    // 601863 kHz rounds up to 300932. Nine lines at 25 and 3 blocks
    // per line need 226 and 28 blocks, plus the DDB allocation margin.
    Panel p = base;
    p.cdclkKHz = 300932;
    p.planeBlocks = 250;
    p.cursorBlocks = 32;
    assert(plan(p, 3024, 2016, r) && r.count == 1);
    --p.cdclkKHz; reject(p); ++p.cdclkKHz;
    --p.planeBlocks; reject(p); ++p.planeBlocks;
    --p.cursorBlocks; reject(p);

    // A different aspect, timing and clock. Stop at the first gap.
    p = {1920, 1080, 2200, 148500, 132000, 800, 64, {4, 8, 12, 16, 20, 24}, 20};
    assert(plan(p, 2560, 1440, r) && r.minCdclkKHz == 132000 && r.count == 6);
    p.latencyUs[2] = 0;
    assert(plan(p, 2560, 1440, r) && r.count == 2 && !r.levels[3].plane);
    reject(p, 1920, 1080);
    reject(p, 2560, 1438);
    reject(p, 2568, 1440);
    reject(p, UINT32_MAX, UINT32_MAX);
    p = base; p.width = 0; reject(p);
    p = base; p.height = 0; reject(p);
    p = base; p.htotal = 2519; reject(p);
    p = base; p.pixelKHz = UINT32_MAX; reject(p);
    p = base; p.cdclkKHz = 0; reject(p);
    p = base; p.cursorBlocks = 79; reject(p);
    p = base; p.planeBlocks = UINT32_MAX; reject(p);
    p = base; p.latencyUs[0] = 0; reject(p);
    p = base; p.sagvUs = UINT32_MAX; reject(p);
    p = base; p.sagvUs = 0; reject(p);
    p = base; p.sagvUs = 144; reject(p); // SAGV fits but conservative WM0 does not
    std::puts("Display 13 fixed-clock HiDPI tests passed");
}
