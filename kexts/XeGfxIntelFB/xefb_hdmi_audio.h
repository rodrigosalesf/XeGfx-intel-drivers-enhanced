// SPDX-License-Identifier: BSD-2-Clause
// HDMI LPCM and HDA packet-0 transaction. Externally serialized with Session.
// No codec discovery, AppleHDA hooks or direct verb writes here.
// See licenses/XeGfx-HDMI-references.txt for protocol and lifecycle sources.
#pragma once
#include "xefb_hdmi_session.h"

namespace XeHDMI { namespace Audio {
// The owner maps the *actual* pipe to a controller, pin and converter.
// Never infer a pin from the DDI number, a PCI ID or hda-gfx alone.
struct Endpoint {
    Ticket key;
    uint64_t controller;
    uint32_t codec;
    unsigned address, ddi, transcoder, pin, converter;
    bool operator==(const Endpoint &o) const {
        return key==o.key && controller==o.controller && codec==o.codec &&
               address==o.address && ddi==o.ddi && transcoder==o.transcoder &&
               pin==o.pin && converter==o.converter;
    }
};
enum class Layout { Unknown, Full14, Compact9 };
struct Witness {
    Endpoint id;
    bool live, owned;
    uint32_t pinCaps;
    unsigned selected; // verified converter node, after resolving connection select
    bool digital, stereo;
    uint32_t pcm, formats; // effective PCM and stream formats, including inheritance
    Layout layout;
    unsigned capacity;
};
struct Image { uint8_t bytes[32] {}; unsigned length = 0; };
enum class Transmit { Unknown, Disabled, Continuous, Once };
struct Packet { Image image; Transmit mode = Transmit::Unknown; };
struct Payload {
    Image image;
    XeEld::Data eld;
    unsigned n = 0, cts = 0;
    bool ready() const { return image.length && eld.len && n && cts; }
};

// One GPU's active endpoints. Reject ambiguity on either side of the link.
inline const Witness *admit(const Endpoint &target, const Witness *rows, unsigned count) {
    if (!rows || !count || count>16 || !target.key.valid() || !target.controller ||
        (target.codec >> 8) != 0x808628 || !uint8_t(target.codec) || target.address>=15 ||
        target.ddi!=1 || target.transcoder>=3 || !target.pin || target.pin>127 ||
        !target.converter || target.converter>127 || target.pin==target.converter) return nullptr;
    const Witness *match=nullptr;
    for (unsigned i=0; i<count; ++i) {
        const auto &r=rows[i];
        if (r.id.key.connector!=target.key.connector) {
            if (!r.live) continue;
            if (r.id.ddi==target.ddi || r.id.transcoder==target.transcoder ||
                (r.id.controller==target.controller && r.id.address==target.address &&
                 (r.id.pin==target.pin || r.id.converter==target.converter))) return nullptr;
            continue;
        }
        constexpr uint32_t outputHdmi=(1u<<4)|(1u<<7), pcm48x16=(1u<<6)|(1u<<17);
        if (match || !(r.id==target) || !r.live || !r.owned || r.selected!=target.converter ||
            r.pinCaps==~0u || (r.pinCaps&outputHdmi)!=outputHdmi || !r.digital || !r.stereo ||
            r.pcm==~0u || (r.pcm&pcm48x16)!=pcm48x16 || r.formats==~0u || !(r.formats&1))
            return nullptr;
        const unsigned bytes=r.layout==Layout::Full14 ? 14 : r.layout==Layout::Compact9 ? 9 : 0;
        if (!bytes || r.capacity<bytes || r.capacity>sizeof(Image::bytes)) return nullptr;
        match=&r;
    }
    return match;
}
inline Payload prepare(const Session &s, const Endpoint &id, const Witness *rows, unsigned count) {
    const auto *p=s.active(id.key);
    const auto *e=s.eld(id.key);
    if (!p || !e || !s.serves(id.key,id.transcoder)) return {};
    const auto *w=admit(id,rows,count);
    if (!w) return {};
    Payload a;
    // 8-bpc RGB TMDS in kHz. 48 kHz = TMDS_Hz * N / (128 * CTS).
    // Restrict the first stream to known audio pixel-clock selectors.
    switch (p->mode.khz) {
    case 297000:
        a.n=5120; a.cts=247500; break;
    case 25175: case 27000: case 74250: case 148500: case 594000:
        a.n=6144; a.cts=p->mode.khz; break;
    default: return {};
    }
    a.eld=*e;
    // CTA Audio InfoFrame: two channels, format from the stream, FL/FR.
    // Compact and full layouts differ only in the implicit trailing zeros.
    auto *b=a.image.bytes;
    b[0]=0x84; b[1]=1; b[2]=10; b[4]=1;
    b[3]=uint8_t(0u-(b[0]+b[1]+b[2]+b[4]));
    a.image.length=w->capacity; // clear all remaining bytes in this window
    return a;
}

inline bool same(const Image &a, const Image &b) {
    if (!a.length || a.length>sizeof a.bytes || a.length!=b.length) return false;
    for (unsigned i=0;i<a.length;++i) if (a.bytes[i]!=b.bytes[i]) return false;
    return true;
}

// The adapter owns packet zero, preserves the index cursor and must check
// its endpoint inside each operation. Recheck the generation at each step.
// A failed write can be partial. Restore only while the same owner is live.
template<class Codec>
ChangeResult commit(const Session &s, Endpoint id, const Witness *rows, unsigned count, Codec &io) {
    const auto target=prepare(s,id,rows,count);
    if (!target.ready()) return ChangeResult::Rejected;
    auto owns=[&] { return s.active(id.key) && io.owns(id); };
    auto read=[&](Packet &p) {
        return owns() && io.read(id,p) && owns() && p.image.length==target.image.length;
    };
    auto send=[&](Transmit mode) { return owns() && io.send(id,mode) && owns(); };
    auto matches=[&](const Image &img,Transmit mode) {
        Packet got;
        return read(got) && got.mode==mode && same(got.image,img);
    };
    auto program=[&](const Image &img,Transmit mode) {
        Packet off;
        if (!send(Transmit::Disabled) || !read(off) || off.mode!=Transmit::Disabled) return false;
        if (!owns() || !io.write(id,img) || !matches(img,Transmit::Disabled)) return false;
        return mode==Transmit::Disabled || (send(mode) && matches(img,mode));
    };
    Packet previous;
    if (!read(previous) || (previous.mode!=Transmit::Continuous && previous.mode!=Transmit::Disabled))
        return owns() ? ChangeResult::Rejected : ChangeResult::Lost;
    if (previous.mode==Transmit::Continuous && same(previous.image,target.image)) return ChangeResult::Unchanged;
    if (program(target.image,Transmit::Continuous)) return ChangeResult::Changed;
    if (!owns()) return ChangeResult::Lost;
    if (program(previous.image,previous.mode)) return ChangeResult::Restored;
    (void)send(Transmit::Disabled);
    return owns() ? ChangeResult::RestoreFailed : ChangeResult::Lost;
}
}} // namespace XeHDMI::Audio
