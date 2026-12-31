// SPDX-License-Identifier: BSD-2-Clause
#pragma once
#include <stdint.h>
#include "../../aci/aci_target.h"

namespace XifbBoard {
// Independent of whether the extra port is wired or its VBT is readable.
inline bool pace60(uint16_t vendor,uint16_t device,uint16_t subvendor,uint16_t subsystem) {
    return aci_target(vendor,device) && subvendor==0x1025 && subsystem==0x1616;
}
} // namespace XifbBoard
