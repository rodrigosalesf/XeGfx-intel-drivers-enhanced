// SPDX-License-Identifier: BSD-2-Clause AND MIT
// The only board admitted for the manual DDC experiment. Keep card-specific
// wiring separate from the generic EDID, power and mode code.
// See licenses/XeGfx-HDMI-references.txt.
#pragma once
#include "xefb_hdmi_edid.h"

namespace XeHDMI { namespace Acer {
constexpr bool board(unsigned vendor,unsigned device,unsigned subvendor,unsigned subsystem) {
    return vendor==0x8086 && device==0x46a3 && subvendor==0x1025 && subsystem==0x1616;
}
inline Route wiring(const uint8_t *v,size_t size) {
    // ADL-P/H DDC 3 maps to TC1, not GMBUS pin 3. Require the firmware
    // to explicitly name DDI B and wire 2. Never infer one from the other.
    const Route route=firmwareRoute(v,size,true);
    return route.pin==2 ? route : Route{};
}
} } // namespace XeHDMI::Acer
