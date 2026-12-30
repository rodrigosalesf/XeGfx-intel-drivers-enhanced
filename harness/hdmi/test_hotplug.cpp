// SPDX-License-Identifier: BSD-2-Clause
#include "xefb_hdmi_mode_catalog.h"
#include "xefb_hdmi_eld.h"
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

int main() {
    identityTests();
    std::printf("HDMI hotplug: %u checks, %u failures\n",checks,failures);
    return failures ? 1 : 0;
}
