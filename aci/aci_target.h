// ACI-R1 internal policy. Use the PCI config space or VkPhysicalDeviceProperties,
// never the public IORegistry device-id used for boot matching.
#pragma once
#define XE_ACI_REVISION 1
#define XE_ACI_TAG "enhanced-ACI-R1"
static inline int aci_target(unsigned vendor, unsigned device) {
    return vendor == 0x8086u && device == 0x46a3u;
}
