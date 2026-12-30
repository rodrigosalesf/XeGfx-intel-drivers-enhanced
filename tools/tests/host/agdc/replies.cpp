// SPDX-License-Identifier: BSD-2-Clause
#include "registry.h"
#include "agdc.inc"

static int checks, failed;
static void expect(bool ok, const char *name) {
    ++checks;
    if (!ok) { ++failed; fprintf(stderr, "FAIL %s\n", name); }
}
static void intel(IOService &pci, uint32_t vendor = 0x8086) {
    pci.set("vendor-id", new OSData(&vendor, sizeof vendor));
}
static void output(IOService &fb, int idx, unsigned stages, unsigned width) {
    if (idx >= 0) fb.set("IOFBDependentIndex", new OSNumber(idx));
    fb.set("XeFBPipeColour", new OSNumber(stages));
    const uint32_t timing[] = {NVK5_TIMING_TAG, 152840000, width, width+48, width+60, width+330,
                               1080, 1086, 1094, 1132, 60000, 0, 0};
    fb.set("NVRMTiming", new OSData(timing, sizeof timing));
}
static bool attach(NVDAGDCLoader &loader, IOService &pci) {
    gAgdcK5 = 1;
    gAgdcFbcapex = -1;
    if (!loader.start(&pci)) return false;
    gAgdcWant = 1;
    nvdaAgdcWorkBody();
    return gAgdc != nullptr;
}
static int query(unsigned cmd, void *in, unsigned long size, void *out, unsigned long length) {
    return gAgdc->vendor_doDeviceAttribute(cmd, (unsigned long *)in, size, (unsigned long *)out, &length, nullptr);
}
static bool table(NVAGDCGPUCapability &reply, bool advance = true) {
    if (advance) ticks += 1000000001;
    return query(0x980, nullptr, 0, &reply, sizeof reply) == kIOReturnSuccess;
}
static bool colour(unsigned idx, unsigned type, bool alias = true) {
    alignas(8) NVAGDCFBExtCap request{}, reply{};
    request.fbIndex = idx;
    request.type = type;
    auto *out = alias ? &request : &reply;
    int r = query(0x711, &request, sizeof request, out, sizeof reply);
    if (r != kIOReturnSuccess) return false;
    uint32_t sig = 0;
    memcpy(&sig, out->entry[0], 4);
    return out->fbIndex == idx && out->type == type && out->count == 1 &&
           sig == (type == 1 ? 5U : type == 2 ? 0x101001U : 0x100001U);
}
static unsigned link(unsigned idx) {
    alignas(8) NVAGDCLinkConfig request{};
    request.id = idx;
    int r = query(0x921, &request, sizeof request, &request, sizeof request);
    return r == kIOReturnSuccess && request.port == 1 + idx ? request.timing.hActive : 0;
}
static unsigned scaler(unsigned idx) {
    alignas(8) NVAGDCFBExtCap request{};
    request.fbIndex = idx;
    request.type = NVK5_CAP_PLANESCALER;
    if (query(0x711, &request, sizeof request, &request, sizeof request) != kIOReturnSuccess) return 0;
    uint32_t width;
    memcpy(&width, request.entry[0] + 0x28, 4);
    return width;
}
static void testHeads() {
    NVDAGDCLoader loader;
    IOService pci(30), other(31), a(40, &pci), b(41, &pci), foreign(50, &other), next(42, &pci);
    intel(pci); intel(other);
    output(a, 0, 3, 1920); output(b, 1, 4, 2560); output(foreign, 0, 4, 1280); output(next, 1, 2, 1600);
    const uint32_t src[2] = {2880, 1620};
    a.set("XeFBSource", new OSData(src, sizeof src));
    devices = {&a, &b};
    assert(attach(loader, pci));
    NVAGDCGPUCapability caps{};
    expect(table(caps) && caps.maxFramebuffers == 2 && caps.pciDevice == &pci && caps.portMask == 6 &&
           caps.framebuffer[0] == &a && caps.framebuffer[1] == &b, "0x980 maps the two indices");
    expect(colour(0, 1) && colour(0, 2, false) && !colour(0, 4), "panel matrix and gamma only");
    expect(colour(1, 4, false) && !colour(1, 1), "indexed linearization on the second capable framebuffer");
    expect(scaler(0) == 2880 && scaler(1) == 2560 && link(0) == 1920 && link(1) == 2560, "source and link remain per output");
    gAgdcScaled = 0;
    expect(scaler(0) == 1920 && scaler(1) == 2560, "scaled switch restores native answers");
    gAgdcScaled = 1;
    devices = {&foreign, &b, &a};
    expect(table(caps) && caps.framebuffer[0] == &a && caps.framebuffer[1] == &b, "reversed enumeration with another Intel GPU");
    expect(colour(0, 1) && !colour(0, 4), "first global match cannot lend its capabilities to the panel");
    devices = {&b, &a};
    expect(table(caps) && colour(0, 2) && !colour(0, 4) && colour(1, 4), "order independent masks");
    expect(!colour(2, 1) && !colour(UINT32_MAX, 1) && !colour(0, 3) && !colour(1, 32), "unknown indices and types refused");
    gAgdcFbcapex = 0;
    expect(!colour(0, 1) && !colour(1, 4) && scaler(0) == 2880, "explicit zero leaves only scaling");
    gAgdcFbcapex = 1;
    expect(colour(0, 1) && !colour(0, 2) && !colour(1, 1) && !colour(1, 4), "override cannot invent a second output stage");
    gAgdcFbcapex = -1;
    gAgdcK5 = 0;
    expect(!colour(0, 2) && !link(0) && !scaler(0), "K5 off");
    gAgdcK5 = 1;
    alignas(8) NVAGDCFBExtCap x{};
    x.type = 1;
    expect(query(0x711, &x, sizeof x-1, &x, sizeof x) == kIOReturnBadArgument && !x.count, "short input");
    expect(query(0x711, &x, sizeof x, &x, sizeof x-1) == kIOReturnBadArgument && !x.count, "short output");
    devices = {&a, &b};
    a.set("XeFBPipeColour", nullptr);
    expect(!colour(0, 1) && !colour(0, 2), "no hardware declaration");
    a.set("XeFBPipeColour", new OSNumber(3));

    // Force a rescan exactly while the second timing property is being read.
    // The reader must survive the swap, then refuse the obsolete result.
    bool pinned = false, swapped = false;
    b.duringRead = [&](const char *key) {
        if (strcmp(key, "NVRMTiming") || swapped) return;
        swapped = true;
        b.inactive = true;
        devices = {&next, &a};
        expect(table(caps) && caps.framebuffer[1] == &next, "replacement published during a reply");
        pinned = b.refs.load() > 1;
    };
    unsigned stale = link(1);
    expect(swapped && pinned, "old output stays retained across the in-flight read");
    expect(!stale, "retired timing never returned");
    expect(b.refs == 1 && link(1) == 1600 && colour(1, 2) && !colour(1, 4), "only the replacement supplies timing and colour");
    next.inactive = true; devices = {&a};
    expect(!link(1) && !scaler(1) && !colour(1, 2), "detach invalidates queries inside throttle window");
    expect(table(caps, false) && caps.maxFramebuffers == 1 && !caps.framebuffer[1], "detach bypasses throttle");
    expect(table(caps) && next.refs == 1, "retired output released");
    a.inactive = true; devices.clear();
    expect(!table(caps) && !link(0) && !scaler(0) && !colour(0, 1), "empty registry cannot resurrect a boot framebuffer");
    loader.stop(&pci);
    expect(a.refs == 1 && b.refs == 1 && next.refs == 1 && foreign.refs == 1 && pci.refs == 1, "ownership balanced on stop");
}
static void testBoot() {
    NVDAGDCLoader loader;
    IOService gpu(1), outside(2), boot(3, &gpu), alt(4, &outside), peer(5, &gpu);
    intel(gpu); intel(outside);
    output(boot, -1, 7, 1920); output(alt, 0, 1, 1280); output(peer, -1, 1, 2560);
    devices = {&alt, &boot};
    NVAGDCGPUCapability c{};
    assert(attach(loader, gpu));
    expect(table(c) && c.pciDevice == &gpu && c.maxFramebuffers == 1 && c.framebuffer[0] == &boot &&
           link(0) == 1920 && colour(0, 2) && !colour(1, 2), "Acer unindexed boot display belongs to the loader PCI device");
    peer.set("IOFBDependentIndex", new OSNumber(1));
    devices = {&peer, &boot};
    expect(table(c) && c.maxFramebuffers == 2 && c.framebuffer[0] == &boot && c.framebuffer[1] == &peer &&
           link(1) == 2560 && colour(1, 1) && !colour(1, 2), "unindexed panel and indexed hotplug");
    peer.set("IOFBDependentIndex", new OSNumber(0));
    expect(!table(c) && !colour(0, 1), "explicit zero and implicit zero collide");
    peer.set("IOFBDependentIndex", nullptr);
    devices = {&boot, &peer};
    expect(!table(c) && !colour(0, 1) && !link(0), "two unindexed devices are ambiguous");
    devices = {&boot};
    expect(table(c) && link(0) == 1920, "unique unindexed panel restored");
    boot.set("IOFBDependentIndex", new OSNumber(1ull << 32));
    expect(!table(c) && !link(0), "a wide index may not wrap into slot zero");
    boot.set("IOFBDependentIndex", new OSNumber(0));
    peer.set("IOFBDependentIndex", new OSNumber(0));
    devices = {&boot, &peer};
    expect(!table(c) && !colour(0, 1), "duplicate zero is not chosen by enumeration order");
    peer.set("IOFBDependentIndex", new OSNumber(2));
    expect(table(c) && c.maxFramebuffers == 1 && !link(2) && !colour(2, 1), "no renumbering over gaps");
    loader.stop(&gpu);
    expect(boot.refs == 1 && alt.refs == 1 && peer.refs == 1, "no unindexed fallback leak");
    devices = {&boot};
    intel(gpu, 0x1234);
    expect(!attach(loader, gpu), "unknown PCI vendor refused");
    loader.stop(&gpu);
    devices.clear();
}
static void testPublication() {
    NVDAGDCLoader loader;
    IOService gpu(5), panel(1, &gpu), second(2, &gpu), spare(3, &gpu), replacement(4, &gpu);
    intel(gpu);
    output(panel, 0, 1, 1920); output(second, 1, 4, 2560);
    output(spare, 1, 2, 3840); output(replacement, 0, 2, 1280);
    devices = {&second, &panel};
    assert(attach(loader, gpu));
    NVAGDCGPUCapability c{};
    expect(table(c), "initial map");
    noIterator = true;
    expect(table(c) && c.framebuffer[1] == &second && colour(0, 1), "transient iterator failure preserves live outputs");
    noIterator = false;
    bool sawComplete = false;
    duringScan = [&] {
        NVAGDCGPUCapability during{};
        sawComplete = table(during, false) && during.maxFramebuffers == 2 && during.framebuffer[1] == &second &&
                      link(0) == 1920 && colour(1, 4);
    };
    devices = {&spare, &panel};
    expect(table(c) && sawComplete && c.framebuffer[1] == &spare, "reentrant read during enumeration sees the old complete table");
    duringScan = {};

    // Swap only the first slot while validating the last slot of a 0x980
    // reply. Even a still-live service may have ceased to be the selected one.
    unsigned probes = 0;
    spare.duringRead = [&](const char *key) {
        if (strcmp(key, "IOFBDependentIndex") || ++probes != 2) return;
        devices = {&replacement, &spare};
        NVAGDCGPUCapability nested{};
        expect(table(nested) && nested.framebuffer[0] == &replacement, "nested scan changes only slot zero");
    };
    bool published = table(c, false);
    expect(probes >= 2 && (!published || c.framebuffer[0] == &replacement), "do not publish a retired slot in 0x980");
    spare.duringRead = {};
    devices = {&second, &panel};
    expect(table(c) && c.framebuffer[0] == &panel, "old panel can become current again");

    bool exchanged = false;
    second.duringRead = [&](const char *key) {
        if (exchanged || strcmp(key, "XeFBPipeColour")) return;
        exchanged = true;
        devices = {&panel, &spare};
        expect(table(c), "hotplug during a colour lookup");
    };
    expect(!colour(1, 4) && exchanged && colour(1, 2), "the retired colour mask is discarded");
    second.duringRead = {};

    std::atomic<unsigned> bad{0}, ready{0};
    std::atomic<bool> run{false};
    std::vector<std::thread> readers;
    for (unsigned t = 0; t < 4; ++t) readers.emplace_back([&] {
        ++ready;
        while (!run.load()) std::this_thread::yield();
        for (unsigned n = 0; n < 1500; ++n) {
            unsigned width = link(1);
            if ((width && width != 2560 && width != 3840) || !colour(0, 1) || colour(1, 1) || scaler(0) != 1920) ++bad;
        }
    });
    while (ready != 4) std::this_thread::yield();
    run = true;
    for (unsigned n = 0; n < 500; ++n) {
        auto *f = (n % 2) ? &second : &spare;
        devices = {f, &panel};
        if (!table(c) || c.framebuffer[0] != &panel || c.framebuffer[1] != f) ++bad;
    }
    for (auto &reader : readers) reader.join();
    expect(bad == 0, "four readers, 6000 rounds and 500 publications preserve ownership");
    expect(spare.refs == 1 && replacement.refs == 1, "retained snapshots drain");
    NVDAGDCLoader duplicate;
    expect(!duplicate.start(&gpu), "second loader rejected");
    duplicate.stop(&gpu);
    expect(gAgdc && link(0) == 1920, "a rejected loader cannot tear down the owner");
    loader.stop(&gpu);
    expect(panel.refs == 1 && second.refs == 1 && gpu.refs == 1, "all loader references returned");
    devices.clear();
}
int main() {
    assert(agdcLoad(nullptr, nullptr) == KERN_SUCCESS);
    testHeads();
    testBoot();
    testPublication();
    assert(agdcUnload(nullptr, nullptr) == KERN_SUCCESS);
    printf("AGDC %d checks, %d failures\n", checks, failed);
    return failed != 0;
}
