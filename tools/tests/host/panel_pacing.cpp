// SPDX-License-Identifier: BSD-2-Clause
#include <cassert>
#include <cstdio>
#include <initializer_list>
#include "kexts/XeGfxIntelFB/xifb_board.h"
#include "kexts/XeGfxIntelFB/xifb_pacing.h"

using namespace XifbPacing;

int main() {
    assert(XifbBoard::pace60(0x8086,0x46a3,0x1025,0x1616));
    assert(!XifbBoard::pace60(0x8086,0x46a6,0x1025,0x1616));
    assert(!XifbBoard::pace60(0x8086,0x46a3,0x1028,0x1616));
    assert(!XifbBoard::pace60(0x8086,0x46a3,0x1025,0x1617));
    constexpr uint32_t clock = 152840000;
    const Mode base = {0x08c9077f,0x046b0437,0x046b0437,0x077f0437,0x94000008,
                       0x0437077f,0,0x00100001,0x4811,0x40000000};
    assert(base.eligible(clock) && !base.eligible(clock/2) && !base.eligible(clock*2));
    for (auto field : {&Mode::htotal,&Mode::vtotal,&Mode::vblank,&Mode::source,
                       &Mode::plane,&Mode::size,&Mode::offset,&Mode::psr,&Mode::psr2,&Mode::fbc}) {
        Mode bad = base;
        bad.*field = ~0u;
        assert(!bad.eligible(clock));
    }
    for (unsigned bit : {31u,26u,23u,20u,15u,12u,11u,10u,9u,8u,4u,1u,0u}) {
        Mode bad = base;
        bad.plane ^= 1u << bit;
        assert(!bad.eligible(clock));
    }
    for (unsigned pitch = 0; pitch <= 131072; ++pitch) {
        const auto linear = geometry(Layout::Linear, pitch);
        const auto y = geometry(Layout::Y, pitch);
        const bool sane = pitch >= 7680 && pitch <= 131008;
        assert(!!linear.units == (sane && !(pitch & 63)));
        assert(!!y.units == (sane && !(pitch & 127)));
        if (y.units) assert(y.needsDpt && y.bytes == pitch*1088u && y.units*128 == pitch);
        if (linear.units) {
            assert(linear.bytes == pitch*1080u && !linear.needsDpt && linear.units*64 == pitch);
            assert(dataMapping(Layout::Linear,0x40000,pitch,linear.bytes));
            assert(!dataMapping(Layout::Linear,0x40000,pitch,linear.bytes-1));
        }
        // No pitch or extra pages can turn a data GGTT VMA into a DPT.
        assert(!dataMapping(Layout::Y,0x40000,pitch,UINT64_MAX));
        assert(!dataMapping(Layout::Unknown,0x40000,pitch,UINT64_MAX));
    }
    assert(geometry(Layout::Y,7680).bytes == 8355840);
    for (auto off : {0x1000ull,0xfffc0000ull,0x100000000ull,0xfffffffffffc0000ull})
        assert(!dataMapping(Layout::Linear,off,7680,8294400));
    unsigned legacy = 0;
    auto fallback = [&] { ++legacy; return true; };
    assert(confirmed(1, fallback));
    for (unsigned status : {2u,3u,4u,UINT32_MAX}) assert(!confirmed(status, fallback));
    assert(legacy == 0 && confirmed(0, fallback) && legacy == 1);
    puts("panel: 131073 pitches, 6 bpc native mode, DPT refusal, peer fallback and cancellation OK");
}
