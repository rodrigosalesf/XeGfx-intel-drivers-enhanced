// SPDX-License-Identifier: BSD-2-Clause AND MIT
// Host-only transaction for the ADL-P resource plan. Exercise the spare
// combo PLL and the inactive transcoder B timing image, then undo both.
// No port selection, PHY, plane or transcoder enable. No kext adapter.
// See licenses/XeGfx-HDMI-references.txt.
#pragma once
#include "xefb_hdmi_fhd.h"
#include "xefb_hdmi_session.h"

namespace XeAdlpTest {
constexpr XeHDMI::Adlp::Latencies latencies{{3,54,83,102,147,147},35};
enum class Outcome { Refused, Complete, Aborted, Unsafe };

// owns() protects the display resources. connected() additionally checks
// the cable. Loss of HPD still allows cleanup under the same resource lease.
// When the lease is gone only the current owner can recover the registers.
template<class IO>
Outcome exercise(IO &io,XeHDMI::Ticket key,const XeHDMI::LinkPlan &link) {
    using namespace XeHDMI::Adlp;
    FhdPlan b;
    const auto idle=[&] {
        return !(io.read(0x71008)>>30) && (io.read(0x64100)&0x80000080u)==0x80u;
    };
    if (!key.valid() || !io.connected(key) || !idle() || prepare(io,link,latencies,b)!=Resource::Ready)
        return Outcome::Refused;
    constexpr uint32_t power=1u<<27, powered=1u<<26, on=1u<<31, locked=1u<<30;
    const uint32_t en=0x46010+4*b.pll, cfg=0x164284+8*b.pll;
    const uint32_t before=io.read(en), mux=io.read(0x164280);
    if (before&(power|powered|on|locked)) return Outcome::Refused;
    const uint32_t regs[]={0x61000,0x61004,0x61008,0x6100c,0x61010,0x61014,0x6101c};
    const uint32_t words[]={b.htotal,b.htotal,b.hsync,b.vtotal,b.vtotal,b.vsync,b.source};
    uint32_t saved[7]={}, old[2]={};
    for (unsigned i=0;i<7;++i) {
        saved[i]=io.read(regs[i]);
        if (saved[i]==~0u) return Outcome::Refused;
    }
    const auto held=[&] {
        return io.owns(key) && io.read(0x164280)==mux && idle();
    };
    const auto wait=[&](uint32_t expected) {
        for (unsigned n=0;n<=10 && held();++n) {
            if (io.read(en)==(before|expected)) return true;
            if (n<10) io.delay();
        }
        return false;
    };
    if (!held() || !io.connected(key)) return Outcome::Refused;
    unsigned programmed=0, timings=0;
    bool started=false;
    io.write(en,before|power);
    bool ok=wait(power|powered) && io.connected(key);
    if (ok) {
        old[0]=io.read(cfg); old[1]=io.read(cfg+4);
        ok=old[0]!=~0u && old[1]!=~0u;
    }
    while (ok && programmed<2) {
        if (!held() || !io.connected(key)) { ok=false; break; }
        const uint32_t reg=cfg+4*programmed, value=programmed ? b.cfg1 : b.cfg0;
        ++programmed;
        io.write(reg,value);
        ok=held() && io.connected(key) && io.read(reg)==value;
    }
    if (ok && held() && io.connected(key)) {
        started=true;
        io.write(en,before|power|on);
        ok=wait(power|powered|on|locked);
    } else ok=false;
    while (ok && timings<7) {
        if (!held() || !io.connected(key)) { ok=false; break; }
        const unsigned index=timings++;
        io.write(regs[index],words[index]);
        ok=held() && io.connected(key) && io.read(regs[index])==words[index];
    }
    bool restored=true;
    while (timings) {
        if (!held()) return Outcome::Unsafe;
        --timings;
        io.write(regs[timings],saved[timings]);
        if (!held() || io.read(regs[timings])!=saved[timings]) restored=false;
    }
    if (!held()) return Outcome::Unsafe;
    if (started) {
        io.write(en,before|power);
        if (!wait(power|powered)) return Outcome::Unsafe;
    }
    while (programmed) {
        if (!held() || io.read(en)!=(before|power|powered)) return Outcome::Unsafe;
        const uint32_t reg=cfg+4*(--programmed);
        io.write(reg,old[programmed]);
        if (!held() || io.read(reg)!=old[programmed]) restored=false;
    }
    if (!held()) return Outcome::Unsafe;
    io.write(en,before);
    if (!wait(0) || !restored) return Outcome::Unsafe;
    return ok && io.connected(key) ? Outcome::Complete : Outcome::Aborted;
}
} // namespace XeAdlpTest
