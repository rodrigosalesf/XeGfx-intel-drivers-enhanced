// SPDX-License-Identifier: BSD-2-Clause
// Independent numeric expectations for the two possible combo PLL owners.
// No hardware access. Resource checks and the clock exercise use the same
// first-light candidate as the framebuffer.
#include "xefb_hdmi_fhd.h"
#include "sinks.h"
#include "xefb_adlp_stage.h"
#include <map>

using namespace XeHDMI;
using namespace XeHDMI::Adlp;
struct Registers {
    std::map<uint32_t,uint32_t> v{
        {0x164280,0x01e07801}, {0x46010,0}, {0x46014,0xcc000000},
        {0x46140,0x10000000},{0x46144,0},{0x46148,0},{0x4614c,0},
        {0x4438c,0x1c000700},{0x45008,0xc040c000},{0x44fe8,0xc040c000},
        {0x44300,0xc040c000},{0x44304,0xc040c000},
        {0x7027c,0x07db0000},{0x7017c,0x07ff07dc},
    };
    uint32_t read(uint32_t r) const { return v.at(r); }
    void swapPanel() {
        v[0x164280]=0x01e07800; v[0x46010]=0xcc000054; v[0x46014]=0;
    }
};

struct Bench : Registers {
    Ticket live{1,9};
    bool cable=true, held=true, refusePower=false, refuseLock=false, refuseUnlock=false;
    bool stuckRestore=false;
    unsigned n=0, drop=0, fault=0, retire=0, waits=0;
    unsigned spare=0;
    uint32_t en=0,cfg=0;
    std::map<uint32_t,uint32_t> initial;
    explicit Bench(unsigned panel) {
        if (!panel) swapPanel();
        spare=1-panel;
        en=0x46010+4*spare;
        cfg=0x164284+8*spare;
        v[cfg]=0x012323; v[cfg+4]=0x451;
        v[0x71008]=0; v[0x64100]=0x80;
        for (unsigned i=0;i<=7;++i) v[0x61000+4*i]=0x150+i;
        initial=v;
    }
    bool owns(Ticket key) const {return held && live==key;}
    bool connected(Ticket key) const {return owns(key) && cable;}
    void delay() {++waits;}
    void write(uint32_t r,uint32_t x) {
        check(held && (r==en || r==cfg || r==cfg+4 ||
              (r>=0x61000 && r<=0x6101c && r!=0x61018)),"write limited to lease");
        if (r==en) {
            check(!(x&0x44000000u),"status bits not written back");
            if ((x&0x08000000) && !refusePower) x|=0x04000000;
            if ((x&0x80000000) && !refuseLock) x|=0x40000000;
            if (refuseUnlock && (v[en]&0x40000000)) x|=0x40000000;
        } else if (r==cfg || r==cfg+4) {
            check((v[en]&0xcc000000)==0x0c000000,"PLL configuration only while powered and unlocked");
        } else {
            check(v[en]==0xcc000000 && !v[0x71008],"timing only with isolated locked PLL and B disabled");
        }
        ++n;
        if (n==drop) cable=false;
        if (n==retire) held=false;
        if (n==fault) x^=1; // bad readback on a config or timing word
        if (stuckRestore && r==cfg && x==initial.at(cfg)) return;
        v.at(r)=x;
    }
};

static void transaction(const LinkPlan &link) {
    using namespace XeAdlpTest;
    for (unsigned panel=0;panel<2;++panel) {
        Bench good(panel);
        check(exercise(good,good.live,link)==Outcome::Complete && good.v==good.initial &&
              good.n==22,"148.5 MHz, seven timing words, full restoration");
        for(unsigned n=1;n<=22;++n) {
            Bench unplug(panel); unplug.drop=n;
            check(exercise(unplug,unplug.live,link)==Outcome::Aborted &&
                  unplug.v==unplug.initial,"loss during every prepare and restore write");
            Bench stale(panel); stale.retire=n;
            check(exercise(stale,stale.live,link)==Outcome::Unsafe && stale.n==n,
                  "no use of retired resource ownership, including for rollback");
            if (n==1 || n==4 || n==19 || n==22) continue;
            Bench corrupt(panel); corrupt.fault=n;
            if (n<=11)
                check(exercise(corrupt,corrupt.live,link)==Outcome::Aborted && corrupt.v==corrupt.initial,
                      "readback error, restore all touched words");
            else
                check(exercise(corrupt,corrupt.live,link)==Outcome::Unsafe && corrupt.v!=corrupt.initial,
                      "never report success after bad rollback readback");
        }
        for (unsigned which=0;which<2;++which) {
            Bench failed(panel);
            failed.refusePower=!which; failed.refuseLock=which;
            check(exercise(failed,failed.live,link)==Outcome::Aborted && failed.v==failed.initial &&
                  failed.waits==10,"bounded lock or power timeout");
        }
        Bench busy(panel); busy.v[0x71008]=0x80000000;
        check(exercise(busy,busy.live,link)==Outcome::Refused && !busy.n,"active B untouched");
        for (uint32_t buf : {0u,0x80000000u,0x80000080u,~0u}) {
            Bench port(panel); port.v[0x64100]=buf;
            check(exercise(port,port.live,link)==Outcome::Refused && !port.n,"B not disabled and idle");
        }
        Bench late(panel); auto t=late.live; ++late.live.generation;
        check(exercise(late,t,link)==Outcome::Refused && !late.n,"old lease untouched");
        Bench stuck(panel); stuck.refuseUnlock=true;
        check(exercise(stuck,stuck.live,link)==Outcome::Unsafe && (stuck.v[stuck.en]&0x40000000),
              "never rewrite locked PLL after timeout");
        Bench bad(panel); bad.stuckRestore=true;
        check(exercise(bad,bad.live,link)==Outcome::Unsafe,"report failed configuration restore");
    }
}

int main() {
    Sink sink;
    uhd(sink);
    const auto src=source();
    const auto best=plan(src,sink.b,256);
    const auto fhd=plan(src,sink.b,256,Selection::Fhd60);
    check(best.mode.vic==97 && fhd.mode.vic==16,"explicit FHD and distinct UHD policy");
    transaction(fhd);
    const auto signal=signalFor(16);
    check(fhd.mode.khz==signal.clockKHz && fhd.mode.ht==signal.ht && fhd.mode.vt==signal.vt,
          "1080p60 clock and totals");
    Registers io;
    FhdPlan b;
    const auto lat=XeAdlpTest::latencies;
    check(prepare(io,fhd,lat,b)==Resource::Ready && b.pll==0,"do not borrow PLL1 from panel");
    check(b.cfg0==0x001001d0 && b.cfg1==0xe84,"8910 MHz DCO, p2 k2 q3, ADL 38.4 MHz");
    check(b.htotal==0x0897077f && b.hsync==0x080307d7 &&
          b.vtotal==0x04640437 && b.vsync==0x0440043b &&
          b.source==0x077f0437,"VIC 16 inclusive counts");
    check(b.plane.relative()==0x07db0000 && b.cursor.relative()==0x07ff07dc &&
          b.wm[0].plane==0x80004010 && b.sagv.plane==0x8000c031,
          "B primary relative to MBUS1 with cursor space and WM0/SAGV");
    check(b.levels==6 && b.plane.first==2048 && b.plane.end==4060 &&
          b.cursor.first==4060 && b.cursor.end==4096,"absolute B bank, 36 cursor blocks");
    check(b.wm[0].cursor==0x80008006 && b.sagv.cursor==0x8000c00a &&
          b.wm[5].cursor==0x8002801f,"independent cursor watermarks");
    check(BRange{2088,4096}.relative()==0x07ff0028 && BRange{2048,2088}.relative()==0x00270000,
          "independent cursor-prefix layout");
    for (const auto &r:{BRange{0,2048},BRange{2047,2049},BRange{2048,2049},BRange{2048,4097},
                        BRange{2100,2100},BRange{2150,2100},BRange{~0u,0}})
        check(r.relative()==~0u,"invalid or disabled B range");
    check(b.pitch==7680 && b.bytes==8294400 && b.pages==2025,"independent linear surface size");
    check(prepare(io,best,lat,b)==Resource::Mode && !b.ready(),"cannot reuse a fast plan");
    for (auto invalid : {0u,65536u,~0u}) {
        auto wrong=lat; wrong.us[0]=invalid;
        check(prepare(io,fhd,wrong,b)==Resource::Buffer && !b.ready(),"invalid WM0");
        wrong=lat; wrong.sagvUs=invalid;
        check(prepare(io,fhd,wrong,b)==Resource::Buffer && !b.ready(),"invalid SAGV");
    }
    auto partial=lat;
    partial.us[3]=0;
    check(prepare(io,fhd,partial,b)==Resource::Buffer && !b.ready(),"invalid latency gap");
    partial.us[4]=partial.us[5]=0;
    check(prepare(io,fhd,partial,b)==Resource::Ready && b.levels==3 && !b.wm[3].plane &&
          b.cursor.first==4074 && b.cursor.relative()==0x07ff07ea,"shorter normalized latency table");
    partial.sagvUs=1800;
    check(prepare(io,fhd,partial,b)==Resource::Buffer && !b.ready(),"SAGV plus cursor exceeds bank");
    for (unsigned a=0;a<2;++a) {
        if (a) io.swapPanel();
        const unsigned spare=a, used=1-a;
        check(prepare(io,fhd,lat,b)==Resource::Ready && b.pll==spare,"either idle combo PLL");
        for (unsigned flag : {0x80000000u,0x40000000u,0x08000000u,0x04000000u}) {
            auto other=io; other.v[0x46010+4*spare]|=flag;
            check(prepare(other,fhd,lat,b)==Resource::Clock && !b.ready(),"spare not off");
            other=io; other.v[0x46010+4*used]&=~flag;
            check(prepare(other,fhd,lat,b)==Resource::Clock && !b.ready(),"panel not locked");
        }
        for (unsigned reg : {0x46140,0x46144,0x46148,0x4614c,0x46010,0x46014,0x164280}) {
            auto other=io; other.v[reg]=~0u;
            check(prepare(other,fhd,lat,b)==Resource::Clock && !b.ready(),"unreadable PLL state");
        }
        for (unsigned bit : {2u,0x400u,0x800u}) {
            auto other=io; other.v[0x164280]^=bit;
            check(prepare(other,fhd,lat,b)==Resource::Clock && !b.ready(),"unknown or active clock route");
        }
    }
    for (unsigned reg : {0x4438c,0x45008,0x44fe8,0x44300,0x44304,0x7027c,0x7017c}) {
        auto other=io; other.v[reg]=~0u;
        check(prepare(other,fhd,lat,b)==Resource::Buffer && !b.ready(),"invalid DBUF register");
    }
    for (unsigned reg : {0x45008,0x44fe8,0x44300,0x44304}) {
        auto other=io; other.v[reg]&=~0x40000000u;
        check(prepare(other,fhd,lat,b)==Resource::Buffer && !b.ready(),"disabled DBUF slice");
    }
    for (unsigned value : {0x08000000u,0x07dc0000u,0x07df07f0u,0x87db0000u,0x07db1000u}) {
        auto other=io; other.v[0x7027c]=value;
        check(prepare(other,fhd,lat,b)==Resource::Buffer && !b.ready(),"plane overlaps cursor or B");
    }
    check(prepare(io,fhd,lat,b)==Resource::Ready,"recover after refusal");
    check(b.range(0x20000000,1ull<<32,0x10000000,8294400),"aligned disjoint frame");
    check(b.range(0xfe600000,1ull<<32,0,8294400),"last aligned 1080p slot");
    for (uint64_t off : {0ull,1ull,0xfe640000ull,0xfef00000ull,0xff000000ull,
                         0x10000000ull,0x0ffc0000ull,0x107c0000ull,~0ull}) {
        check(!b.range(off,1ull<<32,0x10000000,8294400),"refuse wrap, HuC and primary overlap");
    }
    check(!b.range(0x7e640000,1ull<<31,0,8294400),"also reserve firmware region on a smaller GGTT");
    check(!b.range(0x10000000,0,0,8294400) && !b.range(0x10000000,1ull<<32,~0ull,8294400),
          "missing aperture or overflowing primary");
    std::printf("HDMI ADL-P: %u checks, %u failures\n",checks,failures);
    return failures!=0;
}
