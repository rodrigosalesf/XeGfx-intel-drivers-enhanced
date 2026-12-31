// ACI-R1. Deterministic read/write log for the same policy used under flipLock.
#include <cassert>
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <initializer_list>
#include "../aci_target.h"
#include "../../kexts/XeGfxIntelFB/aci_visual.h"
using namespace xifb_visual;
struct Pipe {
    uint32_t conf=0xc0000000, func=0x8a200102, msa=1, live=0x01000050, surf=0x21000;
    unsigned reads=0,writes=0,arms=0;
    bool ignore=false, racing=false;
    uint32_t rd(uint32_t a) {
        ++reads;
        switch (a) {
        case 0x70008: return conf;
        case 0x60400: return func;
        case 0x60410: return msa;
        case 0x70030: return live;
        case 0x7019c: return surf;
        default: assert(false); return 0;
        }
    }
    void wr(uint32_t a,uint32_t v) {
        if (a==0x7019c) { assert(v==surf); ++arms; return; }
        assert(a==kPipeMisc);
        assert(((v^live)&~0x80011cu)==0);
        ++writes;
        if (!ignore) live=v;
        if (racing) live^=0x10;
    }
};
int main(){
    assert(aci_target(0x8086,0x46a3)); assert(!aci_target(0x1002,0x46a3));
    assert(!aci_target(0x8086,0xffff)); assert(!aci_target(0x8086,0x46a6));
    const auto p=Profile::Reference;
    // Negative control toggles bit 4 alone relative to Reference. Link
    // negotiation, the BPC field and the original restore mask are identical.
    Flags flags;
    flags.noDither=true;
    assert(resolveProfile(flags)==Profile::Off);
    flags.master=true;
    assert(resolveProfile(flags)==Profile::NoDither);
    flags.linux=true;
    bool conflict=false;
    assert(resolveProfile(flags,&conflict)==Profile::Off && conflict);
    for (uint32_t word : {0x01000050u,0x41000040u,0x01800154u,0x0180015cu}) {
        Pipe io; VisualPolicy s; io.live=word;
        const auto ref=planPipeMisc(word,p);
        s.step(io,Profile::NoDither,true,true,true,false);
        assert(ref.applicable && s.state==Applied && (io.live^ref.target)==0x10u);
        s.step(io,Profile::NoDither,true,true,false,false);
        assert(io.live==word && !s.owns);
    }
    for(int i=0;i<16;i++) {
        Pipe io; VisualPolicy s;
        bool ready=true, target=true;
        switch(i) {
        case 0:io.conf=0;break; case 1:io.conf=~0u;break;
        case 2:io.func=0x8b200102;break; case 3:io.func=0x8a000102;break;
        case 4:io.func=0x92200102;break; case 5:io.msa=33;break;
        case 6:io.live=0xffffffff;break; case 7:io.live=0x08000050;break;
        case 8:io.live=0x01000850;break; case 9:io.live=0x01000010;break;
        case 10:ready=false;break; case 11:target=false;break;
        case 12:io.conf=0x80000000;break; case 13:io.msa=3;break;
        case 14:io.surf=0xffffffff;break;case 15:io.func=0x88200102;break;
        }
        s.step(io,p,target,ready,true,false);
        assert(!io.writes && !io.arms && s.state!=Applied && !s.owns);
        if (!ready || !target) assert(!io.reads);
    }
    Pipe io; VisualPolicy s;
    s.step(io,p,true,true,true,false); assert(s.state==Applied && s.applied==0x01800150 && io.live==s.applied);
    assert(s.before==0x01000050 && io.writes==1 && io.arms==1 && s.writes==1);
    s.step(io,p,true,true,true,false); assert(io.writes==1 && io.arms==1 && s.state==Applied);
    // Refuse writes while held or asleep, and on an unqualified route after modeset.
    unsigned reads=io.reads;
    s.step(io,p,true,false,true,false); assert(s.state==Pending && io.reads==reads);
    io.live=0x41000040; io.func=0x8b200102;
    s.step(io,p,true,true,true,false); assert(io.writes==1 && s.state!=Applied);
    io.func=0x8a200102;
    s.step(io,p,true,true,true,true); assert(io.writes==2 && io.arms==1 && io.live==0x41800150);
    s.step(io,p,true,false,false,false); assert(io.writes==2 && s.owns);
    s.step(io,p,true,true,false,false); assert(io.live==0x41000050 && !s.owns && s.state==Disabled);
    s.step(io,p,true,true,false,false); assert(io.writes==3);
    io.live=0x01000040; s.step(io,p,true,true,true,false); assert(io.live==0x01800150);
    s.step(io,p,true,true,false,false); assert(io.live==0x01000040);
    // A failed readback is sticky and never starts a write loop.
    io.ignore=true; s.step(io,p,true,true,true,false); assert(s.faults==1 && s.state==Mismatch);
    auto attempts=io.writes;
    for (int n=0;n<50;n++) s.step(io,p,true,true,true,false);
    assert(io.writes==attempts && s.state==Mismatch);
    s.step(io,p,true,true,false,false); io.ignore=false;
    s.step(io,p,true,true,true,false); assert(s.state==Applied && s.writes>0);
    // Check mask preservation across the low register fields and all supported profiles.
    size_t count=0;
    for(auto q:{Profile::Spatial,Profile::Linux,Profile::Reference,Profile::St1,Profile::Round}){
        for(unsigned n=0;n<65536;n++){
            Pipe a; a.live=n|0x01000000u; const auto old=a.live; VisualPolicy v;
            v.step(a,q,true,true,true,false);
            if ((n & 0xe0u)!=0x40u || (n&0x800u)) {assert(!a.writes && v.state!=Applied); continue;}
            assert(v.state==Applied && !((old^a.live)&~profileOverride(q).mask));
            v.step(a,q,true,true,false,false); assert(a.live==old); count++;
        }
    }
    printf("ACI visual: %zu accepted mask round trips, 327680 candidates, 16 gate refusals, wake/off/readback OK\n",count);
}
