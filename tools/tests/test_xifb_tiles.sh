#!/bin/bash
# X tiles on the panel only on display 12 (kexts/XeGfxIntelFB/intelfb.cpp, the code itself): from display 13 on such a plane goes through i915's DPT.
set -euo pipefail
R="$(cd "$(dirname "$0")/../.." && pwd)"; F="$R/kexts/XeGfxIntelFB/intelfb.cpp"; T=$(mktemp -d); trap 'rm -r "$T"' EXIT
{ echo '#include <cstdint>'; echo '#include <cstdio>'; echo '#include "xifb_display.h"'; echo 'struct D { uint16_t fDevice, fVendor=0x8086;'
  grep -E '^    bool isMtl\(\) const' "$F"; awk '/^    bool isDisplay12\(\) const/{p=1} p{print} p&&/^    }$/{exit}' "$F"; grep -E '^    bool tilesCapable\(\) const' "$F"; echo '};'
  cat <<'C'
int main() {
    const uint16_t yes[] = { 0xa78b, 0xa788, 0xa780, 0x4680, 0x4692, 0x9a49, 0x4c8a }, no[] = { 0x46a6, 0x46a8, 0x46a3, 0x46d0, 0xa7a0, 0xa7a1, 0xa720, 0x7d67, 0x7d55, 0x64a0, 0xe20b, 0x9a01, 0xa78f, 0x4cff, 0x469f, 0xffff };
    int bad = 0;
    for (uint16_t d : yes) if (!D{ d }.tilesCapable()) { printf("ERRO %04x devia aceitar\n", d); bad++; }
    for (uint16_t d : no) if (D{ d }.tilesCapable()) { printf("ERRO %04x devia recusar\n", d); bad++; }
    printf("%s\n", bad ? "FALHOU" : "ok"); return bad != 0;
}
C
} > "$T/t.cpp"
clang++ -std=c++17 -I"$R/kexts/XeGfxIntelFB" -Wall -o "$T/t" "$T/t.cpp"; "$T/t"
grep -q 'isEqualTo("xgScanoutTiles")) return fR && tilesCapable()' "$F" || { echo "FALHOU: xgScanoutTiles nao pergunta"; exit 1; }
awk '/IOReturn scanoutArm\(uint64_t off/{p=1;n=NR} p&&NR<=n+2&&/pitch && x && !tilesCapable\(\)/{ok=1} END{exit !ok}' "$F" || { echo "FALHOU: scanoutArm nao recusa"; exit 1; }
