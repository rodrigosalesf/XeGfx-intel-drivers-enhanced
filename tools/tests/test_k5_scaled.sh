#!/bin/bash
# The plane-scaler answer (AGDC 0x711 type 0x10): byte for byte the same without a scaled picture, and only the eight
# size words changed with one. Runs outside the kernel.
set -euo pipefail
R=$(cd "$(dirname "$0")/../.." && pwd); T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
cat > "$T/t.c" <<'C'
#include <stdio.h>
#include <string.h>
#include "nvrm-agdc-k5.h"
static const uint32_t P[13] = { NVK5_TIMING_TAG, 285550000, 1920, 1968, 2000, 2080, 1080, 1083, 1088, 2288, 60001, 1, 0 };
static int fail; static struct NVAGDCFBExtCap in, a, b;
static void ok(int c, const char *n) { printf("%s %s\n", c ? "ok" : "FAIL", n); if (!c) fail = 1; }
static int ask(struct NVAGDCFBExtCap *out, uint32_t idx, uint32_t sw, uint32_t sh) {
    struct nvk5_head h[2] = { { P, sizeof P, sw, sh }, { P, sizeof P, 0, 0 } }; int why = 0; int32_t i;
    memset(&in, 0, sizeof in); in.fbIndex = idx; in.type = 0x10;
    return nvk5_answer_heads(NVK5_CMD_FBCAPEX, &in, sizeof in, out, sizeof *out, h, 2, &why, &i);
}
static uint32_t w(const struct NVAGDCFBExtCap *c, unsigned o) { uint32_t v; memcpy(&v, c->entry[0] + o, 4); return v; }
int main(void) {
    int why; memset(&in, 0, sizeof in); in.type = 0x10;
    ok(nvk5_answer(NVK5_CMD_FBCAPEX, &in, sizeof in, &a, sizeof a, P, sizeof P, &why) == NVK5_R_CAPS, "one-head answer");
    ok(ask(&b, 0, 0, 0) == NVK5_R_CAPS && !memcmp(&a, &b, sizeof a), "no scaled picture: the same bytes");
    ok(w(&a, 0x24) == 1080 && w(&a, 0x28) == 1920 && w(&a, 0x2c) == 1080 && w(&a, 0x30) == 1920, "and they are the panel's size");
    ok(ask(&b, 0, 1920, 1080) == NVK5_R_CAPS && !memcmp(&a, &b, sizeof a), "the native mode: the same bytes");
    ok(ask(&b, 0, 3840, 2160) == NVK5_R_CAPS, "scaled answer");
    static const unsigned hs[4] = { 0x24, 0x2c, 0x1ac, 0x1b4 }, ws[4] = { 0x28, 0x30, 0x1b0, 0x1b8 }; int s = 1;
    for (int i = 0; i < 4; i++) s &= w(&b, hs[i]) == 2160 && w(&b, ws[i]) == 3840;
    ok(s, "both ranges give the picture's size");
    unsigned d = 0; for (unsigned o = 0; o + 4 <= sizeof a.entry[0]; o += 4) d += w(&a, o) != w(&b, o);
    ok(d == 8 && a.count == b.count && a.type == b.type && a.fbIndex == b.fbIndex, "nothing else changes");
    ok(ask(&b, 0, 3840, 0) == NVK5_R_CAPS && !memcmp(&a, &b, sizeof a), "half a size is no size");
    ok(ask(&b, 1, 3840, 2160) == NVK5_R_CAPS && w(&b, 0x28) == 1920 && b.fbIndex == 1, "the other display keeps its own");
    struct NVAGDCLinkConfig l, m; struct nvk5_head h[1] = { { P, sizeof P, 3840, 2160 } }; int32_t i;
    memset(&l, 0, sizeof l); m = l;
    ok(nvk5_answer(NVK5_CMD_LINKCONFIG, &l, sizeof l, &l, sizeof l, P, sizeof P, &why) == NVK5_R_LINK &&
       nvk5_answer_heads(NVK5_CMD_LINKCONFIG, &m, sizeof m, &m, sizeof m, h, 1, &why, &i) == NVK5_R_LINK && !memcmp(&l, &m, sizeof l), "the link still says the panel's timing");
    return fail;
}
C
clang -O1 -Wall -fsanitize=address,undefined -I"$R/kexts/XeGfxAGDC" "$T/t.c" -o "$T/t" && "$T/t"

# Exercise the real Intel loader, registry scan and vendor dispatch. Supply
# only the OS interfaces on the host. The wire structs and driver stay intact.
sed -E '/^#include (<|"(nvrm_off|AppleGraphicsDeviceControl_re))/d' \
    "$R/kexts/XeGfxAGDC/nvrm-agdc.cpp" > "$T/agdc.inc"
sed -n -e '/^    static bool fbPublished(/,/^    }/p' \
    -e '/^    IOService \*pipeFramebuffer(/,/^    }/p' \
    "$R/kexts/XeGfxAccel/accel/nvrm-accel.cpp" > "$T/publisher.inc"
for san in address,undefined thread; do
    clang++ -std=c++17 -O1 -g -Wall -Wextra -Werror -Wno-unused-function \
        -Wno-unused-parameter -Wno-unused-variable -DNMX_XEGFX -I"$T" \
        -I"$R/kexts/XeGfxAGDC" -fsanitize="$san" -fno-sanitize-recover=all \
        "$R/tools/tests/host/agdc/replies.cpp" -o "$T/agdc"
    "$T/agdc"
    clang++ -std=c++17 -O1 -g -Wall -Wextra -Werror -Wno-unused-function \
        -Wno-unused-parameter -Wno-unused-variable -DNMX_XEGFX -I"$T" \
        -fsanitize="$san" -fno-sanitize-recover=all \
        "$R/tools/tests/host/agdc/accel.cpp" -o "$T/publisher"
    "$T/publisher"
done
