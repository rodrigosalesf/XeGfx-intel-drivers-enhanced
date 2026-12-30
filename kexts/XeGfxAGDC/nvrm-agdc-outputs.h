/*
 * XeGfx AGDC framebuffer discovery, derived from nvrm-agdc.cpp
 * Copyright (c) 2026 NullMoth Systems.
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#pragma once

// The framebuffer index belongs to the GPU used for 0x980. It is neither
// iterator order nor a hardware pipe number. Keep the entire parent walk
// pinned, including when an intermediate service is being detached.
static bool agdcOnGPU(IOService *fb, IOService *pci)
{
    if (!fb || fb->isInactive() || !pci || pci->isInactive()) return false;
    IORegistryEntry *p = fb->copyParentEntry(gIOServicePlane);
    for (unsigned i = 0; p && i < 8; ++i) {
        if (p->metaCast("IOPCIDevice")) break;
        IORegistryEntry *next = p->copyParentEntry(gIOServicePlane);
        p->release();
        p = next;
    }
    const bool ours = p == pci;
    OSSafeReleaseNULL(p);
    return ours;
}

enum { kAgdcNoIndex = -1, kAgdcBadIndex = -2 };
static int agdcIndex(IOService *fb)
{
    OSObject *o = fb->copyProperty("IOFBDependentIndex");
    if (!o) return kAgdcNoIndex;
    OSNumber *number = OSDynamicCast(OSNumber, o);
    int index = kAgdcBadIndex;
    if (number && number->unsigned64BitValue() < kAgdcMaxFB) index = (int)number->unsigned64BitValue();
    o->release();
    return index;
}

// Own a reference per non-null entry, also while assembling a new table.
// Only the exchange and the reader's retains take the publication lock.
// Matching, property reads, logging and all releases can enter IOKit.
struct AgdcHeads {
    IOService *fb[kAgdcMaxFB] = {};
    unsigned count = 0;
    bool unindexed = false;  // only slot zero may be implicit

    AgdcHeads() = default;
    AgdcHeads(const AgdcHeads &) = delete;
    AgdcHeads &operator=(const AgdcHeads &) = delete;
    ~AgdcHeads() { for (auto *f : fb) if (f) f->release(); }

    void pin(const AgdcHeads &src) {
        count = src.count;
        unindexed = src.unindexed;
        for (unsigned i = 0; i < count; ++i) {
            fb[i] = src.fb[i];
            fb[i]->retain();
        }
    }
    void exchange(AgdcHeads &other) {
        for (unsigned i = 0; i < kAgdcMaxFB; ++i) {
            IOService *old = fb[i]; fb[i] = other.fb[i]; other.fb[i] = old;
        }
        count = other.count;
        unindexed = other.unindexed;
        other.count = 0;
        other.unindexed = false;
    }
    bool live(IOService *pci, unsigned i) const {
        if (i >= count || !agdcOnGPU(fb[i], pci)) return false;
        return agdcIndex(fb[i]) == (unindexed && i == 0 ? kAgdcNoIndex : (int)i) && !fb[i]->isInactive();
    }
    bool complete(IOService *pci) const {
        for (unsigned i = 0; i < count; ++i) if (!live(pci, i)) return false;
        return count != 0;
    }

    bool discover(IOService *pci, char *map, size_t size) {
        OSDictionary *m = IOService::serviceMatching(AGDC_FB_CLASS);
        OSIterator *it = m ? IOService::getMatchingServices(m) : nullptr;
        OSSafeReleaseNULL(m);
        if (!it) return false;

        unsigned missing = 0, invalid = 0, dup = 0, other = 0, hole = 0;
        unsigned ambiguous = 0;
        while (OSObject *o = it->getNextObject()) {
            IOService *f = OSDynamicCast(IOService, o);
            if (!agdcOnGPU(f, pci)) { ++other; continue; }
            int i = agdcIndex(f);
            // IOFramebuffer::open defaults an absent index to zero. It can
            // coexist with an indexed external display, never another zero.
            if (i == kAgdcNoIndex) { ++missing; unindexed = true; i = 0; }
            if (i < 0) { ++invalid; continue; }
            if (fb[i]) { ++dup; ambiguous |= 1u << i; continue; }
            f->retain();
            fb[i] = f;
        }
        bool valid = it->isValid();
        it->release();
        if (!valid) return false;
        while (count < kAgdcMaxFB && fb[count] && !(ambiguous & (1u << count))) ++count;
        for (unsigned i = count; i < kAgdcMaxFB; ++i) {
            if (fb[i]) { ++hole; OSSafeReleaseNULL(fb[i]); }
        }
        int w = snprintf(map, size, "n=%u%s", count, unindexed ? " unindexed" : "");
        for (unsigned i = 0; i < count && w > 0 && (size_t)w < size; ++i)
            w += snprintf(map + w, size - (size_t)w, " [%u]id %#llx", i, (unsigned long long)fb[i]->getRegistryEntryID());
        if (w > 0 && (size_t)w < size && (missing || invalid || dup || other || hole))
            snprintf(map + w, size - (size_t)w, " (noidx %u range %u dup %u gpu %u hole %u)", missing, invalid, dup, other, hole);
        return true;
    }
};

struct AgdcOutputs {
    IOService *pci = nullptr;
    AgdcHeads heads;
    uint64_t last = 0;
    bool scanning = false;

    ~AgdcOutputs() { OSSafeReleaseNULL(pci); }

    void snapshot(AgdcHeads &out) const {
        IOLockLock(gAgdcLock);
        out.pin(heads);
        IOLockUnlock(gAgdcLock);
    }
    bool current(const AgdcHeads &view, unsigned i) const {
        if (!view.live(pci, i)) return false;
        IOLockLock(gAgdcLock);
        bool ok = i < heads.count && heads.fb[i] == view.fb[i] && heads.unindexed == view.unindexed;
        IOLockUnlock(gAgdcLock);
        return ok;
    }
    // Recheck the whole mapping together. A later slot's property read
    // can trigger replacement of an earlier slot even if it is still live.
    bool capability(const AgdcHeads &view, NVAGDCGPUCapability *c) const {
        if (!view.complete(pci)) return false;
        IOLockLock(gAgdcLock);
        bool ok = heads.count == view.count && heads.unindexed == view.unindexed;
        for (unsigned i = 0; ok && i < view.count; ++i) ok = heads.fb[i] == view.fb[i];
        if (ok) {
            for (unsigned i = 0; i < view.count; ++i) {
                c->framebuffer[i] = view.fb[i];
                c->portMask |= 1ull << (1 + i);
            }
            c->countA = c->countB = c->countC = c->countD = view.count;
            c->maxFramebuffers = view.count;
            c->pciDevice = pci;
            gAgdcMaxFBOut = (int)view.count;
        }
        IOLockUnlock(gAgdcLock);
        return ok;
    }
    // Serialize publishers, not readers. A reentrant query sees the last
    // complete map. An unplug invalidates the one-second throttle.
    void refresh(bool initial) {
        uint64_t now = 0, per = 0;
        clock_get_uptime(&now);
        nanoseconds_to_absolutetime(1000000000ull, &per);
        AgdcHeads before;
        snapshot(before);
        const bool live = before.complete(pci);
        IOLockLock(gAgdcLock);
        if (scanning || (live && last && now >= last && now - last < per)) {
            IOLockUnlock(gAgdcLock);
            return;
        }
        scanning = true;
        IOLockUnlock(gAgdcLock);

        AgdcHeads next;
        char map[kAgdcFBMapBytes] = {};
        bool found = next.discover(pci, map, sizeof map);
        if (!found) strlcpy(map, "n=0 (registry unavailable)", sizeof map);
        // A failed iterator is not evidence of removal. Keep a healthy map,
        // but never hand out the former boot fallback after it has gone.
        bool publish = found || !before.complete(pci);
        const unsigned n = found ? next.count : 0;
        AgdcHeads empty;
        IOLockLock(gAgdcLock);
        if (publish) {
            heads.exchange(found ? next : empty);
            memcpy(gAgdcFBMap, map, sizeof map);
        }
        last = found && !initial ? now : 0;
        scanning = false;
        IOLockUnlock(gAgdcLock);
        if (!initial) OSAddAtomic64(1, &gAgdcRescans);
        if (publish && (initial || before.count != n)) FBLOG("AGDC: slot table %s", map);
    }
};
