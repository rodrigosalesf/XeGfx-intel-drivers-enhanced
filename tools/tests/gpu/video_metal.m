// SPDX-License-Identifier: BSD-2-Clause
// A real VT consumer. Only compressed input and the comparison buffer are
// read on the CPU. Never lock or map the decoded CVPixelBuffer in this client.
#include "xe_provider.h"
#include "video_port.h"
#import <AVFoundation/AVFoundation.h>
#import <VideoToolbox/VideoToolbox.h>
#import <CoreVideo/CoreVideo.h>

static NSString *const source=
    @"#include <metal_stdlib>\nusing namespace metal;\n"
    @"kernel void unpack(texture2d<float,access::read> y [[texture(0)]],"
    @" texture2d<float,access::read> uv [[texture(1)]],device uint *dst [[buffer(0)]],"
    @" constant uint &scale [[buffer(1)]],uint2 p [[thread_position_in_grid]]) {"
    @" uint w=y.get_width(),h=y.get_height();"
    @" if(p.x>=w || p.y>=h) return;"
    @" dst[p.y*w+p.x]=uint(round(y.read(p).r*float(scale)));"
    @" if(p.x<w/2 && p.y<h/2) { uint i=w*h+p.y*w+p.x*2;"
    @" uint2 c=uint2(round(uv.read(p).rg*float(scale)));"
    @" dst[i]=c.x; dst[i+1]=c.y; } }";

typedef struct {
    CVPixelBufferRef frame;
    CMTime pts;
    unsigned errors;
} Frame;

static void receive(void *ctx,void *src,OSStatus st,VTDecodeInfoFlags flags,CVImageBufferRef img,CMTime pts,CMTime dur) {
    (void)src; (void)dur;
    Frame *f=ctx;
    if (st || (flags&kVTDecodeInfo_FrameDropped) || !img || f->frame) { ++f->errors; return; }
    f->frame=CVPixelBufferRetain(img);
    f->pts=pts;
}

static BOOL match(CVPixelBufferRef pb,CFStringRef key,CFStringRef want) {
    CFTypeRef v=CVBufferCopyAttachment(pb,key,NULL);
    BOOL ok=v && CFEqual(v,want);
    if (v) CFRelease(v);
    return ok;
}

static int deliver(CVPixelBufferRef pb,mach_port_t port,OSType pf,unsigned w,unsigned h,unsigned frame) {
    IOSurfaceRef surface=CVPixelBufferGetIOSurface(pb);
    if (!surface || CVPixelBufferGetPixelFormatType(pb)!=pf || CVPixelBufferGetPlaneCount(pb)!=2 ||
        CVPixelBufferGetWidth(pb)!=w || CVPixelBufferGetHeight(pb)!=h) return problem("VT output format",nil);
    const BOOL ten=pf==kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange;
    if (ten && !(match(pb,kCVImageBufferColorPrimariesKey,kCVImageBufferColorPrimaries_ITU_R_2020) &&
                 match(pb,kCVImageBufferTransferFunctionKey,kCVImageBufferTransferFunction_SMPTE_ST_2084_PQ) &&
                 match(pb,kCVImageBufferYCbCrMatrixKey,kCVImageBufferYCbCrMatrix_ITU_R_2020)))
        return problem("BT.2020 PQ",nil);
    return sendFrame(port,surface,frame);
}

static int decode(mach_port_t port,NSString *movie,unsigned frames,BOOL ten) {
    NSError *err=nil;
    AVURLAsset *asset=[AVURLAsset URLAssetWithURL:[NSURL fileURLWithPath:movie] options:nil];
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    AVAssetTrack *track=[asset tracksWithMediaType:AVMediaTypeVideo].firstObject;
    CMFormatDescriptionRef fmt=(__bridge CMFormatDescriptionRef)track.formatDescriptions.firstObject;
#pragma clang diagnostic pop
    if (!track || !fmt) return problem("video track",nil);
    CMVideoDimensions dims=CMVideoFormatDescriptionGetDimensions(fmt);
    unsigned w=dims.width,h=dims.height;
    if (!w || !h || w>4096 || h>4096 || ((w|h)&1))
        return problem("fixture dimensions",nil);
    AVAssetReader *reader=[AVAssetReader assetReaderWithAsset:asset error:&err];
    AVAssetReaderTrackOutput *out=[AVAssetReaderTrackOutput assetReaderTrackOutputWithTrack:track outputSettings:nil];
    if (![reader canAddOutput:out]) return problem("reader output",err);
    [reader addOutput:out];
    if (![reader startReading]) return problem("start reader",reader.error);
    OSType pf=ten ? kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange : kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
    NSDictionary *attrs=@{(__bridge id)kCVPixelBufferPixelFormatTypeKey:@(pf)};
    Frame f={};
    VTDecompressionOutputCallbackRecord cb={receive,&f};
    VTDecompressionSessionRef session=NULL;
    OSStatus st=VTDecompressionSessionCreate(NULL,fmt,NULL,(__bridge CFDictionaryRef)attrs,&cb,&session);
    if (st || !session) return problem("decoder session",nil);
    CFBooleanRef hw=NULL;
    st=VTSessionCopyProperty(session,kVTDecompressionPropertyKey_UsingHardwareAcceleratedVideoDecoder,NULL,&hw);
    BOOL ok=!st && hw==kCFBooleanTrue;
    if (hw) CFRelease(hw);
    if (!ok) fprintf(stderr,"VT hardware status %d\n",(int)st);
    unsigned count=0;
    // No reordering in these fixtures. Drain every sample before recycling its surface.
    while (ok && count<frames) @autoreleasepool {
        CMSampleBufferRef sb=[out copyNextSampleBuffer];
        if (!sb) break;
        if (!CMSampleBufferGetNumSamples(sb)) { CFRelease(sb); continue; }
        CMTime pts=CMSampleBufferGetPresentationTimeStamp(sb);
        if (CMSampleBufferGetNumSamples(sb)!=1 || VTDecompressionSessionDecodeFrame(session,sb,0,NULL,NULL) ||
            VTDecompressionSessionWaitForAsynchronousFrames(session) || f.errors || !f.frame ||
            !CMTIME_IS_NUMERIC(pts) || !CMTIME_IS_NUMERIC(f.pts) || CMTimeCompare(f.pts,pts)!=0 ||
            deliver(f.frame,port,pf,w,h,count)) ok=NO;
        CFRelease(sb);
        if (f.frame) CVPixelBufferRelease(f.frame);
        f.frame=NULL;
        if (ok) ++count;
    }
    if (VTDecompressionSessionFinishDelayedFrames(session)) ok=NO;
    if (VTDecompressionSessionWaitForAsynchronousFrames(session)) ok=NO;
    VTDecompressionSessionInvalidate(session);
    CFRelease(session);
    if (f.frame) { ok=NO; CVPixelBufferRelease(f.frame); }
    CMSampleBufferRef trailing;
    while (ok && (trailing=[out copyNextSampleBuffer])) {
        if (CMSampleBufferGetNumSamples(trailing)) ok=NO;
        CFRelease(trailing);
    }
    printf("decoded=%ux%u frames=%u errors=%u\n",w,h,count,f.errors);
    return !ok || f.errors || count!=frames || reader.status!=AVAssetReaderStatusCompleted;
}

static int consume(IOSurfaceRef surface,id<MTLDevice> d,id<MTLCommandQueue> q,id<MTLComputePipelineState> pso,
                   id<MTLBuffer> dst,BOOL ten,unsigned w,unsigned h,const uint8_t *ref,unsigned frame) {
    printf("frame=%u surface=%u\n",frame,IOSurfaceGetID(surface));
    id<MTLTexture> textures[2]={nil,nil};
    for (unsigned i=0;i<2;++i) {
        MTLPixelFormat fmt=ten ? (i ? MTLPixelFormatRG16Unorm : MTLPixelFormatR16Unorm)
                               : (i ? MTLPixelFormatRG8Unorm : MTLPixelFormatR8Unorm);
        MTLTextureDescriptor *desc=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:fmt
                                                        width:w>>i height:h>>i mipmapped:NO];
        desc.storageMode=MTLStorageModeShared;
        desc.usage=MTLTextureUsageShaderRead;
        textures[i]=[d newTextureWithDescriptor:desc iosurface:surface plane:i];
        if (!textures[i] || !textures[i].iosurface || IOSurfaceGetID(textures[i].iosurface)!=IOSurfaceGetID(surface) || textures[i].iosurfacePlane!=i ||
            textures[i].width!=(w>>i) || textures[i].height!=(h>>i)) return problem("IOSurface plane",nil);
    }
    memset(dst.contents,0xff,dst.length);
    uint32_t scale=ten ? 65535 : 255;
    id<MTLCommandBuffer> cb=[q commandBuffer];
    id<MTLComputeCommandEncoder> enc=[cb computeCommandEncoder];
    if (!enc) return problem("encoder",nil);
    [enc setComputePipelineState:pso];
    [enc setTexture:textures[0] atIndex:0];
    [enc setTexture:textures[1] atIndex:1];
    [enc setBuffer:dst offset:0 atIndex:0];
    [enc setBytes:&scale length:sizeof scale atIndex:1];
    [enc dispatchThreadgroups:MTLSizeMake((w+7)/8,(h+7)/8,1) threadsPerThreadgroup:MTLSizeMake(8,8,1)];
    [enc endEncoding];
    [cb commit];
    [cb waitUntilCompleted];
    if (cb.status!=MTLCommandBufferStatusCompleted || cb.error) return problem("GPU read",cb.error);
    const uint32_t *got=dst.contents;
    unsigned bad=0;
    for (unsigned i=0;i<w*h*3/2;i++) {
        uint32_t want=ten ? ((const uint16_t *)ref)[i] : ref[i];
        if (got[i]!=want && ++bad<=3)
            fprintf(stderr,"frame=%u %s index=%u got=%u want=%u\n",frame,i<w*h?"Y":"UV",i,got[i],want);
    }
    if (bad) { fprintf(stderr,"%u mismatches\n",bad); return 1; }
    return 0;
}

static int exercise(id<MTLDevice> d,char **argv,unsigned frames,BOOL ten) {
    NSError *err=nil;
    id<MTLCommandQueue> q=[d newCommandQueue];
    id<MTLLibrary> lib=[d newLibraryWithSource:source options:nil error:&err];
    if (!lib || !q) return problem("video library and queue",err);
    id<MTLComputePipelineState> pso=[d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"unpack"] error:&err];
    if (!pso) return problem("unpack pipeline",err);
    NSData *ref=[NSData dataWithContentsOfFile:@(argv[4]) options:NSDataReadingMappedAlways error:&err];
    if (!ref.length) return problem("reference",err);
    mach_port_t port=MACH_PORT_NULL;
    char *args[]={argv[0],"--decode",argv[2],argv[3],argv[4],argv[5],argv[6],NULL};
    pid_t child;
    if (channel(&child,args,&port)) return problem("decoder child",nil);
    unsigned w=0,h=0,count=0;
    id<MTLBuffer> dst=nil;
    OSType pf=ten ? kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange : kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
    while (count<frames) @autoreleasepool {
        mach_port_t ack=MACH_PORT_NULL;
        IOSurfaceRef s=receiveFrame(port,count,&ack);
        if (!s) { fprintf(stderr,"surface transfer failed at %u\n",count); break; }
        if (!count) {
            w=(unsigned)IOSurfaceGetWidth(s);
            h=(unsigned)IOSurfaceGetHeight(s);
            if (w && h && w<=4096 && h<=4096 && !((w|h)&1))
                dst=[d newBufferWithLength:w*h*3/2*sizeof(uint32_t) options:MTLResourceStorageModeShared];
        }
        const size_t step=(size_t)w*h*3/2*(ten?2:1);
        BOOL ok=dst && dst.contents && ref.length==frames*step && IOSurfaceGetPixelFormat(s)==pf &&
            IOSurfaceGetWidth(s)==w && IOSurfaceGetHeight(s)==h && IOSurfaceGetPlaneCount(s)==2 &&
            !consume(s,d,q,pso,dst,ten,w,h,(const uint8_t *)ref.bytes+count*step,count);
        CFRelease(s);
        if (replyFrame(ack,count,ok) || !ok) break;
        ++count;
    }
    mach_port_mod_refs(mach_task_self(),port,MACH_PORT_RIGHT_RECEIVE,-1);
    int status;
    if (waitpid(child,&status,0)!=child || !WIFEXITED(status) || WEXITSTATUS(status)!=0) return problem("decoder",nil);
    printf("video=%ux%u bits=%d frames=%u samples=%zu\n",w,h,ten?10:8,count,(size_t)count*w*h*3/2);
    return count!=frames;
}

int main(int argc,char **argv) {
    @autoreleasepool {
        if (geteuid()==0 || argc!=7) return problem("provider decoder movie reference frames depth",nil);
        if (NSProcessInfo.processInfo.thermalState>=NSProcessInfoThermalStateSerious) return 75;
        unsigned frames=(unsigned)atoi(argv[5]);
        BOOL ten=atoi(argv[6])==10;
        if (!frames || frames>4) return problem("fixture length",nil);
        if (!strcmp(argv[1],"--decode")) {
            mach_port_t port=MACH_PORT_NULL;
            if (channel(NULL,NULL,&port)) return problem("renderer port",nil);
            setenv("NVMTL_LOG_PATH","decoder.log",1);
            void *video=dlopen(argv[2],RTLD_LOCAL|RTLD_NOW);
            int32_t (*reg)(int)=video ? dlsym(video,"NMXVT_Register") : NULL;
            Dl_info info={};
            if (!reg || !dladdr((void *)reg,&info) || !info.dli_fname || strcmp(argv[2],info.dli_fname) || reg(5000))
                return problem("local decoder",nil);
            int rc=decode(port,@(argv[3]),frames,ten);
            mach_port_deallocate(mach_task_self(),port);
            return rc;
        }
        id<MTLDevice> d=provider(argv[1],NULL);
        if (!d || !singleProvider()) return problem("provider",nil);
        int rc=exercise(d,argv,frames,ten);
        check(singleProvider(),"single renderer");
        return rc || failed;
    }
}
