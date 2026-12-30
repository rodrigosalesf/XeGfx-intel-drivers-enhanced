// SPDX-License-Identifier: BSD-2-Clause AND MIT
// Read-only resource calculation for a second independent RGB plane on ADL-P/H.
// See licenses/XeGfx-HDMI-references.txt for the i915 clock and DDB sources.
#pragma once
#include "xefb_hdmi_link.h"
#include "xifb_wm.h"

namespace XeHDMI { namespace Adlp {
enum class Resource { Ready, Mode, Clock, Buffer };

struct FhdPlan {
    unsigned pll=2; // neither combo clock
    uint32_t cfg0=0, cfg1=0, htotal=0, hsync=0, vtotal=0, vsync=0, source=0;
    uint32_t ddb=0, wm0=0, sagv=0, pitch=0, bytes=0, pages=0;
    bool ready() const { return pll<2 && bytes!=0; }

    // Validate a proposed drm_mm allocation. This cannot reserve memory or
    // replace i915's exclusion of other clients. Never choose a fixed GGTT VA.
    bool range(uint64_t offset,uint64_t total,uint64_t primary,uint64_t length) const {
        constexpr uint64_t reserved=(1ull<<32)-0xfee00000ull;
        if (!ready() || !length || total<=reserved || total>(1ull<<32) ||
            primary>=total || length>total-primary || !offset || (offset&0x3ffffu)) return false;
        const uint64_t end=total-reserved;
        return offset<end && bytes<=end-offset &&
               (offset+bytes<=primary || primary+length<=offset);
    }
};

// Caller owns the register bank and has checked that B/C/D are inactive.
// No choice here authorizes a modeset. Clock, DBUF and cable ownership must
// be checked again at commit time, together with a real i915 reservation.
template<class IO> Resource prepare(IO &io,const LinkPlan &link,unsigned latencyUs,
                                   unsigned sagvUs,FhdPlan &out) {
    out={};
    FhdPlan candidate;
    const auto &m=link.mode;
    if (m.vic!=16 || m.khz!=148500 || m.millihz!=60000 || m.polarity!=3 ||
        m.h!=1920 || m.hs!=2008 || m.he!=2052 || m.ht!=2200 ||
        m.v!=1080 || m.vs!=1084 || m.ve!=1089 || m.vt!=1125 ||
        link.budgetKHz<m.khz || link.scdc ||
        !XeTiming::pllForClock(m.khz,candidate.cfg0,candidate.cfg1) ||
        link.pll0!=candidate.cfg0 || link.pll1!=candidate.cfg1) return Resource::Mode;

    // A must be enabled on exactly one locked PLL. B must be gated and the
    // other PLL fully off. Do not infer the owner from the pipe number.
    const uint32_t mux=io.read(0x164280);
    const unsigned a=mux&3;
    if (a>1 || (mux&0xc00u)!=0x800u || io.read(0x46140)!=0x10000000u ||
        io.read(0x46144) || io.read(0x46148) || io.read(0x4614c)) return Resource::Clock;
    const uint32_t panel=io.read(0x46010+4*a);
    candidate.pll=1-a;
    if (panel==~0u || (panel&0xcc000000u)!=0xcc000000u ||
        (io.read(0x46010+4*candidate.pll)&0xcc000000u)) return Resource::Clock;

    // ADL-P A+B, unjoined MBUS in 2x2 hashing mode. Leave slices 0/1 to
    // the existing panel and its cursor. Only plan for slices 2/3 if all
    // four are requested and on. This plan has no B cursor or overlays.
    const uint32_t mbus=io.read(0x4438c);
    if ((mbus&0xdc000000u)!=0x1c000000u) return Resource::Buffer;
    constexpr uint32_t dbuf[]={0x45008,0x44fe8,0x44300,0x44304};
    for (auto reg:dbuf) {
        const uint32_t value=io.read(reg);
        if (value==~0u || value>>30!=3) return Resource::Buffer;
    }
    const uint32_t plane=io.read(0x7027c), cursor=io.read(0x7017c);
    const unsigned p0=plane&4095, p1=(plane>>16)&4095;
    const unsigned c0=cursor&4095, c1=(cursor>>16)&4095;
    if (p0>=p1 || p1>=c0 || c0>=c1 || c1>=2048 ||
        !latencyUs || !sagvUs || latencyUs>65535 || sagvUs>65535) return Resource::Buffer;
    const auto base=xifbWmLevel(m.h,m.ht,m.khz,latencyUs,255);
    const auto sagv=xifbWmLevel(m.h,m.ht,m.khz,latencyUs+sagvUs,255);
    if (!base.need || base.need>2048 || !sagv.need || sagv.need>2048) return Resource::Buffer;
    candidate.wm0=xifbWmReg(base);
    candidate.sagv=xifbWmReg(sagv);
    candidate.ddb=(4095u<<16)|2048u;
    candidate.htotal=XeTiming::pair(m.h,m.ht);
    candidate.hsync=XeTiming::pair(m.hs,m.he);
    candidate.vtotal=XeTiming::pair(m.v,m.vt);
    candidate.vsync=XeTiming::pair(m.vs,m.ve);
    candidate.source=XeTiming::pair(m.v,m.h);
    candidate.pitch=m.h*4;
    candidate.bytes=candidate.pitch*m.v;
    candidate.pages=(candidate.bytes+4095)/4096;
    out=candidate;
    return Resource::Ready;
}
} } // namespace XeHDMI::Adlp
