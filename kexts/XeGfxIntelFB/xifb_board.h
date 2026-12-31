// SPDX-License-Identifier: BSD-2-Clause AND MIT
// Keep GPU generation, the opt-in panel profile and physical DDC wiring
// independent. A matching panel never gives permission to access a port.
#pragma once
#include "../../aci/aci_target.h"
#include "xifb_display.h"
#include "xifb_visual.h"
#include "xefb_hdmi_acer.h"

namespace XifbBoard {
inline xifb_visual::PanelInfo panel(uint16_t vendor,uint16_t device,const uint8_t *edid,size_t length) {
    static constexpr xifb_visual::PanelRule innolux={0x0dae,0x15f5,6,5,"N156HGA-EA3"};
    return xifb_visual::parseEdid(edid,length,aci_target(vendor,device) ? &innolux : nullptr);
}

// Independent of whether the extra port is wired or its VBT is readable.
inline bool pace60(uint16_t vendor,uint16_t device,uint16_t subvendor,uint16_t subsystem) {
    return aci_target(vendor,device) && subvendor==0x1025 && subsystem==0x1616;
}

inline bool ddc(uint16_t vendor,uint16_t device,uint16_t subvendor,uint16_t subsystem) {
    return XifbDisplay::version(vendor,device)==13 &&
           XeHDMI::Acer::board(vendor,device,subvendor,subsystem);
}

// Called only after ddc(), explicit request and a validated VBT copy.
inline XeHDMI::Route wiring(const uint8_t *vbt, size_t length) {
    return XeHDMI::Acer::wiring(vbt,length);
}
}
