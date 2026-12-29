// SPDX-License-Identifier: BSD-2-Clause
// Exercise the firmware parser before it feeds the actual panel policy.
#include <cassert>
#include <initializer_list>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include "../../../kexts/XeGfxIntelFB/xifb_visual.h"
#include "../../../kexts/XeGfxIntelFB/xifb_vbt.h"

static void checksum(uint8_t *b, size_t n, size_t at) {
    b[at]=0; unsigned sum=0;
    for (size_t i=0; i<n; ++i) sum+=b[i];
    b[at]=(uint8_t)-sum;
}
int main() {
    using namespace xifb_visual;
    uint8_t e[256]={};
    memset(e+1,255,6); e[8]=0x0d; e[9]=0xae; e[10]=0xf5; e[11]=0x15;
    e[18]=1; e[19]=4; e[20]=0x95; e[75]=0xfe; memcpy(e+77,"N156HGA-EA3\n ",13);
    checksum(e,128,127);
    assert(parseEdid(e,128).reference);
    assert(!parseEdid(e,256).reference);
    e[76]=1; checksum(e,128,127); assert(!parseEdid(e,128).reference);
    e[76]=0; e[126]=1; checksum(e,128,127); assert(!parseEdid(e,128).reference);
    e[126]=0;
    uint8_t v[48+22+4+3+164]={};
    memcpy(v,"$VBT",4); v[22]=48; v[24]=sizeof v; v[28]=48;
    memcpy(v+48,"BIOS_DATA_BLOCK ",16);
    v[64]=230; v[66]=22; v[68]=sizeof(v)-48;
    v[70]=40; v[71]=1; v[74]=27; v[75]=164;
    assert(!xifbVbtBpc(nullptr,0));
    for(unsigned panel=0;panel<16;panel++) for(unsigned code=0;code<4;code++) {
        v[73]=panel;
        memset(v+237,0,4);
        v[237+panel/4]=(uint8_t)(code<<(2*(panel%4)));
        checksum(v,sizeof v,26);
        const unsigned expected=code==3?0:6+code*2;
        assert(xifbVbtBpc(v,sizeof v)==expected);
        for(size_t n=0;n<sizeof v;++n) assert(!xifbVbtBpc(v,n));
        v[26]^=1; assert(!xifbVbtBpc(v,sizeof v));
    }
    for (unsigned i : {22u,28u,48u,66u,68u,70u,73u,74u,75u}) {
        const uint8_t save=v[i]; v[i]=255; v[240]=0; checksum(v,sizeof v,26);
        assert(!xifbVbtBpc(v,sizeof v)); v[i]=save;
    }
    for(unsigned code=0;code<8;code++) {
        e[20]=(uint8_t)(0x85+16*code); checksum(e,128,127);
        auto p=parseEdid(e,128);
        const unsigned bpc=code>0 && code<7 ? 4+2*code : 0;
        assert(p.bpc==bpc);
        assert(panelDepth(p,0).bpc==bpc);
        for (unsigned fallback : {6u,8u,10u}) {
            auto d=panelDepth(p,fallback);
            assert(d.conflict==(bpc && bpc!=fallback));
            assert(d.bpc==(d.conflict?0:bpc?bpc:fallback));
        }
        e[127]^=1;
        auto invalid=parseEdid(e,128);
        assert(!invalid.reference && !invalid.bpc);
    }
    e[20]=0x95; e[19]=3; checksum(e,128,127);
    assert(!parseEdid(e,128).bpc && panelDepth(parseEdid(e,128),8).bpc==8);
    e[19]=4; e[20]=0x15; checksum(e,128,127); assert(!parseEdid(e,128).bpc);
    puts("ok: 16 VBT panel slots, 6/8/10 bpc, malformed lengths, EDID precision and disagreement");
}
