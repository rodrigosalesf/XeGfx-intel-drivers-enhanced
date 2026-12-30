// SPDX-License-Identifier: BSD-2-Clause
#include "sinks.h"
using namespace XeHDMI;

// A four-block monitor. The first extension is DisplayID, the second
// contains the 4K60 VIC, the last supplies the explicit LPCM profile.
struct Ddc {
    Session &port;
    Ticket key, replacement{};
    uint8_t bytes[512]={};
    unsigned calls=0, fail=0, lose=0, flip=0, shortRead=0;
    bool removed=false, changed=false;
    Ddc(Session &s,Ticket t):port(s),key(t) {
        Sink a;
        uhd(a);
        std::memcpy(bytes,a.b,128);
        bytes[126]=3; checksum(bytes);
        bytes[128]=0x70; bytes[129]=0x12; checksum(bytes+128);
        std::memcpy(bytes+256,a.cta(),128);
        bytes[256+14]=0x63; // unknown vendor block instead of audio
        checksum(bytes+256);
        const uint8_t audio[]={2,3,8,0,0x23,9,4,1};
        std::memcpy(bytes+384,audio,sizeof audio); checksum(bytes+384);
    }
    bool owns(Ticket t) const { return !removed && t==key; }
    unsigned transfer(Ticket t, const EdidRead &q, uint8_t *out) {
        const unsigned i=calls++;
        const unsigned block=i==4?0:i;
        check(owns(t) && i<5 && q.pin==2 && q.address==0x50 && q.length==128 &&
              q.segmentAddress==(block>1?0x30:0) && q.segment==(block>>1) &&
              q.offset==((block&1)*128),"correct E-DDC sequence, no segment transfer on 0/1");
        if (i>=5) return 0;
        if (fail==calls) { out[0]=0xff; return 0; }
        if (calls==shortRead) {
            std::memcpy(out,bytes+block*128,127);
            return 127;
        }
        std::memcpy(out,bytes+block*128,128);
        if (flip==calls) out[103]^=1;
        if (i==4 && changed) { out[8]^=1; checksum(out); }
        if (lose==calls) {
            removed=true;
            port.change(Event::Unplug);
            replacement=port.change(Event::Plug);
        }
        return 128;
    }
};

int main() {
    Session session(2);
    uint8_t scratch[512]={};
    auto empty=[&] {
        for(auto byte:scratch) if (byte) return false;
        return true;
    };
    auto t=session.change(Event::Plug);
    Ddc wire(session,t);
    Bus scdc{t};
    check(!XeHDMI::plan(source(),wire.bytes,256).ready(),"a 256-byte prefix alone is insufficient");
    check(session.probe(t,source(),wire,scratch)==ProbeResult::Prepared && wire.calls==5 && empty(),
          "all extensions and base recheck, caller scratch released");
    check(session.pending(t) && session.pending(t)->mode.vic==97 && !session.eld(t),"4K from second extension");
    check(success(session.configure(t,scdc)) && success(session.confirm(t,scdc,signalFor(97))) &&
          session.eld(t) && session.eld(t)->len==24,"audio from third extension only after confirmation");
    for (unsigned op=1;op<=5;++op) {
        for (unsigned failure=1;failure<=3;++failure) {
            t=session.change(Event::Plug);
            Ddc faulty(session,t);
            std::memset(scratch,0x7c,sizeof scratch);
            if (failure==1) faulty.fail=op;
            if (failure==2) faulty.lose=op;
            if (failure==3) faulty.flip=op;
            auto expected=failure==1?ProbeResult::TransferFailed:
                          failure==2?ProbeResult::Lost:ProbeResult::Malformed;
            check(session.probe(t,source(),faulty,scratch)==expected && empty() && faulty.calls==op &&
                  !session.eld(t) && !session.pending(t),"stop at first read error, HPD loss or checksum error");
            if (failure==2) {
                Ddc fresh(session,faulty.replacement);
                check(session.probe(faulty.replacement,source(),fresh,scratch)==ProbeResult::Prepared,
                      "an obsolete reply cannot retire the new cable");
            }
        }
    }
    t=session.change(Event::Plug);
    Ddc partial(session,t);
    // A previous read in the same temporary storage may still contain
    // a matching checksum byte. Only the exact byte count is evidence.
    std::memcpy(scratch,partial.bytes,sizeof scratch);
    partial.shortRead=4;
    check(session.probe(t,source(),partial,scratch)==ProbeResult::TransferFailed && empty() &&
          partial.calls==4 && !session.pending(t),"short read cannot inherit the previous checksum");
    t=session.change(Event::Plug);
    Ddc swapped(session,t); swapped.changed=true;
    check(session.probe(t,source(),swapped,scratch)==ProbeResult::Changed && empty() && !session.pending(t),
          "two valid but different base blocks cannot be merged");
    t=session.change(Event::Plug);
    Ddc big(session,t); big.bytes[126]=255; checksum(big.bytes);
    check(session.probe(t,source(),big,scratch)==ProbeResult::TooLarge && big.calls==1 && empty(),
          "checked before reading past the caller buffer");
    check(session.probe(t,source(),big,scratch)==ProbeResult::Rejected && big.calls==1,
          "a failed probe needs a fresh epoch");
    for (auto kind:{Transport::DP,Transport::USB_C,Transport::EDP,Transport::Unknown}) {
        auto src=source(); src.transport=kind;
        t=session.change(Event::Plug);
        Ddc other(session,t);
        check(session.probe(t,src,other,scratch)==ProbeResult::Rejected && !other.calls,
              "no native HDMI DDC access for other transports");
    }
    std::printf("HDMI E-DDC: %u checks, %u failures\n",checks,failures);
    return failures?1:0;
}
