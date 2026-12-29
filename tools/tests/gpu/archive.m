// SPDX-License-Identifier: BSD-2-Clause
// Standalone offscreen XeGfx binary-archive test. Use archive.py for separate,
// bounded writer and reader processes, with independent translation caches.
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <IOKit/IOKitLib.h>
#import <objc/message.h>
#import <mach-o/dyld.h>
#include <dlfcn.h>
#include <unistd.h>

typedef int (*Stats)(uint64_t *, size_t);
static Stats stats;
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
static id<MTLDevice> provider(const char *path) {
    if (*path != '/' || NSClassFromString(@"XeMTLDevice")) return nil;
    void *image = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!image) { fprintf(stderr, "dlopen %s\n", dlerror()); return nil; }
    Class c = NSClassFromString(@"XeMTLDevice");
    SEL sel = NSSelectorFromString(@"initWithAcceleratorPort:");
    Dl_info info = {};
    if (!c || ![c instancesRespondToSelector:sel] ||
        !dladdr((void *)[c instanceMethodForSelector:sel], &info) ||
        !info.dli_fname || strcmp(path, info.dli_fname)) return nil;
    stats = (Stats)dlsym(image, "xe_archive_stats_v1");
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

static NSString *const source =
    @"#include <metal_stdlib>\nusing namespace metal;\n"
     "kernel void step(device uint *out [[buffer(0)]], uint i [[thread_position_in_grid]]) {"
     " out[i] = (i * 7u) ^ 0x4eda112bu; }\n"
     "vertex float4 tri(uint v [[vertex_id]]) {"
     " return float4(v==1?3.f:-1.f,v==2?3.f:-1.f,0.f,1.f); }\n"
     "fragment float4 rgba() { return float4(1.f,0.f,1.f,1.f); }\n";

static id<MTLBinaryArchive> openArchive(id<MTLDevice> d, NSURL *url, NSError **err) {
    MTLBinaryArchiveDescriptor *desc = [MTLBinaryArchiveDescriptor new];
    desc.url = url;
    return [d newBinaryArchiveWithDescriptor:desc error:err];
}
static id<MTLRenderPipelineState> render(id<MTLDevice> d, MTLRenderPipelineDescriptor *r, NSError **err) {
    return [d newRenderPipelineStateWithDescriptor:r options:MTLPipelineOptionFailOnBinaryArchiveMiss
                                        reflection:NULL error:err];
}
static id<MTLComputePipelineState> compute(id<MTLDevice> d, MTLComputePipelineDescriptor *c, NSError **err) {
    return [d newComputePipelineStateWithDescriptor:c options:MTLPipelineOptionFailOnBinaryArchiveMiss
                                         reflection:NULL error:err];
}

static BOOL readback(id<MTLDevice> d, id<MTLComputePipelineState> cs, id<MTLRenderPipelineState> rs) {
    enum { N = 64, B = N * 4 };
    id<MTLCommandQueue> q = [d newCommandQueue];
    id<MTLCommandBuffer> cmd = [q commandBuffer];
    id<MTLBuffer> values = [d newBufferWithLength:B options:MTLResourceStorageModeShared];
    id<MTLBuffer> pixels = [d newBufferWithLength:B*N options:MTLResourceStorageModeShared];
    MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                                                width:N height:N mipmapped:NO];
    td.storageMode = MTLStorageModePrivate;
    td.usage = MTLTextureUsageRenderTarget;
    id<MTLTexture> tex = [d newTextureWithDescriptor:td];
    if (!cmd || !values.contents || !pixels.contents || !tex) return NO;
    memset(values.contents, 0, B);
    memset(pixels.contents, 0, B*N);
    id<MTLComputeCommandEncoder> ce = [cmd computeCommandEncoder];
    if (!ce) return NO;
    [ce setComputePipelineState:cs];
    [ce setBuffer:values offset:0 atIndex:0];
    [ce dispatchThreadgroups:MTLSizeMake(1,1,1) threadsPerThreadgroup:MTLSizeMake(N,1,1)];
    [ce endEncoding];
    MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
    pass.colorAttachments[0].texture = tex;
    pass.colorAttachments[0].loadAction = MTLLoadActionClear;
    pass.colorAttachments[0].clearColor = MTLClearColorMake(0,1,0,1);
    pass.colorAttachments[0].storeAction = MTLStoreActionStore;
    id<MTLRenderCommandEncoder> re = [cmd renderCommandEncoderWithDescriptor:pass];
    if (!re) return NO;
    [re setRenderPipelineState:rs];
    [re setViewport:(MTLViewport){0,0,N,N,0,1}];
    [re drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    [re endEncoding];
    id<MTLBlitCommandEncoder> be = [cmd blitCommandEncoder];
    if (!be) return NO;
    [be copyFromTexture:tex sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0)
             sourceSize:MTLSizeMake(N,N,1) toBuffer:pixels destinationOffset:0
             destinationBytesPerRow:B destinationBytesPerImage:B*N];
    [be endEncoding];
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    [cmd addCompletedHandler:^(id<MTLCommandBuffer> c){ (void)c; dispatch_semaphore_signal(done); }];
    [cmd commit];
    if (dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 10*NSEC_PER_SEC))) _exit(75);
    if (cmd.status != MTLCommandBufferStatusCompleted || cmd.error) return NO;
    unsigned bad = 0, wrong = 0;
    for (unsigned i = 0; i < N; i++) bad += ((uint32_t *)values.contents)[i] != ((i*7u)^0x4eda112bu);
    for (unsigned i = 0; i < N*N; i++) wrong += ((uint32_t *)pixels.contents)[i] != 0xffff00ffu;
    printf("readback compute_wrong=%u/%u render_wrong=%u/%u\n", bad, N, wrong, N*N);
    return !bad && !wrong;
}

int main(int argc, char **argv) { @autoreleasepool {
    if (argc < 4 || geteuid() == 0) return 64;
    BOOL write = !strcmp(argv[1], "write");
    if (!write && strcmp(argv[1], "read")) return 64;
    if (NSProcessInfo.processInfo.thermalState >= NSProcessInfoThermalStateSerious) return 75;
    id<MTLDevice> d = provider(argv[2]);
    if (!d || !singleProvider()) return problem("provider identity", nil);
    NSError *error = nil;
    NSURL *file = [NSURL fileURLWithPath:@(argv[3])];
    uint64_t start[5] = {}, end[5] = {};
    BOOL measured = stats && !stats(start, 5);
    id<MTLBinaryArchive> a = openArchive(d, write ? nil : file, &error);
    if (!a) return problem("create or reopen archive", error);
    id<MTLLibrary> lib = [d newLibraryWithSource:source options:nil error:&error];
    if (!lib) return problem("compile library", error);
    MTLRenderPipelineDescriptor *r = [MTLRenderPipelineDescriptor new];
    r.vertexFunction = [lib newFunctionWithName:@"tri"];
    r.fragmentFunction = [lib newFunctionWithName:@"rgba"];
    r.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA8Unorm;
    MTLComputePipelineDescriptor *c = [MTLComputePipelineDescriptor new];
    c.computeFunction = [lib newFunctionWithName:@"step"];
    if (!r.vertexFunction || !r.fragmentFunction || !c.computeFunction) return problem("shader functions", nil);

    if (write) {
        if (![a addComputePipelineFunctionsWithDescriptor:c error:&error] ||
            ![a addRenderPipelineFunctionsWithDescriptor:r error:&error] ||
            ![a addComputePipelineFunctionsWithDescriptor:c error:&error] ||
            ![a serializeToURL:file error:&error]) return problem("write archive", error);
        check(singleProvider(), "writer used a single XeGfx provider");
        return failed != 0;
    }

    r.binaryArchives = @[a];
    c.binaryArchives = @[a];
    id<MTLComputePipelineState> cs = compute(d, c, &error);
    if (!cs) return problem("same compute descriptor missed", error);
    id<MTLRenderPipelineState> rs = render(d, r, &error);
    if (!rs) return problem("same render descriptor missed", error);
    check(readback(d, cs, rs), "cold consumer executes both pipelines");
    measured = measured && !stats(end, 5);
    check(measured, "archive consumption counters available");
    if (measured) {
        for (unsigned i = 0; i < 5; i++)
            if (end[i] < start[i]) return problem("counter reset", nil);
        printf("deltas consumed_spirv=%llu cache_imports=%llu cached_creations=%llu\n",
               end[0]-start[0], end[1]-start[1], end[2]-start[2]);
        check(end[0]-start[0] >= 3, "consumer used vertex, fragment and compute modules");
        check(end[1] > start[1], "consumer imported Vulkan pipeline cache");
        check(end[2]-start[2] >= 2, "consumer passed cache to pipeline creation");
        printf("Vulkan reported valid_feedback=%llu application_hits=%llu\n",end[3]-start[3],end[4]-start[4]);
        check(end[3]-start[3] >= 2 && end[4]-start[4] >= 2, "Vulkan reports graphics and compute cache hits");
    }

    const char *names[] = {"format mismatch", "write mask mismatch", "blending mismatch"};
    for (int i = 0; i < 3; ++i) {
        MTLRenderPipelineDescriptor *other = [r copy];
        MTLRenderPipelineColorAttachmentDescriptor *a0 = other.colorAttachments[0];
        if (i == 0) a0.pixelFormat = MTLPixelFormatBGRA8Unorm;
        if (i == 1) a0.writeMask = MTLColorWriteMaskGreen;
        if (i == 2) { a0.blendingEnabled = YES; a0.destinationRGBBlendFactor = MTLBlendFactorOne; }
        error = nil;
        id<MTLRenderPipelineState> hit = render(d, other, &error);
        check(!hit && error, names[i]);
        // These alternatives must be valid without the archive requirement.
        other.binaryArchives = nil;
        error = nil;
        if (![d newRenderPipelineStateWithDescriptor:other error:&error])
            return problem("ordinary pipeline creation control", error);
    }
    MTLComputePipelineDescriptor *changed = [c copy];
    changed.maxTotalThreadsPerThreadgroup=128;
    error = nil;
    check(!compute(d, changed, &error) && error, "compute limit mismatch");
    changed.binaryArchives=nil;
    error=nil;
    check([d newComputePipelineStateWithDescriptor:changed options:0 reflection:nil error:&error]!=nil,
          "changed compute limit is otherwise valid");
    error = nil;
    id<MTLBinaryArchive> empty = openArchive(d, nil, &error);
    if (!empty) return problem("empty archive", error);
    r.binaryArchives = @[empty];
    error = nil;
    id<MTLRenderPipelineState> miss = render(d, r, &error);
    check(!miss && error, "empty archive misses");
    r.binaryArchives = @[empty, a];
    error = nil;
    check(render(d, r, &error) != nil, "later archive can satisfy lookup");

    for (int i = 4; i < argc; i++) {
        error = nil;
        id<MTLBinaryArchive> invalid = openArchive(d, [NSURL fileURLWithPath:@(argv[i])], &error);
        BOOL rejected = !invalid && error;
        if (invalid) {
            // An incompatible archive may load as empty, but cannot satisfy strict lookups.
            r.binaryArchives = @[invalid];
            c.binaryArchives = @[invalid];
            NSError *e1 = nil, *e2 = nil;
            id<MTLRenderPipelineState> rp = render(d, r, &e1);
            id<MTLComputePipelineState> cp = compute(d, c, &e2);
            rejected = !rp && !cp && e1 && e2;
        }
        check(rejected, @(argv[i]).lastPathComponent.UTF8String);
    }
    check(singleProvider(), "reader used a single XeGfx provider");
    return failed != 0;
}}
