// Clock floor for late composites. Return the time still allowed after this
// frame, in the same units as now. A gap longer than hold starts a new
// animation. Track even the refused frames until that gap. max 0 = unlimited.
#pragma once
#include <stdint.h>
struct xe_boost_run { uint64_t last, since; int active; };
static inline uint64_t xe_boost_duration(struct xe_boost_run *r, uint64_t now, uint64_t hold, uint64_t max)
{
    if (!r->active || now - r->last > hold) r->since = now;
    r->active = 1;
    r->last = now;
    if (!max) return hold;
    const uint64_t elapsed = now - r->since;
    if (elapsed >= max) return 0;
    return hold < max - elapsed ? hold : max - elapsed;
}
