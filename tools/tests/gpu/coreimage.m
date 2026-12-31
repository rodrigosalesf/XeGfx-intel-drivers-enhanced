// SPDX-License-Identifier: BSD-2-Clause
// A producer writes a BGRA IOSurface with the selected Metal plugin. A
// separate Core Image client uses the system device and returns its result
// on a second IOSurface. Never open two XeGfx providers in the same process.
#include "xe_provider.h"
#include "video_port.h"
#import <CoreImage/CoreImage.h>
#import <CoreGraphics/CoreGraphics.h>

enum { W=240, H=128, Row=1024, Pad=0xd7, Frames=8 };

static id surface(void) {
    NSDictionary *attrs=@{(__bridge id)kIOSurfaceWidth:@(W), (__bridge id)kIOSurfaceHeight:@(H),
        (__bridge id)kIOSurfaceBytesPerElement:@4, (__bridge id)kIOSurfaceBytesPerRow:@(Row),
        (__bridge id)kIOSurfacePixelFormat:@(0x42475241)};
    id holder=CFBridgingRelease(IOSurfaceCreate((__bridge CFDictionaryRef)attrs));
    IOSurfaceRef s=(__bridge IOSurfaceRef)holder;
    if (!s || IOSurfaceGetBytesPerRow(s)!=Row || IOSurfaceGetAllocSize(s)<Row*H ||
        IOSurfaceLock(s,0,NULL)) return nil;
    memset(IOSurfaceGetBaseAddress(s),Pad,Row*H);
    return IOSurfaceUnlock(s,0,NULL) ? nil : holder;
}

static id<MTLTexture> wrap(id<MTLDevice> device,IOSurfaceRef s,BOOL write) {
    if (!s || IOSurfaceGetWidth(s)!=W || IOSurfaceGetHeight(s)!=H ||
        IOSurfaceGetBytesPerRow(s)!=Row || IOSurfaceGetPixelFormat(s)!=0x42475241) return nil;
    MTLTextureDescriptor *desc=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
        width:W height:H mipmapped:NO];
    desc.storageMode=MTLStorageModeShared;
    desc.usage=write ? MTLTextureUsageShaderWrite|MTLTextureUsageRenderTarget : MTLTextureUsageShaderRead;
    return [device newTextureWithDescriptor:desc iosurface:s plane:0];
}

static NSString *const code=
    @"#include <metal_stdlib>\nusing namespace metal;\n"
    @"kernel void paint(texture2d<float,access::write> t [[texture(0)]],constant uint &f [[buffer(0)]],"
    @"uint2 p [[thread_position_in_grid]]) {"
    @"uint4 c=uint4((p.x^p.y^(f*39u))&255u,(2u*p.y+f*23u)&255u,(p.x+17u*f)&255u,255u);"
    @"if (f==8u && all(p==uint2(11,7))) c.x^=128u;"
    @"t.write(float4(c)/255.0f,p); }\n"
    @"kernel void inspect(texture2d<float,access::read> t [[texture(0)]],device uchar4 *out [[buffer(0)]],"
    @"uint2 p [[thread_position_in_grid]]) {"
    @"out[p.y*t.get_width()+p.x]=uchar4(round(t.read(p).bgra*255.0f)); }";

static BOOL submit(id<MTLCommandQueue> q,id<MTLComputePipelineState> pso,id<MTLTexture> t,
                   unsigned frame,id<MTLBuffer> buffer) {
    id<MTLCommandBuffer> cb=[q commandBuffer];
    id<MTLComputeCommandEncoder> enc=[cb computeCommandEncoder];
    if (!t || !enc) return NO;
    [enc setComputePipelineState:pso];
    [enc setTexture:t atIndex:0];
    if (buffer) [enc setBuffer:buffer offset:0 atIndex:0];
    else [enc setBytes:&frame length:sizeof frame atIndex:0];
    [enc dispatchThreadgroups:MTLSizeMake(W/8,H/8,1) threadsPerThreadgroup:MTLSizeMake(8,8,1)];
    [enc endEncoding];
    [cb commit];
    [cb waitUntilCompleted];
    return cb.status==MTLCommandBufferStatusCompleted;
}

// The final frame has exactly one intentionally altered component. No CPU
// locks or data copies intervene between GPU paint, CI and GPU inspection.
static BOOL verify(IOSurfaceRef dst,const uint8_t *gpu,unsigned f) {
    if (IOSurfaceLock(dst,kIOSurfaceLockReadOnly,NULL)) return NO;
    const uint8_t *cpu=IOSurfaceGetBaseAddress(dst);
    unsigned wrong=0,padding=0,views=0,control=0;
    for (unsigned y=0;y<H;y++) {
        for (unsigned x=0;x<W;x++) {
            const int expected[4]={(x^y^(f*39))&255,(2*y+f*23)&255,(x+f*17)&255,255};
            for (unsigned c=0;c<4;c++) {
                uint8_t v=cpu[y*Row+4*x+c];
                views+=v!=gpu[4*(y*W+x)+c];
                if (v!=expected[c]) {
                    if (f==Frames && x==11 && y==7 && !c && v==(expected[c]^128)) ++control;
                    else ++wrong;
                }
            }
        }
        for (unsigned x=W*4;x<Row;x++) padding+=cpu[y*Row+x]!=Pad;
    }
    if (IOSurfaceUnlock(dst,kIOSurfaceLockReadOnly,NULL)) return NO;
    printf("frame=%u wrong=%u views=%u padding=%u control=%u\n",f,wrong,views,padding,control);
    return !wrong && !views && !padding && control==(f==Frames);
}

static int produce(id<MTLDevice> device,mach_port_t port) {
    id<MTLCommandQueue> q=[device newCommandQueue];
    NSError *error=nil;
    id<MTLLibrary> lib=[device newLibraryWithSource:code options:nil error:&error];
    if (!lib) return problem("producer library",error);
    id<MTLComputePipelineState> write=[device newComputePipelineStateWithFunction:[lib newFunctionWithName:@"paint"]
        error:&error];
    if (!write) return problem("paint",error);
    id<MTLComputePipelineState> read=[device newComputePipelineStateWithFunction:[lib newFunctionWithName:@"inspect"]
        error:&error];
    if (!read) return problem("inspect",error);
    id<MTLBuffer> result=[device newBufferWithLength:W*H*4 options:MTLResourceStorageModeShared];
    id from=surface(),to=surface();
    if (!q || !result.contents || !from || !to) return problem("producer allocation",nil);
    IOSurfaceRef src=(__bridge IOSurfaceRef)from,dst=(__bridge IOSurfaceRef)to;
    printf("pair %u %u\n",IOSurfaceGetID(src),IOSurfaceGetID(dst));
    for (unsigned f=0;f<=Frames;f++) @autoreleasepool {
        if (!submit(q,write,wrap(device,src,YES),f,nil)) return problem("paint command",nil);
        if (sendFrame(port,src,2*f) || sendFrame(port,dst,2*f+1)) return problem("surface handoff",nil);
        memset(result.contents,Pad,result.length);
        if (!submit(q,read,wrap(device,dst,NO),f,result)) return problem("read command",nil);
        if (!verify(dst,result.contents,f)) return problem("colour matrix result",nil);
    }
    return 0;
}

static BOOL filter(CIContext *ci,id<MTLCommandQueue> q,id color,IOSurfaceRef src,IOSurfaceRef dst) {
    id<MTLTexture> input=wrap(q.device,src,NO),output=wrap(q.device,dst,YES);
    if (!input || !output) return NO;
    CIImage *image=[CIImage imageWithMTLTexture:input options:@{kCIImageColorSpace:color}];
    image=[image imageByApplyingFilter:@"CIColorMatrix" withInputParameters:@{
        @"inputRVector":[CIVector vectorWithX:0 Y:0 Z:1 W:0],
        @"inputBVector":[CIVector vectorWithX:1 Y:0 Z:0 W:0]}];
    id<MTLCommandBuffer> cb=[q commandBuffer];
    if (!image || !cb) return NO;
    [ci render:image toMTLTexture:output commandBuffer:cb bounds:CGRectMake(0,0,W,H)
        colorSpace:(__bridge CGColorSpaceRef)color];
    [cb commit];
    [cb waitUntilCompleted];
    return cb.status==MTLCommandBufferStatusCompleted;
}

static int consume(id<MTLDevice> device,char **argv) {
    id color=CFBridgingRelease(CGColorSpaceCreateWithName(kCGColorSpaceSRGB));
    id<MTLCommandQueue> q=[device newCommandQueue];
    if (!color || !q) return problem("system queue",nil);
    CIContext *ci=[CIContext contextWithMTLCommandQueue:q options:@{
        kCIContextWorkingColorSpace:color, kCIContextOutputColorSpace:color,
        kCIContextUseSoftwareRenderer:@NO, kCIContextCacheIntermediates:@NO}];
    if (!ci) return problem("Metal CIContext",nil);
    mach_port_t port=MACH_PORT_NULL;
    pid_t child;
    char *args[]={argv[0],"produce",argv[3],argv[4],argv[5],NULL};
    if (channel(&child,args,&port)) return problem("producer channel",nil);
    unsigned count=0;
    while (count<=Frames) @autoreleasepool {
        mach_port_t ack=MACH_PORT_NULL;
        id from=CFBridgingRelease(receiveFrame(port,2*count,&ack));
        if (!from || replyFrame(ack,2*count,YES)) break;
        id to=CFBridgingRelease(receiveFrame(port,2*count+1,&ack));
        if (!to) break;
        IOSurfaceRef src=(__bridge IOSurfaceRef)from,dst=(__bridge IOSurfaceRef)to;
        BOOL ok=IOSurfaceGetID(src)!=IOSurfaceGetID(dst) && filter(ci,q,color,src,dst);
        if (replyFrame(ack,2*count+1,ok) || !ok) break;
        ++count;
    }
    mach_port_mod_refs(mach_task_self(),port,MACH_PORT_RIGHT_RECEIVE,-1);
    int status=0;
    if (waitpid(child,&status,0)!=child || !WIFEXITED(status) || WEXITSTATUS(status)!=0 ||
        count!=Frames+1) return problem("producer or transfer",nil);
    [ci clearCaches];
    printf("Core Image frames=%u pixels=%u padding=%u intentional=1\n",Frames,Frames*W*H,Frames*H*(Row-4*W));
    return 0;
}

int main(int argc,char **argv) { @autoreleasepool {
    if (geteuid()==0 || argc<2) return 64;
    const BOOL producer=!strcmp(argv[1],"produce");
    if ((producer && argc!=5) || (!producer && (argc!=6 || strcmp(argv[1],"consume")))) return 64;
    if (NSProcessInfo.processInfo.thermalState>=NSProcessInfoThermalStateSerious) return 75;
    mach_port_t port=MACH_PORT_NULL;
    if (producer) {
        NSString *home=@(argv[3]).stringByDeletingLastPathComponent;
        if (channel(NULL,NULL,&port) || setenv("NVMTL_LOG_PATH",argv[3],1) ||
            setenv("NVMTL_AIRCACHE",[home stringByAppendingPathComponent:@"source-air"].fileSystemRepresentation,1) ||
            setenv("MESA_SHADER_CACHE_DIR",[home stringByAppendingPathComponent:@"source-mesa"].fileSystemRepresentation,1) ||
            setenv("NVMTL_NO_SURFACE_HOST",argv[4],1)) return problem("client setup",nil);
    }
    id<MTLDevice> d=producer ? provider(argv[2],NULL) : MTLCreateSystemDefaultDevice();
    if (!d || !singleProvider()) return problem("device",nil);
    const char *image=class_getImageName(object_getClass(d));
    if (!image || strcmp(image,argv[2])) return problem("device identity",nil);
    int rc=producer ? produce(d,port) : consume(d,argv);
    if (producer) mach_port_deallocate(mach_task_self(),port);
    check(singleProvider(),producer ? "single producer" : "single system consumer");
    return rc ? rc : failed!=0;
} }
