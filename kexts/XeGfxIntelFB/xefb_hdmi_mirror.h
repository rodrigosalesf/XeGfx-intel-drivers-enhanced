// SPDX-License-Identifier: BSD-2-Clause AND MIT
// ADL-P/H single-owner, manual TMDS on pipe B. Intel combo PHY programming,
// CSC and register definitions per i915. See licenses/XeGfx-HDMI-references.txt.
// The caller owns the power lock and two reserved linear scanout slots.
#pragma once
#include "xefb_hdmi_adlp.h"

namespace XeHDMI { namespace Adlp {
struct Mirror {
    static constexpr uint32_t Slot=8u<<20, Bytes=2*Slot, Pitch=1920*4, Height=1080;
    static constexpr uint32_t Enable=1u<<31, State=1u<<30, Power=1u<<27, Powered=1u<<26;
    static constexpr uint32_t Mux=0x164280, Gate=1u<<11, Select=3u<<2;
    static constexpr uint32_t Well=0x45454, Clock=0x46144, Buf=0x64100, Idle=0x80;
    static constexpr uint32_t Func=0x61400, Pipe=0x71008, Count=0x71040;
    static constexpr uint32_t Plane=0x71180, Surface=0x7119c, Live=0x711ac;
    static constexpr uint32_t Tx5Group=0x6c694, Xrgb=0x94000008;
    static constexpr uint32_t tx(unsigned lane,unsigned dw) { return 0x6c880+256*lane+4*dw; }
    static constexpr uint32_t pcs(unsigned lane) { return 0x6c804+256*lane; }

    // Restore shadow registers in reverse programming order. Ports with
    // state bits, the DPLL and the shared clock mux require explicit teardown.
    struct Change { uint32_t reg, prior; };
    Change changes[96]{};
    unsigned used=0;
    uint32_t base=0, armed=0, edge=0, pll=0, cfg=0, mux=0, savedPll=0, savedCfg[2]{};
    uint32_t savedPipe=0, savedFunc=0, savedBuf=0, savedCtl=0, savedSurf=0;
    uint32_t training=0, lastCount=0, ddb=0, cur=0, panelDdb=0, panelCur=0;
    bool power=false, configured=false, enabled=false, routed=false, ddi=false, clock=false;
    bool phy=false, function=false, pipe=false, buffer=false, plane=false, active=false;
    const char *reason="idle";

    bool ownsResources() const { return power; }
    template<class IO> static bool matches(IO &io,uint32_t reg,uint32_t mask,uint32_t want) {
        const uint32_t now=io.read(reg);
        return now!=~0u && (now&mask)==want;
    }
    template<class IO> static bool poll(IO &io,uint32_t reg,uint32_t mask,uint32_t want,unsigned ms=25) {
        for (unsigned i=0;;++i) {
            const uint32_t now=io.read(reg);
            if (now==~0u) return false;
            if ((now&mask)==want) return true;
            if (i==ms) return false;
            io.delay();
        }
    }
    template<class IO> static bool frame(IO &io) {
        const uint32_t prev=io.read(Count);
        for (unsigned i=0;i<40 && prev!=~0u;++i) {
            io.delay();
            const uint32_t now=io.read(Count);
            if (now==~0u) return false;
            if (now!=prev) return true;
        }
        return false;
    }
    template<class IO> bool set(IO &io,uint32_t reg,uint32_t value,uint32_t mask=~0u) {
        if (used>=sizeof changes/sizeof changes[0]) return false;
        const uint32_t old=io.read(reg);
        if (old==~0u) return false;
        changes[used++]={reg,old};
        io.write(reg,(old&~mask)|(value&mask));
        return matches(io,reg,mask,value&mask);
    }
    template<class IO> bool present(IO &io) const {
        uint32_t now=0;
        return io.available() && presence(io,now)==Presence::Present && now==edge;
    }
    template<class IO> bool panel(IO &io) const {
        return (io.read(Mux)&~(Gate|Select))==(mux&~(Gate|Select)) &&
               matches(io,0x46010+4*(mux&3),0xcc000000,0xcc000000) &&
               matches(io,0x45404,0x1401,0x1401) && io.read(0x46140)==0x10000000 &&
               matches(io,0x70008,Enable|State,Enable|State) &&
               io.read(0x6001c)==0x077f0437 && io.read(0x70180)==Xrgb &&
               io.read(0x70188)==120 && io.read(0x70190)==0x0437077f &&
               !io.read(0x7018c) && !io.read(0x701a4) &&
               io.read(0x7027c)==panelDdb && io.read(0x7017c)==panelCur &&
               matches(io,0x4438c,0xdc000000,0x1c000000);
    }
    template<class IO> bool admit(IO &io,const Prepared &p,uint64_t offset) {
        const auto &b=p.b;
        reason="route";
        edge=p.hotplug;
        if (!b.ready() || p.level>=7 || p.link.mode.vic!=16 || p.link.mode.khz!=148500 ||
            p.link.useScdc || p.link.scdc || b.pitch!=Pitch || b.bytes!=Pitch*Height ||
            !present(io)) return false;
        reason="memory";
        if (offset>0xfee00000ull-Bytes) return false;
        constexpr uint32_t addresses[]={0x7019c,0x701ac};
        for (const uint32_t r:addresses) {
            const uint32_t a=io.read(r);
            if ((a&4095) || !b.range(offset,1ull<<32,a,b.bytes) ||
                !b.range(offset+Slot,1ull<<32,a,b.bytes)) return false;
        }
        base=uint32_t(offset);
        armed=base;
        reason="busy";
        mux=io.read(Mux);
        pll=0x46010+4*b.pll;
        cfg=0x164284+8*b.pll;
        savedPll=io.read(pll);
        panelDdb=io.read(0x7027c);
        panelCur=io.read(0x7017c);
        ddb=b.plane.relative();
        cur=b.cursor.relative();
        if ((mux&3)!=1-b.pll || (mux&0xc00)!=Gate || (savedPll&0xcc000000) ||
            !panel(io) || io.read(Clock) || io.read(0x46148) || io.read(0x4614c) ||
            (io.read(Well)&12) || (io.read(0x64c04)&(1u<<23)) ||
            !matches(io,0x6c100,Enable,Enable)) return false;
        savedPipe=io.read(Pipe);
        savedFunc=io.read(Func);
        savedBuf=io.read(Buf);
        savedCtl=io.read(Plane);
        savedSurf=io.read(Surface);
        if ((savedPipe&(Enable|State)) || (savedFunc&Enable) || savedBuf!=Idle ||
            savedSurf==~0u || (io.read(0x71080)&0x3f) || io.read(0x7127c) || io.read(0x7117c) ||
            (io.read(0x61404)&8) || (io.read(0x61420)&Enable) ||
            ((io.read(0x68980)|io.read(0x68a80))&Enable) ||
            (io.read(XePacket::CTL)&XePacket::OTHER)) return false;
        for (unsigned i=0;i<7;++i) if (io.read(Plane+256*i)&Enable) return false;
        return true;
    }

    template<class IO> bool startClock(IO &io,const FhdPlan &b) {
        reason="power";
        power=true;
        io.write(pll,savedPll|Power);
        if (!poll(io,pll,Power|Powered,Power|Powered)) return false;
        reason="pll";
        savedCfg[0]=io.read(cfg);
        savedCfg[1]=io.read(cfg+4);
        if (savedCfg[0]==~0u || savedCfg[1]==~0u) return false;
        configured=true;
        io.write(cfg,b.cfg0);
        io.write(cfg+4,b.cfg1);
        if (io.read(cfg)!=b.cfg0 || io.read(cfg+4)!=b.cfg1) return false;
        enabled=true;
        io.write(pll,savedPll|Power|Enable);
        if (!poll(io,pll,0xcc000000,0xcc000000) || !present(io) || io.read(Mux)!=mux) return false;
        reason="mux";
        const uint32_t next=(mux&~Select)|(b.pll<<2);
        routed=true;
        io.write(Mux,next);
        if (io.read(Mux)!=next) return false;
        io.write(Mux,next&~Gate);
        if (io.read(Mux)!=(next&~Gate)) return false;
        reason="ddi";
        const uint32_t w=io.read(Well);
        if (w&12) return false;
        ddi=true;
        io.write(Well,w|8);
        if (!poll(io,Well,12,12)) return false;
        clock=true;
        io.write(Clock,0x20000000);
        return io.read(Clock)==0x20000000 && present(io) && panel(io);
    }

    template<class IO> bool signal(IO &io,unsigned level) {
        // icl_combo_phy_trans_hdmi. Post-cursor 2 is zero at all levels.
        struct Entry { uint32_t swing, scalar, cursor, post1; };
        constexpr Entry levels[]={{10,96,63,0},{11,115,54,9},{6,127,49,14},
                                  {11,115,63,0},{6,127,55,8},{6,127,63,0},{6,127,53,10}};
        reason="phy";
        const auto &e=levels[level];
        training=io.read(tx(0,5));
        if (training==~0u) return false;
        for (unsigned i=1;i<4;++i) if (training!=io.read(tx(i,5))) return false;
        for (unsigned i=0;i<4;++i) if (!set(io,pcs(i),0,1u<<26)) return false;
        for (unsigned i=0;i<4;++i) if (!set(io,tx(i,4),i?Enable:0,Enable)) return false;
        if (!set(io,0x6c014,3,3)) return false;
        phy=true;
        io.write(Tx5Group,training&~Enable);
        const uint32_t value=(training&~(0xe6000000u|(7u<<18)|(7u<<3)))|(1u<<29)|(2u<<18)|(6u<<3);
        io.write(Tx5Group,value);
        const uint32_t swing=((e.swing&8)<<12)|((e.swing&7)<<11)|0x98;
        for (unsigned i=0;i<4;++i)
            if (!set(io,tx(i,2),swing,0xb8ff) ||
                !set(io,tx(i,4),(e.post1<<12)|e.cursor,0x3ffff) ||
                !set(io,tx(i,7),e.scalar<<24,0x7f000000)) return false;
        io.write(Tx5Group,value|Enable);
        for (unsigned i=0;i<4;++i) if (io.read(tx(i,5))!=(value|Enable)) return false;
        return set(io,0x6c028,0,0xf0) && present(io);
    }

    template<class IO> bool video(IO &io,const Prepared &p) {
        const auto &b=p.b;
        const auto &m=p.link.mode;
        reason="timing";
        const uint32_t timing[]={b.htotal,b.htotal,b.hsync,b.vtotal,b.vtotal,b.vsync};
        for (unsigned i=0;i<6;++i) if (!set(io,0x61000+4*i,timing[i])) return false;
        if (!set(io,0x6101c,b.source) || !set(io,0x45274,XeTiming::line(m)) ||
            !set(io,0x71030,0x100) || !set(io,0x71034,0) || !set(io,0x71188,b.pitch/64) ||
            !set(io,0x7118c,0) || !set(io,0x71190,XeTiming::plane(m)) ||
            !set(io,0x711a4,0) || !set(io,0x711cc,0x2000)) return false;
        reason="dbuf";
        if (!set(io,0x7127c,ddb) || !set(io,0x7117c,cur)) return false;
        for (unsigned i=0;i<6;++i) {
            const uint32_t mask=i?~Enable:~0u; // DC states off. Enable WM0 alone.
            if (!set(io,0x71240+4*i,b.wm[i].plane&mask) ||
                !set(io,0x71140+4*i,b.wm[i].cursor&mask)) return false;
        }
        if (!set(io,0x71258,b.sagv.plane) || !set(io,0x71158,b.sagv.cursor) ||
            !set(io,0x7125c,0) || !set(io,0x7115c,0) ||
            !set(io,0x71268,0) || !set(io,0x71168,0)) return false;
        reason="colour";
        const bool limited=p.link.rgb==XePacket::RgbRange::Limited;
        if (!set(io,0x4ac80,0,0xc0000003u)) return false;
        if (limited) {
            constexpr uint32_t scale=219u<<4, black=16u<<4;
            const uint32_t matrix[]={scale<<16,0,scale,0,0,scale<<16,0,0,0,black,black,black};
            for (unsigned i=0;i<12;++i) if (!set(io,0x49150+4*i,matrix[i])) return false;
        }
        if (!set(io,0x49128,limited?State:0,Enable|State)) return false;
        reason="packets";
        if (!set(io,XePacket::GCP,0)) return false;
        for (unsigned i=0;i<8;++i) if (!set(io,XePacket::AVI+4*i,p.link.avi[i])) return false;
        return set(io,XePacket::CTL,XePacket::OWN,XePacket::OWN) && present(io) && panel(io);
    }

    // A partially completed start is always followed by stop(). Do not
    // discard the journal or unmap either surface until stop() succeeds.
    template<class IO> bool start(IO &io,const Prepared &p,uint64_t offset) {
        if (ownsResources() || !admit(io,p,offset) || !startClock(io,p.b) ||
            !signal(io,p.level) || !video(io,p)) return false;
        reason="link";
        function=true;
        io.write(Func,XeTiming::link(p.link.mode,true));
        if (io.read(Func)!=XeTiming::link(p.link.mode,true)) return false;
        reason="pipe";
        pipe=true;
        io.write(Pipe,Enable);
        if (!poll(io,Pipe,Enable|State,Enable|State,50) || !present(io)) return false;
        reason="buffer";
        buffer=true;
        io.write(Buf,Enable);
        if (!poll(io,Buf,Enable|Idle,Enable) || !frame(io) || !present(io)) return false;
        reason="plane";
        plane=true;
        io.write(Plane,Xrgb);
        io.write(Surface,base);
        if (io.read(Plane)!=Xrgb || !poll(io,Live,0xfffff000,base,50) || !frame(io) ||
            !matches(io,0x49128,Enable|State,p.link.rgb==XePacket::RgbRange::Limited?State:0) ||
            !present(io) || !panel(io)) return false;
        lastCount=io.read(Count);
        reason="running";
        active=true;
        return true;
    }

    template<class IO> bool live(IO &io) const {
        if (!active || !present(io) || !panel(io) ||
            !matches(io,Mux,Gate|Select,((pll-0x46010)/4)<<2) ||
            !matches(io,pll,0xcc000000,0xcc000000) || !matches(io,Well,12,12) ||
            io.read(Clock)!=0x20000000 || io.read(Plane)!=Xrgb ||
            !matches(io,Pipe,Enable|State,Enable|State) || !matches(io,Buf,Enable|Idle,Enable) ||
            io.read(Func)!=0x90030000 || io.read(0x7127c)!=ddb || io.read(0x7117c)!=cur ||
            io.read(Surface)!=armed) return false;
        const uint32_t front=io.read(Live)&0xfffff000;
        return front==base || front==base+Slot;
    }

    // A pending flip consumes both slots. Drop the new frame instead of
    // overwriting pixels currently scanned or queued for the next vblank.
    template<class IO> uint32_t back(IO &io) const {
        if (!active || (io.read(Live)&0xfffff000)!=armed || io.read(Surface)!=armed) return 0;
        return armed==base ? base+Slot : base;
    }
    template<class IO> bool flip(IO &io,uint32_t target) {
        if (!target || !present(io) || target!=back(io)) return false;
        io.write(Surface,target);
        armed=target;
        return io.read(Surface)==target;
    }

    template<class IO> bool stop(IO &io) {
        active=false;
        if (!power) return true;
        // Do not turn off the panel clock if ownership changed. A failure
        // remains retryable and forces the allocation to stay pinned.
        const uint32_t current=io.read(Mux);
        if (current==~0u || (current&3)!=(mux&3) ||
            !matches(io,0x45404,0x1401,0x1401)) return false;
        if (plane) {
            io.write(Plane,savedCtl);
            io.write(Surface,armed);
            if (!poll(io,Plane,Enable,0)) return false;
            (void)frame(io); // a wedged counter must not prevent a pipe stop
        }
        if (pipe) {
            io.write(Pipe,savedPipe);
            if (!poll(io,Pipe,Enable|State,0,60)) return false;
            pipe=false;
        }
        if (plane) {
            io.write(Surface,savedSurf);
            if (io.read(Surface)!=savedSurf || io.read(Plane)!=savedCtl) return false;
            plane=false;
        }
        if (function) {
            io.write(Func,savedFunc);
            if (io.read(Func)!=savedFunc) return false;
            function=false;
        }
        if (buffer) {
            io.write(Buf,savedBuf&~Idle);
            if (!poll(io,Buf,Enable|Idle,Idle)) return false;
            buffer=false;
        }
        if (phy) io.write(Tx5Group,training&~Enable);
        while (used) {
            const Change &v=changes[used-1];
            io.write(v.reg,v.prior);
            if (io.read(v.reg)!=v.prior) return false;
            --used;
        }
        if (phy) {
            io.write(Tx5Group,training);
            for (unsigned i=0;i<4;++i) if (io.read(tx(i,5))!=training) return false;
            phy=false;
        }
        if (clock) {
            io.write(Clock,0);
            if (io.read(Clock)) return false;
            clock=false;
        }
        if (ddi) {
            const uint32_t w=io.read(Well);
            if (w==~0u) return false;
            io.write(Well,w&~8u);
            if (!poll(io,Well,12,0)) return false;
            ddi=false;
        }
        if (routed) {
            const uint32_t v=io.read(Mux);
            if (v==~0u || (v&3)!=(mux&3)) return false;
            io.write(Mux,v|Gate);
            if (io.read(Mux)!=(v|Gate)) return false;
            const uint32_t original=(v&~(Gate|Select))|(mux&(Gate|Select));
            io.write(Mux,original);
            if (io.read(Mux)!=original) return false;
            routed=false;
        }
        if (enabled) {
            io.write(pll,savedPll|Power);
            if (!poll(io,pll,Enable|State,0)) return false;
            enabled=false;
        }
        if (configured) {
            io.write(cfg,savedCfg[0]);
            io.write(cfg+4,savedCfg[1]);
            if (io.read(cfg)!=savedCfg[0] || io.read(cfg+4)!=savedCfg[1]) return false;
            configured=false;
        }
        io.write(pll,savedPll);
        if (!poll(io,pll,0xcc000000,0)) return false;
        power=false;
        return true;
    }
};
} } // namespace XeHDMI::Adlp
