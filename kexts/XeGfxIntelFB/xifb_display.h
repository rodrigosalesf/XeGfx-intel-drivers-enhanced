// SPDX-License-Identifier: MIT
// Explicit subset of the i915 PCI inventory in NMIntelFB/display_ids.inc.
// Only integrated display 12 and 13 paths. DG1 and later display engines
// stay on their existing paths. Keep high-byte neighbours out of tile,
// colour and power decisions. tools/tests/host/display_ids.cpp checks all IDs.
#pragma once
#include <stdint.h>

namespace XifbDisplay {
inline unsigned version(uint16_t vendor, uint16_t device) {
    if (vendor!=0x8086) return 0;
    switch (device) {
        case 0x4680: case 0x4682: case 0x4688: case 0x468a: case 0x468b: case 0x4690:
        case 0x4692: case 0x4693: case 0x4c80: case 0x4c8a: case 0x4c8b: case 0x4c8c:
        case 0x4c90: case 0x4c9a: case 0x9a40: case 0x9a49: case 0x9a59: case 0x9a60:
        case 0x9a68: case 0x9a70: case 0x9a78: case 0x9ac0: case 0x9ac9: case 0x9ad9:
        case 0x9af8: case 0xa780: case 0xa781: case 0xa782: case 0xa783: case 0xa788:
        case 0xa789: case 0xa78a: case 0xa78b:
            return 12;
        case 0x4626: case 0x4628: case 0x462a: case 0x46a0: case 0x46a1: case 0x46a2:
        case 0x46a3: case 0x46a6: case 0x46a8: case 0x46aa: case 0x46b0: case 0x46b1:
        case 0x46b2: case 0x46b3: case 0x46c0: case 0x46c1: case 0x46c2: case 0x46c3:
        case 0x46d0: case 0x46d1: case 0x46d2: case 0x46d3: case 0x46d4: case 0xa720:
        case 0xa721: case 0xa7a0: case 0xa7a1: case 0xa7a8: case 0xa7a9: case 0xa7aa:
        case 0xa7ab: case 0xa7ac: case 0xa7ad:
            return 13;
        default: return 0;
    }
}
}
