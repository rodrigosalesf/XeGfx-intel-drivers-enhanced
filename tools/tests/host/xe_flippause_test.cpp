// The wait for a flip, on a display that only exists here: how often it wakes, how long it spins, and when it notices the frame.
#include "xe_flippause.h"
#include "../../../kexts/XeGfxIntelFB/xifb_pacing.h"
#include <stdio.h>
#include <string.h>
static bool gNew;                                            // false: as in 0.3.1
struct Disp {
    unsigned active, total, lineNs; double now, latch;       // ns; latch: when the armed address goes live
    unsigned stuck = 0;                                      // not 0: the line counter stands at this line (panel in self refresh)
    unsigned wakes = 0; double spun = 0; double jitter = 0;  // jitter: how late a timer fires, as a part of its interval
    double frame() const { return (double)total * lineNs; }
    unsigned line() { return stuck ? stuck : (unsigned)((unsigned long long)(now / lineNs) % total); }
    void arm(unsigned at) { now = 5 * frame() + (double)at * lineNs + 1; const double f = 5 * frame(), v = f + (double)active * lineNs; latch = now < v ? v : v + frame(); }
    bool live() { return now >= latch; }
    void delay(unsigned us) { now += us * 1e3; spun += us; }
    void sleep(uint32_t us) { now += us * 1e3 * (1 + jitter); wakes++; }
};
static void waitVblank(Disp &d)                              // nvXeWaitVblank
{
    unsigned last = 0;
    for (;;) {
        const unsigned l = d.line();
        if (l >= d.active || l < last) return;
        last = l;
        const uint64_t left = (uint64_t)(d.active - l) * d.lineNs / 1000;
        if (left > 250) d.sleep((uint32_t)((left - 120) * 7 / 8)); else d.delay(5);
    }
}
static void flip(Disp &d)                                    // the end of nvXeFlipFrame
{
    unsigned s, t; bool live = gNew && xe_flippause(d, d.active, d.total, d.lineNs, s, t);
    if (!live) waitVblank(d);
    for (unsigned i = 0; !live && i < 100 && !(live = d.live()); i++) d.delay(20);
    for (unsigned i = 0; i < 50 && !live; i++) { d.sleep(1000); live = d.live(); }
}
static int bad;
static void run(const char *what, unsigned total, unsigned from, unsigned to, double jitter)
{
    unsigned wakes = 0; double spun = 0, after = 0;
    for (unsigned at = from; at < to; at++) {
        Disp d{1080, total, 7280, 0, 0}; d.jitter = jitter; d.arm(at); flip(d);
        if (!d.live()) { printf("BAD %s: line %u never went live\n", what, at); bad = 1; return; }
        if (d.wakes > wakes) wakes = d.wakes;
        if (d.spun > spun) spun = d.spun;
        if (d.now - d.latch > after) after = d.now - d.latch;
    }
    const bool ok = wakes <= 4 && spun <= 500 && after <= 1.2e6;
    printf("%s %s: at most %u wakeups, %.0f us of spinning, seen %.2f ms after it went live\n", ok ? "ok " : "BAD", what, wakes, spun, after / 1e6);
    bad |= !ok;
}
static void eq(const char *w, unsigned a, unsigned b) { printf("%s %s: %u\n", a == b ? "ok " : "BAD", w, a); bad |= a != b; }
// Deliberately resume the arm worker *after* the hardware latched the
// target. The older algorithm sees an active line and waits a second time.
// This comparison measures requested virtual time, excluding real IRQ,
// scheduling and MMIO costs. It says nothing about the frequency of preemption.
static void afterLatch() {
    using namespace XifbPacing;
    struct Observe {
        Disp &d;
        unsigned sequence() { return 0; }
        Sample sample() { return d.live() ? Sample::Live : Sample::Pending; }
        bool park(uint32_t, uint64_t) { bad = 1; return false; }
        void delay() { d.delay(20); }
    };
    double worst = 0;
    for (unsigned line = 0; line < 1080; ++line) {
        Disp d{1080, 1132, 14721, 0, 0};
        d.arm(1079);
        d.now = 6 * d.frame() + line * d.lineNs + 1;
        const double start = d.now;
        Observe io{d};
        if (wait(io, 18000000) != Result::Immediate || d.now != start) bad = 1;
        flip(d);
        if (d.now - start > worst) worst = d.now - start;
    }
    if (worst < 15000000 || worst > 17000000) bad = 1;
    printf("46a3 after latch, 1080 lines: legacy max %.3f ms, event path 0 extra simulated waits\n", worst/1e6);
}
int main(int c, char **v)
{
    gNew = !(c > 1 && !strcmp(v[1], "old"));
    if (gNew) afterLatch();
    const double J[] = { 0, 0.06, 0.125 };
    // the 120 Hz panel of the G15: every slower rate is the same picture with a longer vblank. 24 is a rate it does not have, for the loop
    const struct { unsigned hz, total; } R[] = { { 120, 1144 }, { 90, 1526 }, { 60, 2288 }, { 48, 2860 }, { 24, 5720 } };
    for (double j : J) {
        printf("timers up to %.1f %% late\n", j * 100);
        for (const auto &r : R) {
            char w[64];
            snprintf(w, sizeof w, "%u Hz, armed in the picture", r.hz); run(w, r.total, 0, 1080, j);
            snprintf(w, sizeof w, "%u Hz, armed in the vblank", r.hz); run(w, r.total, 1080, r.total, j);
        }
    }
    double worst = 0;                                        // the counter stands still in the vblank and the frame lands when it wants
    for (int us = 0; us < 16000; us += 50) {
        Disp d{1080, 2288, 7280, 0, 0}; d.stuck = 1500; d.latch = us * 1e3; flip(d);
        if (!d.live()) { puts("BAD counter standing still: never went live"); bad = 1; }
        if (d.now - d.latch > worst) worst = d.now - d.latch;
    }
    printf("%s counter standing still in the vblank: seen %.2f ms after it went live\n", worst <= 1.2e6 ? "ok " : "BAD", worst / 1e6); bad |= worst > 1.2e6;
    eq("in the picture: no sleep", xe_flippause_us(1079, 1080, 2288, 7280), 0);
    eq("a line past the end (a register read as garbage): no sleep", xe_flippause_us(0xfffff, 1080, 2288, 7280), 0);
    eq("no height in the high half: no sleep", xe_flippause_us(1500, 1080, 1, 7280), 0);
    eq("time per line not known yet: no sleep", xe_flippause_us(1500, 1080, 2288, 0), 0);
    eq("never past 50 ms", xe_flippause_us(1080, 1080, 60000, 7280), (50000 - 120) * 7 / 8);
    return bad;
}
