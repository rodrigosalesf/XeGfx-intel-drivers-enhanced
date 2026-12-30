// SPDX-License-Identifier: BSD-2-Clause
#include "xefb_hdmi_mode_catalog.h"
#include "xefb_hdmi_eld.h"
#include "xefb_hdmi_link.h"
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
static void identityTests() {
    Sink a;
    using namespace XeModeCatalog;
    XeEld::Data eld;
    uint64_t old = caps(true,a.b,256);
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

static XeHDMI::Source source() {
    return {XeHDMI::Transport::HDMI, 1, {2, 594000}, 600000, 8, true, true, true};
}
static void uhd(Sink &sink) {
    auto *c = sink.cta();
    // Native HDMI, HF-VSDB with max 600 MHz and SCDC, RGB VICs 97 and 95.
    const uint8_t forum[]={0x67,0xd8,0x5d,0xc4,1,120,0x80,0,0x42,97,95};
    std::memcpy(c+18,forum,sizeof forum);
    c[2]=uint8_t(18+sizeof forum);
    checksum(c);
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
    check(p.pll0 && p.pll1 && p.avi[2]==97 && ((p.avi[1]>>24)&12)==4,"PLL and limited RGB AVI");
    unsigned char sum=0;
    for (auto word : p.avi) for(unsigned i=0;i<4;++i) sum+=uint8_t(word>>(8*i));
    check(sum==0,"4K AVI checksum");
    auto choice=[&](){return plan(src,a.b,256).mode.vic;};
    src.route.limitKHz=340000;
    check(choice()==95, "VBT cap forces 4K30");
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
    uhd(a); c[18]=0xe7; c[19]=0x79; c[20]=0; c[21]=0; checksum(c);
    check(choice()==97, "HDMI Forum sink capability data block");
    c[19]=0x78; checksum(c);
    check(choice()==0,"uncollected extension override rejected");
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

int main() {
    identityTests();
    videoTests();
    std::printf("HDMI hotplug: %u checks, %u failures\n",checks,failures);
    return failures ? 1 : 0;
}
