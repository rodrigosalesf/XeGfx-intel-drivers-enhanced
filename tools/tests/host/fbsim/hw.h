// A display engine of version 12 or 13 with its eDP panel, as much of it as kexts/XeGfxIntelFB uses: power wells, the two clocks'
// PLLs, DBUF, the port and its PHY, transcoder, pipe, plane, scaler, cursor, power sequencer, backlight PWM, AUX channel, and a panel
// that trains, sleeps and forgets. Registers of a well that is off read and write nothing and come back empty, S3 empties all of
// them, and what the hardware forbids is a fault. Not a copy of any code: the rules are those of Intel's public manuals (Tiger
// Lake and Alder Lake volumes 2 and 12) and of what the testers' machines sent. machines.h holds their values.
#pragma once
#include "kernel.h"
#include "hdmi.h"

struct Machine {
    const char *name; uint16_t dev; int ver;                             // display version
    unsigned w, h, ht, vt, pclk, lanes;                                  // pclk in Hz
    const char *maker; uint16_t product; unsigned mmW, mmH, hzMin, hzMax; // for the EDID; hzMax 0: no range in it
    std::vector<std::pair<uint32_t, uint32_t>> regs;                     // what its firmware leaves
    std::map<uint32_t, uint8_t> dpcd; int coding; bool cmtg;             // coding: 1 reads back 0 at DPCD 108, 2 that and trains whatever is written there; the firmware runs the CMTG
};

struct Hw {
    HdmiWire hdmi;
    std::function<void()> irqA;
    bool interruptA=false, holdA=false;
    bool mirror=false, stopStuck=false, freezeB=false, latchStuck=false;
    uint64_t bAt=0;
    uint32_t ignoreWrite=0, unplugAt=0;
    std::vector<uint32_t> touched;
    const Machine *m = nullptr; std::vector<uint8_t> store; uint8_t *bar = nullptr; uint32_t *R = nullptr;
    struct Ev { uint64_t at; std::function<void()> f; }; std::vector<Ev> evs;
    std::set<uint32_t> odd;                                              // registers nobody described
    std::map<uint32_t, uint32_t> fw;                                     // as the firmware left them
    // panel
    std::map<uint32_t, uint8_t> dpcd; std::vector<uint8_t> edid; uint8_t i2cAt = 0; bool lit = false; uint64_t litAt = 0, darkAt = 0;
    bool cr = false, eq = false; unsigned long auxN = 0, trainings = 0;
    // scanning
    uint64_t frameAt = 0; uint32_t frames = 0; unsigned still = 0; uint32_t live = 0, curLive = 0; bool psrOn = false;
    static constexpr uint32_t REQ = 0xAAAAAAAAu;

    uint32_t &r(uint32_t o) { return R[o / 4]; }
    bool v13() const { return m->ver == 13; }
    void later(uint64_t us, std::function<void()> f) { evs.push_back({ sim().ns + us * 1000, std::move(f) }); }

    // --- wells. PWR_WELL_CTL1 (firmware) and 2 (driver): request at bit 2i+1, state at 2i, the same state in both ---
    bool well(int i) { return i < 0 || (r(0x45404) >> (2 * i) & 1); }
    static bool in(uint32_t o, uint32_t a, uint32_t b) { return o >= a && o < b; }
    // the well a register needs: -1 for the part that is always on (south display, clocks, PHYs, wells, DBUF: a
    // Raptor Lake-S read 0060c000 there in DC9)
    int needs(uint32_t o) {
        const bool trans = in(o, 0x60000, 0x61000) || in(o, 0x64000, 0x64100) || in(o, 0x70000, 0x70010) || o == 0x70040 || o == 0x70044 || o == 0x420c0 || o == 0x46520 || o == 0x4654c;
        const bool pipe = in(o, 0x70010, 0x71000) || in(o, 0x68100, 0x68300) || in(o, 0x4a400, 0x4a500) || in(o, 0x49000, 0x49100) || o == 0x45270 || in(o, 0x44400, 0x44410);
        if (trans && o != 0x70040 && o != 0x70044) return 0;
        if (pipe || trans) return v13() ? 5 : 0;
        static const uint32_t other[3] = { 0x61000, 0x62000, 0x63000 };
        for (int i = 0; i < 3; i++) if (in(o, other[i], other[i] + 0x1000) || in(o, other[i] + 0x10000, other[i] + 0x11000)) return v13() ? 6 + i : 2 + i;
        return -1;
    }
    void wellLost(int i) {
        for (uint32_t o = 0x42000; o < 0x74000; o += 4) if (needs(o) == i) r(o) = 0;
        if (i == (v13() ? 5 : 0)) { live = curLive = 0; r(0x7003c) = 0xb1034602; r(0x70028) = 0xa0f; }   // the reset values a Raptor Lake-S came back with
    }
    void wells() {
        const uint32_t want = (r(0x45400) | r(0x45404)) & REQ;
        for (int i = 0; i < 16; i++) {
            const uint32_t st = 1u << (2 * i); const bool on = r(0x45404) & st, w = want & (st << 1);
            if (w == on) continue;
            if (w && (r(0x45504) & 8)) fault(str("power well %d is asked for in DC9", i));
            if (w && i && !well(0)) fault(str("power well %d is asked for with power well 1 off", i));
            if (!w && !i) {
                if (r(0x45404) & 0x55555554u) fault(str("power well 1 is turned off with others on (%08x)", r(0x45404)));
                if ((r(0x45440) | r(0x45444) | r(0x45450) | r(0x45454)) & 2) fault("power well 1 is turned off with port A's or AUX A's on");
                if (r(0x46070) >> 30) fault("power well 1 is turned off with the CDCLK PLL on");
                if (dbufOn()) fault("power well 1 is turned off with the DBUF on");
            }
            if (!w && running() && (!i || (v13() && i == 5))) fault(str("power well %d is turned off with the pipe running", i));
            later(w ? 25 : 5, [this, i, st] {
                const bool now = ((r(0x45400) | r(0x45404)) & (st << 1)); if (now == !!(r(0x45404) & st)) return;
                for (uint32_t c : { 0x45400u, 0x45404u }) r(c) = now ? r(c) | st : r(c) & ~st;
                if (now) later(5, [this, i] { r(0x42000) |= 1u << (26 - i); }); else { r(0x42000) &= ~(1u << (26 - i)); wellLost(i); }
            });
        }
    }
    void ioWells(uint32_t c1, uint32_t c2) {
        later(10, [this, c1, c2] { const uint32_t st = ((r(c1) | r(c2)) & REQ) >> 1; r(c1) = (r(c1) & REQ) | st; r(c2) = (r(c2) & REQ) | st; });
        if (((r(c1) | r(c2)) & 2) && !well(0)) fault("port A's IO well is asked for with power well 1 off");
    }
    bool dbufOn() { for (uint32_t d : { 0x45008u, 0x44fe8u, 0x44300u, 0x44304u }) if (r(d) >> 30 & 1) return true; return false; }

    // --- clocks, port, pipe ---
    int pll() { return r(0x164280) & 3; }
    static uint32_t cfg(int i, int k) { return (i ? 0x16428c : 0x164284) + 4 * k; }
    bool pllGood(int i) { return i < 2 && (r(0x46010 + 4 * i) >> 30 & 1) && r(cfg(i, 0)) == cfgWant[0] && r(cfg(i, 1)) == cfgWant[1]; }
    uint32_t cfgWant[2] = {};
    bool portClock() { return pllGood(pll()) && !(r(0x164280) & (1u << 10)); }
    bool portOn() { return r(0x64000) >> 31; }
    bool running() { return r(0x70008) >> 30 & 1; }
    // frames go out: the transcoder has clock, port and function, and is not waiting for a timing generator that is off
    bool scans() {
        return running() && well(0) && portClock() && portOn() && (r(0x46140) >> 28) == 1 && (r(0x60400) >> 31) &&
               (!(r(0x60404) & 8) || (r(0x6fa88) >> 31));
    }
    uint64_t frameNs() {
        const uint64_t ht = (r(0x60000) >> 16) + 1, vt = (r(0x6000c) >> 16) + 1; return ht * vt * 1000000000ull / m->pclk;
    }
    void frame() {                                                       // the start of a frame: what was armed is now shown
        frames++; frameAt = sim().ns; r(0x70040) = frames;
        if (!holdA) { live = r(0x7019c); r(0x701ac) = live; }
        curLive = r(0x70084); r(0x700ac) = curLive;
        if (interruptA && irqA) irqA();
        still++;
        const bool can = (r(0x60800) >> 31) && (dpcd[0x170] & 1) && lit && dpcd[0x600] == 1;
        if (can && still > (r(0x60800) & 15) && !psrOn) { psrOn = true; r(0x60840) = 2u << 29; }
    }
    void wake() { still = 0; if (psrOn) { psrOn = false; r(0x60840) = 0; frameAt = sim().ns; } }
    void advance() {
        static bool busy = false; if (busy || !m) return; busy = true;
        for (size_t i = 0; i < evs.size();) if (evs[i].at <= sim().ns) { auto f = std::move(evs[i].f); evs.erase(evs.begin() + (long)i); f(); } else i++;
        if (mirror && !(r(0x71008)>>30)) r(0x711ac)=0;
        if (mirror && !freezeB && (r(0x71008)>>30)==3 && (r(0x61400)>>31) &&
            (r(0x64100)>>31) && (r(0x45454)&4) && !(r(0x164280)&0x800)) {
            const uint64_t frames=(sim().ns-bAt)/16666667;
            if (frames) {
                bAt+=frames*16666667;
                r(0x71040)+=uint32_t(frames);
                if (!latchStuck) r(0x711ac)=r(0x71180)>>31?r(0x7119c):0;
            }
        }
        if (scans() && !psrOn && well(v13() ? 5 : 0)) {
            const uint64_t f = frameNs(); if (sim().ns - frameAt > 40 * f) frameAt = sim().ns - f;
            while (!psrOn && sim().ns - frameAt >= f) { const uint64_t at = frameAt + f; frame(); frameAt = at; }
            r(0x70000) = (uint32_t)((sim().ns - frameAt) * ((r(0x6000c) >> 16) + 1) / f);
        }
        busy = false;
    }

    // --- panel ---
    bool power() { return r(0xc7204) & 9; }                              // on, or VDD forced
    void pps(uint32_t was) {
        const bool on = r(0xc7204) & 1, before = was & 1;
        if (power() && !lit) {
            if (darkAt && sim().ns - darkAt < 500000000ull) fault(str("the panel is powered %u ms after it was turned off (eDP asks for 500)", (unsigned)((sim().ns - darkAt) / 1000000)));
            lit = true; litAt = sim().ns; sinkReset();
        }
        if (!power() && lit) { lit = false; darkAt = sim().ns; cr = eq = false; if (portOn()) fault("the panel loses its power with the port on"); }
        if (on && !before) { r(0xc7200) = 1u << 31 | 1u << 28 | 9; later(1000, [this] { r(0xc7200) = 1u << 31 | 8; }); }
        if (!on && before) { r(0xc7200) = 1u << 31 | 2u << 28 | 3; later(1000, [this] { r(0xc7200) = 0; }); }
        if ((r(0xc7204) & 4) && !on) fault("the backlight is enabled with the panel off");
    }
    void sinkReset() { dpcd = m->dpcd; for (uint32_t a : { 0x100u, 0x101u, 0x102u, 0x107u, 0x108u, 0x115u, 0x170u, 0x202u, 0x203u, 0x204u, 0x2008u }) dpcd[a] = 0; dpcd[0x600] = 1; }
    // does what the port sends and what the sink was told go together
    void train() {
        const uint32_t tp = r(0x60540); const unsigned pat = tp >> 8 & 7, n = m->lanes, told = dpcd[0x102] & 15;
        const bool sent = portOn() && portClock() && (tp >> 31) && (r(0x64000) >> 1 & 7) == n - 1 && lit && dpcd[0x600] == 1 && phyKept();
        const bool agree = (coding || m->coding == 2) && (dpcd[0x101] & 0x1f) == (m->dpcd.at(0x101) & 0x1f) &&
                           (m->dpcd.at(0x115) ? dpcd[0x115] == m->dpcd.at(0x115) : dpcd[0x100] == m->dpcd.at(0x100));   // an eDP 1.4 panel is told an entry of its table
        if (!sent || !agree) cr = eq = false;
        else if (told == 1 && pat == 0) { cr = true; eq = false; }
        else if (cr && ((told == 2 && pat == 1) || (told == 3 && pat == 4))) { if (!eq) trainings++; eq = true; }
        else if (told == 0 && pat != 3) cr = eq = false;
        const uint8_t l = (uint8_t)((cr ? 1 : 0) | (eq ? 6 : 0));
        dpcd[0x202] = n > 1 ? (uint8_t)(l | l << 4) : l; dpcd[0x203] = n > 2 ? (uint8_t)(l | l << 4) : 0; dpcd[0x204] = eq ? 0x81 : 0x80;
    }
    bool coding = true;                                                  // what was last written to DPCD 108, which some panels do not read back
    bool phyKept() { for (uint32_t o : { 0x162104u, 0x162108u, 0x162120u }) if (fw.count(o) && r(o) != fw[o]) return false; return true; }
    uint8_t dpcdRead(uint32_t a) { if (a >= 0x202 && a <= 0x204) train(); if (a == 0x108 && m->coding) return 0; auto i = dpcd.find(a); return i == dpcd.end() ? 0 : i->second; }
    void dpcdWrite(uint32_t a, uint8_t v) {
        if (a == 0x108) coding = v == 1;
        if (a < 0x100 || (a >= 0x202 && a <= 0x207)) { fault(str("DPCD %05x is read only", a)); return; }
        if (a == 0x2006) { dpcd[a] &= (uint8_t)~v; return; }
        dpcd[a] = v; if (a >= 0x100 && a <= 0x115) train();
    }
    void aux() {
        uint32_t &c = r(0x64010); const unsigned n = c >> 20 & 31; uint8_t q[20], a[20] = {}; unsigned len = 1; auxN++;
        for (unsigned i = 0; i < 20; i++) q[i] = (uint8_t)(r(0x64014 + (i & ~3u)) >> (24 - 8 * (i & 3)));
        if (r(0x45504) & 0xb) fault(str("an AUX transfer while DC states are allowed (DC_STATE_EN %08x)", r(0x45504)));
        const bool ear = (r(0x45444) & 1) && lit && sim().ns - litAt >= 80000000ull;
        c &= ~(1u << 31 | 1u << 30 | 1u << 28 | 1u << 25 | 31u << 20);
        if (!ear) { c |= 1u << 30 | 1u << 28; return; }                  // done, and timed out
        const unsigned cmd = q[0] >> 4, size = n > 3 ? q[3] + 1u : 0; const uint32_t at = (q[0] & 15u) << 16 | q[1] << 8 | q[2];
        if (cmd == 9) { for (unsigned i = 0; i < size; i++) a[1 + i] = dpcdRead(at + i); len += size; }
        else if (cmd == 8) for (unsigned i = 0; i < size; i++) dpcdWrite(at + i, q[4 + i]);
        else if ((cmd & 3) == 0) { if (size) i2cAt = q[4]; }             // I2C over AUX: the EDID's offset
        else if ((cmd & 3) == 1) { for (unsigned i = 0; i < size; i++) a[1 + i] = i2cAt < edid.size() ? edid[i2cAt] : 0xff, i2cAt++; len += size; }
        for (unsigned i = 0; i < 20; i += 4) r(0x64014 + i) = (uint32_t)a[i] << 24 | a[i + 1] << 16 | a[i + 2] << 8 | a[i + 3];
        c |= 1u << 30 | len << 20;
    }

    // --- accesses ---
    uint32_t read(uint32_t o) {
        pass(300);
        if (HdmiWire::handles(o)) return hdmi.read(o);
        // Read-only sleep snapshots: GUC_STATUS, RC_CONTROL, RC_STATE and
        // NDE_RSTWRN_OPT. Their contents do not model GT residency.
        if (o==0xc000 || o==0xa090 || o==0x138104 || o==0x46408) return r(o);
        if (o >= 0x800000) return r(o);
        if (in(o, 0x162600, 0x162700)) return ~0u;                       // a write to all lanes at once: not for reading
        const int w = needs(o);
        if (!well(w) && (o == 0x71008 || o == 0x72008 || o == 0x73008)) return 0;   // "does another pipe run?": with its well off it does not
        if (!well(w)) { fault(str("%05x is read with its power well (%d) off", o, w)); return 0; }
        if (r(0x45504) & 8 && w >= 0) fault(str("%05x is read in DC9", o));
        look(o); return r(o);
    }
    void write(uint32_t o, uint32_t v) {
        pass(200);
        if (HdmiWire::handles(o)) { hdmi.write(o,v); return; }
        if (mirror) {
            touched.push_back(o);
            if (unplugAt==o) { hdmi.connected=false; unplugAt=0; }
            if (ignoreWrite==o && v!=r(o)) { ignoreWrite=0; return; }
        }
        if (o >= 0x800000) { r(o) = v; return; }
        const int w = needs(o);
        if (!well(w)) { fault(str("%05x is written with its power well (%d) off", o, w)); return; }
        look(o); if (in(o, 0x162600, 0x162700)) { r(o + 0x200) = v; return; }
        const uint32_t was = r(o); r(o) = v;
        const bool set = v & ~was & 1u << 31, clr = was & ~v & 1u << 31;
        switch (o) {
        case 0x6c694:
            for (unsigned i=0;i<4;++i) r(0x6c894+0x100*i)=v;
            r(o)=was;
            break;
        case 0x71008:
            if (set && (r(0x46144)!=0x20000000 || r(0x61400)!=0x90030000 ||
                        (r(0x164280)&0x800) || (r(0x45454)&12)!=12)) fault("pipe B before HDMI clocks");
            if (clr && r(0x71180)>>31) fault("pipe B stopped with plane enabled");
            r(o)=(v&~(1u<<30))|(was&(1u<<30));
            later(160,[this,o] {
                if (r(o)>>31) r(o)|=1u<<30;
                else if (!stopStuck) r(o)&=~(1u<<30);
            });
            break;
        case 0x64100:
            if (set && r(0x71008)>>30!=3) fault("buffer B before transcoder");
            if (clr && r(0x71008)>>30) fault("buffer B disabled before transcoder stopped");
            r(o)=(v&~128u)|(was&128);
            if (set) bAt=sim().ns;
            later(500,[this,o] { if (r(o)>>31) r(o)&=~128u; else r(o)|=128; });
            break;
        case 0x45400: case 0x45404: r(o) = (v & REQ) | (was & ~REQ); wells(); break;
        case 0x45440: case 0x45444: r(o) = (v & REQ) | (was & ~REQ); ioWells(0x45440, 0x45444); break;
        case 0x45450: case 0x45454: r(o) = (v & REQ) | (was & ~REQ); ioWells(0x45450, 0x45454); break;
        case 0x42000: case 0x51004: r(o) = was; break;
        case 0x45504:
            if ((v & 8) && (r(0x45404) & 0x55555555u)) fault(str("DC9 with wells on (%08x)", r(0x45404)));
            if ((v & 8) && lit) fault("DC9 with the panel powered");
            if ((v & 3) && !(r(0x80000) || r(0x8f074))) fault("DC5/DC6 allowed without the DMC's program");
            break;
        case 0x45008: case 0x44fe8: case 0x44300: case 0x44304:
            r(o) = (v & ~(1u << 30)) | (was & 1u << 30);
            if (set && !(r(0x46070) >> 30 & 1)) fault("DBUF on without the CDCLK PLL");
            if (clr && (r(0x70180) >> 31) && running()) fault("DBUF off with plane 1 on");
            later(5, [this, o] { r(o) = (r(o) & ~(1u << 30)) | (r(o) >> 31) << 30; });
            break;
        case 0x46070:
            r(o) = (v & ~(1u << 30)) | (was & 1u << 30);
            if (set && !well(0)) fault("the CDCLK PLL is turned on with power well 1 off");
            if (clr && running()) fault("the CDCLK PLL is turned off with the pipe running");
            if ((was >> 31) && !clr && ((was ^ v) & 0xff)) fault("the CDCLK PLL's ratio changes while it runs");
            later(50, [this] { r(0x46070) = (r(0x46070) & ~(1u << 30)) | (r(0x46070) >> 31) << 30; });
            break;
        case 0x46000: if (v != was && running()) fault("CDCLK changes with the pipe on"); break;
        case 0x46010: case 0x46014:
            r(o) = (v & ~(5u << 28 & 1u << 30) & ~(1u << 30 | 1u << 26)) | (was & (1u << 30 | 1u << 26));
            if (set && !(was >> 26 & 1)) fault("the port's PLL is enabled without its power");
            if (clr && ((portOn() && o==0x46010+4*pll()) ||
                (mirror && (r(0x64100)>>31) && o==0x46010+(r(0x164280)&12))))
                fault("the port's PLL is turned off with the port on");
            if ((was & ~v & 1u << 27) && (was >> 30 & 1)) fault("the port's PLL loses its power while locked");
            later(20, [this, o] { uint32_t &c = r(o); c = (c & ~(1u << 26)) | (c >> 27 & 1) << 26; });
            later(60, [this, o] { uint32_t &c = r(o); c = (c & ~(1u << 30)) | (c >> 31 & (c >> 26 & 1)) << 30; });
            break;
        case 0x164284: case 0x164288: if (v != was && r(0x46010) >> 31) fault("the port's PLL is set up while on"); break;
        case 0x16428c: case 0x164290: if (v != was && r(0x46014) >> 31) fault("the port's PLL is set up while on"); break;
        case 0x164280: if ((v & ~was & 1u << 10) && portOn()) fault("the port's clock is gated with the port on"); break;
        case 0x46140: if (v != was && running()) fault("the transcoder's clock changes while it runs"); break;
        case 0x64000:
            if (set) {
                if (!portClock()) fault("the port is turned on without its clock");
                if (!(r(0x45454) & 1)) fault("the port is turned on without its IO well");
                if (!phyKept()) fault("the port is turned on with its PHY not set up");
                later(500, [this] { if (portOn()) r(0x64000) &= ~(1u << 7); });
            } else if (clr) {
                if (running()) fault("the port is turned off with the transcoder on");
                later(16, [this] { if (!portOn()) r(0x64000) |= 1u << 7; });
            }
            r(o) = (v & ~(1u << 7)) | (was & 1u << 7); train(); break;
        case 0x60540: train(); break;
        case 0x60400: if (clr && running()) fault("the transcoder's port function is turned off while it runs"); break;
        case 0x60000: case 0x60004: case 0x60008: case 0x60030: case 0x60034: case 0x60040: case 0x60044:
            if (v != was && running()) fault(str("%05x (timing or M/N) changes with the transcoder on", o)); break;
        case 0x70008:
            r(o) = (v & ~(1u << 30)) | (was & 1u << 30);
            if (set) {
                if (!portClock() || (r(0x46140) >> 28) != 1 || !(r(0x60400) >> 31)) fault("the transcoder is turned on without clock or port function");
                if (!eq) fault("the transcoder is turned on with the link not trained");
                frameAt = sim().ns; later(20, [this] { r(0x70008) |= r(0x70008) >> 1 & 1u << 30; });
            } else if (clr) later(frameNs() / 1000 + 1, [this] { if (!(r(0x70008) >> 31)) r(0x70008) &= ~(1u << 30); });
            break;
        case 0x7019c: case 0x70084: wake(); if (!scans()) { r(o + 0x10 + (o == 0x70084 ? 0x18 : 0)) = v; (o == 0x7019c ? live : curLive) = v; } break;
        case 0x60800: if (clr) wake(); if (set && !eq) fault("self refresh is turned on with the link not trained"); break;
        case 0x60840: case 0x70040: case 0x70000: case 0x701ac: case 0x700ac: r(o) = was; break;
        case 0x70058: r(o) = was & ~v; break;
        case 0xc7200: r(o) = was; break;
        case 0xc7204: pps(was); break;
        case 0xc8250: if (clr && (r(0xc7204) & 4) && r(0xc8258)) fault("the backlight's PWM stops at a level other than 0 with the backlight on"); break;
        case 0xc8258: if (v > r(0xc8254)) fault(str("a backlight duty of %u in a period of %u", v, r(0xc8254))); break;
        case 0x64010: r(o) = v & ~(v & (1u << 30 | 1u << 28 | 1u << 25)); if (v >> 31) aux(); break;
        case 0x138124: if (v >> 31) { pcode(v); r(o) = v & 0x7fffff00u; } break;
        }
    }
    uint32_t lat[2] = {}, sagv = 0;
    void pcode(uint32_t c) {
        const unsigned cmd = c & 0xff; uint32_t &d = r(0x138128);
        if (cmd == 6) d = lat[d & 1]; else if (cmd == 0x23) d = sagv; else if (cmd == 0xe) d = 1; else if (cmd == 0xd) d = 0x100;
    }
    void look(uint32_t o) {
        if (mirror && (o==0x45274 || o==0x64c04 || o==0x4ac80 || o==0x68980 || o==0x68a80 ||
            in(o,0x49128,0x49180) || in(o,0x61000,0x61424) || in(o,0x71000,0x71800) ||
            in(o,0x6c000,0x6cc00))) return;
        static const std::pair<uint32_t, uint32_t> known[] = {
            { 0x43208, 0x4320c },
            { 0x42000, 0x42004 }, { 0x42080, 0x42084 }, { 0x420c0, 0x420c4 }, { 0x4421c, 0x44220 }, { 0x44300, 0x44308 }, { 0x4438c, 0x44390 }, { 0x44400, 0x44410 }, { 0x44fe8, 0x44fec },
            { 0x45000, 0x4500c }, { 0x45130, 0x45148 }, { 0x45270, 0x45274 }, { 0x45400, 0x45410 }, { 0x45440, 0x45448 }, { 0x45450, 0x45458 }, { 0x45504, 0x45508 }, { 0x45520, 0x45524 },
            { 0x46000, 0x46018 }, { 0x46070, 0x46074 }, { 0x46140, 0x46150 }, { 0x46430, 0x46438 }, { 0x46520, 0x46550 }, { 0x49000, 0x49060 }, { 0x4a400, 0x4a490 },
            { 0x51000, 0x51008 }, { 0x60000, 0x60060 }, { 0x6007c, 0x60080 }, { 0x60400, 0x60440 }, { 0x60540, 0x60548 }, { 0x60800, 0x60870 }, { 0x60900, 0x60904 }, { 0x64000, 0x64028 }, { 0x64100, 0x64104 }, { 0x64c00, 0x64c04 },
            { 0x68170, 0x68198 }, { 0x68270, 0x68284 }, { 0x6fa88, 0x6fa8c }, { 0x70000, 0x70060 }, { 0x70080, 0x7008c }, { 0x700ac, 0x700b0 }, { 0x70140, 0x70180 }, { 0x70180, 0x701d0 }, { 0x70240, 0x70280 }, { 0x70280, 0x70284 },
            { 0x71008, 0x7100c }, { 0x72008, 0x7200c }, { 0x73008, 0x7300c }, { 0x80000, 0x90000 }, { 0xc2000, 0xc2004 }, { 0xc2020, 0xc2024 }, { 0xc6200, 0xc6208 }, { 0xc7200, 0xc7210 }, { 0xc8250, 0xc825c }, { 0xc8350, 0xc835c },
            { 0x101000, 0x101040 }, { 0x138124, 0x138130 }, { 0x162000, 0x162900 }, { 0x164280, 0x164294 },
        };
        for (auto &k : known) if (in(o, k.first, k.second)) return;
        if (odd.insert(o).second && sim().trace) printf("%10.3f ms  register %05x is in no table\n", sim().ns / 1e6, o);
    }

    // --- S3: everything off but the memory. What stands after it is what the XPS 13 9320 sent (issues 15 and 39) ---
    void cut() {
        if (lit) { lit = false; darkAt = sim().ns; }
        cr = eq = psrOn = false; coding = false; evs.clear(); live = curLive = 0; const uint32_t raw = r(0xc6204), strap = r(0x51004), dcpr = r(0x46434);
        memset(bar + 0x42000, 0, 0x90000 - 0x42000); memset(bar + 0xc2000, 0, 0x8000); memset(bar + 0x162000, 0, 0x3000);
        r(0x42000) = 0x88000000; r(0x46000) = 0x00800518; r(0x70028) = 0xa0f; r(0x7003c) = 0xb1034602; r(0xc6204) = raw; r(0x51004) = strap; r(0x46434) = dcpr;
        for (uint32_t d : { 0x45008u, 0x44fe8u, 0x44300u, 0x44304u }) if (fw.count(d)) r(d) = fw[d] & ~(3u << 30);
        r(0x164280) = 0x01e07c00; r(0x64c00) = 0x23000000; r(0xc2000) = 0x900; r(0x162014) = 0x12040448; r(0x162028) = 0x0003000a; r(0x1628a0) = 0x50035b7c;   // every port's clock gated, PLL 0 chosen
        r(0x162100) = fw[0x162100] & ~(1u << 31) & ~0xeu; r(0x162104) = 0x81440404; r(0x162120) = 0x000d0280; r(0x64000) = 0x80;
    }
    void boot(const Machine &mm, uint8_t *b) {
        m = &mm; bar = b; R = (uint32_t *)b;
        for (auto &x : m->regs) { if (x.first == 1) lat[0] = x.second; else if (x.first == 2) lat[1] = x.second; else if (x.first == 3) sagv = x.second; else r(x.first) = x.second; }
        for (uint32_t o = 0; o < 0x200000; o += 4) if (r(o)) fw[o] = r(o);
        cfgWant[0] = r(cfg(pll(), 0)); cfgWant[1] = r(cfg(pll(), 1));
        dpcd = m->dpcd; dpcd[0x600] = 1; lit = true; litAt = 0; cr = eq = true; frameAt = sim().ns; train();
    }
};
inline Hw &hw() { static Hw h; return h; }
inline void hwAdvance() { hw().advance(); }
inline uint32_t hwRead(uint32_t o) { return hw().read(o); }
inline void hwWrite(uint32_t o, uint32_t v) { hw().write(o, v); }
