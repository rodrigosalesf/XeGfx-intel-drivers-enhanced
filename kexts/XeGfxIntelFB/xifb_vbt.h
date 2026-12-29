// The panel's lowest usable brightness from the firmware's video BIOS table, 0-255, or -1 when the table does not say.
// Plain C on a copied buffer, so it also builds and runs on the host. Layout and rules as i915's intel_bios.c
// (block 40 names the panel, block 43 describes its backlight; the minimum moved to 16 bit fields in version 234).
#pragma once
#include <stdint.h>
#include <stddef.h>
static inline uint32_t xifbLe(const uint8_t *p, int n) { uint32_t v = 0; while (n--) v = v << 8 | p[n]; return v; }
// the table's version, 0 without one; its blocks 40 and 43 with their sizes, 0 for one that is missing
static inline uint32_t xifbVbtFind(const uint8_t *v, size_t n, const uint8_t *&b40, size_t &n40, const uint8_t *&b43, size_t &n43)
{
    b40 = b43 = nullptr; n40 = n43 = 0;
    if (n < 0x30 || v[0] != '$' || v[1] != 'V' || v[2] != 'B' || v[3] != 'T') return 0;
    const size_t bdb = xifbLe(v + 0x1c, 4);
    if (bdb > n || n - bdb < 22) return 0;
    size_t end = bdb + xifbLe(v + bdb + 20, 2); if (end > n) end = n;
    for (size_t o = bdb + xifbLe(v + bdb + 18, 2); o + 3 <= end;) {
        const size_t sz = xifbLe(v + o + 1, 2);
        if (!v[o] || o + 3 + sz > end) break;
        if (v[o] == 40 && !b40) { b40 = v + o + 3; n40 = sz; }
        if (v[o] == 43 && !b43) { b43 = v + o + 3; n43 = sz; }
        o += 3 + sz;
    }
    return xifbLe(v + bdb + 16, 2);
}
// how long, in ms, a panel dimmed over AUX needs from being told who drives it to its registers being good: block 43, in units
// of 10 us from version 239 on, 30 ms before that or without a table (i915's hdr_dpcd_refresh_timeout)
static inline uint32_t xifbVbtAuxWait(const uint8_t *v, size_t n)
{
    const uint8_t *b40, *b43; size_t n40, n43; const uint32_t ver = xifbVbtFind(v, n, b40, n40, b43, n43);
    const size_t at = 1 + 16 * 6 + 16 + 16 + 16 * 4 + 16 * 4 + 16;
    if (ver < 239 || !n40 || b40[0] > 15 || n43 < at + (b40[0] + 1u) * 2) return 30;
    return (xifbLe(b43 + at + b40[0] * 2u, 2) + 99) / 100;
}
static inline int xifbVbtMinBrightness(const uint8_t *v, size_t n)
{
    const uint8_t *b40, *b43; size_t n40, n43; const uint32_t ver = xifbVbtFind(v, n, b40, n40, b43, n43);
    if (!n40 || !n43 || b40[0] > 15 || b43[0] != 6 || n43 < 1 + 16 * 6) return -1;
    const size_t p = b40[0];
    const uint8_t *e = b43 + 1 + p * 6;
    if ((e[0] & 3) != 2) return -1;                              // not a PWM backlight
    if (ver < 234) return e[3];
    const size_t lv = 1 + 16 * 6 + 16 + 16, mn = lv + 16 * 4, bits = mn + 16 * 4;
    if (n43 < mn + (p + 1) * 4 || (ver >= 236 && n43 < bits + p + 1)) return -1;
    uint32_t m = xifbLe(b43 + mn + p * 4, 2);
    if (ver >= 236 ? b43[bits + p] == 16 : xifbLe(b43 + lv + p * 4, 2) > 255) m /= 255;
    return m > 255 ? 255 : (int)m;
}

// eDP link depth in BDB 27, indexed by LFP options (40). The table is a
// fallback for reporting only. It cannot identify a particular physical panel.
// https://github.com/torvalds/linux/blob/7d0a66e4bb9081d75c82ec4957c50034cb0ea449/drivers/gpu/drm/i915/display/intel_bios.c#L1430
static inline uint8_t xifbVbtBpc(const uint8_t *v, size_t n)
{
    if (!v || n < 48 || v[0]!='$' || v[1]!='V' || v[2]!='B' || v[3]!='T') return 0;
    const size_t header=xifbLe(v+22,2), size=xifbLe(v+24,2), b=xifbLe(v+28,4);
    if (header<48 || header>b || size>n || b>size || size-b<22) return 0;
    uint8_t checksum=0;
    for (size_t i=0;i<size;++i) checksum+=v[i];
    if (checksum) return 0;
    const char sig[]="BIOS_DATA_BLOCK";
    for (unsigned i=0;i<sizeof(sig)-1;++i) if (v[b+i]!=(uint8_t)sig[i]) return 0;
    const size_t h=xifbLe(v+b+18,2), end=b+xifbLe(v+b+20,2);
    if (h<22 || end>size || b+h>end) return 0;
    const uint8_t *depth=nullptr;
    unsigned panel=16;
    for (size_t at=b+h;at<end;) {
        if (end-at<3) return 0;
        const unsigned id=v[at];
        const size_t len=xifbLe(v+at+1,2);
        at+=3;
        if (!id || len>end-at) return 0;
        if (id==40) {
            if (panel!=16 || len<1 || v[at]>=16) return 0;
            panel=v[at];
        } else if (id==27) {
            // 16 sets of five little-endian 16-bit power sequencing delays.
            if (depth || len<16*10+4) return 0;
            depth=v+at+16*10;
        }
        at+=len;
    }
    if (!depth || panel==16) return 0;
    const unsigned code=(xifbLe(depth,4)>>(panel*2))&3u;
    return code==3 ? 0 : (uint8_t)(6+2*code);
}
