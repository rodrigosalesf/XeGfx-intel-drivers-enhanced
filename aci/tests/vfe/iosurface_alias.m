// Regression for a read-only IOSurface import followed by a writable wrapper.
// No window or display. Lab.h selects a sibling driver in a fresh process.
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <IOSurface/IOSurface.h>
#include "Lab.h"

static void record(NSDictionary *row) {
    NSData *data = [NSJSONSerialization dataWithJSONObject:row options:NSJSONWritingSortedKeys error:NULL];
    if (!data || fwrite(data.bytes, 1, data.length, stdout) != data.length) exit(74);
    putchar('\n');
    fflush(stdout);
}

#define REQUIRE(expr) do { if (!(expr)) { \
    record(@{@"type": @"error", @"line": @(__LINE__), @"check": @#expr}); return 2; \
} } while (0)

enum { width = 96, height = 48, bytes = 4, pitch = 512, sentinel = 0xa5 };
static NSString *const program =
    @"#include <metal_stdlib>\nusing namespace metal;\n"
    @"kernel void stamp(texture2d<float,access::write> image [[texture(0)]],"
    @"                  constant uint &seed [[buffer(0)]],uint2 p [[thread_position_in_grid]]){"
    @" uint x=p.x, y=p.y;"
    @" uint4 rgba=uint4((x*3u+y*7u+seed)&255u, (x^y^seed)&255u, (x+y*13u+seed)&255u, 64u+(seed&63u));"
    @" image.write(float4(rgba)/255.0f, p+uint2(1,1)); }";

typedef struct {
    const char *name;
    BOOL hasFirst;
    MTLTextureUsage first, second;
} Scenario;

static int check(id<MTLDevice> device, id<MTLCommandQueue> q, id<MTLComputePipelineState> pso,
                 BOOL bgra, Scenario scenario) {
    NSDictionary *properties = @{(id)kIOSurfaceWidth: @(width), (id)kIOSurfaceHeight: @(height),
        (id)kIOSurfaceBytesPerElement: @(bytes), (id)kIOSurfaceBytesPerRow: @(pitch),
        (id)kIOSurfacePixelFormat: @((uint32_t)(bgra ? 'BGRA' : 'RGBA'))};
    IOSurfaceRef surface = IOSurfaceCreate((__bridge CFDictionaryRef)properties);
    REQUIRE(surface);
    __attribute__((objc_precise_lifetime)) id keep = CFBridgingRelease(surface);
    (void)keep;
    REQUIRE(IOSurfaceGetBytesPerRow(surface) == pitch && IOSurfaceGetAllocSize(surface) >= pitch*height);
    REQUIRE(!IOSurfaceLock(surface, 0, NULL));
    memset(IOSurfaceGetBaseAddress(surface), sentinel, pitch*height);
    REQUIRE(!IOSurfaceUnlock(surface, 0, NULL));

    MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:
        bgra ? MTLPixelFormatBGRA8Unorm : MTLPixelFormatRGBA8Unorm width:width height:height mipmapped:NO];
    td.storageMode = MTLStorageModeShared;
    td.usage = scenario.first;
    __attribute__((objc_precise_lifetime)) id<MTLTexture> first = scenario.hasFirst ?
        [device newTextureWithDescriptor:td iosurface:surface plane:0] : nil;
    REQUIRE(!scenario.hasFirst || first);
    td.usage = scenario.second;
    id<MTLTexture> writer = [device newTextureWithDescriptor:td iosurface:surface plane:0];
    REQUIRE(writer && writer != first);

    unsigned wrong = 0, unchanged = 0, guard = 0, padded = 0, tested = 0;
    for (unsigned pass=0; pass<2; ++pass) @autoreleasepool {
        const uint32_t seed = pass ? 173 : 19;
        id<MTLCommandBuffer> command = [q commandBuffer];
        id<MTLComputeCommandEncoder> enc = [command computeCommandEncoder];
        REQUIRE(enc);
        [enc setComputePipelineState:pso];
        [enc setTexture:writer atIndex:0];
        [enc setBytes:&seed length:sizeof seed atIndex:0];
        [enc dispatchThreads:MTLSizeMake(width-2,height-2,1) threadsPerThreadgroup:MTLSizeMake(8,8,1)];
        [enc endEncoding];
        [command commit];
        [command waitUntilCompleted];
        REQUIRE(command.status == MTLCommandBufferStatusCompleted && !command.error);
        REQUIRE(!IOSurfaceLock(surface, kIOSurfaceLockReadOnly, NULL));
        const uint8_t *ptr = IOSurfaceGetBaseAddress(surface);
        for (unsigned row=0; row<height; ++row) {
            const uint8_t *line = ptr + row*pitch;
            for (unsigned i=width*bytes; i<pitch; ++i) padded += line[i] != sentinel;
            for (unsigned col=0; col<width; ++col) {
                const uint8_t *v = line + col*bytes;
                if (row==0 || col==0 || row==height-1 || col==width-1) {
                    for (unsigned i=0; i<bytes; ++i) guard += v[i] != sentinel;
                    continue;
                }
                unsigned x=col-1, y=row-1;
                uint8_t r = (x*3+y*7+seed)&255, g = (x^y^seed)&255, b = (x+y*13+seed)&255;
                uint8_t a = 64+(seed&63);
                wrong += v[bgra?2:0]!=r || v[1]!=g || v[bgra?0:2]!=b || v[3]!=a;
                unchanged += v[0]==sentinel && v[1]==sentinel && v[2]==sentinel && v[3]==sentinel;
                ++tested;
            }
        }
        REQUIRE(!IOSurfaceUnlock(surface, kIOSurfaceLockReadOnly, NULL));
    }
    record(@{@"type": @"pixels", @"scenario": @(scenario.name), @"format": bgra ? @"BGRA8" : @"RGBA8",
             @"completed": @2, @"pixels": @(tested), @"incorrect": @(wrong), @"untouched": @(unchanged),
             @"border_bytes_changed": @(guard), @"padding_bytes_changed": @(padded)});
    return wrong || guard || padded;
}

int main(void) { @autoreleasepool {
    REQUIRE(getenv("LAB_SIBLING") && !strcmp(getenv("LAB_SIBLING"),"1"));
    id<MTLDevice> device = labDevice();
    REQUIRE(device && labLocal && labUUID && labHandle);
    id<MTLCommandQueue> q = [device newCommandQueue];
    NSError *error = nil;
    id<MTLLibrary> lib = [device newLibraryWithSource:program options:nil error:&error];
    if (!lib) fprintf(stderr,"%s\n",error.description.UTF8String);
    REQUIRE(lib && q);
    id<MTLFunction> function = [lib newFunctionWithName:@"stamp"];
    REQUIRE(function);
    id<MTLComputePipelineState> pso = [device newComputePipelineStateWithFunction:function error:&error];
    if (!pso) fprintf(stderr,"%s\n",error.description.UTF8String);
    REQUIRE(pso);
    const MTLTextureUsage r = MTLTextureUsageShaderRead, w = MTLTextureUsageShaderWrite, u = MTLTextureUsageUnknown;
    const Scenario cases[] = {{"direct-write",NO,u,w}, {"direct-unknown",NO,u,u},
                              {"write-write",YES,w,w}, {"write-unknown",YES,w,u},
                              {"read-write",YES,r,w}, {"read-unknown",YES,r,u},
                              {"read-readwrite",YES,r,r|w},
                              {"unknown-write",YES,u,w}, {"unknown-unknown",YES,u,u},
                              {"target-write",YES,MTLTextureUsageRenderTarget,w}};
    unsigned failed=0;
    for (unsigned bgra=0; bgra<2; ++bgra)
        for (unsigned i=0; i<sizeof(cases)/sizeof(*cases); ++i) @autoreleasepool {
            int rc = check(device,q,pso,bgra,cases[i]);
            if (rc>1) return rc;
            failed += rc;
        }
    labReport();
    return failed ? 1 : 0;
} }
