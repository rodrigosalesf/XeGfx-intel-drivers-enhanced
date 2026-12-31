// SPDX-License-Identifier: BSD-2-Clause AND MIT
// ADL-P/H south-display DDC. The caller serializes power and validates the
// owner, board and VBT before entry. No modeset, IRQ ack, SCDC or HDA writes.
// References and notices in licenses/XeGfx-HDMI-references.txt.
#pragma once
#include "xefb_hdmi_session.h"
#include "xefb_hdmi_fhd.h"

namespace XeHDMI { namespace Adlp {
struct Sample {
    uint32_t sequence=0;
    const char *state="none", *ddc="idle", *clock="none";
    unsigned pin=0;
    Advertisement sink{};
    unsigned clockKHz=0;
};
struct Scratch { uint8_t bytes[8*128]; };

inline const char *transferName(Result value) {
    switch (value) {
    case OK: return "ok";
    case NoHPD: case Removed: return "removed";
    case Busy: return "busy";
    case Nak: return "nak";
    case Timeout: return "timeout";
    default: return "invalid";
    }
}
inline const char *probeName(ProbeResult value) {
    switch (value) {
    case ProbeResult::Prepared: return "prepared";
    case ProbeResult::Lost: return "lost";
    case ProbeResult::TransferFailed: return "transfer";
    case ProbeResult::TooLarge: return "too_large";
    case ProbeResult::Malformed: return "malformed";
    case ProbeResult::Changed: return "changed";
    case ProbeResult::Unsupported: return "unsupported";
    default: return "rejected";
    }
}

// SDEIMR may legitimately mask every interrupt. Do not try to fix a
// pending IRQ, enable HPD, or clear the latched long pulse in SHOTPLUG.
enum class Presence { Unsafe, Absent, Present };
template<class IO> Presence presence(IO &io,uint32_t &port) {
    constexpr uint32_t watched=HPDB|(1u<<23); // DDI B and ICP GMBUS
    const uint32_t mask=io.read(0xc4004), pending=io.read(0xc4008), enabled=io.read(0xc400c);
    const uint32_t hotplug=io.read(0xc4030), live=io.read(HPD);
    if (live==~0u || pending==~0u || enabled==~0u || hotplug==~0u ||
        (watched & (pending | (enabled & ~mask))) || (hotplug&0xc0)!=0x80) return Presence::Unsafe;
    port=hotplug&0xf0;
    return live&HPDB ? Presence::Present : Presence::Absent;
}

template<class IO> struct Reader {
    IO &io;
    Ticket owner;
    unsigned pin;
    uint32_t initial;
    const char *last="idle";
    bool owns(Ticket t) {
        uint32_t now=0;
        return t.valid() && t==owner && io.available() &&
               presence(io,now)==Presence::Present && now==initial;
    }
    unsigned transfer(Ticket t,const EdidRead &q,uint8_t *dest) {
        if (!owns(t) || !dest || q.pin!=pin || q.address!=0x50 || q.length!=128 ||
            q.segment>=sizeof(Scratch)/256 || q.segmentAddress!=(q.segment?0x30u:0u) ||
            (q.offset!=0 && q.offset!=128)) return 0;
        const Result r=block(io,pin,q.offset,dest,q.segment);
        last=transferName(r);
        return r==OK ? 128u : 0u;
    }
};

// Passed directly from a successful probe to a single synchronous modeset.
// Never cache this in the diagnostic record or reuse it on a retry.
struct Prepared {
    LinkPlan link{};
    FhdPlan b{};
    uint32_t hotplug=0;
    unsigned level=0;
};
enum class Outcome { Prepared, Absent, Busy, Failed };
template<class IO> Outcome sample(IO &io, Route route, unsigned refKHz, const Latencies &lat,
                                  Scratch &buf, Sample &out, Prepared *next=nullptr) {
    if (next) *next={};
    const uint32_t sequence=out.sequence;
    out={};
    out.sequence=sequence;
    out.state="unavailable";
    if (!sequence || route.pin!=2 || refKHz!=38400 || !io.available()) return Outcome::Busy;
    out.pin=route.pin;
    uint32_t hotplug=0;
    const auto status=presence(io,hotplug);
    if (status!=Presence::Present) {
        out.state=status==Presence::Absent ? "absent" : "unsafe";
        return status==Presence::Absent ? Outcome::Absent : Outcome::Busy;
    }
    // A new short-lived session owns exactly one diagnostic call. No link
    // or audio state, EDID or ticket may be reused by a subsequent command.
    Session session(sequence,Selection::Fhd60);
    const auto ticket=session.change(Event::Plug);
    Reader<IO> reader{io,ticket,route.pin,hotplug};
    const Source src{Transport::HDMI,1,route,148500,8,false,true,true,refKHz};
    Advertisement sink{};
    const auto result=session.probe(ticket,src,reader,buf.bytes,&sink);
    out.ddc=reader.last;
    out.state=probeName(result);
    if (result!=ProbeResult::Prepared) return Outcome::Failed;
    const auto *plan=session.pending(ticket);
    if (!reader.owns(ticket) || !plan || plan->mode.vic!=16 || plan->mode.khz!=148500 ||
        plan->useScdc || plan->scdc || !(sink.flags&Advertisement::Fhd)) {
        out.state="lost"; return Outcome::Failed;
    }
    FhdPlan b;
    const auto resource=prepare(io,*plan,lat,b);
    if (!reader.owns(ticket)) { out.state="lost"; return Outcome::Failed; }
    if (resource!=Resource::Ready) {
        out.state=resource==Resource::Buffer ? "buffer" : resource==Resource::Clock ? "clock" : "rejected";
        return resource==Resource::Mode ? Outcome::Failed : Outcome::Busy;
    }
    out.clock=b.pll ? "dpll1" : "dpll0";
    out.sink=sink;
    out.clockKHz=plan->mode.khz;
    if (next) *next={*plan,b,hotplug,route.level};
    return Outcome::Prepared;
}
} } // namespace XeHDMI::Adlp
