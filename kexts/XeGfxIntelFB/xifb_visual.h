// xifb_visual.h - XeGfx ADLP Visual Fidelity R1: the word the panel's pipe is given for dithering
// and output rounding, and the EDID that makes the policy apply. Pure C++: no registers, no locks
// (tools/test_xifb_visual.cpp runs it on the host).
//
// The board policy supplies an optional exact panel match. Reading the
// generic bit depth alone must never qualify a panel for register writes.
//
// The register meanings used here are public hardware documentation (Intel display programming
// reference, PIPE_MISC of displays 12 and 13; the field layout is the same one Linux i915 names
// PIPE_MISC_BPC_*, PIPE_MISC_DITHER_*, PIPE_MISC_PIXEL_ROUNDING_TRUNC and
// PIPE_MISC_HDR_MODE_PRECISION). No driver code is copied. Written for XeGfx, BSD-2-Clause.
#ifndef XIFB_VISUAL_H
#define XIFB_VISUAL_H

#include <stdint.h>
#include <stddef.h>

namespace xifb_visual {

// PIPE_MISC_A, the only pipe this framebuffer adopts (pipe A, eDP transcoder A).
constexpr uint32_t kPipeMisc = 0x70030;

// PIPE_MISC fields, bits 7:5 target BPC, 4 dither enable, 3:2 dither type, 8 rounding, 23 HDR precision.
constexpr uint32_t kTargetBpcMask      = 0xe0u;      // colour depth the pipe is set to output
constexpr uint32_t kTargetBpc6         = 0x40u;      // 2 << 5: 6 bpc (18 bpp)
constexpr uint32_t kDitherEnable       = 0x10u;      // bit 4
constexpr uint32_t kDitherTypeMask     = 0x0cu;      // bits 3:2
constexpr uint32_t kDitherTypeSpatial  = 0x00u;      // 00: spatial dither
constexpr uint32_t kDitherTypeSt1      = 0x04u;      // 01: ST1; defined by the register, i915 programs only spatial
constexpr uint32_t kPixelRoundingTrunc = 0x100u;     // bit 8: truncate at the end of the pipe (display 12+)
constexpr uint32_t kHdrModePrecision   = 0x800000u;  // bit 23: HDR mode precision (WhateverXe's "PipePrecision")
constexpr uint32_t kYuvOutput          = 0x800u;     // bit 11: YUV output colours: not a plain RGB pipe
constexpr uint32_t kYuv420Enable       = 0x8000000u; // bit 27: YUV 4:2:0 output: not a plain RGB pipe
constexpr uint32_t kNotRgbGuard        = kYuvOutput | kYuv420Enable;

// TRANS_DDI_FUNC_CTL_A: enabled, DisplayPort SST, 6 bpc (bits 26:24 mode, 22:20 BPC = 2). The
// policy only ever runs on a stream the firmware already negotiated as 6 bpc RGB; it never changes
// the stream depth, the link or the MSA.
constexpr uint32_t kTransDdiFuncCtl = 0x60400;
inline bool transcoderIsDpSst6bpc(uint32_t func) {
    return (func & 0x80000000u) && ((func >> 24) & 7u) == 2u && ((func >> 20) & 7u) == 2u;
}

// TRANS_MSA_MISC_A: bits 7:5 carry the stream's colour depth, 0 = 6 bpc.
constexpr uint32_t kTransMsaMisc = 0x60410;
inline bool msaIs6bpc(uint32_t misc) { return ((misc >> 5) & 7u) == 0u; }

// The same word the firmware left on the reference Acer's pipe at boot (measured 2026-12-23):
// 6 bpc target, dither enabled, spatial, plus bit 24 which this policy never touches.
constexpr uint32_t kBootstrapWord = 0x01000050u;

enum class Profile : uint8_t {
    Off = 0,     // no policy: the boot arguments did not ask for one
    Spatial,     // dither enabled, spatial; rounding and precision stay as the firmware left them
    Linux,       // + truncation, as i915 programs display 12 and later; bit 23 stays as it was
    Reference,   // + HDR mode precision: ...150, the word of WhateverXe's CI201/CI203 reference
    St1,         // Reference with the ST1 dither type: ...154, the word of WhateverXe's CI258 Group 1
    Round,       // Reference without truncation: ...050, a negative control (WhateverXe's round arm was worse)
    NoDither,    // Reference with bit 4 cleared for a diagnostic A/B comparison
};

inline const char *profileName(Profile p) {
    switch (p) {
    case Profile::Spatial:   return "spatial";
    case Profile::Linux:     return "linux";
    case Profile::Reference: return "reference";
    case Profile::St1:       return "st1";
    case Profile::Round:     return "round";
    case Profile::NoDither:  return "nodither";
    default:                 return "off";
    }
}

// Which boot arguments asked for what. Presence-only flags, as the other -xegfx... arguments of
// this framebuffer: a master switch, at most one profile modifier and a debug note.
struct Flags { bool master = false, debug = false, spatial = false, linux = false, st1 = false, round = false, noDither = false; };

inline Profile resolveProfile(const Flags &f, bool *conflict = nullptr) {
    if (conflict) *conflict = false;
    if (!f.master) return Profile::Off;
    const unsigned n = (unsigned)f.spatial + (unsigned)f.linux + (unsigned)f.st1 + (unsigned)f.round + (unsigned)f.noDither;
    if (n > 1) { if (conflict) *conflict = true; return Profile::Off; }   // ambiguous: refuse, keep the firmware's word
    if (f.spatial) return Profile::Spatial;
    if (f.linux) return Profile::Linux;
    if (f.st1) return Profile::St1;
    if (f.round) return Profile::Round;
    if (f.noDither) return Profile::NoDither;
    return Profile::Reference;
}

struct Override { uint32_t mask, bits; };

// Bits a profile manages and what it puts in them. Everything outside mask is preserved.
inline Override profileOverride(Profile p) {
    constexpr uint32_t dither = kDitherEnable | kDitherTypeMask;
    constexpr uint32_t quant = kPixelRoundingTrunc | kHdrModePrecision;
    switch (p) {
    case Profile::Spatial:   return { dither, kDitherEnable | kDitherTypeSpatial };
    case Profile::Linux:     return { dither | kPixelRoundingTrunc, kDitherEnable | kDitherTypeSpatial | kPixelRoundingTrunc };
    case Profile::Reference: return { dither | quant, kDitherEnable | kDitherTypeSpatial | quant };
    case Profile::St1:       return { dither | quant, kDitherEnable | kDitherTypeSt1 | quant };
    case Profile::Round:     return { dither | quant, kDitherEnable | kDitherTypeSpatial | kHdrModePrecision };
    case Profile::NoDither:  return { dither | quant, kDitherTypeSpatial | quant };
    case Profile::Off:       break;
    }
    return { 0, 0 };
}

struct Plan {
    bool applicable = false;   // true: target is the PIPE_MISC word to program
    bool change = false;       // target differs from live: a write is needed
    uint32_t target = 0;       // the complete word, with every bit outside mask as live has it
    uint32_t mask = 0;         // bits the profile manages
    uint32_t bits = 0;         // their values in target
    const char *why = "";      // applicable == false: short reason
};

// live: the PIPE_MISC_A word as read from the pipe. Refuses anything that is not a readable,
// plain RGB pipe already targeting 6 bpc, so a different panel, depth or YUV stream keeps the
// firmware's word.
inline Plan planPipeMisc(uint32_t live, Profile p) {
    Plan out;
    if (p == Profile::Off) { out.why = "off"; return out; }
    const Override ov = profileOverride(p);
    if (!ov.mask) { out.why = "profile"; return out; }
    if (live == 0xffffffffu) { out.why = "unreadable"; return out; }
    if (live & kNotRgbGuard) { out.why = "not-rgb"; return out; }
    if ((live & kTargetBpcMask) != kTargetBpc6) { out.why = "not-6bpc"; return out; }
    out.applicable = true;
    out.mask = ov.mask;
    out.bits = ov.bits & ov.mask;
    out.target = (live & ~ov.mask) | out.bits;
    out.change = out.target != live;
    return out;
}

// What the telemetry reports about a PIPE_MISC word.
struct Decoded { uint8_t bpc, ditherType; bool ditherEnable, trunc, precision, hdrYuv; };

inline Decoded decodePipeMisc(uint32_t v) {
    Decoded d {};
    switch ((v >> 5) & 7u) { case 0: d.bpc = 8; break; case 1: d.bpc = 10; break; case 2: d.bpc = 6; break; case 4: d.bpc = 12; break; default: d.bpc = 0; }
    d.ditherEnable = (v & kDitherEnable) != 0;
    d.ditherType = (uint8_t)((v >> 2) & 3u);
    d.trunc = (v & kPixelRoundingTrunc) != 0;
    d.precision = (v & kHdrModePrecision) != 0;
    d.hdrYuv = (v & kNotRgbGuard) != 0;
    return d;
}

// ---- EDID base block and caller-selected policy ----
struct PanelInfo {
    bool valid = false;        // a 128-byte base block with the EDID header
    bool checksumOk = false;
    bool digital = false;
    uint8_t bpc = 0;           // byte 0x14 bits 6:4: 6, 8, 10, 12, 14, 16; 0 when undefined
    uint8_t interface = 0;     // byte 0x14 bits 3:0: 5 is DisplayPort (eDP included)
    uint16_t vendor = 0;       // bytes 0x08-0x09 big-endian
    uint16_t product = 0;      // bytes 0x0A-0x0B little-endian
    char model[14] = {};       // a display-name descriptor (tag 0xFC or 0xFE), trimmed
    bool reference = false;    // matches the supplied rule and has a good checksum
};

struct PanelRule {
    uint16_t vendor, product;
    uint8_t bpc, interface;
    const char *model;
};

// EDID 1.4 holds up to 13 bytes of text. Accept space padding with
// at most one LF, never a prefix, NUL padding or an empty policy.
inline bool namedModel(const uint8_t *d, const char *want) {
    if (!want || !want[0]) return false;
    unsigned n=0;
    while (n<13 && want[n]) {
        if (d[5+n]!=(uint8_t)want[n]) return false;
        ++n;
    }
    if (want[n]) return false;
    bool lf=false;
    for (;n<13;++n) {
        const uint8_t c=d[5+n];
        if (c==0x0a && !lf) lf=true;
        else if (c!=0x20) return false;
    }
    return true;
}

inline PanelInfo parseEdid(const uint8_t *e, size_t len, const PanelRule *rule=nullptr) {
    PanelInfo p;
    if (!e || len < 128) return p;
    static const uint8_t hdr[8] = { 0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00 };
    for (unsigned i = 0; i < 8; i++) if (e[i] != hdr[i]) return p;
    p.valid = true;
    unsigned sum = 0;
    for (unsigned i = 0; i < 128; i++) sum += e[i];
    p.checksumOk = (sum & 0xffu) == 0;
    p.vendor = (uint16_t)((e[8] << 8) | e[9]);
    p.product = (uint16_t)(e[10] | (e[11] << 8));
    const uint8_t in = e[0x14];
    p.digital = (in & 0x80) != 0;
    p.interface = in & 0x0fu;
    if (!p.checksumOk || !p.digital || e[18] != 1 || e[19] != 4) return p;
    switch ((in >> 4) & 7u) { case 1: p.bpc = 6; break; case 2: p.bpc = 8; break; case 3: p.bpc = 10; break;
                              case 4: p.bpc = 12; break; case 5: p.bpc = 14; break; case 6: p.bpc = 16; break; default: p.bpc = 0; }
    bool modelOk = false, named = false;
    for (unsigned o = 54; o <= 108; o += 18) {
        const uint8_t *d = e + o;
        if (d[0] || d[1] || d[2] || d[4] || (d[3] != 0xfc && d[3] != 0xfe)) continue;
        bool same = rule && namedModel(d,rule->model);
        if (same || !named) {
            unsigned k = 0;
            for (unsigned i = 0; i < 13; i++) { const uint8_t c = d[5 + i]; if (c == 0x0a || c == 0x20 || c == 0x00) break; p.model[k++] = (char)c; }
            p.model[k] = 0;
            named = true;
        }
        if (same) modelOk = true;
    }
    p.reference = rule && modelOk && len == 128 && !e[126] && p.vendor == rule->vendor &&
                  p.product == rule->product && p.bpc && p.bpc == rule->bpc && p.digital &&
                  p.interface == rule->interface;
    return p;
}

struct Depth { unsigned bpc; bool conflict; };
inline Depth panelDepth(const PanelInfo &p, unsigned vbt) {
    const unsigned e = p.valid && p.digital && p.checksumOk ? p.bpc : 0;
    if (vbt != 6 && vbt != 8 && vbt != 10) vbt = 0;
    if (e && vbt && e != vbt) return {0, true};
    return {e ? e : vbt, false};
}

} // namespace xifb_visual
#endif
