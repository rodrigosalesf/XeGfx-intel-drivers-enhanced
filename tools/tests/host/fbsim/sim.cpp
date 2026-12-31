// XeGfxIntelFB's own source on a simulated laptop. test_xifb_sim.sh makes intelfb.sim.cpp from intelfb.cpp with sed: the four
// functions that touch registers go to the model in hw.h, nothing else changes. This file is macOS: it starts the framebuffer, moves
// the cursor, flips, changes modes, sleeps in each way, and after every step asks whether a picture is really on the panel.
//   sim <machine> <scenario> [-v] [boot-arg=value ...]
#include "machines.h"
#include "intelfb.sim.cpp"

struct FakeXe : IOService {
    unsigned maps=0, unmaps=0;
    uint32_t address=0x02000000;
    bool reserved=false, failMap=false, failUnmap=false;
    IOReturn callPlatformFunction(const OSSymbol *f,bool,void *a,void *b,void *c,void *d) override {
        mayBlock("a call into XeGfx");
        if (f->isEqualTo("xgVblank")) {
            if (c) hw().irqA = [a,b] { reinterpret_cast<void (*)(void *)>(a)(b); };
            else hw().irqA = {};
            return kIOReturnSuccess;
        }
        if (f->isEqualTo("xgDesktop")) return kIOReturnSuccess;
        if (!hw().mirror) return kIOReturnUnsupported;
        if (!locks().held.empty()) fault("a resident call with a framebuffer lock held");
        auto *entries=reinterpret_cast<uint64_t *>(hw().bar+0x800000)+(0x02000000>>12);
        if (f->isEqualTo("xgScanoutMap")) {
            if (reserved || !a || !d || uintptr_t(b)!=4096 || uintptr_t(c)!=255)
                fault("bad GGTT reservation");
            auto *pages=static_cast<uint64_t *>(a);
            unsigned long long off=address;
            memcpy(d,&off,8);
            int err=failMap?ENOMEM:0;
            memcpy(static_cast<char *>(d)+8,&err,4);
            if (err) return kIOReturnSuccess;
            for (unsigned i=0;i<4096;++i) {
                if (!physAt(pages[i]) || (pages[i]&4095)) fault("bad physical page");
                if (address==0x02000000) entries[i]=pages[i]|1;
            }
            reserved=true;
            ++maps;
            return kIOReturnSuccess;
        }
        if (f->isEqualTo("xgScanoutUnmap")) {
            if (!reserved || uintptr_t(a)!=address || (hw().r(0x71008)>>30) || (hw().r(0x71180)>>31))
                fault("unmap while scanning or wrong GGTT range");
            *static_cast<int *>(d)=failUnmap?EBUSY:0;
            if (!failUnmap) {
                if (address==0x02000000) memset(entries,0,4096*8);
                reserved=false;
                ++unmaps;
            }
            return kIOReturnSuccess;
        }
        return kIOReturnUnsupported;
    }
};
static const Machine *M; static XeGfxIntelFramebuffer *fb; static IOPCIDevice *pci; static std::map<std::string, int> opt;
static uint32_t G(uint32_t o) { return hw().r(o); }
static void step(const std::string &s) { sim().phase = s; if (sim().trace) printf("%10.3f ms  --- %s\n", sim().ns / 1e6, s.c_str()); }
static void idle(unsigned ms) { IOSleep(ms); }

// GGTT pages from there on, and their memory
static uint64_t *pte(uint32_t off) { return (uint64_t *)(hw().bar + 0x800000) + (off >> 12); }
static void mapped(uint32_t off, uint64_t bytes) { Phys *p = physNew(bytes); for (uint64_t i = 0; i < bytes; i += 4096) pte(off)[i >> 12] = (p->pa + i) | 1; }

static unsigned cdclkKhz() {
    static const unsigned div2[4] = { 2, 3, 4, 8 }; const uint32_t ref[4] = { 24000, 19200, 38400, 38400 };
    return (unsigned)((uint64_t)ref[2] * (G(0x46070) & 0xff) / div2[G(0x46000) >> 22 & 3]);
}
// Is there a picture on the panel, and the right one?
static void picture(uint32_t w = 0, uint32_t h = 0, int hz = 0) {
    Hw &k = hw(); idle(80); const uint32_t f0 = k.frames;
    if (opt.count("expect_misc") && G(0x70030) != (uint32_t)opt["expect_misc"])
        fault(str("PIPE_MISC %08x expected %08x", G(0x70030), (unsigned)opt["expect_misc"]));
    if (!k.lit) { fault("dark: the panel has no power"); return; }
    if (!k.eq) { fault("dark: the link is not trained"); return; }
    if (!k.scans()) {
        fault(!k.running() ? "dark: the transcoder is off" : (G(0x60404) & 8) && !(G(0x6fa88) >> 31) ? "dark: the transcoder waits for the CMTG, which is off" : "dark: the transcoder has no clock or port");
        return;
    }
    k.wake(); idle(100);
    if (k.frames < f0 + 2) fault(str("dark: %u frames in 100 ms", k.frames - f0));
    for (uint32_t o : { 0x60000u, 0x60004u, 0x60008u, 0x60014u, 0x60030u, 0x60034u, 0x60040u, 0x60044u, 0x60400u, 0x60410u, 0x64000u })
        if (G(o) != k.fw[o]) fault(str("%05x is %08x, the firmware had %08x", o, G(o), k.fw[o]));
    if ((G(0x6000c) & 0xffff) != M->h - 1 || (G(0x60010) & 0xffff) != M->h - 1) fault(str("the panel gets %u lines", (G(0x6000c) & 0xffff) + 1));
    if (hz) { const unsigned got = (unsigned)(1000000000ull / k.frameNs()); if (abs((int)got - hz) > 1) fault(str("%u Hz, %d asked for", got, hz)); }
    const uint32_t src = G(0x6001c), sw = (src >> 16) + 1, sh = (src & 0xffff) + 1, ctl = G(0x70180), size = G(0x70190), surf = k.live & ~0xfffu;
    if (w && (sw != w || sh != h)) fault(str("the pipe reads %ux%u, the mode is %ux%u", sw, sh, w, h));
    if ((size & 0xffff) + 1 != sw || (size >> 16) + 1 != sh) fault(str("plane 1 is %ux%u, the pipe %ux%u", (size & 0xffff) + 1, (size >> 16) + 1, sw, sh));
    if (!(ctl >> 31)) fault("dark: plane 1 is off");
    if (((ctl ^ k.fw[0x70180]) & 0x1f800000 & ~(1u << 30))) fault(str("plane 1 has another format (%08x)", ctl));
    const unsigned tile = ctl >> 10 & 7; const uint32_t pitch = (G(0x70188) & 0x7ff) * (tile == 1 ? 512 : 64);
    if (tile > 1 || (tile == 1 && M->ver != 12)) fault(str("plane 1 reads tiles of a kind this display cannot (%u)", tile));
    if (pitch < sw * 4) fault(str("rows of %u bytes for %u pixels", pitch, sw));
    if ((G(0x7019c) & ~0xfffu) != surf) fault(str("the plane shows %08x, armed is %08x", surf, G(0x7019c)));
    for (uint64_t o = surf; o < surf + (uint64_t)pitch * sh; o += 4096) if (!(*pte((uint32_t)o) & 1) || !physAt(*pte((uint32_t)o) & 0x7ffffff000ull)) { fault(str("plane 1 reads %08x, where nothing is mapped", (uint32_t)o)); break; }
    const bool scaled = sw != M->w || sh != M->h, sc = G(0x68180) >> 31;
    if (scaled != sc) fault(str("the picture is %ux%u on a %ux%u panel and the scaler is %s", sw, sh, M->w, M->h, sc ? "on" : "off"));
    if (sc && (G(0x68174) != (M->w << 16 | M->h) || G(0x68170))) fault(str("the scaler gives %08x at %08x", G(0x68174), G(0x68170)));
    // memory for the lines: inside the slices that are on, plane and cursor apart, level 0 fits
    const uint32_t b = G(0x7027c), cb = G(0x7017c), lo = b & 0xfff, hi = b >> 16 & 0xfff, wm = G(0x70240); const bool cur = G(0x70080) & 0x27;
    static const uint32_t slice[4] = { 0x45008, 0x44fe8, 0x44300, 0x44304 };
    if (hi <= lo) fault(str("plane 1 has no buffer (%08x)", b));
    for (uint32_t i = lo; i <= hi; i += 512) if (!(G(slice[(i / 1024) & 3]) >> 30 & 1)) { fault(str("plane 1's buffer (%08x) is in a slice that is off", b)); break; }
    if (cur && (cb & 0xfff) <= hi && (cb >> 16 & 0xfff) >= lo) fault(str("the cursor and plane 1 share a buffer (%08x, %08x)", cb, b));
    if (cur && !(G(0x70140) >> 31)) fault("the cursor is on without its watermark");
    if (!(wm >> 31) || (wm & 0xfff) > hi - lo + 1) fault(str("plane 1's watermark %08x for %u blocks", wm, hi - lo + 1));
    const uint64_t rate = (uint64_t)M->pclk * (sc ? (uint64_t)sw * sh * 1000 / (M->w * M->h) : 1000) / 1000000;
    if (2ull * cdclkKhz() * 1001 / 1000 < rate) fault(str("CDCLK of %u kHz for %llu kHz of pixels", cdclkKhz(), (unsigned long long)rate));
    if (!(G(0xc8250) >> 31) || !G(0xc8254) || !G(0xc8258)) fault(str("no light: PWM %08x, %u of %u", G(0xc8250), G(0xc8258), G(0xc8254)));
    if (!(G(0xc7204) & 4)) fault("no light: the panel's backlight is not enabled");
}

// everything set up, to see what a sleep changed. Not what counts, says or arms: status, counters, AUX, PSR, DC states, surfaces
static std::map<uint32_t, uint32_t> settings() {
    std::map<uint32_t, uint32_t> v; Hw &k = hw();
    static const std::pair<uint32_t, uint32_t> no[] = { { 0x4421c, 0x44220 }, { 0x44408, 0x4440c }, { 0x45504, 0x45524 }, { 0x4a400, 0x4a480 }, { 0x4a484, 0x4a490 }, { 0x60840, 0x60870 }, { 0x64010, 0x64028 }, { 0x6fa88, 0x6fa8c },
        { 0x70000, 0x70004 }, { 0x70040, 0x70048 }, { 0x70058, 0x7005c }, { 0x7019c, 0x701a0 }, { 0x701ac, 0x701b0 }, { 0x70084, 0x7008c }, { 0x700ac, 0x700b0 }, { 0x80000, 0x90000 }, { 0x101000, 0x101010 }, { 0x138124, 0x138130 } };
    for (uint32_t o = 0x42000; o < 0x170000; o += 4) {
        bool skip = false; for (auto &n : no) skip |= Hw::in(o, n.first, n.second);
        if (!skip && k.r(o)) v[o] = k.r(o);
    }
    return v;
}
// a power cut changes these too, and the XPS 13 9320's picture came back all the same (issue 39): only the bits given count
static const std::map<uint32_t, uint32_t> cutOnly = { { 0x162100, 1u << 31 }, { 0x162014, 1u << 4 }, { 0x162028, 0 }, { 0x162104, 0x00ff00ff }, { 0x162120, 1u << 24 }, { 0x162804, 3u << 20 }, { 0x1628a0, 7u << 29 },
    { 0x64c00, 1u << 23 }, { 0xc2000, 0x80 }, { 0xc2020, 0 } };
static void same(const std::map<uint32_t, uint32_t> &a, const std::map<uint32_t, uint32_t> &b, bool cut = false) {
    std::set<uint32_t> all; for (auto &x : a) all.insert(x.first); for (auto &x : b) all.insert(x.first);
    for (uint32_t o : all) {
        const uint32_t x = a.count(o) ? a.at(o) : 0, y = b.count(o) ? b.at(o) : 0;
        if (o == 0x60404 && (x & 8) && y == (x & ~8u)) continue;         // the CMTG is left for good (issue 39)
        if (o == 0x46430 && y == (x | 1u << 15)) continue;               // Wa_16013190616 stays
        if (o == 0x46014 || o == 0x46010) { if ((x ^ y) & 0xcc000000) fault(str("%05x was %08x, is %08x after the sleep", o, x, y)); continue; }
        if ((o == 0x45444 || o == 0x45454) && y == (x | 2)) continue;    // the driver's own request beside the firmware's
        if (Hw::in(o, 0x68170, 0x68198) && !(G(0x68180) >> 31)) continue; // what a scaler that is off holds
        if ((o == 0x60800 || o == 0x60900) && !((x | y) >> 31)) continue; // self refresh, off before and after
        if (cut && cutOnly.count(o) && !((x ^ y) & cutOnly.at(o))) continue;
        if (x != y) fault(str("%05x was %08x, is %08x after the sleep", o, x, y));
    }
}

// --- what macOS does ---
static void boot() {
    static std::vector<uint8_t> store(33u << 20); uint8_t *bar = (uint8_t *)(((uintptr_t)store.data() + 0xffffff) & ~(uintptr_t)0xffffff);
    hw().edid = makeEdid(*M);
    if (opt["extension"]) {
        hw().edid[126] = 1; --hw().edid[127];
        hw().edid.resize(256);
        hw().edid[128] = 2; hw().edid[129] = 3; hw().edid[130] = 4;
        hw().edid[255] = 247;
    }
    if (opt["corrupt"]) hw().edid.back() ^= 1;
    if (opt["panelpll1"]) {
        // Second 46A3 firmware layout. The observed panel used PLL1.
        static Machine alternate;
        alternate=*M;
        alternate.regs.insert(alternate.regs.end(),{
            {0x46010,0},{0x46014,0xcc000000},{0x164280,0x01e07801},
            {0x16428c,0x00e001a5},{0x164290,0x88},{0x64100,0x80},{0x4438c,0x1c000700}
        });
        M=&alternate;
    }
    hw().boot(*M, bar);
    if (opt["invalidClock"]) hw().r(0x46000) ^= 1;
    if (opt["transition"]) hw().r(0x7025c) |= 1u << 31;
    const uint64_t bytes = (uint64_t)M->w * 4 * M->h; Phys *gop = physNew(bytes, 0x4000000000ull);
    for (uint64_t i = 0; i < bytes; i += 4096) pte(0)[i >> 12] = (gop->pa + i) | 1;
    services()["XeGfxResident"] = new FakeXe;
    auto *panel = new IOService; auto *pnlf = new IOService; pnlf->setProperty("_UID", "19"); panel->provider = pnlf;
    auto *tab = new OSDictionary; panel->setProperty("ApplePanels", tab); services()["AppleIntelPanel"] = panel;
    pci = new IOPCIDevice; pci->dev = M->dev; pci->bar = bar;
    if (opt["acer"]) {
        hw().r(0x4438c)=0x1c000700; // separate MBUS halves on both PLL layouts
        hw().r(0x64100)=0x80;
        if (opt["shortBar"]) pci->barLength=0x164280; // excludes DPCLKA_CFGCR0
        pci->subsystemVendor=opt["acer"]==2 ? 0x1028 : 0x1025;
        pci->subsystem=opt["acer"]==3 ? 0x1617 : 0x1616;
        if (!opt["unclaimed"]) pci->setProperty("nmxgpu-claimed",kOSBooleanTrue);
        services()["XeGfxResident"]->setProperty("XeGfxStage",opt["early"]?6:7,32);
    }
    if (opt["wire"]) {
        // Firmware data only. Use the same simulated OpRegion read as the
        // panel, with either an inline table or a version 2.1 RVDA.
        pci->asls=0x70000000;
        auto *op=physPtr(physNew(8192,pci->asls));
        memcpy(op,"IntelGraphicsMem",16);
        op[16]=8; op[0x17]=2; op[0x16]=1; op[0x58]=4;
        auto *v=op+0x400;
        if (opt["rvda"]) {
            op[0x3bb]=0x30; op[0x3c2]=opt["wire"]==8 ? 166 : 118;
            v=physPtr(physNew(4096,pci->asls+0x3000));
        }
        memcpy(v,"$VBT",4); v[22]=48; v[24]=118; v[28]=48;
        auto *b=v+48;
        memcpy(b,"BIOS_DATA_BLOCK ",16);
        b[16]=249; b[18]=22; b[20]=70; b[22]=2; b[23]=45; b[29]=40;
        auto *child=b+30;
        child[2]=0x12; child[7]=uint8_t((opt["cap"]<<5)|opt["level"]); child[16]=1; child[19]=2;
        if (opt["wire"]==2) child[33]=1;  // USB-C
        if (opt["wire"]==3) child[2]|=4;  // DP capable
        if (opt["wire"]==4) child[23]=4;  // LSPCON
        if (opt["wire"]==5) b[23]=90;    // truncated
        if (opt["wire"]==6) child[19]=3; // ADL-P TC1
        if (opt["wire"]==7) child[19]=1; // not the qualified pair
        if (opt["wire"]==8) {            // second general definitions record
            v[24]+=48; b[20]+=48; memcpy(b+70,b+22,48);
        }
        for (unsigned i=0;i<v[24];++i) if (i!=26) v[26]-=v[i];
        if (opt["wire"]==9) ++v[26];
    }
    fb = new XeGfxIntelFramebuffer; fb->gop = IODeviceMemory::withRange(gop->pa, bytes);
    if (opt["vlab"]==1) fb->setProperty("XeGfxVBlankLab",kOSBooleanTrue);
    if (opt["vlab"]==2) fb->setProperty("XeGfxVBlankLab","true");
    if (opt["lab"]==1) fb->setProperty("XeGfxHDMILab",kOSBooleanTrue);
    if (opt["lab"]==2) fb->setProperty("XeGfxHDMILab","true"); // no coercion
    fb->pix.activeWidth = M->w; fb->pix.activeHeight = M->h; fb->pix.bytesPerRow = M->w * 4; fb->pix.bitsPerPixel = 32; fb->pix.bitsPerComponent = 8; fb->pix.componentCount = 3; fb->pix.pixelType = kIORGBDirectPixels;
    step("start"); SInt32 score = 0;
    if (!fb->probe(pci, &score) || !fb->start(pci)) { fault("the framebuffer does not start"); return; }
    // IONDRVFramebuffer::initForPM is where -xefbsleep takes effect.
    IOPMPowerState pm[3]={};
    for (auto &st:pm) st.capabilityFlags=kIOPMPreventSystemSleep;
    if (fb->registerPowerDriver(fb,pm,3)!=kIOReturnSuccess) fault("PM registration failed");
    if (fb->sleepAllowed!=(sim().args.count("-xefbsleep")!=0)) fault("PM policy not forwarded");
    auto *route=OSDynamicCast(OSData,fb->getProperty("XeFBHDMIRoute"));
    if (opt["expect_wire"]) {
        uint32_t desc[4]={};
        if (route && route->getLength()==sizeof desc) memcpy(desc,route->getBytesNoCopy(),sizeof desc);
        if (desc[0]!=1 || desc[1]!=1 || desc[2]!=2 || desc[3]!=uint32_t(opt["expect_cap"]))
            fault("HDMI firmware route missing or wrong");
    } else if (route) fault("unqualified HDMI firmware route");
    idle(50); picture();
    // IOFramebuffer::open()
    step("open"); IODisplayModeID id = 0; IOIndex d = 0; IOPixelInformation pi; std::vector<IODisplayModeID> ids(fb->getDisplayModeCount()); fb->getDisplayModes(ids.data());
    fb->getCurrentDisplayMode(&id, &d); fb->getPixelInformation(id, d, kIOFBSystemAperture, &pi);
    uintptr_t hwCur = 0; fb->getAttribute(kIOHardwareCursorAttribute, &hwCur);
    void *vbl = nullptr; fb->registerForInterruptType(kIOFBVBLInterruptType, [](OSObject *, void *) {}, fb, nullptr, &vbl); if (vbl) fb->setInterruptState(vbl, 1);
    if (hwCur) { fb->setCursorImage((void *)1); fb->setCursorState(100, 100, true); }
    fb->setAttribute(kIOWindowServerActiveAttribute, kIOWSAA_Accelerated); fb->setAttributeForConnection(0, XIFB_ATTR_BKLT, 40000);
    idle(100); picture();
}
static bool flip(uint32_t off, uint32_t pitch, bool x = false) {
    const OSSymbol *f = OSSymbol::withCStringNoCopy(x ? "xgScanoutFlipX" : "xgScanoutFlip"); const IOReturn r = fb->callPlatformFunction(f, false, (void *)(uintptr_t)off, (void *)(uintptr_t)pitch, nullptr, nullptr); f->release(); return r == kIOReturnSuccess;
}
static void use() {                                                      // a few frames of a desktop
    IOPixelInformation pi; IODisplayModeID id; IOIndex d; fb->getCurrentDisplayMode(&id, &d); fb->getPixelInformation(id, d, kIOFBSystemAperture, &pi);
    for (int i = 0; i < 6; i++) { fb->setCursorImage((void *)(uintptr_t)(i + 2)); fb->setCursorState(50 + i * 9, 60 + i, true); flip(0x10000000u + (uint32_t)(i & 1) * 0x4000000u, pi.bytesPerRow); idle(17); }
}
static void wsaa(uint32_t v) { fb->setAttribute(kIOWindowServerActiveAttribute, v); }
static void to(unsigned long s, unsigned blankMs = 250) {                // a power change as PM and WindowServer make it
    const int acks = fb->acks; fb->powerStateWillChangeTo(s == 2 ? kIOPMDeviceUsable : 0, s, fb);
    if (s < 2 && fb->pmState == 2 && blankMs) after(blankMs, [] { wsaa(kIOWSAA_Sleep); });
    const IOReturn r = fb->setPowerState(s, fb);
    if (r != kIOPMAckImplied) { unsigned ms = 0; while (fb->acks == acks && ms < 20000) { idle(10); ms += 10; } if (fb->acks == acks) fault("the power change is never acknowledged"); }
    if (fb->pmState != s) fault(str("power state %lu, %lu asked for", fb->pmState, s));
    if (s == 2) { wsaa(kIOWSAA_Accelerated); idle(60); }
}
enum Way { DISPLAY, KEEPS, S3, DARK };
static void sleepOnce(Way w, const std::string &name) {
    const auto was = settings(); IODisplayModeID id; IOIndex d; fb->getCurrentDisplayMode(&id, &d);
    step(name + ", down"); to(1); idle(300);
    if (w != DISPLAY) { to(0); if (hw().r(0x45504) & 8 && hw().lit) fault("DC9 with the panel lit"); sim().slept += 60000000000ull; if (w == S3) hw().cut(); }
    if (w == DARK) { step(name + ", dark wake"); to(1); idle(2000); to(0); sim().slept += 60000000000ull; }
    step(name + ", up"); to(2); picture(); same(was, settings(), w == S3);
    step(name + ", in use"); use(); picture();
}
static void modes() {
    std::vector<IODisplayModeID> ids(fb->getDisplayModeCount()); fb->getDisplayModes(ids.data()); IODisplayModeID was; IOIndex d; fb->getCurrentDisplayMode(&was, &d);
    if (opt.count("expect_maxw")) {
        unsigned top = 0;
        for (auto id : ids) {
            IODisplayModeInformation info{};
            if (fb->getInformationForDisplayMode(id, &info)) fault("missing advertised mode");
            if (info.nominalWidth > top) top = info.nominalWidth;
        }
        if (top != (unsigned)opt["expect_maxw"])
            fault(str("widest desktop %u, expected %u", top, (unsigned)opt["expect_maxw"]));
    }
    const uint32_t planeSagv = G(0x70258), curSagv = G(0x70158), clock = G(0x46000), pll = G(0x46070);
    unsigned seen = 0;
    ids.push_back(was);
    for (IODisplayModeID id : ids) {
        IODisplayModeInformation in; IOPixelInformation pi; fb->getInformationForDisplayMode(id, &in); fb->getPixelInformation(id, 0, kIOFBSystemAperture, &pi);
        const int hz = (int)((in.refreshRate + 0x8000) >> 16);
        step(str("mode %ux%u at %d Hz", (unsigned)in.nominalWidth, (unsigned)in.nominalHeight, hz));
        if (opt["check13"] && in.nominalWidth > M->w) {
            // The clock or cursor share can change after the catalogue was
            // published. A refused switch must leave the old picture intact.
            for (uint32_t o : {0x46000u, 0x7017cu, 0x7027cu, 0x7025cu, 0x70180u}) {
                const uint32_t initial = G(o);
                hw().r(o) ^= o == 0x7025c ? 1u << 31 : o == 0x70180 ? 1u << 15 : 1u;
                const auto before = settings();
                if (fb->setDisplayMode(id, 0) != kIOReturnNotReady || before != settings())
                    fault(str("mode consumed a changed layout at %05x", o));
                hw().r(o) = initial;
            }
        }
        if (const IOReturn e = fb->setDisplayMode(id, 0)) { fault(str("the mode is refused: %x", e)); continue; }
        wsaa(kIOWSAA_Accelerated); picture(pi.activeWidth, pi.activeHeight, hz); use(); picture(pi.activeWidth, pi.activeHeight, hz);
        if (opt["check13"]) {
            // Compare the two AGDC properties with the advertised source and
            // fixture timing, including the final return to the native mode.
            OSData *size = OSDynamicCast(OSData, fb->getProperty("XeFBSource"));
            uint32_t wh[2] = { M->w, M->h };
            if (size && size->getLength() == sizeof wh) memcpy(wh, size->getBytesNoCopy(), sizeof wh);
            if (wh[0] != in.nominalWidth || wh[1] != in.nominalHeight) fault("wrong AGDC source size");
            OSData *timing = OSDynamicCast(OSData, fb->getProperty("NVRMTiming"));
            uint32_t t[NVK5_TIMING_WORDS] = {};
            if (timing && timing->getLength() == sizeof t) memcpy(t, timing->getBytesNoCopy(), sizeof t);
            if (nvk5_timing_bad(t, sizeof t) || t[NVK5_T_HVIS] != M->w || t[NVK5_T_VVIS] != M->h ||
                t[NVK5_T_PCLK] != M->pclk) fault("scaled mode changed the AGDC panel timing");
            if (clock != G(0x46000) || pll != G(0x46070)) fault("fixed clock changed");
            if (in.nominalWidth == 2880 || in.nominalWidth == 2560) {
                // 38 us with 2250 clocks per line needs 6 or 5 full lines.
                // 24 or 21 plane blocks per line, three for the cursor.
                const bool large = in.nominalWidth == 2880;
                const uint32_t plane = large ? 0x80018091 : 0x8001406a;
                const uint32_t cursor = large ? 0x80018013 : 0x80014010;
                if (G(0x70258) != plane || G(0x70240) != plane ||
                    G(0x70158) != cursor || G(0x70140) != cursor)
                    fault(str("WM0/SAGV mismatch: %x %x %x %x", G(0x70240), G(0x70258), G(0x70140), G(0x70158)));
                seen |= large ? 1 : 2;
            } else if (G(0x70258) != planeSagv || G(0x70158) != curSagv)
                fault("native SAGV watermarks not restored");
        }
        if (opt["modesleep"]) sleepOnce(opt["modesleep"] == 3 ? S3 : opt["modesleep"] == 2 ? KEEPS : DISPLAY, sim().phase + ", sleep");
    }
    if (opt["check13"] && seen != 3) fault("missing 2560x1440 or 2880x1620");
}
static void light() {
    step("brightness"); uintptr_t v = 0;
    for (uint32_t l : { 65535u, 30000u, 600u, 40000u }) {
        fb->setAttributeForConnection(0, XIFB_ATTR_BKLT, l); fb->getAttribute(XIFB_ATTR_BKSV, &v);
        if (v > l || (l > 5000 && v + 8 < l)) fault(str("the level is %u and reads back %lu", l, (unsigned long)v));
    }
    step("brightness, display asleep"); to(1); to(0); fb->getAttribute(XIFB_ATTR_BKSV, &v);
    if (v + 8 < 40000) fault(str("asleep the level reads %lu, it was 40000 (issue 41)", (unsigned long)v));
    step("brightness, awake again"); to(2); picture(); fb->getAttribute(XIFB_ATTR_BKSV, &v); if (v + 8 < 40000 || v > 40000) fault(str("after waking the level is %lu, it was 40000", (unsigned long)v));
}

// A display's connection index is local to its framebuffer. Only connection
// zero of this panel may supply its EDID, built-in flags or backlight.
static void ddc() {
    step("panel DDC");
    uint8_t data[136] = {};
    IOByteCount size = sizeof data;
    uintptr_t attr[16] = {};
    auto refused = [&](IOIndex ci, UInt32 block, IOSelect type) {
        memset(data, 0x5a, sizeof data);
        size = sizeof data;
        if (fb->getDDCBlock(ci, block, type, 0, data, &size) == kIOReturnSuccess || size != sizeof data)
            fault(str("unexpected EDID answer for connection %u block %u type %u", (unsigned)ci, block, (unsigned)type));
        for (auto b : data) if (b != 0x5a) { fault("refused DDC request wrote data"); break; }
    };
    if (opt["corrupt"]) {
        if (fb->hasDDCConnect(0)) fault("invalid EDID advertised");
        refused(0, 1, 0);
        return;
    }
    if (!fb->hasDDCConnect(0) || fb->getAttributeForConnection(0, kConnectionSupportsHLDDCSense, attr))
        fault("valid panel missing");
    for (unsigned i = 0; i < hw().edid.size() / 128; ++i) {
        memset(data, 0x5a, sizeof data);
        size = sizeof data;
        if (fb->getDDCBlock(0, i + 1, 0, 0, data, &size) || size != 128 || data[128] != 0x5a ||
            memcmp(data, hw().edid.data() + i * 128, 128)) fault("wrong panel block");
    }
    size = 32;
    if (fb->getDDCBlock(0, 1, 0, 0, data, &size) || size != 32 || memcmp(data, hw().edid.data(), 32))
        fault("short DDC read");
    if (fb->hasDDCConnect(1) || !fb->getAttributeForConnection(1, kConnectionSupportsHLDDCSense, attr))
        fault("panel DDC advertised on a different connection");
    refused(1, 1, 0);
    refused(0, 1, 1);
    refused(0, 0, 0);
    refused(0, (UInt32)hw().edid.size() / 128 + 1, 0);
    if (!fb->getAttributeForConnection(1, kConnectionFlags, attr) && (*attr & kIOConnectionBuiltIn))
        fault("foreign connection marked built in");
    if (!fb->getAttributeForConnection(1, kConnectionCheckEnable, attr) && *attr)
        fault("foreign connection forced online");
    UInt32 display = 0;
    if (!fb->getAppleSense(1, nullptr, nullptr, nullptr, &display) && display == kPanelTFTConnect)
        fault("foreign connection called a panel");
    if (!fb->setAttributeForConnection(1, XIFB_ATTR_BKLT, 10000)) fault("foreign backlight changed this panel");
    fb->inactive = true;
    if (fb->hasDDCConnect(0) || !fb->getAttributeForConnection(0, kConnectionSupportsHLDDCSense, attr))
        fault("retired panel still advertises DDC");
    refused(0, 1, 0);
    fb->inactive = false;
}

static void hdmi() {
    step("one-shot external DDC");
    auto &w=hw().hdmi;
    const char *trigger="xefb_hdmi_probe", *last="xefb_hdmi_last";
    if (opt["absent"]) {
        if (sysctlSet(trigger,1)!=ENOENT || !sysctlText(last).empty()) fault("HDMI control escaped the board gate");
        return;
    }
    if (sysctlSet(trigger,2)!=EINVAL || sysctlText(last)!="v1 0 none idle 0 0 0 0 0 none") {
        fault("HDMI control missing or not initially idle"); return;
    }
    auto attempt=[&](unsigned kind,const char *state,int error,bool beforeBus=false) {
        static unsigned seq=0;
        w.reset(kind);
        const auto was=settings();
        const uint64_t start=sim().ns;
        const int err=sysctlSet(trigger,1);
        const unsigned reads=w.accesses+w.irqReads;
        w.admitted=false;
        const auto report=sysctlText(last);
        const auto want=str("v1 %u %s %s",++seq,state,error?"none":opt["panelpll1"]?"dpll0":"dpll1");
        if (err!=error || report!=want) fault(str("case %u: %d '%s', expected %d '%s'",kind,err,report.c_str(),error,want.c_str()));
        if (w.accesses+w.irqReads!=reads || (beforeBus && (w.accesses || w.writes))) fault("unexpected DDC traffic");
        if ((kind==2 || kind==9) && w.writes) fault("busy GMBUS modified");
        if (w.locks!=w.releases || w.owned || w.pin || w.segmentPending || w.left || w.pos || w.nack) fault("GMBUS state leaked");
        if (sim().ns-start>300000000u) fault("probe held the display for too long");
        if (!error) {
            const unsigned n=kind==20?8:kind==21?2:4;
            std::vector<unsigned> wanted;
            for (unsigned i=0;i<n;++i) wanted.push_back(i);
            for (unsigned i=1;i<=n;++i) wanted.push_back(i%n);
            if (w.blocks!=wanted || w.selected!=2*n || w.segments!=2*(n-2) ||
                w.stops!=2*n || w.locks!=2*n) fault("incomplete or split E-DDC transfer");
        }
        same(was,settings()); picture();
    };
    if (opt["rejected"]) {
        attempt(0,"unavailable idle 0 0 0 0 0",EBUSY,true);
        if (w.irqReads) fault("unavailable parent sampled HPD");
    } else if (opt["badroute"]) {
        attempt(0,"route idle 0 0 0 0 0",EINVAL,true);
        if (w.irqReads) fault("invalid VBT sampled HPD");
    } else {
        attempt(0,"prepared ok 2 4 600000 31 148500",0);
        attempt(1,"absent idle 2 0 0 0 0",ENXIO,true);
        attempt(2,"transfer busy 2 0 0 0 0",EIO);
        attempt(3,"unsafe idle 2 0 0 0 0",EBUSY,true);
        attempt(4,"unsafe idle 2 0 0 0 0",EBUSY,true);
        attempt(5,"too_large ok 2 0 0 0 0",EIO);
        attempt(6,"unsupported ok 2 0 0 0 0",EIO);
        attempt(7,"prepared ok 2 4 600000 15 148500",0);
        attempt(8,"malformed ok 2 0 0 0 0",EIO);
        attempt(9,"transfer busy 2 0 0 0 0",EIO);
        attempt(10,"lost removed 2 0 0 0 0",EIO);
        attempt(11,"lost ok 2 0 0 0 0",EIO);
        attempt(12,"lost removed 2 0 0 0 0",EIO);
        if (w.starts!=2 || w.stops!=3) fault("read proceeded after segment removal");
        attempt(13,"transfer nak 2 0 0 0 0",EIO);
        attempt(14,"transfer timeout 2 0 0 0 0",EIO);
        attempt(15,"changed ok 2 0 0 0 0",EIO);
        attempt(16,"changed ok 2 0 0 0 0",EIO);
        attempt(17,"unsafe idle 2 0 0 0 0",EBUSY,true);
        attempt(18,"lost ok 2 0 0 0 0",EIO);
        attempt(19,"unsafe idle 2 0 0 0 0",EBUSY,true);
        attempt(20,"prepared ok 2 8 600000 31 148500",0);
        attempt(21,"prepared ok 2 2 600000 31 148500",0);
        hw().r(0x64100)=0; // disabled but not yet idle
        attempt(0,"unavailable idle 0 0 0 0 0",EBUSY,true);
        hw().r(0x64100)=0x80;
        fb->powerStateWillChangeTo(0,1,fb);
        attempt(0,"unavailable idle 0 0 0 0 0",EBUSY,true);
        fb->setPowerState(2,fb);
        fb->scanoutHold(true,"pending modeset");
        attempt(0,"unavailable idle 0 0 0 0 0",EBUSY,true);
        fb->scanoutHold(false,"");
        use(); picture();
        auto blocked=[&](unsigned reg,unsigned value,const char *why) {
            const auto previous=G(reg);
            hw().r(reg)=value;
            attempt(0,why,EBUSY);
            hw().r(reg)=previous;
        };
        blocked(0x46010+4*(hw().pll()^1),0xcc000000,"clock ok 2 0 0 0 0");
        blocked(0x46144,0x20000000,"clock ok 2 0 0 0 0");
        blocked(0x4438c,0xc0000000,"buffer ok 2 0 0 0 0");
        blocked(0x44304,0,"buffer ok 2 0 0 0 0");
        wsaa(kIOWSAA_Sleep);
        attempt(0,"unavailable idle 0 0 0 0 0",EBUSY,true);
        wsaa(kIOWSAA_Accelerated);
        attempt(0,"prepared ok 2 4 600000 31 148500",0);
        ddc();  // still only the internal panel on connection zero
    }
}

#include "mirror.h"

// The boot driver may report the same mode or finish restoring the link
// after the WSAA callback. Mutate only the model. The real arm must repair
// the dither bits, never an unqualified MSA, and preserve unrelated bits.
static void panelResume() {
    const bool late = opt.count("late");
    const uint32_t wanted = sim().args.count("-xegfx_nodither") ? 0x41800140 : 0x41800150;
    if (late) {
        step("panel wakes before the eDP stream is ready");
        to(1);
        hw().r(0x60410) = 0x21;
    }
    hw().r(0x70030) = 0x41000040;
    if (late) {
        to(2);
        if (G(0x70030) != 0x41000040) fault("wrote PIPE_MISC for an incompatible MSA");
        if (opt.count("exhaust")) {
            // Keep the incompatible link for all three arm opportunities.
            use();
            if (G(0x70030) != 0x41000040) fault("changed an incompatible stream");
            hw().r(0x60410) = 1;
            use();
            if (G(0x70030) != 0x41000040) fault("unbounded colour retries");
            wsaa(kIOWSAA_Sleep);
            wsaa(kIOWSAA_Accelerated);
        }
        hw().r(0x60410) = 1;
        step("first valid flip after stream recovery");
        if (!flip(0x14000000, 7680)) fault("first flip rejected");
        idle(20);
    } else {
        step("IOGraphics repeats the current mode after a reset");
        IODisplayModeID id; IOIndex depth;
        if (fb->getCurrentDisplayMode(&id, &depth) || fb->setDisplayMode(id, depth))
            fault("repeated mode rejected");
    }
    if (G(0x70030) != wanted) fault(str("PIPE_MISC %08x after recovery, expected %08x", G(0x70030), wanted));
}

static void pacedPanel() {
    const auto arm = [](uint32_t address, uint32_t pitch=7680) {
        auto *fn = OSSymbol::withCStringNoCopy("xgScanoutFlip");
        const auto r = fb->callPlatformFunction(fn,false,(void *)uintptr_t(address),
                                                (void *)uintptr_t(pitch),(void *)1,nullptr);
        fn->release();
        return r;
    };
    const auto check = [](uint32_t address, uint32_t expected) {
        auto *fn = OSSymbol::withCStringNoCopy("xgWaitPlane60");
        uint32_t status = 0;
        auto r = fb->callPlatformFunction(fn,false,(void *)uintptr_t(address),(void *)7680,&status,nullptr);
        fn->release();
        if (status != expected || (expected ? r != kIOReturnSuccess : r != kIOReturnUnsupported))
            fault(str("wait status %u (0x%x), wanted %u",status,r,expected));
        if (expected == 1 && G(0x701ac) != address) fault("retired an unlatched frame");
        if (parked.key || !locks().held.empty()) fault("leaked wait or lock");
    };
    constexpr uint32_t a = 0x10000000, b = 0x14000000;
    if (opt.count("decline")) { check(G(0x7019c),0); return; }
    step("paced arm with invalid pitch and end of aperture");
    if (arm(a,7616) != kIOReturnBadArgument || arm(0xfffc0000) != kIOReturnBadArgument)
        fault("invalid scanout range accepted");
    if (G(0x7019c) != b) fault("invalid arm reached the plane");
    hw().interruptA = true;
    step("immediate presentation");
    check(b,1);
    step("a repeated surface still needs a refresh after arming");
    const uint32_t prevFrame = G(0x70040);
    if (arm(b)) fault("repeated arm refused");
    parked.race = [] { if (hw().irqA) hw().irqA(); };
    check(b,1);
    if (G(0x70040) == prevFrame) fault("repeated surface retired in the old refresh");
    parked.race = nullptr;
    step("regular vblank");
    if (arm(a)) fault("valid arm refused");
    const uint64_t start = sim().ns;
    check(a,1);
    if (sim().ns-start > 17000000) fault("wait missed the interrupt");
    step("IRQ between read and registration");
    if (arm(b)) fault("second arm refused");
    parked.race = [] { hw().frame(); };
    const uint64_t before = sim().ns;
    check(b,1);
    if (sim().ns-before > 100000) fault("check-to-sleep race lost a frame");
    step("early pulse without a latch");
    if (arm(a)) fault("third arm refused");
    parked.race = [] { if (hw().irqA) hw().irqA(); };
    check(a,1);
    step("missing interrupt, hardware still latches");
    hw().interruptA = false;
    if (arm(b)) fault("fourth arm refused");
    const uint64_t lost = sim().ns;
    check(b,1);
    if (sim().ns-lost < 18000000 || sim().ns-lost > 19000000) fault("IRQ timeout outside budget");
    step("self refresh and FBC must preserve their controls");
    for (const uint32_t reg : {0x60800u,0x60900u,0x43208u}) {
        const auto old = G(reg);
        hw().r(reg) = old | 0x80000000;
        check(b,0);
        if (G(reg) != (old|0x80000000)) fault("changed power policy");
        hw().r(reg) = old;
    }
    step("WindowServer blank while waiting");
    hw().interruptA = true;
    if (arm(a)) fault("fifth arm refused");
    parked.race = [] { wsaa(kIOWSAA_Sleep); };
    check(a,2);
    wsaa(kIOWSAA_Accelerated);
    idle(20);
    step("power hold cancels the pending worker, resume permits another");
    if (arm(b)) fault("power test arm refused");
    parked.race = [] { to(1,0); };
    check(b,2);
    to(2);
    if (arm(a)) fault("arm refused after sleep");
    check(a,1);
    step("stuck plane cannot be reported as live");
    hw().holdA = true;
    if (arm(b)) fault("sixth arm refused");
    const uint64_t stuck = sim().ns;
    check(b,3);
    if (sim().ns-stuck > 54000000 || G(0x701ac) == b) fault("stuck wait exceeded budget or lied");
    hw().holdA = false;
    idle(20);
    check(b,1);
    step("two returns to a stalled firmware plane");
    hw().holdA = true;
    if (flip(0,0) || flip(0,0)) fault("reported home while the old front is still being scanned");
    hw().holdA = false;
    idle(20);
    if (!flip(0,0)) fault("home still refused after the plane recovered");
    const auto telemetry = sysctlText("xefb_visual");
    if (telemetry.find("wait60: immediate=2 edge=5 late=1 stopped=2 timeout=1 bypass=3") == std::string::npos)
        fault("unexpected counters: " + telemetry.substr(telemetry.find("wait60:") == std::string::npos ? 0 : telemetry.find("wait60:")));
    use();
    picture();
}

#ifdef XIFB_TEST_SWAP
#include "panel_worker.h"
#endif

int main(int argc, char **argv) {
    std::string what = argc > 2 ? argv[2] : ""; for (auto &m : machines()) if (argc > 1 && !strcmp(argv[1], m.name)) M = &m;
    if (!M) { printf("sim <machine> <scenario> [-v] [boot-arg=value]\n"); return 2; }
    sim().args["xegfxboot"] = 1;
    for (int i = 3; i < argc; i++) {
        std::string a = argv[i]; const size_t e = a.find('=');
        if (a == "-v") sim().trace = true; else if (a[0] == '+') opt[a.substr(1, e - 1)] = (int)strtol(a.c_str() + e + 1, nullptr, 0);
        else sim().args[a.substr(0, e)] = e == std::string::npos ? 1 : strtol(a.c_str() + e + 1, nullptr, 0);
    }
    boot(); mapped(0x10000000, 0x3000000); mapped(0x14000000, 0x3000000); step("in use"); use(); picture();
    step("a picture in X tiles"); { const bool took = flip(0x10000000, (M->w * 4 + 511) / 512 * 512, true); idle(40); if (took != (M->ver == 12)) fault(took ? "X tiles are taken on a display that cannot read them" : "X tiles are refused"); picture(); use(); picture(); }
    if (what == "pace60") pacedPanel();
#ifdef XIFB_TEST_SWAP
    else if (what == "worker60") Worker::exercise();
#endif
    else if (what == "panelresume") panelResume();
    else if (what == "mirror") mirror();
    else if (what == "hdmi") hdmi();
    else if (what == "ddc") ddc();
    else if (what == "modes") modes();
    else if (what == "light") light();
    else if (what == "panel") { for (int i = 0; i < 2; i++) { step("panel test"); const auto was = settings(); if (const int e = sysctlSet("xefb_panel_test", 2)) fault(str("the panel test is refused: %d", e)); idle(5000); picture(); same(was, settings()); use(); picture(); } }
    else if (what == "sleep") for (int i = 1; i <= 2; i++) { sleepOnce(DISPLAY, str("display sleep %d", i)); sleepOnce(KEEPS, str("sleep with the power kept %d", i)); sleepOnce(DARK, str("sleep with a dark wake %d", i)); }
    else if (what == "s3") for (int i = 1; i <= 2; i++) { sleepOnce(S3, str("S3 %d", i)); sleepOnce(DISPLAY, str("display sleep after S3 %d", i)); }
    else if (what != "start") { printf("no scenario %s\n", what.c_str()); return 2; }
    if (what=="sleep" && fb->sleepAllowed &&
        (!fb->getProperty("XeFBSleepDown") || !fb->getProperty("XeFBSleepUp")))
        fault("PM registration did not reach sleep snapshots");
    for (uint32_t o : hw().odd) fault(str("register %05x is not in the model", o));
    for (auto &f : sim().faults) printf("  %s\n", f.c_str());
    printf("%s %s %s: %zu faults, %u frames, %lu trainings, %.1f s\n", sim().faults.empty() ? "ok  " : "FAIL", M->name, what.c_str(), sim().faults.size(), hw().frames, hw().trainings, sim().ns / 1e9);
    return !sim().faults.empty();
}
