// SPDX-License-Identifier: BSD-2-Clause
#include "sinks.h"
#include "xefb_hdmi_audio.h"
using namespace XeHDMI;
using namespace XeHDMI::Audio;

static Ticket connect(Session &s, const Sink &a, unsigned clock=594000, unsigned vic=97) {
    auto t=s.change(Event::Plug);
    Source x=source();
    x.maxKHz=clock;
    Bus b{t};
    check(s.accept(t,x,a.b,256) && success(s.configure(t,b)) &&
          success(s.confirm(t,b,signalFor(vic))),"confirm link before audio");
    return t;
}
static Endpoint endpoint(Ticket t) {
    return {t,17,0x8086281c,2,1,1,6,2};
}
static Witness evidence(Ticket t) {
    return {endpoint(t),true,true,0x90,2,true,true,0x20040,1,Layout::Full14,32};
}

static void admissions() {
    Session s(7);
    Sink a;
    uhd(a);
    auto t=connect(s,a);
    auto id=endpoint(t);
    Witness rows[]={evidence(t),evidence(t)};
    auto &r=rows[0];
    auto prepareOne=[&](){return prepare(s,id,rows,1);};
    auto audio=prepareOne();
    const uint8_t expected[32]={0x84,1,10,0x70,1};
    check(audio.n==6144 && audio.cts==594000 && audio.eld.len==24 &&
          audio.image.length==32 && !std::memcmp(audio.image.bytes,expected,32),"stereo PCM48 packet, checksum and zero tail");
    check(audio.eld.bytes[20]==9 && audio.eld.bytes[21]==4 && audio.eld.bytes[22]==1 &&
          !XeEld::word(audio.eld,1000),"ELD stereo SAD and word bounds");
    check(!prepare(s,id,rows,2).ready(),"duplicate ownership refused");
    rows[1].id.key.connector++;
    check(!prepare(s,id,rows,2).ready(),"competing transcoder refused");
    rows[1].id.ddi++; rows[1].id.transcoder++;
    check(!prepare(s,id,rows,2).ready(),"same HDA converter cannot serve another active output");
    rows[1].id.converter++; rows[1].id.pin++;
    check(prepare(s,id,rows,2).ready(),"independent output permitted");
    rows[1].id.ddi=1;
    check(!prepare(s,id,rows,2).ready(),"same physical DDI cannot have a second owner");
    check(!prepare(s,id,nullptr,1).ready() && !prepare(s,id,rows,17).ready(),"bounded candidate list");
    auto reject=[&](const char *why) {
        check(!prepareOne().ready(),why);
        r=evidence(t); id=endpoint(t);
    };
    r.live=false; reject("disconnected");
    r.owned=false; reject("unclaimed");
    r.id.controller++; reject("controller mismatch");
    r.id.key.generation++; reject("stale binding");
    r.id.codec=id.codec=0x10ec0256; reject("analog codec");
    r.id.address=id.address=15; reject("broadcast codec address");
    r.id.ddi=id.ddi=0; reject("internal panel");
    r.id.transcoder=id.transcoder=0; reject("different pipe on the same wire");
    r.id.pin=id.pin=0; reject("unidentified pin");
    r.id.converter=id.converter=6; reject("pin is not a converter");
    r.selected=3; reject("wrong connection select");
    r.pinCaps=0x1000010; reject("DP-only pin");
    r.digital=false; reject("analog converter");
    r.stereo=false; reject("mono converter");
    r.pcm=0x20020; reject("missing 48 kHz");
    r.pcm=0x40040; reject("missing 16-bit");
    r.formats=0; reject("non PCM");
    r.layout=Layout::Unknown; reject("cannot infer DIP layout");
    r.capacity=13; reject("short DIP");
    r.capacity=33; reject("past DIP window");
    r.layout=Layout::Compact9; r.capacity=9;
    check(prepareOne().image.length==9 && !std::memcmp(prepareOne().image.bytes,expected,9),"proven compact layout");
    r.capacity=8; reject("short compact window");
    auto t2=connect(s,a,297000,95);
    check(!prepareOne().ready(),"reprobe invalidates route");
    r=evidence(t2); id=endpoint(t2);
    audio=prepareOne();
    check(audio.n==5120 && audio.cts==247500,"4K30 N and CTS agree with i915");
    check(uint64_t(audio.n)*297000000==uint64_t(48000)*128*audio.cts,"exact 48 kHz reconstruction");
    a.cta()[2]=14; a.cta()[3]=0x40; checksum(a.cta());
    check(XeModes::pcm48(a.b,256) && !s.eld(connect(s,a,148500,16)),"basic audio alone remains diagnostic");
    a.cta()[2]=21; a.cta()[14]=0x26;
    a.cta()[17]=4; a.cta()[18]=9; a.cta()[19]=2; a.cta()[20]=1; checksum(a.cta());
    check(!s.eld(connect(s,a,148500,16)),"never combine 48 kHz and 16 bits across SADs");
    a.cta()[17]=1; checksum(a.cta());
    check(s.eld(connect(s,a,148500,16)),"explicit matching pair");
}

struct Codec {
    Endpoint route;
    Packet current {};
    unsigned steps=0, fail=0, lose=0, silent=0, mutations=0;
    bool lost=false, rollbackBlocked=false;
    bool owns(const Endpoint &id) const { return !lost && id==route; }
    bool step(const Endpoint &id) {
        check(owns(id),"transaction stays on the verified pin and generation");
        if (++steps==lose) lost=true;
        return fail!=steps;
    }
    bool read(const Endpoint &id, Packet &p) { p=current; return step(id); }
    bool send(const Endpoint &id, Transmit mode) {
        if (steps+1!=silent) current.mode=mode;
        ++mutations;
        return step(id);
    }
    bool write(const Endpoint &id, const Image &v) {
        check(current.mode==Transmit::Disabled,"quiescent writes only");
        if (steps+1!=silent && !(rollbackBlocked && steps>=fail)) current.image=v;
        ++mutations;
        return step(id);
    }
};

static void transactionTests() {
    Sink a; uhd(a);
    Session s(7);
    auto t=connect(s,a);
    Witness w=evidence(t);
    Packet initial;
    initial.image.length=32;
    std::memset(initial.image.bytes,0xaa,32);
    initial.mode=Transmit::Continuous;
    auto apply=[&](Codec &c){ return commit(s,w.id,&w,1,c); };
    Codec fresh{w.id,initial};
    check(apply(fresh)==ChangeResult::Changed && fresh.current.mode==Transmit::Continuous &&
          fresh.current.image.bytes[3]==0x70 && fresh.current.image.bytes[31]==0,"packet applied and verified");
    const unsigned operations=fresh.steps;
    check(operations==7 && fresh.mutations==3,"read, disable, read, write, read, enable, read");
    check(apply(fresh)==ChangeResult::Unchanged && fresh.mutations==3,"idempotent commit");
    for (unsigned i=1;i<=operations;++i) {
        Codec c{w.id,initial}; c.fail=i;
        const auto status=apply(c);
        check(status==(i==1?ChangeResult::Rejected:ChangeResult::Restored) &&
              c.current.mode==initial.mode && !std::memcmp(c.current.image.bytes,initial.image.bytes,32),
              "failure before or after mutation restores entire packet");
        Codec gone{w.id,initial}; gone.lose=i;
        check(apply(gone)==ChangeResult::Lost && gone.steps==i,"no writes after ownership loss");
    }
    for (unsigned step : {2,4,6}) {
        Codec c{w.id,initial}; c.silent=step;
        check(apply(c)==ChangeResult::Restored,"detect silently dropped operation");
    }
    Codec c{w.id,initial}; c.fail=4; c.rollbackBlocked=true;
    check(apply(c)==ChangeResult::RestoreFailed && c.current.mode==Transmit::Disabled,
          "failed rollback leaves transmission disabled");
    Codec single{w.id,initial}; single.current.mode=Transmit::Once;
    check(apply(single)==ChangeResult::Rejected && !single.mutations,"never replay a one-shot packet");
    Codec wrong{w.id,initial}; wrong.current.image.length=14;
    check(apply(wrong)==ChangeResult::Rejected && !wrong.mutations,"DIP capacity must match");
    s.change(Event::Unplug);
    Codec stale{w.id,initial};
    check(apply(stale)==ChangeResult::Rejected && !stale.steps,"unplug blocks even the initial read");
}
int main() {
    admissions();
    transactionTests();
    std::printf("HDMI audio: %u checks, %u failures\n",checks,failures);
    return failures ? 1 : 0;
}
