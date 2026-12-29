// A compute writer, filtered fragment reader and fixed-function source-over
// blend. A fresh process and private IOSurfaces, no display capture.
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <IOSurface/IOSurface.h>
#import <CoreGraphics/CoreGraphics.h>
#import <ImageIO/ImageIO.h>
#include <time.h>
#include <objc/runtime.h>
#include "Lab.h"
#include "Glass.h"

static void record(NSDictionary *row) {
    NSData *d=[NSJSONSerialization dataWithJSONObject:row options:NSJSONWritingSortedKeys error:NULL];
    if(!d||fwrite(d.bytes,1,d.length,stdout)!=d.length)exit(74);
    putchar('\n');fflush(stdout);
}
#define MUST(x) do{if(!(x)){fprintf(stderr,"line %d: %s\n",__LINE__,#x);return 2;}}while(0)
static uint64_t stamp(void){return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);}
static uint64_t cpu(void){return clock_gettime_nsec_np(CLOCK_PROCESS_CPUTIME_ID);}
// Inspect a scalar of this lab's own provider. Only diagnostics, outside the timing loop.
static int flagOf(id obj,const char *name) {
    Class cl=object_getClass(obj);
    Ivar iv=class_getInstanceVariable(cl,name);
    if(!iv||strcmp(ivar_getTypeEncoding(iv),@encode(BOOL)))return -1;
    const ptrdiff_t offset=ivar_getOffset(iv);
    if(offset<0||(size_t)offset+sizeof(BOOL)>class_getInstanceSize(cl))return -1;
    BOOL value=NO;
    memcpy(&value,(const char *)(__bridge const void *)obj+offset,sizeof(value));
    return value?1:0;
}
static const unsigned back[4]={12,28,54,204};

static IOSurfaceRef makeSurface(unsigned w,unsigned h,unsigned pitch,BOOL bgra){
    NSDictionary *props=@{(id)kIOSurfaceWidth:@(w),(id)kIOSurfaceHeight:@(h),
        (id)kIOSurfaceBytesPerElement:@4,(id)kIOSurfaceBytesPerRow:@(pitch),
        (id)kIOSurfacePixelFormat:@((uint32_t)(bgra?'BGRA':'RGBA'))};
    IOSurfaceRef surface=IOSurfaceCreate((__bridge CFDictionaryRef)props);
    if(!surface || IOSurfaceGetBytesPerRow(surface)!=pitch ||
       IOSurfaceGetAllocSize(surface)<pitch*h || IOSurfaceLock(surface,0,NULL))return NULL;
    memset(IOSurfaceGetBaseAddress(surface),0xa5,pitch*h);
    if(IOSurfaceUnlock(surface,0,NULL))return NULL;
    return surface;
}
static BOOL savePNG(const uint8_t *p,unsigned w,unsigned h,unsigned pitch,NSString *name){
    CGColorSpaceRef profile=CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGDataProviderRef provider=CGDataProviderCreateWithData(NULL,p,pitch*h,NULL);
    CGImageRef im=CGImageCreate(w,h,8,32,pitch,profile,
        kCGBitmapByteOrder32Little|kCGImageAlphaPremultipliedFirst,provider,NULL,NO,kCGRenderingIntentDefault);
    if(!im)return NO;
    NSMutableData *buf=[NSMutableData new];
    CGImageDestinationRef dest=CGImageDestinationCreateWithData((__bridge CFMutableDataRef)buf,CFSTR("public.png"),1,NULL);
    BOOL ok=NO;
    if(dest){CGImageDestinationAddImage(dest,im,NULL);ok=CGImageDestinationFinalize(dest);CFRelease(dest);}
    CGImageRelease(im);CGDataProviderRelease(provider);CGColorSpaceRelease(profile);
    return ok&&[buf writeToFile:name options:NSDataWritingWithoutOverwriting error:NULL];
}
typedef struct { unsigned sampled,sourceBad,blendBad,alphaBad,guard,maxError,steps,down; } Check;

static Check check(const uint8_t *src,const uint8_t *dst,const unsigned *cfg,
                   unsigned pitch,BOOL bgra,BOOL full,BOOL srgb) {
    double decoded[256];
    if(srgb)for(unsigned k=0;k<256;k++){
        const double encoded=k/255.;
        decoded[k]=(encoded<=0.04045?encoded/12.92:pow((encoded+0.055)/1.055,2.4))*255.;
    }
    Check c={}; const unsigned w=cfg[0],h=cfg[1];
    // Prepare the ideal input for a whole row, independent of GPU readback.
    uint8_t row[1920][4];
    for(unsigned y=0;y<h;y++) {
        if(!full && y!=0 && y!=h/2 && y!=h-1 && y!=cfg[3]%h)continue;
        const unsigned a=(255*y)/(h-1);
        const uint8_t *s=src+pitch*y,*d=dst+pitch*y;
        for(unsigned x=0;x<w;x++){
            unsigned t=255*x/(w-1);
            const unsigned rgb[]={24+215*t/255,(x<cfg[2]?82:168)+cfg[3],235-169*t/255};
            for(unsigned k=0;k<3;k++)row[x][k]=(uint8_t)((rgb[k]*a+127)/255);
            row[x][3]=(uint8_t)a;
        }
        for(unsigned x=0;x<w;x++) {
            unsigned badIn=0,badOut=0;
            const unsigned l=x?x-1:0,r=MIN(x+1,w-1);
            for(unsigned k=0;k<4;k++) {
                const unsigned q=k==0?2:(k==2?0:k);
                badIn|=s[4*x+(bgra?q:k)]!=row[x][k];
                unsigned filter=row[l][k]+2*row[x][k]+row[r][k];
                // One division after weighting, including destination alpha.
                unsigned ref=(filter*255+4*back[k]*(255-a)+510)/1020;
                if(srgb && k<3){
                    double f=(decoded[row[l][k]]+2*decoded[row[x][k]]+decoded[row[r][k]])/4;
                    ref=(unsigned)lround(f+back[k]*(255-a)/255.);
                }
                unsigned actual=d[4*x+q];
                unsigned error=actual>=ref?actual-ref:ref-actual;
                c.maxError=MAX(c.maxError,error);
                badOut|=error>1;
                if(k==3)c.alphaBad+=error>1;
            }
            if(y==h-1 && x) {
                c.steps+=d[4*x+2]!=d[4*(x-1)+2];
                c.down+=d[4*x+2]<d[4*(x-1)+2];
            }
            ++c.sampled;c.sourceBad+=badIn;c.blendBad+=badOut;
        }
        for(unsigned x=4*w;x<pitch;x++)c.guard+=(s[x]!=0xa5)+(d[x]!=0xa5);
    }
    return c;
}
int main(int argc,char **argv){@autoreleasepool{
    MUST(argc==6||argc==7);
    NSString *scenario=@(argv[1]); BOOL bgra=!strcmp(argv[2],"BGRA");
    MUST(bgra||!strcmp(argv[2],"RGBA"));
    unsigned w=(unsigned)atoi(argv[3]),h=(unsigned)atoi(argv[4]),frames=(unsigned)atoi(argv[5]);
    MUST(w>=256&&w<=1920&&h>=64&&h<=1080&&frames&&frames<=5000);
    const BOOL alias=[scenario isEqual:@"alias"]||[scenario isEqual:@"reader"];
    const BOOL explicitUsage=[scenario isEqual:@"explicit"];
    const BOOL srgb=[scenario isEqual:@"srgb"];
    MUST(alias||explicitUsage||srgb||[scenario isEqual:@"root"]);
    MUST(getenv("LAB_SIBLING")&&!strcmp(getenv("LAB_SIBLING"),"1"));
    id<MTLDevice> d=labDevice(); MUST(d&&labLocal&&labHandle&&labUUID);
    id<MTLCommandQueue> q=[d newCommandQueue];MUST(q);
    NSError *e=nil;
    NSString *program=[[NSString alloc] initWithBytes:Glass_metal length:Glass_metal_len encoding:NSUTF8StringEncoding];
    id<MTLLibrary> lib=[d newLibraryWithSource:program options:nil error:&e];
    if(!lib)fprintf(stderr,"%s\n",e.description.UTF8String);
    MUST(lib);
    id<MTLComputePipelineState> compute=[d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"ramp"] error:&e];
    MTLRenderPipelineDescriptor *p=[MTLRenderPipelineDescriptor new];
    p.vertexFunction=[lib newFunctionWithName:@"triangle"];
    p.fragmentFunction=[lib newFunctionWithName:@"soften"];
    MTLRenderPipelineColorAttachmentDescriptor *ca=p.colorAttachments[0];
    ca.pixelFormat=MTLPixelFormatBGRA8Unorm;ca.blendingEnabled=YES;
    ca.sourceRGBBlendFactor=ca.sourceAlphaBlendFactor=MTLBlendFactorOne;
    ca.destinationRGBBlendFactor=ca.destinationAlphaBlendFactor=MTLBlendFactorOneMinusSourceAlpha;
    id<MTLRenderPipelineState> render=[d newRenderPipelineStateWithDescriptor:p error:&e];
    if(!render||!compute)fprintf(stderr,"%s\n",e.description.UTF8String);
    MUST(render&&compute);
    unsigned pitch=((w*4+255)&~255u)+256u;
    IOSurfaceRef src=makeSurface(w,h,pitch,bgra),dst=makeSurface(w,h,pitch,YES); MUST(src&&dst);
    MTLTextureDescriptor *td=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:
        bgra?MTLPixelFormatBGRA8Unorm:MTLPixelFormatRGBA8Unorm width:w height:h mipmapped:NO];
    td.storageMode=MTLStorageModeShared;td.usage=MTLTextureUsageShaderRead;
    __attribute__((objc_precise_lifetime)) id<MTLTexture> first=alias?[d newTextureWithDescriptor:td iosurface:src plane:0]:nil;
    td.usage=explicitUsage?(MTLTextureUsageShaderWrite|MTLTextureUsageShaderRead):MTLTextureUsageUnknown;
    id<MTLTexture> writer=[d newTextureWithDescriptor:td iosurface:src plane:0];
    id<MTLTexture> reader=[scenario isEqual:@"reader"]?first:writer;
    const MTLPixelFormat formats[]={MTLPixelFormatRGBA8Unorm,MTLPixelFormatRGBA8Unorm_sRGB,
        MTLPixelFormatBGRA8Unorm,MTLPixelFormatBGRA8Unorm_sRGB,MTLPixelFormatR32Float,
        MTLPixelFormatRGBA8Uint,MTLPixelFormatRG16Float,MTLPixelFormatRGB10A2Unorm};
    unsigned views=0;
    for(unsigned i=0;i<sizeof(formats)/sizeof(*formats);++i)@autoreleasepool{
        id<MTLTexture> v=[writer newTextureViewWithPixelFormat:formats[i]];
        if(v&&v.pixelFormat==formats[i])views|=1u<<i;
    }
    if(srgb) reader=[writer newTextureViewWithPixelFormat:bgra?MTLPixelFormatBGRA8Unorm_sRGB:MTLPixelFormatRGBA8Unorm_sRGB];
    td.pixelFormat=MTLPixelFormatBGRA8Unorm;td.usage=MTLTextureUsageRenderTarget;
    id<MTLTexture> output=[d newTextureWithDescriptor:td iosurface:dst plane:0];
    MUST((!alias||first)&&writer&&reader&&output);
    record(@{@"type":@"case",@"scenario":scenario,@"format":@(argv[2]),@"width":@(w),@"height":@(h),@"frames":@(frames),@"views":@(views),
             @"direct":@(flagOf(writer,"_stex")),@"host":@(flagOf(writer,"_hostImg"))});
    unsigned failed=0;
    // Only the mixed-load runner requests a timed producer. Keep the
    // separate frame-count benchmark deterministic when this is unset.
    const char *duration=getenv("VFE_PRODUCER_MS");
    const unsigned ms=duration?(unsigned)atoi(duration):0;
    MUST(!duration||(ms>=1000&&ms<=8000&&frames==5000));
    const char *rate=getenv("VFE_FIXED_HZ");
    const BOOL fixed=rate&&ms==2800&&!strcmp(rate,"60");
    MUST(!rate||fixed);
    uint64_t epoch=stamp(),period=0;
    const char *base=getenv("VFE_LINK_NS"),*step=getenv("VFE_PERIOD_NS");
    if(base&&step){
        uint64_t origin=strtoull(base,NULL,10);
        period=strtoull(step,NULL,10);
        MUST(fixed&&period>=16000000&&period<=17000000&&origin<=epoch&&epoch-origin<70000000000ULL);
        epoch=origin+((epoch-origin)/period+1)*period;
    }
    const uint64_t stop=ms?epoch+1000000ULL*ms:0;
    for(unsigned i=0;i<frames;i++)@autoreleasepool{
        if(fixed) {
            if(i>=168)break;
            const uint64_t due=epoch+(period?i*period:i*1000000000ULL/60);
            for(;;){
                const uint64_t now=stamp();
                if(now>=due)break;
                struct timespec left={0,(long)(due-now)};
                nanosleep(&left,NULL);
            }
        } else if(i&&stop&&stamp()>=stop)break;
        unsigned cfg[4]={w,h,w/4+(i*19+w/8)%(w/2),i%64};
        const uint64_t ct=cpu(),t0=stamp();
        id<MTLCommandBuffer> cb=[q commandBuffer]; MUST(cb);
        id<MTLComputeCommandEncoder> ce=[cb computeCommandEncoder]; MUST(ce);
        [ce setComputePipelineState:compute];[ce setTexture:writer atIndex:0];
        [ce setBytes:cfg length:sizeof cfg atIndex:0];
        [ce dispatchThreads:MTLSizeMake(w,h,1) threadsPerThreadgroup:MTLSizeMake(8,8,1)];
        [ce endEncoding];
        MTLRenderPassDescriptor *rp=[MTLRenderPassDescriptor renderPassDescriptor];
        rp.colorAttachments[0].texture=output;
        rp.colorAttachments[0].loadAction=MTLLoadActionClear;
        rp.colorAttachments[0].storeAction=MTLStoreActionStore;
        rp.colorAttachments[0].clearColor=MTLClearColorMake(back[0]/255.,back[1]/255.,back[2]/255.,back[3]/255.);
        id<MTLRenderCommandEncoder> re=[cb renderCommandEncoderWithDescriptor:rp]; MUST(re);
        [re setRenderPipelineState:render];[re setFragmentTexture:reader atIndex:0];
        [re setFragmentBytes:&w length:sizeof w atIndex:0];
        [re drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];[re endEncoding];
        const uint64_t t1=stamp();[cb commit];const uint64_t t2=stamp();
        [cb waitUntilCompleted]; const uint64_t t3=stamp(),ct3=cpu();
        MUST(cb.status==MTLCommandBufferStatusCompleted&&!cb.error);
        MUST(!IOSurfaceLock(src,kIOSurfaceLockReadOnly,NULL));
        MUST(!IOSurfaceLock(dst,kIOSurfaceLockReadOnly,NULL));
        BOOL full=frames<=16||i==0||i==frames-1||i%16==0;
        Check c=check(IOSurfaceGetBaseAddress(src),IOSurfaceGetBaseAddress(dst),cfg,pitch,bgra,full,srgb);
        if(i==0&&argc==7) MUST(savePNG(IOSurfaceGetBaseAddress(dst),w,h,pitch,@(argv[6])));
        MUST(!IOSurfaceUnlock(dst,kIOSurfaceLockReadOnly,NULL));
        MUST(!IOSurfaceUnlock(src,kIOSurfaceLockReadOnly,NULL));
        failed+=c.guard||c.sourceBad||c.blendBad||c.down||c.steps<(srgb?145u:200u);
        record(@{@"type":@"frame",@"index":@(i),@"begin_ns":@(t0),@"end_ns":@(t3),
            @"encode_us":@((t1-t0)/1000.),@"commit_us":@((t2-t1)/1000.),
            @"finish_us":@((t3-t1)/1000.),@"cpu_us":@((ct3-ct)/1000.),@"total_us":@((t3-t0)/1000.),
            @"sampled":@(c.sampled),@"source_bad":@(c.sourceBad),@"blend_bad":@(c.blendBad),
            @"alpha_bad":@(c.alphaBad),@"step_count":@(c.steps),@"max_error":@(c.maxError),
            @"reversals":@(c.down),@"guard":@(c.guard),@"full":@(full)});
    }
    labReport();CFRelease(src);CFRelease(dst);return failed?1:0;
}}
