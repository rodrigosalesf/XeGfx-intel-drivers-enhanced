// SPDX-License-Identifier: BSD-2-Clause
#pragma once
#include "xefb_hdmi_mode_catalog.h"
#include "xefb_hdmi_eld.h"
#include "xefb_hdmi_session.h"
#include <initializer_list>
#include <cstdio>
#include <cstring>
#include <cstdint>

static unsigned checks, failures;
static void check(bool result, const char *label) {
    ++checks;
    if (!result) { ++failures; std::printf("FAIL %s\n", label); }
}
static void checksum(uint8_t *b) {
    unsigned sum = 0;
    for (unsigned i = 0; i < 127; ++i) sum += b[i];
    b[127] = uint8_t(0u - sum);
}

struct Sink {
    uint8_t b[384] = {0,255,255,255,255,255,255,0};
    uint8_t *cta() { return b + 128; }
    Sink() {
        b[8]=0x11; b[9]=0x22; b[10]=0x33; b[11]=0x44;
        b[18]=1; b[19]=4; b[20]=0x80; b[126]=1;
        checksum(b);
        // 1080p60, HDMI VSDB at 300 MHz, stereo 48 kHz / 16 bit LPCM.
        const uint8_t c[]={2,3,18,0, 0x41,16, 0x67,3,12,0,0x10,0,0,60, 0x23,9,4,1};
        std::memcpy(cta(),c,sizeof c);
        checksum(cta());
    }
};
static XeHDMI::Source source() {
    return {XeHDMI::Transport::HDMI, 1, {2, 594000}, 600000, 8, true, true, true, 38400};
}
// Values from an independently observed source, never from LinkPlan.
static XeHDMI::Observed signalFor(unsigned vic) {
    using XePacket::RgbRange;
    switch (vic) {
    case 97: return {1,1,594000,97,3840,4400,2160,2250,8,RgbRange::Limited,true,true,true};
    case 95: return {1,1,297000,95,3840,4400,2160,2250,8,RgbRange::Limited,true,false,false};
    case 16: return {1,1,148500,16,1920,2200,1080,1125,8,RgbRange::Limited,true,false,false};
    case 4: return {1,1,74250,4,1280,1650,720,750,8,RgbRange::Limited,true,false,false};
    default: return {};
    }
}
static void uhd(Sink &sink) {
    auto *c = sink.cta();
    // Native HDMI, HF-VSDB with max 600 MHz and SCDC, RGB VICs 97 and 95.
    const uint8_t forum[]={0x67,0xd8,0x5d,0xc4,1,120,0x80,0,0x42,97,95};
    std::memcpy(c+18,forum,sizeof forum);
    c[2]=uint8_t(18+sizeof forum);
    checksum(c);
}
// Synthetic DDC owner. A failed write may reach the sink. Never issue a
// second bus request once a different cable generation owns the endpoint.
struct Bus {
    XeHDMI::Ticket key;
    uint8_t value=0xa0;
    unsigned calls=0, writes=0, failAt=0, loseAt=0;
    bool stale=false, faultyRollback=false;
    bool owns(XeHDMI::Ticket t) const { return !stale && t==key; }
    bool access(XeHDMI::Ticket t, unsigned address, unsigned reg) {
        check(owns(t) && address==0x54 && reg==0x20,"bounded owned TMDS config access");
        if (++calls==loseAt) stale=true;
        return calls!=failAt;
    }
    bool read(XeHDMI::Ticket t, unsigned a, unsigned r, uint8_t &out) {
        out=value;
        return access(t,a,r);
    }
    bool write(XeHDMI::Ticket t, unsigned a, unsigned r, uint8_t v) {
        ++writes;
        if (!faultyRollback || writes==1) value=v;
        return access(t,a,r);
    }
};
