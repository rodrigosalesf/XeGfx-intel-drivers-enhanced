// Offscreen CALayer composition targeting the selected device through public
// CARenderer, followed by a separate 3x3 Metal filter over a shared IOSurface.
// The CPU derives its reference from the actual native input at every pixel.
#import <Foundation/Foundation.h>
#import <QuartzCore/QuartzCore.h>
#import <Metal/Metal.h>
#import <IOSurface/IOSurface.h>
#import <CoreGraphics/CoreGraphics.h>
#import <ImageIO/ImageIO.h>
#include <mach-o/dyld.h>
#include <time.h>
#include <CommonCrypto/CommonDigest.h>
#include "Lab.h"

#define CHECK(x) do{if(!(x)){fprintf(stderr,"line %d: %s\n",__LINE__,#x);return 2;}}while(0)
static void record(NSDictionary *row){
    NSData *d=[NSJSONSerialization dataWithJSONObject:row options:NSJSONWritingSortedKeys error:NULL];
    if(!d||fwrite(d.bytes,1,d.length,stdout)!=d.length)exit(74);
    putchar('\n');fflush(stdout);
}
static int providers(void){
    int n=0;
    for(uint32_t i=0;i<_dyld_image_count();i++){
        const char *name=_dyld_get_image_name(i);
        if(name&&[[@(name) lastPathComponent] isEqual:@"NVMTLDriverXe"])++n;
    }
    return n;
}
static uint64_t stamp(void){return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);}
enum { W=640,H=360,STEP=W*4,ROW=STEP+256 };
static id color(double r,double g,double b,double a){
    return CFBridgingRelease(CGColorCreateSRGB(r,g,b,a));
}
static CALayer *add(CALayer *root,CGRect frame,CGFloat radius,id fill){
    CALayer *l=[CALayer layer];l.frame=frame;l.cornerRadius=radius;l.backgroundColor=(__bridge CGColorRef)fill;
    [root addSublayer:l];return l;
}
static BOOL png(const void *p,unsigned pitch,CGColorSpaceRef cs,NSString *name){
    CGDataProviderRef dp=CGDataProviderCreateWithData(NULL,p,H*pitch,NULL);
    CGImageRef im=CGImageCreate(W,H,8,32,pitch,cs,kCGBitmapByteOrder32Little|kCGImageAlphaPremultipliedFirst,
                                  dp,NULL,NO,kCGRenderingIntentDefault);
    if(!im)return NO;
    NSMutableData *buf=[NSMutableData new];
    CGImageDestinationRef dst=CGImageDestinationCreateWithData((__bridge CFMutableDataRef)buf,CFSTR("public.png"),1,NULL);
    BOOL ok=NO;
    if(dst){CGImageDestinationAddImage(dst,im,NULL);ok=CGImageDestinationFinalize(dst);CFRelease(dst);}
    CGImageRelease(im);CGDataProviderRelease(dp);
    return ok&&[buf writeToFile:name options:NSDataWritingWithoutOverwriting error:NULL];
}
static NSString *digest(const void *bytes,size_t n){
    uint8_t out[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256(bytes,(CC_LONG)n,out);
    char hex[CC_SHA256_DIGEST_LENGTH*2+1];
    for(unsigned i=0;i<sizeof out;i++)snprintf(hex+2*i,3,"%02x",out[i]);
    return @(hex);
}
static NSString *kernelSource=
@"#include <metal_stdlib>\n"
"using namespace metal;\n"
"kernel void smooth(texture2d<float,access::read> src [[texture(0)]],"
" texture2d<float,access::write> dst [[texture(1)]],uint2 p [[thread_position_in_grid]]){"
" int2 end=int2(src.get_width(),src.get_height())-1;"
" float4 sum=0;"
" for(int y=-1;y<=1;y++)for(int x=-1;x<=1;x++){"
"  sum+=src.read(uint2(clamp(int2(p)+int2(x,y),int2(0),end)))*float((2-abs(x))*(2-abs(y)));"
" }"
" dst.write(sum/16.f,p);"
"}\n"
"kernel void prepass(texture2d<float,access::read> src [[texture(0)]],"
" texture2d<float,access::write> dst [[texture(1)]],uint2 p [[thread_position_in_grid]]){"
" dst.write(float4(src.read(p).rgb*.5f,1.f),p);"
"}\n"
"kernel void inspect(texture2d<float,access::read> src [[texture(1)]],"
" device uint4 *probe [[buffer(0)]],uint2 p [[thread_position_in_grid]]){"
" if(p.x==0 && p.y==0)probe[0]=uint4(round(src.read(uint2(0))*255.f));"
"}";

int main(int argc,char **argv){@autoreleasepool{
    CHECK(argc==3&&getenv("LAB_SIBLING")&&!strcmp(getenv("LAB_SIBLING"),"1"));
    int n=atoi(argv[1]);CHECK(n>=2&&n<=240);
    BOOL reused=!strcmp(argv[2],"alias");
    BOOL view=!strcmp(argv[2],"view"),change=!strcmp(argv[2],"switch"),replace=!strcmp(argv[2],"replace");
    CHECK(reused||view||change||replace||!strcmp(argv[2],"root"));
    id<MTLDevice> dev=labDevice(); CHECK(dev&&labLocal&&labHandle&&labUUID);
    id<MTLCommandQueue> q=[dev newCommandQueue]; CHECK(q);
    CGColorSpaceRef cs=CGColorSpaceCreateWithName(kCGColorSpaceSRGB); CHECK(cs);
    MTLTextureDescriptor *native=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:W height:H mipmapped:NO];
    native.storageMode=MTLStorageModePrivate;
    native.usage=MTLTextureUsageShaderRead|MTLTextureUsageRenderTarget;
    id<MTLTexture> target=[dev newTextureWithDescriptor:native]; CHECK(target);
    id<MTLBuffer> readback=[dev newBufferWithLength:STEP*H options:MTLResourceStorageModeShared]; CHECK(readback);
    NSDictionary *params=@{kCARendererMetalCommandQueue:q,kCARendererColorSpace:(__bridge id)cs};
    CARenderer *renderer=[CARenderer rendererWithMTLTexture:target options:params]; CHECK(renderer);
    [CATransaction begin];[CATransaction setDisableActions:YES];
    CAGradientLayer *bg=[CAGradientLayer layer];
    bg.frame=CGRectMake(0,0,W,H);
    bg.startPoint=CGPointMake(0,0);bg.endPoint=CGPointMake(1,1);
    bg.colors=@[color(.022,.072,.18,1),color(.038,.54,.72,1),color(.93,.58,.28,1)];
    add(bg,CGRectMake(310,40,208,208),104,color(.88,.31,.24,.68));
    add(bg,CGRectMake(62,144,240,156),31,color(.18,.12,.71,.64));
    CALayer *tile=add(bg,CGRectMake(104,78,344,190),28,color(1,1,1,.31));
    tile.borderColor=(__bridge CGColorRef)color(1,1,1,.62);
    tile.borderWidth=1.5;
    tile.shadowOpacity=.25;tile.shadowRadius=15;tile.shadowOffset=CGSizeMake(0,-6);
    add(tile,CGRectMake(23,22,90,146),14,color(.03,.08,.20,.57));
    for(int k=0;k<4;k++)add(tile,CGRectMake(37,120-k*25,k%2==0?56:40,8),4,color(1,1,1,.66));
    for(int k=0;k<5;k++)add(tile,CGRectMake(137+k*38,35,28,42+17*(k%3)+24*(k%2)),8,
                          color(.10+.14*k,.36+.09*k,.70,.83));
    add(tile,CGRectMake(138,140,139,10),5,color(1,1,1,.95));
    renderer.bounds=bg.bounds;renderer.layer=bg;
    [CATransaction commit];[CATransaction flush];
    NSDictionary *props=@{(id)kIOSurfaceWidth:@(W),(id)kIOSurfaceHeight:@(H),
        (id)kIOSurfaceBytesPerElement:@4,(id)kIOSurfaceBytesPerRow:@(ROW),
        (id)kIOSurfacePixelFormat:@((uint32_t)'BGRA')};
    IOSurfaceRef surf=IOSurfaceCreate((__bridge CFDictionaryRef)props);CHECK(surf);
    CHECK(IOSurfaceGetBytesPerRow(surf)==ROW&&IOSurfaceGetAllocSize(surf)>=ROW*H);
    CHECK(!IOSurfaceLock(surf,0,NULL));
    memset(IOSurfaceGetBaseAddress(surf),0xa5,ROW*H);
    CHECK(!IOSurfaceUnlock(surf,0,NULL));
    MTLTextureDescriptor *shared=[native copy];shared.storageMode=MTLStorageModeShared;
    shared.usage=MTLTextureUsageShaderRead;
    __attribute__((objc_precise_lifetime)) id<MTLTexture> prior=reused?[dev newTextureWithDescriptor:shared iosurface:surf plane:0]:nil;
    CHECK(!reused||prior);
    shared.usage=MTLTextureUsageUnknown;
    id<MTLTexture> writer=[dev newTextureWithDescriptor:shared iosurface:surf plane:0]; CHECK(writer);
    if(view){writer=[writer newTextureViewWithPixelFormat:shared.pixelFormat];CHECK(writer);}
    id<MTLTexture> alt=nil;
    if(replace){
        shared.usage=MTLTextureUsageShaderWrite|MTLTextureUsageShaderRead;
        alt=[dev newTextureWithDescriptor:shared iosurface:surf plane:0];CHECK(alt);
    }
    id<MTLBuffer> probe=[dev newBufferWithLength:16 options:MTLResourceStorageModeShared];CHECK(probe.contents);
    NSError *err=nil;
    id<MTLLibrary> lib=[dev newLibraryWithSource:kernelSource options:nil error:&err];
    if(!lib)fprintf(stderr,"%s\n",err.description.UTF8String);
    CHECK(lib);
    id<MTLComputePipelineState> ps=[dev newComputePipelineStateWithFunction:[lib newFunctionWithName:@"smooth"] error:&err];
    if(!ps)fprintf(stderr,"%s\n",err.description.UTF8String);
    CHECK(ps);
    id<MTLComputePipelineState> first=nil;
    if(change||replace){
        first=[dev newComputePipelineStateWithFunction:[lib newFunctionWithName:change?@"inspect":@"prepass"] error:&err];
        CHECK(first);
    }
    uint8_t *last=calloc(STEP,H);CHECK(last);
    unsigned failures=0;
    CFTimeInterval epoch=CACurrentMediaTime();
    // First use of CARenderer may initialize its internal surfaces. Wait for the
    // unmeasured render on this queue before beginning the identical moving scene.
    [renderer beginFrameAtTime:epoch timeStamp:NULL];
    [renderer addUpdateRect:renderer.bounds];[renderer render];[renderer endFrame];
    id<MTLCommandBuffer> warm=[q commandBuffer];CHECK(warm);
    id<MTLBlitCommandEncoder> wb=[warm blitCommandEncoder];CHECK(wb);
    [wb copyFromTexture:target sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0)
             sourceSize:MTLSizeMake(W,H,1) toBuffer:readback destinationOffset:0
        destinationBytesPerRow:STEP destinationBytesPerImage:STEP*H];
    [wb endEncoding];[warm commit];[warm waitUntilCompleted];
    CHECK(warm.status==MTLCommandBufferStatusCompleted&&!warm.error);
    memcpy(last,readback.contents,STEP*H);
    epoch+=1.0/60.0;
    for(int i=0;i<n;i++)@autoreleasepool{
        [CATransaction begin];[CATransaction setDisableActions:YES];
        tile.position=CGPointMake(224+8*abs(24-(i%48)),180+2*abs(16-(i%32)));
        [CATransaction commit];[CATransaction flush];
        const uint64_t begin=stamp();
        [renderer beginFrameAtTime:epoch+i/60.0 timeStamp:NULL];
        [renderer addUpdateRect:renderer.bounds];
        [renderer render];[renderer endFrame];
        id<MTLCommandBuffer> cb=[q commandBuffer];CHECK(cb);
        id<MTLComputeCommandEncoder> enc=[cb computeCommandEncoder];CHECK(enc);
        if(first){
            [enc setComputePipelineState:first];
            [enc setTexture:writer atIndex:1];
            if(replace){
                [enc setTexture:target atIndex:0];
                [enc dispatchThreads:MTLSizeMake(W,H,1) threadsPerThreadgroup:MTLSizeMake(8,8,1)];
            }else{
                [enc setBuffer:probe offset:0 atIndex:0];
                [enc dispatchThreadgroups:MTLSizeMake(1,1,1) threadsPerThreadgroup:MTLSizeMake(1,1,1)];
            }
            [enc memoryBarrierWithScope:MTLBarrierScopeTextures];
        }
        [enc setComputePipelineState:ps];[enc setTexture:target atIndex:0];
        if(!change)[enc setTexture:replace?alt:writer atIndex:1];
        [enc dispatchThreads:MTLSizeMake(W,H,1) threadsPerThreadgroup:MTLSizeMake(8,8,1)];
        [enc endEncoding];
        id<MTLBlitCommandEncoder> copy=[cb blitCommandEncoder];CHECK(copy);
        [copy copyFromTexture:target sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0)
                   sourceSize:MTLSizeMake(W,H,1) toBuffer:readback destinationOffset:0
       destinationBytesPerRow:STEP destinationBytesPerImage:STEP*H];
        [copy endEncoding];[cb commit];[cb waitUntilCompleted];
        const uint64_t end=stamp();
        CHECK(cb.status==MTLCommandBufferStatusCompleted&&!cb.error);
        CHECK(!IOSurfaceLock(surf,kIOSurfaceLockReadOnly,NULL));
        const uint8_t *in=readback.contents,*out=IOSurfaceGetBaseAddress(surf);
        unsigned stale=0,bad=0,peak=0,guard=0,moved=0,opaque=0,prepassPixels=0;
        for(int y=0;y<H;y++){
            for(int x=0;x<W;x++){
                const uint8_t *at=out+y*ROW+x*4,*before=in+y*STEP+x*4;
                moved+=!!memcmp(before,last+y*STEP+x*4,4);
                opaque+=before[3]==255;
                int error=0;
                for(int k=0;k<4;k++){
                    int sum=0;
                    for(int j=-1;j<=1;j++)for(int u=-1;u<=1;u++)
                        sum+=in[MIN(H-1,MAX(0,y+j))*STEP+MIN(W-1,MAX(0,x+u))*4+k]*(2-abs(u))*(2-abs(j));
                    error=MAX(error,abs((sum+8)/16-at[k]));
                }
                stale+=at[0]==165&&at[1]==165&&at[2]==165&&at[3]==165;
                if(replace && error>1 && at[3]==255) {
                    // The discarded pass writes input * 0.5 to RGB. Allow one level of conversion error.
                    BOOL previous=YES;
                    for(int k=0;k<3;k++)previous=previous && abs(2*(int)at[k]-(int)before[k])<=2;
                    prepassPixels+=previous;
                }
                peak=MAX(peak,(unsigned)error);bad+=error>1;
            }
            for(int x=STEP;x<ROW;x++)guard+=out[y*ROW+x]!=0xa5;
        }
        if(!i||i==n/2){
            CHECK(png(in,STEP,cs,[NSString stringWithFormat:@"camadas-%d.png",i]));
            CHECK(png(out,ROW,cs,[NSString stringWithFormat:@"filtro-%d.png",i]));
        }
        NSString *input=digest(in,STEP*H),*output=digest(out,ROW*H);
        memcpy(last,in,STEP*H);
        CHECK(!IOSurfaceUnlock(surf,kIOSurfaceLockReadOnly,NULL));
#ifdef VFE_LOAD
        mach_task_basic_info_data_t mem={0};
        mach_msg_type_number_t count=MACH_TASK_BASIC_INFO_COUNT;
        CHECK(task_info(mach_task_self(),MACH_TASK_BASIC_INFO,(task_info_t)&mem,&count)==KERN_SUCCESS);
        NSProcessInfoThermalState thermal=NSProcessInfo.processInfo.thermalState;
        CHECK(thermal<NSProcessInfoThermalStateSerious);
#endif
        record(@{@"type":@"frame",@"frame":@(i),@"case":@(argv[2]),@"input":input,@"output":output,@"opaque":@(opaque),@"moved":@(moved),@"max_error":@(peak),
                 @"bad":@(bad),@"unchanged":@(stale),@"prepass_pixels":@(prepassPixels),@"guard":@(guard),@"pixels":@(W*H),
#ifdef VFE_LOAD
                 @"begin_ns":@(begin),@"end_ns":@(end),@"verified_ns":@(stamp()),
                 @"rss":@(mem.resident_size),@"thermal":@(thermal),
#endif
                 @"elapsed_us":@((end-begin)/1000.),@"providers":@(providers())});
        CHECK(!guard&&moved>500&&opaque==W*H&&providers()==1);
        failures+=bad!=0;
    }
    labReport();free(last);renderer.layer=nil;CFRelease(surf);CGColorSpaceRelease(cs);
    return failures?1:0;
}}
