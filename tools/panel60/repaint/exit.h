// SPDX-License-Identifier: BSD-2-Clause
// WindowServer may report both the exiting player and its regular window.
// Do not repaint while the outgoing window or its moving title bar is live.
#ifndef XEGFX_EXIT_H
#define XEGFX_EXIT_H
#include <stdint.h>
#include <stdbool.h>
#include <math.h>

typedef struct {
    int pid;
    bool full, regular, toolbar;
} XeView;
typedef struct {
    int fullOwner, settledOwner;
    uint64_t stableSince;
} XeExit;

enum { XeWidth=1920, XeHeight=1080, XeBandHeight=48, XeSettlingMS=110 };

static inline void xeObserve(XeView *s, int owner, int layer, double alpha,
                             double x, double y, double w, double h) {
    if (owner != s->pid || owner <= 0 || layer != 0 || !(alpha > 0.01 && alpha <= 1) ||
        !isfinite(x) || !isfinite(y) || !isfinite(w) || !isfinite(h) ||
        w <= 0 || h <= 0 || x >= XeWidth || y >= XeHeight || x+w <= 0 || y+h <= 0) return;
    bool wide=fabs(x) <= 1 && fabs(w-XeWidth) <= 1;
    if (wide && fabs(y)<=1 && fabs(h-XeHeight)<=1) s->full=true;
    else if (wide && y>=-1 && y<=64 && h>=16 && h<=64) s->toolbar=true;
    else if (w>=128 && h>=100 && x+w>=64 && y+h>=64 &&
             x<=XeWidth-64 && y<=XeHeight-64) s->regular=true;
}

static inline void xeReset(XeExit *s) {
    s->fullOwner=0;
    s->settledOwner=0;
    s->stableSince=0;
}

// Called only for a bounded series of samples around a change of Space.
// Require the same process on both sides. Any interruption cancels settling.
static inline bool xeReturned(XeExit *s, XeView now, uint64_t ms) {
    if (now.pid<=0 || now.pid!=s->fullOwner) xeReset(s);
    if (now.pid<=0) return false;
    if (now.full) s->fullOwner=now.pid;
    if (now.full || now.toolbar || !now.regular || !s->fullOwner) {
        s->settledOwner=0;
        return false;
    }
    if (s->settledOwner!=now.pid || ms<s->stableSince) {
        s->settledOwner=now.pid;
        s->stableSince=ms;
        return false;
    }
    if (ms-s->stableSince<XeSettlingMS) return false;
    xeReset(s);
    return true;
}
#endif
