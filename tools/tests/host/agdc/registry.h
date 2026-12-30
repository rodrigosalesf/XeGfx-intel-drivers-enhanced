// SPDX-License-Identifier: BSD-2-Clause
// Stand-ins for the IOKit registry and kernel services used by the AGDC tests.
// Each fixture owns one reference. An iterator pins its entries until release.
#pragma once
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using SInt64 = int64_t;
using SInt32 = int32_t;
using UInt32 = uint32_t;
using IOReturn = int;
enum { kIOReturnSuccess, kIOReturnUnsupported, kIOReturnBadArgument, kIOReturnNotFound,
       kIOReturnNotReady, kIOServiceRequired = 1, kIOServiceSynchronous = 2 };
using kern_return_t = int;
using kmod_info_t = int;
#define KMOD_EXPLICIT_DECL(...)
#define KERN_SUCCESS 0
#define KERN_FAILURE 1
#define _start agdcLoad
#define _stop agdcUnload
#define OSDeclareDefaultStructors(...)
#define OSDefineMetaClassAndStructors(...)
#define APPLE_KEXT_OVERRIDE override
#define OSTypeAlloc(className) new className
#define OSDynamicCast(className, o) dynamic_cast<className *>(o)
#define OSSafeReleaseNULL(o) do { if (o) (o)->release(); (o) = nullptr; } while (0)
#define SYSCTL_HANDLER_ARGS (void *oidp, void *arg1, int arg2, Req *req)
#define SYSCTL_PROC(...)
#define SYSCTL_STRING(...)
#define SYSCTL_QUAD(...)
#define SYSCTL_INT(...)
#define sysctl_register_oid(...)
#define sysctl_unregister_oid(...)
struct Req { void *newptr; };
static struct { const char *oid_name; } sysctl__debug_xegfx_agdc = {"xegfx_agdc"};
static int sysctl_handle_int(void *, int *, int, Req *) { return 0; }
static int sysctl_handle_string(void *, char *, int, Req *) { return 0; }
static void IOLog(const char *, ...) {}
static void IOSleep(int) { std::this_thread::yield(); }
static bool PE_parse_boot_argn(const char *name, void *value, int) {
    if (strcmp(name, "xegfxboot")) return false;
    *static_cast<int *>(value) = 1;
    return true;
}
using thread_call_param_t = void *;
using thread_call_t = void (*)(void *, void *);
enum { THREAD_CALL_PRIORITY_HIGH, THREAD_CALL_OPTIONS_ONCE };
static thread_call_t thread_call_allocate(thread_call_t f, void *) { return f; }
static thread_call_t thread_call_allocate_with_options(thread_call_t f, void *, int, int) { return f; }
static void thread_call_enter(thread_call_t f) { f(nullptr, nullptr); }
static bool thread_call_cancel(thread_call_t) { return true; }
static bool thread_call_free(thread_call_t) { return true; }
static std::atomic<uint64_t> ticks{1};
static void clock_get_uptime(uint64_t *t) { *t = ticks.load(); }
static void nanoseconds_to_absolutetime(uint64_t n, uint64_t *t) { *t = n; }
#define OSAddAtomic64(n, p) __atomic_fetch_add(p, n, __ATOMIC_SEQ_CST)
#define OSBitOrAtomic(n, p) __atomic_fetch_or(p, n, __ATOMIC_SEQ_CST)
#define OSIncrementAtomic(p) __atomic_fetch_add(p, 1, __ATOMIC_SEQ_CST)
#define OSDecrementAtomic(p) __atomic_fetch_sub(p, 1, __ATOMIC_SEQ_CST)
using IOLock = std::mutex;
static thread_local int held;
static IOLock *IOLockAlloc() { return new IOLock; }
static void IOLockFree(IOLock *l) { delete l; }
static void IOLockLock(IOLock *l) { assert(l && !held); l->lock(); ++held; }
static void IOLockUnlock(IOLock *l) { assert(held == 1); --held; l->unlock(); }

struct OSObject {
    std::atomic<int> refs{1};
    virtual ~OSObject() = default;
    virtual void free() {}
    void retain() { assert(refs.fetch_add(1) > 0); }
    void release() {
        assert(!held);
        int was = refs.fetch_sub(1);
        assert(was > 0);
        if (was == 1) { free(); delete this; }
    }
};
struct OSNumber : OSObject {
    uint64_t value;
    explicit OSNumber(uint64_t n) : value(n) {}
    uint32_t unsigned32BitValue() const { return (uint32_t)value; }
    uint64_t unsigned64BitValue() const { return value; }
};
struct OSData : OSObject {
    std::vector<uint8_t> bytes;
    OSData(const void *v, size_t n) : bytes((const uint8_t *)v, (const uint8_t *)v + n) {}
    unsigned getLength() const { return (unsigned)bytes.size(); }
    const void *getBytesNoCopy() const { return bytes.data(); }
};
struct OSDictionary : OSObject {};
static std::vector<OSObject *> devices;
static bool noIterator;
static std::function<void()> duringScan;
struct OSIterator : OSObject {
    std::vector<OSObject *> set = devices;
    size_t cursor = 0;
    OSIterator() { for (auto *f : set) f->retain(); }
    ~OSIterator() override { for (auto *f : set) f->release(); }
    bool isValid() const { return true; }
    OSObject *getNextObject() {
        assert(!held);
        if (cursor == 0 && duringScan) duringScan();
        return cursor < set.size() ? set[cursor++] : nullptr;
    }
};
static const int gIOServicePlane = 1;
struct IORegistryEntry : OSObject {
    std::map<std::string,OSObject *> props;
    IORegistryEntry *parent = nullptr;
    std::function<void(const char *)> duringRead;
    ~IORegistryEntry() override { for (auto &p : props) p.second->release(); }
    void set(const char *key, OSObject *value) {
        auto it = props.find(key);
        if (it != props.end()) { it->second->release(); props.erase(it); }
        if (value) props.emplace(key, value);
    }
    OSObject *getProperty(const char *key) const {
        auto it = props.find(key);
        return it == props.end() ? nullptr : it->second;
    }
    OSObject *copyProperty(const char *key) {
        assert(!held);
        OSObject *o = getProperty(key);
        if (o) o->retain();
        if (duringRead) duringRead(key);
        return o;
    }
    IORegistryEntry *copyParentEntry(int) {
        assert(!held);
        if (parent) parent->retain();
        return parent;
    }
    virtual bool metaCast(const char *) const { return false; }
};
struct IOService : IORegistryEntry {
    unsigned long long rid;
    bool pci;
    std::atomic<bool> inactive{false};
    explicit IOService(unsigned id = 0, IOService *p = nullptr) : rid(id), pci(!p) { parent = p; }
    bool init(void *) { return true; }
    bool attach(IOService *p) { parent = p; return true; }
    void detach(IOService *) { parent = nullptr; }
    virtual bool start(IOService *p) { parent = p; return true; }
    virtual void stop(IOService *) {}
    bool terminate(int) { inactive = true; return true; }
    bool isInactive() const { return inactive.load(); }
    bool metaCast(const char *name) const override { return pci && !strcmp(name, "IOPCIDevice"); }
    unsigned long long getRegistryEntryID() const { return rid; }
    virtual const char *getName() const { return pci ? "GFX0" : "display"; }
    IOService *getProvider() const { return dynamic_cast<IOService *>(parent); }
    static OSDictionary *serviceMatching(const char *) { assert(!held); return new OSDictionary; }
    static OSIterator *getMatchingServices(OSDictionary *) { return noIterator ? nullptr : new OSIterator; }
    static IOService *copyMatchingService(OSDictionary *) {
        if (devices.empty()) return nullptr;
        devices.front()->retain();
        return dynamic_cast<IOService *>(devices.front());
    }
};
struct IOExternalMethodArguments {};
struct AppleGraphicsDeviceControl : IOService {
    virtual IOReturn vendor_doDeviceAttribute(unsigned, unsigned long *, unsigned long, unsigned long *,
                                              unsigned long *, IOExternalMethodArguments *) = 0;
};
