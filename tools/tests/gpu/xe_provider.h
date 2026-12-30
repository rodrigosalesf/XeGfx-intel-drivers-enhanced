// SPDX-License-Identifier: BSD-2-Clause
#pragma once
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <IOKit/IOKitLib.h>
#import <objc/message.h>
#import <mach-o/dyld.h>
#include <dlfcn.h>
#include <unistd.h>

static int failed;
static void check(BOOL ok, const char *what) {
    printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) failed++;
}
static int problem(const char *what, NSError *error) {
    fprintf(stderr, "ERROR %s %s\n", what, error.localizedDescription.UTF8String ?: "");
    return 2;
}

// Only this client loads the caller's explicit, separately verified plugin.
// Never fall through to a different Metal device on a load or identity error.
static id<MTLDevice> provider(const char *path, void **handle) {
    if (*path != '/' || NSClassFromString(@"XeMTLDevice")) return nil;
    void *image = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!image) { fprintf(stderr, "dlopen %s\n", dlerror()); return nil; }
    Class c = NSClassFromString(@"XeMTLDevice");
    SEL sel = NSSelectorFromString(@"initWithAcceleratorPort:");
    Dl_info info = {};
    if (!c || ![c instancesRespondToSelector:sel] ||
        !dladdr((void *)[c instanceMethodForSelector:sel], &info) ||
        !info.dli_fname || strcmp(path, info.dli_fname)) return nil;
    if (handle) *handle = image;
    io_service_t port = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("NMXAccel"));
    if (!port) return nil;
    return ((id (*)(id, SEL, mach_port_t))objc_msgSend)([c alloc], sel, port);
}
static BOOL singleProvider(void) {
    unsigned n = 0;
    for (uint32_t i = 0; i < _dyld_image_count(); i++) {
        const char *name = _dyld_get_image_name(i);
        if (name && [@(name).lastPathComponent isEqualToString:@"NVMTLDriverXe"]) n++;
    }
    return n == 1;
}
