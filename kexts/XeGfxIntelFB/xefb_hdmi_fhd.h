// SPDX-License-Identifier: BSD-2-Clause AND MIT
// Read-only resource calculation for a second independent RGB plane on ADL-P/H.
// See licenses/XeGfx-HDMI-references.txt for the i915 clock and DDB sources.
#pragma once
#include "xefb_hdmi_link.h"
#include "xifb_wm.h"

namespace XeHDMI { namespace Adlp {
enum class Resource { Ready, Mode, Clock, Buffer };

// Absolute half-open ranges describe slice ownership. PLANE_BUF_CFG and
// CUR_BUF_CFG take inclusive endpoints relative to MBUS1 on unjoined B.
// A zero end field disables the entry. Never feed a global range to MMIO.
struct BRange {
    unsigned first=0, end=0;
    uint32_t relative() const {
        if (first<2048 || first>=end || end>4096 || end==2049) return ~0u;
        return ((end-1-2048)<<16) | (first-2048);
    }
};
struct Latencies { uint32_t us[6], sagvUs; };
struct Watermarks { uint32_t plane=0, cursor=0; };

struct FhdPlan {
    unsigned pll=2; // neither combo clock
    uint32_t cfg0=0, cfg1=0, htotal=0, hsync=0, vtotal=0, vsync=0, source=0;
    BRange plane{}, cursor{};
    Watermarks wm[6]{}, sagv{};
    unsigned levels=0;
    uint32_t pitch=0, bytes=0, pages=0;
    bool ready() const { return pll<2 && levels && bytes && plane.relative()!=~0u && cursor.relative()!=~0u; }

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
template<class IO> Resource prepare(IO &io,const LinkPlan &link,const Latencies &lat,FhdPlan &out) {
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
    // four are requested and on. Reserve the B cursor even while hidden.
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
    if (((plane|cursor)&0xf000f000u) || p0>=p1 || p1>=c0 || c0>=c1 || c1>=2048 ||
        !lat.us[0] || !lat.sagvUs || lat.sagvUs>65535) return Resource::Buffer;

    // One linear primary and a 256px cursor. Reserve the tail of the bank
    // for the largest cursor requirement at any usable level, including
    // SAGV. The two-pipe i915 minimum is eight blocks.
    uint32_t primaryNeed=0, cursorNeed=8;
    auto level=[&](uint32_t us,Watermarks &wm) {
        const auto p=xifbWmLevel(m.h,m.ht,m.khz,us,255);
        const auto c=xifbWmLevel(256,m.ht,m.khz,us,255);
        if (!p.need || !c.need) return false;
        if (primaryNeed<p.need) primaryNeed=p.need;
        if (cursorNeed<c.need) cursorNeed=c.need;
        wm={xifbWmReg(p),xifbWmReg(c)};
        return true;
    };
    for (unsigned i=0;i<6;++i) {
        if (!lat.us[i]) continue; // only a zero tail is valid after normalization
        if (i!=candidate.levels || lat.us[i]>65535 || !level(lat.us[i],candidate.wm[i]))
            return Resource::Buffer;
        ++candidate.levels;
    }
    if (!level(lat.us[0]+lat.sagvUs,candidate.sagv) || primaryNeed+cursorNeed>2048)
        return Resource::Buffer;
    candidate.plane={2048,4096-cursorNeed};
    candidate.cursor={candidate.plane.end,4096};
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
