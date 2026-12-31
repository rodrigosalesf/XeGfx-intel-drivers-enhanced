// SPDX-License-Identifier: BSD-2-Clause
// End-to-end test of the production control path. Only a privileged command
// on the qualified machine may start the external transmitter.
static void mirror() {
    step("HDMI B mirror");
    auto &wire = hw().hdmi;
    const char *name = "xefb_hdmi_mirror", *status = "xefb_hdmi_status";
    if (opt["absent"]) {
        if (sysctlSet(name,1)!=ENOENT || !sysctlText(status).empty())
            fault("mirror enabled on the wrong profile");
        return;
    }
    hw().mirror=true;
    hw().r(0x6c100)=0x80005f25;
    hw().r(0x64c04)=0x23000000;
    hw().r(0x61400)=0x30000;
    hw().r(0x71180)=8;
    wire.reset(0);
    if (sysctlSet(name,3)!=EINVAL || sysctlSet(name,0)!=0 || wire.accesses ||
        wire.irqReads || wire.writes || sysctlText(status).find("v1 off ")!=0) {
        fault("missing opt-in mirror, invalid command or bus access before start");
        return;
    }
    auto &k=hw();
    auto &xe=*static_cast<FakeXe *>(services()["XeGfxResident"]);
    const bool second=opt["panelpll1"];
    const unsigned en=second?0x46010:0x46014, cfg=second?0x164284:0x16428c;
    const auto before=settings();
    const auto nphys=physMap().size();
    auto state=[&](const std::string &expected){
        const auto observed=sysctlText(status);
        if (observed.find("v1 "+expected+" ")!=0)
            fault("expected "+expected+", got "+observed);
    };
    auto safe=[&](){
        state("off");
        if (xe.reserved || xe.maps!=xe.unmaps || *pte(0x02000000u) || physMap().size()!=nphys)
            fault("unbalanced GGTT reservation or scanout lifetime");
        auto check=[&](uint32_t o) {
            const auto previous=before.find(o);
            if (k.r(o)!=(previous==before.end()?0u:previous->second))
                fault(str("register %x not restored",o));
        };
        check(0x45450);
        for (unsigned i=0;i<4;++i) check(0x6c894+256*i);
        for (const auto o:k.touched) {
            check(o);
            if (o==en || o==cfg || o==cfg+4 || o==0x164280 || o==0x45454 || o==0x46144 ||
                o==0x64100 || o==0x45274 || o==0x4ac80 || o==0x49128 ||
                (o>=0x49150 && o<0x49180) || (o>=0x61000 && o<=0x6101c) ||
                (o>=0x61200 && o<=0x6123c) || o==0x61400 || (o>=0x6c000 && o<0x6cc00) ||
                (o>=0x71000 && o<=0x7127c)) continue;
            fault(str("unexpected MMIO write %x",o));
        }
        k.touched.clear();
        picture();
    };
    auto start=[&](int cmd){
        wire.reset(0);
        const int e=sysctlSet(name,cmd);
        if (e || !xe.reserved || G(0x71008)>>30!=3 || G(0x64100)!=0x80000000 ||
            G(0x71180)!=0x94000008 || G(0x711ac)!=xe.address || !G(0x71040)) {
            fault(str("no live second link, err=%d %s %s",e,sysctlText(status).c_str(),
                      sysctlText("xefb_hdmi_last").c_str()));
            return false;
        }
        state(cmd==2?"bars running":"mirror running");
        if (sysctlSet(name,1)!=EBUSY || sysctlSet("xefb_hdmi_probe",1)!=EBUSY ||
            wire.starts!=8) fault("overlapping command or missing EDID revalidation");
        return true;
    };
    if (opt["badlevel"] || opt["rejected"]) {
        if (!sysctlSet(name,1) || xe.maps || wire.accesses || !k.touched.empty())
            fault("invalid route, owner or PHY level admitted");
        safe();
        return;
    }
    if (!start(1)) return;
    if (G(cfg)!=0x001001d0 || G(cfg+4)!=0xe84 || G(en)>>30!=3 ||
        (G(0x164280)&0xc0f)!=(second?1u:4u) || G(0x46144)!=0x20000000 ||
        G(0x61000)!=0x0897077f || G(0x61008)!=0x080307d7 || G(0x6100c)!=0x04640437 ||
        G(0x61014)!=0x0440043b || G(0x6101c)!=0x077f0437 || G(0x45274)!=119 ||
        G(0x71190)!=0x0437077f || G(0x71188)!=120 || G(0x7127c)!=0x07db0000 ||
        G(0x7117c)!=0x07ff07dc || G(0x71240)!=0x80004010 || G(0x71258)!=0x8000c031)
        fault(str("wrong FHD, clock or DBUF: %x %x %x %x",G(0x7127c),G(0x7117c),G(0x71240),G(0x71258)));
    if (G(0x61200)!=0x11000 || G(0x61220)!=0xd0282 || (G(0x61228)&255)!=16 ||
        (G(0x61224)&0x0c000000)!=0x04000000 || G(0x49128)!=0x40000000 ||
        G(0x49150)!=0x0db00000 || G(0x49158)!=0xdb0 || G(0x49164)!=0x0db00000 ||
        G(0x49174)!=0x100 || G(0x4917c)!=0x100) fault("limited RGB did not reach both CSC and AVI");
    unsigned sum=0;
    for (unsigned i=0;i<18;++i) sum+=G(0x61220+(i&~3u))>>(8*(i&3))&255;
    if (sum&255) fault("invalid AVI checksum");
    for (unsigned i=0;i<4;++i) {
        const unsigned lane=0x6c800+0x100*i;
        if (!(G(lane+0x94)>>31) || G(lane+0x88)!=0x3098 || G(lane+0x9c)!=0x7f000000 ||
            G(lane+0x90)!=((i?0x80000000u:0)|(opt["level"]==4?0x8037u:0xa035u)))
            fault(str("wrong TMDS level on lane %u",i));
    }

    // A padded source must not leak a single byte of padding into B.
    std::vector<uint32_t> src(1984*1080,0xdeadbeef);
    for (unsigned y=0;y<1080;++y)
        for (unsigned x=0;x<1920;++x) src[1984*y+x]=0xff000000u+(y<<12)+x;
    XeHDMI::Frame f{src.data(),src.size()*4,1920,1080,7936,0x42475241};
    auto pixel=[&](uint32_t address,unsigned x,unsigned y) {
        const uint32_t at=address+4*(1920*y+x);
        const uint64_t pa=(*pte(at)&~4095ull)+(at&4095);
        Phys *phys=physAt(pa);
        if (!phys) { fault("unmapped scanout pixel"); return 0u; }
        return *reinterpret_cast<uint32_t *>(physPtr(phys)+(pa-phys->pa));
    };
    const uint32_t secondSlot=xe.address+0x800000;
    if (pixel(xe.address,0,0) || pixel(secondSlot,1919,1079)) fault("uncleared external slots");
    auto send=[&](bool completed=true,bool tiled=false,unsigned head=4) {
        return XeHDMI::send(fb,f,completed,tiled,head);
    };
    if (send(false) || send(true,true) || send(true,false,1)) fault("unsafe source forwarded");
    --f.bytes;
    if (send()) fault("short source allowed");
    ++f.bytes;
    f.format=0x34323076;
    if (send()) fault("planar source allowed");
    f.format=0x42475241;
    if (G(0x7119c)!=xe.address || !send() || G(0x7119c)!=secondSlot || G(0x711ac)!=xe.address)
        fault("first flip did not use the back slot");
    src[0]=0x12345678;
    if (send() || pixel(secondSlot,0,0)!=0xff000000 || pixel(xe.address,0,0))
        fault("overwrote pending or displayed slot");
    idle(18);
    if (G(0x711ac)!=secondSlot) fault("no latch");
    for (unsigned y=0;y<1080;++y) for (unsigned x:{0u,1u,957u,1919u})
        if (pixel(secondSlot,x,y)!=0xff000000u+(y<<12)+x) fault("row boundary or stale pixel");
    if (!send()) fault("a free slot was not reused");
    idle(18);
    if (G(0x711ac)!=xe.address || pixel(xe.address,0,0)!=0x12345678 ||
        pixel(secondSlot,0,0)!=0xff000000) fault("wrong slot after second latch");
    if (sysctlSet(name,0) || sysctlSet(name,0)) fault("manual stop failed");
    safe();
    auto restored=settings();
    restored.erase(0x71040);
    same(before,restored);
    if (opt["short"]) return;
    step("HDMI bars timeout");
    if (!start(2)) return;
    if (send() || pixel(xe.address,0,0)!=0xffffffff || pixel(xe.address,1440,0)!=0xff0000ff ||
        pixel(xe.address,1919,1079)!=0xff000000) fault("pattern is not isolated from desktop frames");
    idle(9900);
    state("bars running");
    idle(250);
    state("off expired");
    safe();
    step("mirror needs a producer");
    if (!start(1)) return;
    idle(5200);
    state("off no_frames");
    safe();
    step("unplug after start");
    if (!start(1) || !send()) return fault("no frame before removal");
    wire.connected=false;
    idle(125);
    state("off lost");
    safe();
    step("stationary B frame counter");
    if (!start(1)) return;
    k.freezeB=true;
    idle(450);
    k.freezeB=false;
    state("off stalled");
    safe();
    step("WSAA retirement");
    if (!start(1)) return;
    wsaa(kIOWSAA_Sleep);
    idle(120);
    wsaa(kIOWSAA_Accelerated);
    state("off wsaa");
    safe();
    step("retain surfaces while stop is unconfirmed");
    if (!start(1)) return;
    k.stopStuck=true;
    if (!sysctlSet(name,0) || !xe.reserved || !sysctlSet(name,1)) fault("released live allocation");
    state("retained cleanup");
    k.stopStuck=false;
    if (sysctlSet(name,0)) fault("stop retry failed");
    safe();
    step("resident loses stage seven");
    if (!start(1)) return;
    xe.setProperty("XeGfxStage",6,32);
    idle(140);
    state("off lost");
    safe();
    wire.reset(0);
    const auto paused=xe.maps;
    if (!sysctlSet(name,1) || !k.touched.empty() || wire.accesses || paused!=xe.maps)
        fault("started with no owner");
    xe.setProperty("XeGfxStage",7,32);
    step("resident refuses unmap");
    if (!start(1)) return;
    xe.failUnmap=true;
    if (!sysctlSet(name,0) || !xe.reserved || !sysctlSet(name,1)) fault("forgot resident reservation");
    state("retained unmap");
    xe.failUnmap=false;
    if (sysctlSet(name,0)) fault("unmap retry failed");
    safe();
    step("HDMI sink without 16-bit PCM");
    wire.reset(7);
    if (sysctlSet(name,1) || !send() || sysctlSet(name,0)) fault("audio capability blocked video");
    safe();
    // No changes, and no attempt to reuse a previous successful probe.
    for (unsigned kind:{1u,2u,3u,4u,5u,6u,8u,18u}) {
        step(str("DDC refusal %u",kind));
        wire.reset(kind);
        if (!sysctlSet(name,1) || !k.touched.empty()) fault("DDC rejected but link programmed");
        safe();
    }
    step("failed reservation");
    wire.reset(0);
    xe.failMap=true;
    if (!sysctlSet(name,1) || wire.accesses || !k.touched.empty()) fault("started without a GGTT allocation");
    xe.failMap=false;
    safe();
    for (uint32_t a:{0u,0x2000u,G(0x701ac),G(0x701ac)-0x800000u,0xfe000000u,0xfef00000u}) {
        step(str("unsafe GGTT offset %x",a));
        wire.reset(0);
        xe.address=a;
        if (!sysctlSet(name,1) || !k.touched.empty()) fault("accepted unsafe GGTT allocation");
        if (xe.reserved) sysctlSet(name,0);
        xe.address=0x02000000;
        safe();
    }
    const std::pair<uint32_t,uint32_t> foreign[]={
        {en,0xcc000000},{0x46144,0x10000000},{0x45454,0xc},{0x64c04,0x800000},{0x6c100,0},
        {0x71180,0x80000008},{0x71780,0x80000000},{0x71080,0x23},{0x7117c,0x00030000},
        {0x61400,0x89000000},{0x61200,0x1000},{0x61420,0x80000000},{0x61404,8},
        {0x68980,0x80000000},{0x68a80,0x80000000},{0x7127c,0x01000000},
        {0x70180,0x94000408},{0x70188,127},{0x7018c,1},{0x701a4,1},{0x70190,0x0383067f}
    };
    for (auto v:foreign) {
        step(str("busy resource %x",v.first));
        wire.reset(0);
        auto &reg=k.r(v.first);
        const auto saved=reg;
        reg=v.second;
        const auto maps=xe.maps;
        if (!sysctlSet(name,1) || !k.touched.empty() || reg!=v.second) fault("modified a foreign resource");
        if ((v.first==0x71180 || v.first==0x71780 || v.first==0x71080) && maps!=xe.maps)
            fault("reserved a mapping despite foreign scanout");
        reg=saved;
        safe();
    }
    for (unsigned reg:{en,cfg,cfg+4,0x164280u,0x45454u,0x46144u,0x6c014u,0x6c888u,0x6c99cu,
                       0x61000u,0x71030u,0x71188u,0x7127cu,0x7117cu,0x71240u,0x49150u,
                       0x49128u,0x61220u,0x61200u,0x61400u,0x71008u,0x64100u,0x71180u,0x7119cu}) {
        step(str("write failure %x",reg));
        wire.reset(0);
        k.ignoreWrite=reg;
        if (!sysctlSet(name,1) || k.ignoreWrite) fault("missed failed write");
        k.ignoreWrite=0;
        if (xe.reserved) sysctlSet(name,0);
        safe();
    }
    for (unsigned reg:{en,0x46144u,0x6c694u,0x61000u,0x71008u,0x64100u,0x7119cu}) {
        step(str("unplug during modeset %x",reg));
        wire.reset(0);
        k.unplugAt=reg;
        if (!sysctlSet(name,1) || k.unplugAt) fault("continued after removal");
        safe();
    }
    step("no latch");
    wire.reset(0);
    k.latchStuck=true;
    if (!sysctlSet(name,1)) fault("accepted disabled plane");
    k.latchStuck=false;
    safe();
    step("failed clock before scanout");
    wire.reset(0);
    k.freezeB=true;
    if (!sysctlSet(name,1)) fault("accepted a stuck frame counter");
    k.freezeB=false;
    safe();
    step("sustained flips and stall");
    if (!start(1)) return;
    f.pitch=7680;
    f.bytes=uint64_t(f.pitch)*f.height;
    for (unsigned i=0;i<42;++i) {
        src[0]=0xff110000u+i;
        if (!send()) fault("dropped valid completed frame");
        idle(17);
        if (pixel(G(0x711ac),0,0)!=src[0]) fault("stale linear frame");
    }
    k.latchStuck=true;
    if (!send()) fault("first pending frame rejected");
    idle(550);
    state("off stalled");
    k.latchStuck=false;
    safe();
    step("plug again after faults");
    if (!start(1) || !send() || sysctlSet(name,0)) fault("reconnect failed");
    safe();
    restored=settings();
    restored.erase(0x71040);
    same(before,restored);
}
