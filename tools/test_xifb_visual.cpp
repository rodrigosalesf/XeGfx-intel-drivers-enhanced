// host test of kexts/XeGfxIntelFB/xifb_visual.h:
//   clang++ -std=c++17 -Wall -Wextra -Werror -o /tmp/t tools/test_xifb_visual.cpp && /tmp/t
// Also under -fsanitize=address,undefined. No GPU, no registers: the header is pure.
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <initializer_list>
#include "../kexts/XeGfxIntelFB/xifb_board.h"
using namespace xifb_visual;

static xifb_visual::PanelInfo referencePanel(const uint8_t *e, size_t n) {
    return XifbBoard::panel(0x8086,0x46a3,e,n);
}

static int failures;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); if (++failures > 20) return 1; } } while (0)

static void fixChecksum(uint8_t *e) {
    unsigned s = 0; for (unsigned i = 0; i < 127; i++) s += e[i];
    e[127] = (uint8_t)((256 - (s & 0xff)) & 0xff);
}

// The EDID the reference Acer's panel returned on 2026-12-23 (no serial in it). 128 bytes.
static const char kReferenceEdidHex[] =
    "00ffffffffffff000daef515000000000f1b0104952213780228659759548e271e505400000001010101010101010101010101010101"
    "b43b804a71383440503c680058c110000018000000fe004e3135364847412d4541330a20000000fe00434d4e0a202020202020202020"
    "000000fe004e3135364847412d4541330a2000d5";

static bool unhex(const char *h, uint8_t *out, size_t n) {
    for (size_t i = 0; i < n; i++) {
        unsigned v = 0;
        for (int k = 0; k < 2; k++) {
            const char c = h[2 * i + k];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= (unsigned)(c - '0');
            else if (c >= 'a' && c <= 'f') v |= (unsigned)(c - 'a' + 10);
            else return false;
        }
        out[i] = (uint8_t)v;
    }
    return h[2 * n] == 0;
}

int main() {
    uint8_t edid[128];
    CHECK(strlen(kReferenceEdidHex) == 256);
    CHECK(unhex(kReferenceEdidHex, edid, 128));

    // --- reference panel identity ---
    {
        const PanelInfo p = referencePanel(edid, 128);
        CHECK(p.valid && p.checksumOk && p.digital);
        CHECK(p.vendor == 0x0dae && p.product == 0x15f5);
        CHECK(p.bpc == 6 && p.interface == 5);
        CHECK(!strcmp(p.model, "N156HGA-EA3"));
        CHECK(p.reference);
    }
    CHECK(!referencePanel(nullptr, 128).valid);
    CHECK(!referencePanel(edid, 127).valid);
    CHECK(!referencePanel(edid, 0).valid);
    { uint8_t bad[128]; memcpy(bad, edid, 128); bad[0] = 1; CHECK(!referencePanel(bad, 128).valid && !referencePanel(bad, 128).reference); }

    // --- checksum damage: identity is not trusted ---
    { uint8_t bad[128]; memcpy(bad, edid, 128); bad[127] ^= 1; const PanelInfo p = referencePanel(bad, 128);
      CHECK(p.valid && !p.checksumOk && !p.reference); }

    { uint8_t e[128]; memcpy(e, edid, 128); e[19]=3; fixChecksum(e); CHECK(!referencePanel(e, 128).reference); }
    // --- other panels / depths / interfaces are never the reference ---
    { uint8_t e[128]; memcpy(e, edid, 128); e[8] = 0x0a; e[9] = 0xbc; fixChecksum(e); CHECK(!referencePanel(e, 128).reference); }   // Apple mfg
    { uint8_t e[128]; memcpy(e, edid, 128); e[10] ^= 1; fixChecksum(e); CHECK(!referencePanel(e, 128).reference); }
    { uint8_t e[128]; memcpy(e, edid, 128); e[20] = 0xa5; fixChecksum(e);      // 8 bpc
      const PanelInfo p = referencePanel(e, 128); CHECK(p.valid && p.checksumOk && p.bpc == 8 && !p.reference); }
    { uint8_t e[128]; memcpy(e, edid, 128); e[20] = 0xb5; fixChecksum(e); CHECK(referencePanel(e, 128).bpc == 10 && !referencePanel(e, 128).reference); }
    { uint8_t e[128]; memcpy(e, edid, 128); e[20] = 0xc5; fixChecksum(e); CHECK(referencePanel(e, 128).bpc == 12 && !referencePanel(e, 128).reference); }
    { uint8_t e[128]; memcpy(e, edid, 128); e[20] = 0x85; fixChecksum(e); CHECK(referencePanel(e, 128).bpc == 0 && !referencePanel(e, 128).reference); }
    { uint8_t e[128]; memcpy(e, edid, 128); e[20] = 0x93; fixChecksum(e); CHECK(referencePanel(e, 128).interface == 3 && !referencePanel(e, 128).reference); }   // HDMI
    { uint8_t e[128]; memcpy(e, edid, 128); e[20] = 0x15; fixChecksum(e); CHECK(!referencePanel(e, 128).digital && !referencePanel(e, 128).reference); }

    // --- the model descriptors (the panel lists its name twice, at 72 and 108): every two-byte
    //     terminator in both, and a near miss ---
    for (unsigned a = 0; a < 256; a++) for (unsigned b = 0; b < 256; b++) {
        uint8_t e[128]; memcpy(e, edid, 128);
        e[72 + 16] = (uint8_t)a; e[72 + 17] = (uint8_t)b; e[108 + 16] = (uint8_t)a; e[108 + 17] = (uint8_t)b;
        fixChecksum(e);
        const bool accept = (b == 0x20 && (a == 0x0a || a == 0x20)) || (a == 0x20 && b == 0x0a);
        if (referencePanel(e, 128).reference != accept) { std::printf("FAIL tail %02x %02x\n", a, b); return 1; }
    }
    { uint8_t e[128]; memcpy(e, edid, 128); e[72 + 5 + 10] = '4'; e[108 + 5 + 10] = '4'; fixChecksum(e); CHECK(!referencePanel(e, 128).reference); }   // N156HGA-EA4
    { uint8_t e[128]; memcpy(e, edid, 128); for (unsigned o = 54; o <= 108; o += 18) if (e[o + 3] == 0xfe) e[o + 3] = 0xff; fixChecksum(e);
      CHECK(!referencePanel(e, 128).reference); }

    // --- the profiles, from the word the reference Acer's firmware leaves in PIPE_MISC ---
    {
        const uint32_t live = kBootstrapWord;   // 0x01000050, measured
        CHECK(live == 0x01000050u);
        Plan p = planPipeMisc(live, Profile::Spatial);
        CHECK(p.applicable && !p.change && p.target == 0x01000050u);
        p = planPipeMisc(live, Profile::Linux);
        CHECK(p.applicable && p.change && p.target == 0x01000150u);
        p = planPipeMisc(live, Profile::Reference);
        CHECK(p.applicable && p.change && p.target == 0x01800150u && p.mask == 0x0080011cu && p.bits == 0x00800110u);
        p = planPipeMisc(live, Profile::St1);
        CHECK(p.applicable && p.change && p.target == 0x01800154u);
        p = planPipeMisc(live, Profile::Round);
        CHECK(p.applicable && p.change && p.target == 0x01800050u);
        p = planPipeMisc(live, Profile::Off);
        CHECK(!p.applicable && !strcmp(p.why, "off") && p.target == 0);
    }
    // a pipe whose dither the firmware left off, or in another type, is brought to the profile's word
    for (Profile prof : { Profile::Spatial, Profile::Linux, Profile::Reference, Profile::St1, Profile::Round }) {
        const uint32_t want = planPipeMisc(kBootstrapWord, prof).target;
        for (uint32_t live : { 0x01000040u, 0x01000044u, 0x01000048u, 0x0100004cu, 0x01000050u, 0x01000054u,
                               0x01000058u, 0x0100005cu, 0x01000150u, 0x01800150u, 0x01800154u, 0x01800158u }) {
            const Plan p = planPipeMisc(live, prof);
            CHECK(p.applicable);
            // What the managed bits say after the write does not depend on what they said before.
            const uint32_t ditherWord = 0x01000040u | (p.target & (kDitherEnable | kDitherTypeMask | kPixelRoundingTrunc | kHdrModePrecision));
            CHECK((p.target & p.mask) == (want & p.mask));
            CHECK((planPipeMisc(ditherWord, prof).target & p.mask) == (want & p.mask));
            // Everything outside the managed mask is exactly what was there.
            CHECK((p.target & ~p.mask) == (live & ~p.mask));
            CHECK((p.target & p.mask) == p.bits);
            // Idempotent: the planned word plans to itself without a write.
            const Plan again = planPipeMisc(p.target, prof);
            CHECK(again.applicable && !again.change && again.target == p.target);
        }
    }

    // --- refusals: unreadable, YUV, wrong depth, unknown profile ---
    {
        Plan p = planPipeMisc(0xffffffffu, Profile::Reference);
        CHECK(!p.applicable && !strcmp(p.why, "unreadable"));
        p = planPipeMisc(kBootstrapWord | kYuvOutput, Profile::Reference);
        CHECK(!p.applicable && !strcmp(p.why, "not-rgb"));
        p = planPipeMisc(kBootstrapWord | kYuv420Enable, Profile::Reference);
        CHECK(!p.applicable && !strcmp(p.why, "not-rgb"));
        for (uint32_t word : { 0x01000000u, 0x01000010u, 0x01000020u, 0x010000a0u, 0x01000050u ^ kTargetBpc6, 0u }) {
            const Plan q = planPipeMisc(word, Profile::Reference);
            CHECK(!q.applicable && !strcmp(q.why, "not-6bpc"));
        }
        CHECK(!planPipeMisc(kBootstrapWord, static_cast<Profile>(99)).applicable);
    }

    // --- preservation: for every word with a 6 bpc target and no YUV, only mask bits move ---
    {
        uint32_t x = 0x12345678u;
        for (int i = 0; i < 200000; i++) {
            x ^= x << 13; x ^= x >> 17; x ^= x << 5;
            const uint32_t live = (x & ~(kTargetBpcMask | kNotRgbGuard)) | kTargetBpc6;
            for (Profile prof : { Profile::Spatial, Profile::Linux, Profile::Reference, Profile::St1, Profile::Round }) {
                const Plan p = planPipeMisc(live, prof);
                CHECK(p.applicable);
                CHECK((p.target & ~p.mask) == (live & ~p.mask));
                CHECK((p.target & p.mask) == p.bits);
                CHECK((p.target & kTargetBpcMask) == kTargetBpc6);
                CHECK((p.target & kNotRgbGuard) == 0);
                CHECK(planPipeMisc(p.target, prof).target == p.target);
            }
        }
    }

    // --- the transcoder and the MSA must say what the pipe says: DisplayPort SST, 6 bpc ---
    {
        CHECK(transcoderIsDpSst6bpc(0x8a200102u));                 // measured on the reference Acer
        CHECK(!transcoderIsDpSst6bpc(0x0a200102u));                // disabled
        CHECK(!transcoderIsDpSst6bpc(0x8a200102u & ~(3u << 24)));  // HDMI
        CHECK(!transcoderIsDpSst6bpc(0x8b200102u));                // DP MST
        CHECK(!transcoderIsDpSst6bpc(0x8a000102u));                // 8 bpc stream
        CHECK(!transcoderIsDpSst6bpc(0x8a100102u));                // 12 bpc stream
        CHECK(!transcoderIsDpSst6bpc(0xffffffffu));
        CHECK(msaIs6bpc(0x00000001u));                             // measured: 6 bpc + sync clock
        CHECK(!msaIs6bpc(0x00000021u));                            // 8 bpc
        CHECK(!msaIs6bpc(0x00000041u));                            // 10 bpc
        CHECK(!msaIs6bpc(0x00000061u));                            // 12 bpc
    }

    // --- boot-argument profile resolution: one master switch, at most one modifier ---
    {
        Flags f;
        bool conflict = true;
        CHECK(resolveProfile(f, &conflict) == Profile::Off && !conflict);
        f.master = true; CHECK(resolveProfile(f, &conflict) == Profile::Reference && !conflict);
        f.spatial = true; CHECK(resolveProfile(f, &conflict) == Profile::Spatial && !conflict);
        f.linux = true;  CHECK(resolveProfile(f, &conflict) == Profile::Off && conflict);                 // two modifiers: refused
        f.spatial = false; CHECK(resolveProfile(f, &conflict) == Profile::Linux);
        f.linux = false; f.st1 = true; CHECK(resolveProfile(f, &conflict) == Profile::St1);
        f.st1 = false; f.round = true; CHECK(resolveProfile(f, &conflict) == Profile::Round);
        f.master = false; CHECK(resolveProfile(f, &conflict) == Profile::Off && !conflict);              // modifier without master does nothing
        CHECK(!strcmp(profileName(Profile::Reference), "reference") && !strcmp(profileName(Profile::St1), "st1") && !strcmp(profileName(Profile::Off), "off"));
    }

    // --- decode, for the telemetry ---
    {
        const Decoded d = decodePipeMisc(kBootstrapWord);
        CHECK(d.bpc == 6 && d.ditherEnable && d.ditherType == 0 && !d.trunc && !d.precision && !d.hdrYuv);
        const Decoded r = decodePipeMisc(0x01800154u);
        CHECK(r.bpc == 6 && r.ditherEnable && r.ditherType == 1 && r.trunc && r.precision && !r.hdrYuv);
        const Decoded u = decodePipeMisc(0x01000020u);
        CHECK(u.bpc == 10 && !u.ditherEnable);
    }

    if (failures) { std::printf("%d failure(s)\n", failures); return 1; }
    std::printf("ok: xifb_visual policy and reference-panel EDID\n");
    return 0;
}
