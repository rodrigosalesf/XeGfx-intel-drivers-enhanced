// SPDX-License-Identifier: BSD-2-Clause
// Offscreen, silent, local AVPlayer seeks. Map the returned surfaces only for
// the test oracle. No changes to display, audio, preferences or device state.
#import <AVFoundation/AVFoundation.h>
#import <CoreVideo/CoreVideo.h>
#import <CommonCrypto/CommonDigest.h>
#import <dlfcn.h>
#import <mach/mach.h>
#import <sys/sysctl.h>
#import <unistd.h>
#import <stdatomic.h>
#import <time.h>

static int fail(const char *what, NSError *e)
{
    fprintf(stderr, "FAIL %s (%ld)\n", what, (long)e.code);
    return 1;
}

static double now(void)
{
    return clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW) / 1e9;
}

static void tick(void)
{
    [NSRunLoop.currentRunLoop runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.005]];
}

static uint64_t footprint(void)
{
    task_vm_info_data_t info;
    mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
    return task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&info, &count)==KERN_SUCCESS ? info.phys_footprint : 0;
}

static BOOL attachment(CVPixelBufferRef pb, CFStringRef key, CFStringRef want)
{
    CFTypeRef value = CVBufferCopyAttachment(pb, key, NULL);
    BOOL ok = value && CFEqual(value,want);
    if (value) CFRelease(value);
    return ok;
}

static BOOL digest(CVPixelBufferRef pb, OSType format, char hex[65])
{
    const size_t bytes = format=='x420' ? 2 : 1;
    if (CVPixelBufferGetWidth(pb)!=640 || CVPixelBufferGetHeight(pb)!=360 ||
        CVPixelBufferGetPixelFormatType(pb)!=format || CVPixelBufferGetPlaneCount(pb)!=2 ||
        !CVPixelBufferGetIOSurface(pb)) return NO;
    if (format=='x420' &&
        (!attachment(pb,kCVImageBufferColorPrimariesKey,kCVImageBufferColorPrimaries_ITU_R_2020) ||
         !attachment(pb,kCVImageBufferTransferFunctionKey,kCVImageBufferTransferFunction_SMPTE_ST_2084_PQ) ||
         !attachment(pb,kCVImageBufferYCbCrMatrixKey,kCVImageBufferYCbCrMatrix_ITU_R_2020))) return NO;
    if (CVPixelBufferLockBaseAddress(pb,kCVPixelBufferLock_ReadOnly)) return NO;
    BOOL ok = YES;
    CC_SHA256_CTX hash;
    CC_SHA256_Init(&hash);
    for (size_t p=0; p<2; ++p) {
        const uint8_t *base = CVPixelBufferGetBaseAddressOfPlane(pb,p);
        size_t stride = CVPixelBufferGetBytesPerRowOfPlane(pb,p);
        if (!base || stride<640*bytes || CVPixelBufferGetWidthOfPlane(pb,p)!=(640u>>p) ||
            CVPixelBufferGetHeightOfPlane(pb,p)!=(360u>>p)) { ok=NO; break; }
        for (unsigned y=0; y<(360u>>p); y++) CC_SHA256_Update(&hash,base+y*stride,(CC_LONG)(640*bytes));
    }
    if (CVPixelBufferUnlockBaseAddress(pb,kCVPixelBufferLock_ReadOnly)) ok=NO;
    unsigned char sum[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256_Final(sum,&hash);
    for (unsigned i=0; i<sizeof sum; i++) snprintf(hex+2*i,3,"%02x",sum[i]);
    return ok;
}

int main(int argc, char **argv) { @autoreleasepool {
    setbuf(stdout,NULL);
    int stage = 0;
    size_t len = sizeof stage;
    if (argc!=4 || !geteuid() || sysctlbyname("debug.xegfx_stage",&stage,&len,NULL,0) || stage!=7 ||
        (strcmp(argv[3],"420v") && strcmp(argv[3],"x420"))) return 64;
    const OSType format = *argv[3]=='x' ? 'x420' : '420v';
    void *image = dlopen(argv[1],RTLD_NOW|RTLD_LOCAL);
    int32_t (*reg)(int) = image ? (int32_t (*)(int))dlsym(image,"NMXVT_Register") : NULL;
    if (!reg || reg(5000)) return fail("registration",nil);
    NSURL *url = [NSURL fileURLWithPath:@(argv[2])];
    AVPlayerItem *item = [AVPlayerItem playerItemWithURL:url];
    AVPlayerItemVideoOutput *out = [[AVPlayerItemVideoOutput alloc] initWithPixelBufferAttributes:@{
        (__bridge id)kCVPixelBufferPixelFormatTypeKey:@(format),
        (__bridge id)kCVPixelBufferIOSurfacePropertiesKey:@{},
        (__bridge id)kCVPixelBufferMetalCompatibilityKey:@YES}];
    out.suppressesPlayerRendering = YES;
    [item addOutput:out];
    AVPlayer *player = [AVPlayer playerWithPlayerItem:item];
    player.muted = YES;
    double limit = now()+10;
    while (item.status==AVPlayerItemStatusUnknown && now()<limit) tick();
    if (item.status!=AVPlayerItemStatusReadyToPlay) return fail("item not ready",item.error);
    const int targets[] = {1,28,31,62,12,59,60,29,30,74,3,89,0,61,15,87};
    for (unsigned i=0; i<sizeof targets/sizeof *targets; i++) @autoreleasepool {
        if (NSProcessInfo.processInfo.thermalState>=NSProcessInfoThermalStateSerious) return 75;
        CMTime target = CMTimeMake(targets[i],30);
        __block _Atomic int done = 0;
        double start = now();
        [player seekToTime:target toleranceBefore:kCMTimeZero toleranceAfter:kCMTimeZero
          completionHandler:^(BOOL finished){ done = finished ? 1 : -1; }];
        limit = start+5;
        while (!done && now()<limit) tick();
        if (done!=1) return fail("seek",item.error);
        CMTime display = kCMTimeInvalid;
        CVPixelBufferRef pb = NULL;
        while (!pb && now()<limit) {
            if ([out hasNewPixelBufferForItemTime:target]) pb = [out copyPixelBufferForItemTime:target itemTimeForDisplay:&display];
            if (!pb) tick();
        }
        if (!pb) return fail("no picture",item.error);
        double ms = (now()-start)*1000;
        char hex[65];
        BOOL ok = digest(pb,format,hex);
        CVPixelBufferRelease(pb);
        if (!ok) return fail("planar IOSurface or colour metadata",nil);
        if (!CMTIME_IS_NUMERIC(display) || CMTimeCompare(target,display)) return fail("presentation timestamp",nil);
        printf("seek %d sha256 %s ms %.3f footprint %llu\n",targets[i],hex,ms,(unsigned long long)footprint());
    }
    [item removeOutput:out];
    [player replaceCurrentItemWithPlayerItem:nil];
    printf("PASS AVPlayer %s\n",argv[3]);
    return 0;
}}
