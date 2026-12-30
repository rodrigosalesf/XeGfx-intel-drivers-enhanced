// SPDX-License-Identifier: BSD-2-Clause
#include "sinks.h"

static void identityTests() {
    Sink a;
    using namespace XeModeCatalog;
    XeEld::Data eld;
    uint64_t old = caps(true,a.b,256);
    Sink invalid;
    invalid.b[57]=0xfc; invalid.b[59]='X'; invalid.b[60]=0x7f; checksum(invalid.b);
    check(!XeEld::make(invalid.b,256,eld) && !eld.len && !eld.bytes[20],"no partial ELD on invalid name");
    check(old==1 && allowed(old,1) && XeEld::make(a.b,256,eld),"A has 1080p and LPCM");
    a.b[255] ^= 1;
    check(!caps(true,a.b,256) && !allowed(0,1),"no 1080p on a removed or corrupt sink");
    check(!defaultMode(a.b,256,old),"corrupt replacement cannot inherit preferred mode");
    check(!XeEld::make(a.b,256,eld) && !eld.len,"bad checksum clears ELD");
    Sink b;
    b.cta()[5]=0x84; checksum(b.cta());
    check(caps(true,b.b,256)==4 && !defaultMode(b.b,256,old),"720p-only B rejects A's old mask");
    // For SVDs 193..253 bit 7 is part of the code, not a native flag.
    b.cta()[5]=225; checksum(b.cta());
    check(!XeModes::ctaVic(b.b,256,97),"extended VIC 225 is not 4K60 VIC 97");
    b.cta()[5]=236; checksum(b.cta());
    check(!XeModes::ctaVic(b.b,256,108,true) && !XeModes::advertised(b.b,256),
          "extended VIC 236 is not native VIC 108");
    b.cta()[5]=0x90; checksum(b.cta());
    check(XeModes::ctaVic(b.b,256,16,true),"native VIC16 still works");
    b.cta()[16]=0x84; checksum(b.cta());
    check(!XeEld::make(b.b,256,eld),"invalid LPCM rate flags are refused");
    b.cta()[16]=4; b.cta()[17]=0xf9; checksum(b.cta());
    check(!XeEld::make(b.b,256,eld),"invalid LPCM depth flags are refused");
    b.cta()[17]=1; checksum(b.cta()); b.b[126]=2; checksum(b.b);
    uint8_t *later=b.b+256;
    later[0]=2; later[1]=3; later[2]=7; later[4]=0x22; later[5]=9; later[6]=4;
    checksum(later);
    check(XeModes::validEdid(b.b,384) && XeEld::make(b.b,256,eld),"checked first block contains LPCM");
    check(!XeEld::make(b.b,384,eld) && !eld.len,"later broken audio block invalidates prior evidence");
}

static void videoTests() {
    using namespace XeHDMI;
    Sink a;
    uhd(a);
    Source src=source();
    const auto p=plan(src,a.b,256);
    check(p.ready() && p.mode.vic==97 && p.mode.khz==594000 && p.scdc==3, "4K60 with verified bandwidth and SCDC");
    check(p.mode.h==3840 && p.mode.v==2160 && p.mode.ht==4400 && p.mode.vt==2250 &&
          p.mode.hs==4016 && p.mode.he==4104 && p.mode.vs==2168 && p.mode.ve==2178 &&
          p.mode.audioCode==13 && p.mode.polarity==3 && p.mode.millihz==60000, "VIC 97 complete timing");
    // 8910 MHz DCO with 38.4 MHz reference and 3:1 / 6:1 dividers.
    check(p.pll0==0x001001d0 && p.pll1==0x448 && p.avi[2]==97 && ((p.avi[1]>>24)&12)==4,"PLL and limited RGB AVI");
    unsigned char sum=0;
    for (auto word : p.avi) for(unsigned i=0;i<4;++i) sum+=uint8_t(word>>(8*i));
    check(sum==0,"4K AVI checksum");
    auto choice=[&](){return plan(src,a.b,256).mode.vic;};
    src.route.limitKHz=340000;
    check(choice()==95, "VBT cap forces 4K30");
    const auto low=plan(src,a.b,256);
    check(low.pll0==0x001001d0 && low.pll1==0x488 && low.avi[2]==95 && low.scdc==0 &&
          low.mode.audioCode==11 && low.mode.millihz==30000, "4K30 clock, packet and audio selection");
    src.route.limitKHz=0; src.maxKHz=593999;
    check(choice()==95, "source one kHz below required clock");
    src.maxKHz=296999;
    check(choice()==16, "source below 4K30 selects advertised 1080p");
    src.maxKHz=148499;
    check(choice()==0, "no unadvertised fallback");
    src=source(); src.scdc=false;
    check(choice()==95, "source without SCDC cannot choose 4K60");
    src=source(); auto *c=a.cta();
    c[24]=0; checksum(c);
    check(choice()==95, "sink without SCDC falls back to 4K30");
    c[24]=0x80; c[23]=118; checksum(c);
    check(choice()==95, "590 MHz sink cannot take 594 MHz");
    c[23]=119; checksum(c);
    check(choice()==97, "595 MHz sink budget admits 594 MHz");
    c[27]=225; checksum(c);
    check(choice()==95, "VIC 225 never aliases 97 in a plan");
    c[26]=0xe2; c[27]=0x0e; c[28]=97; checksum(c);
    check(choice()==16, "YCbCr 420-only VIC not offered as RGB");
    // An RGB DTD or VIC contradicting an explicit 4:2:0-only declaration
    // must not enable the high clock on a marginal link.
    const uint8_t dtd[]={0x08,0xe8,0x00,0x30,0xf2,0x70,0x5a,0x80,0xb0,0x58,0x8a,0,0,0,0,0,0,0x1e};
    std::memcpy(a.b+54,dtd,sizeof dtd); checksum(a.b);
    check(XeModes::dtdMode(a.b+54,uhd60) && choice()==16,"Y420-only overrides contradictory 4K60 DTD");
    c[5]=97; checksum(c);
    check(!choice(),"Y420-only overrides contradictory RGB SVD");
    c[5]=16; c[27]=0x0f; c[28]=1; checksum(c);
    check(choice()==97,"Y420 capability does not prohibit RGB");
    c[2]=26; checksum(c);
    check(choice()==97,"complete RGB DTD with no Y420 conflict");
    std::memset(a.b+54,0,sizeof dtd); checksum(a.b);
    uhd(a); c[18]=0xe7; c[19]=0x79; c[20]=0; c[21]=0; checksum(c);
    check(choice()==97, "HDMI Forum sink capability data block");
    c[19]=0x78; checksum(c);
    check(choice()==0,"uncollected extension override rejected");
    uhd(a); c[23]=121; checksum(c);
    check(choice()==0,"reject HF-VSDB max TMDS above 600 MHz");
    uhd(a); c[2]=37; std::memcpy(c+29,c+18,8); checksum(c);
    check(choice()==0,"ambiguous duplicate Forum data refused");
    uhd(a); c[2]=18; checksum(c);
    check(choice()==16,"legacy HDMI still works");
    uhd(a); c[19]=0; checksum(c);
    check(choice()==95,"legacy VSDB only admits the advertised 300 MHz");
    c[13]=0; checksum(c);
    check(choice()==16,"without a TMDS limit use the single-link budget");
    uhd(a); c[7]=0; checksum(c);
    check(choice()==0,"do not treat DVI as HDMI");
    uhd(a); c[7]=3; checksum(c);
    a.b[126]=2; checksum(a.b);
    check(choice()==0,"a prefix cannot authorize a stream");
    a.b[126]=1; checksum(a.b);
    src.hpd=false; check(!choice(),"require HPD");
    src=source(); src.owned=false; check(!choice(),"require current ownership");
    src=source(); src.route.pin=0; check(!choice(),"missing firmware pin");
    src=source(); src.ddi=0; check(!choice(),"never borrow a panel route");
    src=source(); src.maxKHz=~0u; check(!choice(),"unavailable source limit");
    src=source(); src.route.limitKHz=~0u; check(!choice(),"unavailable firmware limit");
    src=source(); src.refKHz=19200; check(!choice(),"wrong reference for the combo PLL calculation");
    src=source(); src.bpc=10; check(!choice(),"10 bpc is not RGB 8 bpc");
    src=source();
    for (auto t : {Transport::DP,Transport::USB_C,Transport::EDP,Transport::Unknown}) {
        src.transport=t;
        check(!choice(),"no HDMI negotiation for another transport");
    }
    src=source();
    c[5]=0x84; c[2]=18; checksum(c);
    check(choice()==4, "real fallback only to 720p when it is the sole VIC");
    c[2]=29; c[5]=97; c[28]=97; checksum(c);
    check(choice()==97, "sink advertising only 4K60 works without a legacy mode");
    src.scdc=false; check(!choice(),"4K60-only sink has no fallback on an incompatible link");
}

static void lifecycleTests() {
    using namespace XeHDMI;
    Sink a, b;
    uhd(a);
    b.b[8]=0x88; checksum(b.b);
    b.cta()[5]=0x84; b.cta()[2]=14; checksum(b.cta());
    Session hdmi(42), other(43);
    auto first=hdmi.change(Event::Plug);
    auto second=other.change(Event::Plug);
    check(!hdmi.accept(second,source(),a.b,256),"other connector cannot complete probe");
    check(hdmi.accept(first,source(),a.b,256) && other.accept(second,source(),b.b,256),"independent HDMI sessions");
    Bus bus{first}, legacy{second};
    check(!hdmi.eld(first) && !hdmi.active(first),"planning alone never publishes audio");
    check(hdmi.configure(first,bus)==ChangeResult::Changed && bus.value==0xa3 && bus.writes==1,"enable and verify scrambling, preserve other bits");
    check(!hdmi.eld(first) && !hdmi.active(first),"wait for link proof after SCDC");
    check(success(hdmi.confirm(first,bus,signalFor(97))) && hdmi.eld(first) &&
          hdmi.eld(first)->bytes[16]==0x11,"active 4K60 publishes A's ELD");
    check(other.configure(second,legacy)==ChangeResult::Unchanged && !legacy.calls &&
          success(other.confirm(second,legacy,signalFor(4))) && !other.eld(second),"720p without audio or SCDC");
    auto mode=hdmi.change(Event::Mode);
    check(!hdmi.eld(first) && !hdmi.active(first) && !hdmi.accept(first,source(),a.b,256),"mode change invalidates old results");
    Source reduced=source(); reduced.maxKHz=300000;
    bus.key=mode;
    check(hdmi.accept(mode,reduced,a.b,256) && hdmi.configure(mode,bus)==ChangeResult::Changed &&
          bus.value==0xa0 && success(hdmi.confirm(mode,bus,signalFor(95))),"clear high-rate state on 4K30");
    hdmi.change(Event::Unplug);
    check(!hdmi.eld(mode) && !hdmi.active(mode) && !hdmi.accept(mode,source(),a.b,256),"unplug revokes the old sink");
    check(other.active(second) && other.active(second)->mode.vic==4,"unplug leaves another output alone");
    auto reconnect=hdmi.change(Event::Plug);
    bus.key=reconnect;
    check(hdmi.accept(reconnect,source(),b.b,256) && hdmi.configure(reconnect,bus)==ChangeResult::Unchanged &&
          success(hdmi.confirm(reconnect,bus,signalFor(4))) && !hdmi.eld(reconnect),"A to B revokes audio");
    hdmi.change(Event::Suspend);
    check(!hdmi.change(Event::Plug).valid() && !hdmi.active(reconnect),"no hotplug publication during suspend");
    auto wake=hdmi.change(Event::Resume);
    check(!hdmi.eld(wake) && !hdmi.active(wake) && !hdmi.accept(reconnect,source(),a.b,256),"resume must reprobe");
    a.b[255]^=1;
    check(!hdmi.accept(wake,source(),a.b,256) && !hdmi.eld(wake),"bad replacement checksum never leaks old audio");
    a.b[255]^=1;
    for (unsigned step=1;step<=3;++step) {
        auto t=hdmi.change(Event::Plug);
        Bus broken{t}; broken.failAt=step;
        check(hdmi.accept(t,source(),a.b,256),"accepted preflight");
        auto r=hdmi.configure(t,broken);
        check((r==(step==1?ChangeResult::Rejected:ChangeResult::Restored)) && broken.value==0xa0 &&
              !success(hdmi.confirm(t,broken,signalFor(97))) && !hdmi.eld(t),"transfer error prevents commit");
        t=hdmi.change(Event::Plug);
        Bus gone{t}; gone.loseAt=step;
        check(hdmi.accept(t,source(),a.b,256) && hdmi.configure(t,gone)==ChangeResult::Lost &&
              gone.calls==step && !hdmi.active(t),"stop on lost ownership, even during verification");
    }
    auto t=hdmi.change(Event::Plug);
    Bus broken{t}; broken.failAt=2; broken.faultyRollback=true;
    check(hdmi.accept(t,source(),a.b,256) && hdmi.configure(t,broken)==ChangeResult::RestoreFailed &&
          !hdmi.eld(t),"failed rollback is distinct");
    t=hdmi.change(Event::Plug);
    auto incorrect=signalFor(97); incorrect.scrambling=false;
    Bus unchanged{t}; unchanged.value=3;
    check(hdmi.accept(t,source(),a.b,256) && hdmi.configure(t,unchanged)==ChangeResult::Unchanged &&
          !unchanged.writes && !success(hdmi.confirm(t,unchanged,incorrect)) &&
          !hdmi.active(t),"readback mismatch prevents activation");
    t=hdmi.change(Event::Plug);
    Source low=source(); low.scdc=false;
    auto stale=signalFor(95); stale.scrambling=stale.ratio40=true;
    Bus blocked{t};
    check(hdmi.accept(t,low,a.b,256) && hdmi.pending(t)->mode.vic==95 &&
          success(hdmi.configure(t,blocked)) && blocked.calls==0 &&
          !success(hdmi.confirm(t,blocked,stale)),"no SCDC access on a source without it, stale high state refused");
    for (unsigned i=0;i<1000;++i) {
        auto now=hdmi.change(Event::Plug);
        Bus port{now};
        const Sink &s = (i&1) ? a : b;
        check(hdmi.accept(now,source(),s.b,256) && success(hdmi.configure(now,port)) &&
              success(hdmi.confirm(now,port,signalFor((i&1)?97:4))) &&
              bool(hdmi.eld(now))==bool(i&1) && !hdmi.eld(t),"repeated A/B plug and removal");
        t=now;
        hdmi.change(Event::Unplug);
    }
}

static void signalTests() {
    using namespace XeHDMI;
    Sink a;
    uhd(a);
    Session s(44);
    for (unsigned fault=0;fault<17;++fault) {
        auto t=s.change(Event::Plug);
        Bus bus{t};
        check(s.accept(t,source(),a.b,256) && s.configure(t,bus)==ChangeResult::Changed,"prepare 4K60 readback");
        auto reply=signalFor(97);
        auto expected=ChangeResult::Restored;
        // An unrelated bit changed after preparation. Preserve its new value.
        bus.value=0xb3;
        switch (fault) {
        case 0: ++reply.h; break;
        case 1: ++reply.v; break;
        case 2: ++reply.ht; break;
        case 3: ++reply.vt; break;
        case 4: reply.bpc=10; break;
        case 5: reply.rgb=XePacket::RgbRange::Full; break;
        case 6: ++reply.clockKHz; break;
        case 7: reply.vic=95; break;
        case 8: reply.ratio40=false; break;
        case 9: reply.scrambling=false; break;
        case 10: reply.transcoder=3; break;
        case 11: reply.ddi=0; break;
        case 12: reply.hpd=false; expected=ChangeResult::Lost; break;
        case 13: bus.stale=true; expected=ChangeResult::Lost; break;
        case 14: bus.value=0xb1; ++reply.ht; expected=ChangeResult::RestoreFailed; break;
        case 15: bus.faultyRollback=true; ++reply.ht; expected=ChangeResult::RestoreFailed; break;
        default: bus.loseAt=bus.calls+1; ++reply.ht; expected=ChangeResult::Lost; break;
        }
        check(s.confirm(t,bus,reply)==expected && !s.eld(t) && !s.active(t) && !s.pending(t),
              "a mismatched source cannot publish audio or stale video");
        if (expected==ChangeResult::Restored)
            check(bus.writes==2 && bus.value==0xb0,"restore original low bits and preserve concurrent unrelated change");
        else if (!bus.faultyRollback)
            check(bus.writes==1,"no restore on another generation or conflicting owned bits");
        if (!fault) {
            const auto retry=s.change(Event::Mode);
            auto lower=source(); lower.maxKHz=340000;
            bus.key=retry;
            check(s.accept(retry,lower,a.b,256) && success(s.configure(retry,bus)) &&
                  success(s.confirm(retry,bus,signalFor(95))) && s.eld(retry) && !s.eld(t),
                  "fresh lower-bandwidth probe after failed 4K60 readback");
        }
    }
}

int main() {
    identityTests();
    videoTests();
    lifecycleTests();
    signalTests();
    std::printf("HDMI hotplug: %u checks, %u failures\n",checks,failures);
    return failures ? 1 : 0;
}
