// SPDX-License-Identifier: BSD-2-Clause AND MIT
// Fixed native HDMI, RGB 8 bpc only. No MMIO, power or clock writes.
// CTA timings, HF-VSDB/SCDB and SCDC references in licenses/XeGfx-HDMI-references.txt.
#pragma once
#include "xefb_hdmi_edid.h"
#include "xefb_hdmi_modes.h"
#include "xefb_hdmi_packet.h"

namespace XeHDMI {
// The firmware pin is independent of the port, pipe and IOGraphics index.
// An owner must independently establish platform clock and SCDC capabilities.
enum class Transport : uint8_t { Unknown, HDMI, DP, USB_C, EDP };
struct Source {
    Transport transport;
    unsigned ddi;
    Route route;
    unsigned maxKHz, bpc;
    bool scdc, hpd, owned;
    unsigned refKHz; // verified combo-PLL reference
};
enum class Selection { Best, Fhd60 };
struct LinkPlan {
    XeTiming::Mode mode {};
    uint32_t pll0 = 0, pll1 = 0, avi[8] {};
    XePacket::RgbRange rgb = XePacket::RgbRange::Limited;
    unsigned budgetKHz = 0;
    uint8_t scdc = 0; // SCDC TMDS_CONFIG bits 0 and 1
    bool useScdc = false;
    bool ready() const { return mode.khz != 0; }
};

// Keep high-rate timings outside the legacy catalogue. An EDID by itself
// cannot prove that the source, the path and the sink can all sustain them.
constexpr XeTiming::Mode uhd60 {594000,3840,4016,4104,4400,2160,2168,2178,2250,60000,97,13,3,2,0};
constexpr XeTiming::Mode uhd30 {297000,3840,4016,4104,4400,2160,2168,2178,2250,30000,95,11,3,2,0};

struct SinkLimits {
    unsigned maxKHz = 0;
    bool scdc = false;
};
inline SinkLimits sinkLimits(const uint8_t *edid, unsigned n) {
    if (!XeModes::validEdid(edid, n) || n != (edid[126] + 1u) * 128u) return {};
    bool hdmi = false, forum = false, scdc = false;
    unsigned legacyKHz = 165000, forumKHz = 0;
    for (unsigned off = 128; off < n; off += 128) {
        const auto *c = edid + off;
        if (c[0] != 2) continue;
        if (c[1] < 3 || c[1] > 7) return {};
        for (unsigned i = 4; i < c[2];) {
            const unsigned tag = c[i] >> 5, len = c[i] & 31;
            const uint8_t *d = c + i + 1;
            i += len + 1;
            if (tag == 7 && len && d[0] == 0x78) return {}; // extension override not collected
            if (tag == 3 && len >= 3 && le(d,3) == 0x000c03) {
                if (hdmi || len < 5) return {};
                hdmi = true;
                if (len >= 7 && d[6]) {
                    legacyKHz = d[6] * 5000u;
                    if (legacyKHz > 340000) legacyKHz = 340000;
                }
            }
            const bool vendor = tag == 3 && len >= 3 && le(d,3) == 0xc45dd8;
            const bool extended = tag == 7 && len && d[0] == 0x79;
            if (!vendor && !extended) continue;
            if (forum || len < 7 || d[3] != 1 ||
                (extended && (d[1] || d[2]))) return {};
            forum = true;
            forumKHz = d[4] * 5000u;
            if (forumKHz > 600000) return {};
            scdc = (d[5] & 0x80) != 0;
        }
    }
    if (!hdmi) return {};
    // No SCDC or a lower source maximum can still permit a <=340 MHz mode.
    return {forumKHz ? forumKHz : legacyKHz, scdc};
}

// A Y420VDB explicitly excludes RGB, even if a different descriptor
// contradicts it. A Y420 capability map (tag 0x0f) merely adds an option.
inline bool only420Unchecked(const uint8_t *p, unsigned n, unsigned vic) {
    return vic && XeModes::anyCtaUnchecked(p,n,[&](const uint8_t *c) {
        for (unsigned i=4; i<c[2];) {
            const unsigned tag=c[i]>>5, len=c[i]&31;
            ++i;
            if (tag==7 && len && c[i]==0x0e) {
                for (unsigned j=1; j<len; ++j)
                    if (c[i+j]==vic) return true;
            }
            i+=len;
        }
        return false;
    });
}
inline bool explicitRgbUnchecked(const uint8_t *p, unsigned n, const XeTiming::Mode &m) {
    if (only420Unchecked(p,n,m.vic)) return false;
    if (XeModes::ctaVicUnchecked(p,n,m.vic)) return true;
    for (unsigned i = 54; i <= 108; i += 18)
        if (XeModes::dtdMode(p+i,m)) return true;
    return XeModes::anyCtaUnchecked(p,n,[&](const uint8_t *c) {
        if (c[2] < 4) return false;
        for (unsigned i = c[2]; i + 18 <= 127; i += 18)
            if (XeModes::dtdMode(c+i,m)) return true;
        return false;
    });
}
inline bool supportsSource(const Source &s) {
    return s.owned && s.hpd && s.transport==Transport::HDMI && s.ddi==1 &&
           s.route.pin>=1 && s.route.pin<=3 && s.maxKHz && s.maxKHz<=600000 &&
           s.route.limitKHz<=594000 && s.bpc==8 && s.refKHz==38400;
}
inline LinkPlan plan(const Source &s, const uint8_t *edid, unsigned n, Selection select=Selection::Best) {
    if (!supportsSource(s)) return {};
    const auto sink = sinkLimits(edid,n);
    if (!sink.maxKHz) return {};
    LinkPlan p;
    p.useScdc = sink.scdc && s.scdc;
    p.budgetKHz = s.maxKHz < sink.maxKHz ? s.maxKHz : sink.maxKHz;
    if (s.route.limitKHz && s.route.limitKHz < p.budgetKHz) p.budgetKHz = s.route.limitKHz;
    if ((!s.scdc || !sink.scdc) && p.budgetKHz > 340000) p.budgetKHz = 340000;
    if (select==Selection::Fhd60) {
        // The first link must explicitly announce CTA-16 or its exact DTD.
        // A standard timing with the same size cannot establish blanking.
        const auto &fhd=XeTiming::get(XeTiming::FHD60);
        if (p.budgetKHz<fhd.khz || !explicitRgbUnchecked(edid,n,fhd)) return {};
        p.mode=fhd;
    } else if (p.budgetKHz >= uhd60.khz && explicitRgbUnchecked(edid,n,uhd60)) {
        p.mode = uhd60;
        p.scdc = 3; // scrambling enabled, clock ratio 1/40
    } else if (p.budgetKHz >= uhd30.khz && explicitRgbUnchecked(edid,n,uhd30)) {
        p.mode = uhd30;
    } else {
        uint64_t mask = XeModes::advertised(edid,n);
        for (unsigned id = 1; id <= XeTiming::Count; ++id)
            if (XeTiming::get(id).khz > p.budgetKHz ||
                only420Unchecked(edid,n,XeTiming::get(id).vic)) mask &= ~(1ull << (id-1));
        const unsigned id = XeModes::preferredMode(edid,n,mask);
        if (!id) return {};
        p.mode = XeTiming::get(id);
    }
    if (!XeTiming::pllForClock(p.mode.khz,p.pll0,p.pll1)) return {};
    const bool qs = XeModes::rgbQuantRangeSelectable(edid,n);
    p.rgb = qs ? XePacket::RgbRange::Full : XePacket::defaultRgbRange(p.mode);
    XePacket::aviTiming(p.avi,p.mode,qs,p.rgb);
    return p;
}
} // namespace XeHDMI
