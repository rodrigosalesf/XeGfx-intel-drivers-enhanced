// SPDX-License-Identifier: BSD-2-Clause
// The display inventory comes from i915. Only integrated parts already
// covered by the framebuffer's 12/13 paths may use those paths.
#include <cassert>
#include <cstdint>
#include <cstdio>
#include "kexts/XeGfxIntelFB/xifb_display.h"
#include "kexts/XeGfxIntelFB/xifb_hidpi13.h"
#include "kexts/XeGfxIntelFB/xifb_board.h"

struct Device { uint16_t id; unsigned version; };
static constexpr Device inventory[] = {
#include "kexts/NMIntelFB/display_ids.inc"
};

int main()
{
    uint8_t expected[65536]={};
    for (auto row : inventory) {
        assert(!expected[row.id]);
        if ((row.version==12 || row.version==13) && (row.id&0xff00)!=0x4900)
            expected[row.id]=(uint8_t)row.version;
    }
    unsigned n12=0,n13=0,ports=0;
    for (unsigned d=0;d<65536;++d) {
        const auto id=(uint16_t)d;
        assert(XifbDisplay::version(0x8086,id)==expected[id]);
        assert(!XifbDisplay::version(0x1002,id));
        assert(XifbHiDPI13::knownDevice(id)==(expected[id]==13));
        bool admitted=XifbBoard::ddc(0x8086,id,0x1025,0x1616);
        assert(admitted==(id==0x46a3));
        assert(!XifbBoard::ddc(0x8086,id,0x1028,0x1616));
        assert(!XifbBoard::ddc(0x8086,id,0x1025,0x1617));
        assert(!XifbBoard::ddc(0x1002,id,0x1025,0x1616));
        ports+=admitted;
        n12+=expected[id]==12;
        n13+=expected[id]==13;
    }
    constexpr Device requests[] = {
        {0x46a3,13},{0x46a8,13},{0x46a6,13},{0xa78b,12},{0xa7a0,13},
        {0xa7a1,13},{0x9a49,12},{0x7d67,0},{0x46ff,0},{0xa7ff,0},{0xffff,0}
    };
    for (auto row : requests) assert(XifbDisplay::version(0x8086,row.id)==row.version);
    std::printf("ok: 65536 PCI ids, display12=%u display13=%u DDC=%u\n",n12,n13,ports);
}
