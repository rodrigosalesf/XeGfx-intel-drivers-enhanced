// SPDX-License-Identifier: BSD-2-Clause
// Compare the main display's Core Video callbacks with the nominal rate.
// No display configuration calls. The callback only copies timing data.
#include <CoreGraphics/CoreGraphics.h>
#include <CoreVideo/CoreVideo.h>
#include <dispatch/dispatch.h>
#include <stdatomic.h>
#include <stdio.h>
#include <unistd.h>

enum { COUNT=241 };
typedef struct { uint64_t now, output; int64_t video; int32_t scale; uint64_t flags; } Sample;
static Sample samples[COUNT];
static _Atomic unsigned count;
static dispatch_semaphore_t gate;

static CVReturn stamp(CVDisplayLinkRef link,const CVTimeStamp *now,const CVTimeStamp *output,
                      CVOptionFlags in,CVOptionFlags *out,void *ctx)
{
    (void)link; (void)in; (void)out; (void)ctx;
    const unsigned i=atomic_load_explicit(&count,memory_order_relaxed);
    if (i<COUNT) {
        samples[i]=(Sample){now->hostTime,output->hostTime,output->videoTime,output->videoTimeScale,output->flags};
        atomic_store_explicit(&count,i+1,memory_order_release);
        if (i+1==COUNT) dispatch_semaphore_signal(gate);
    }
    return kCVReturnSuccess;
}

int main(void)
{
    if (geteuid()==0) return 64;
    const CGDirectDisplayID id=CGMainDisplayID();
    if (!id || !CGDisplayIsActive(id) || CGDisplayIsAsleep(id)) return 75;
    const size_t w=CGDisplayPixelsWide(id), h=CGDisplayPixelsHigh(id);
    gate=dispatch_semaphore_create(0);
    CVDisplayLinkRef link=NULL;
    CVReturn rc=CVDisplayLinkCreateWithCGDisplay(id,&link);
    if (rc || !link) { fprintf(stderr,"FAIL CVDisplayLinkCreateWithCGDisplay %d\n",rc); return 1; }
    const CVTime nominal=CVDisplayLinkGetNominalOutputVideoRefreshPeriod(link);
    rc=CVDisplayLinkSetOutputCallback(link,stamp,NULL);
    if (rc==kCVReturnSuccess) rc=CVDisplayLinkStart(link);
    if (rc!=kCVReturnSuccess) { CVDisplayLinkRelease(link); return 2; }
    const long timeout=dispatch_semaphore_wait(gate,dispatch_time(DISPATCH_TIME_NOW,15*NSEC_PER_SEC));
    rc=CVDisplayLinkStop(link);
    const int stable=CVDisplayLinkGetCurrentCGDisplay(link)==id && CGMainDisplayID()==id &&
                     w==CGDisplayPixelsWide(id) && h==CGDisplayPixelsHigh(id);
    CVDisplayLinkRelease(link);
    if (rc || timeout || !stable || atomic_load_explicit(&count,memory_order_acquire)!=COUNT) return 3;
    const double freq=CVGetHostClockFrequency();
    if (freq<=0 || nominal.timeValue<=0 || nominal.timeScale<=0 || (nominal.flags&kCVTimeIsIndefinite)) return 4;
    printf("main %zux%zu internal=%d nominal=%.6f\n",w,h,CGDisplayIsBuiltin(id),nominal.timeScale/(double)nominal.timeValue);
    for (unsigned i=0;i<COUNT;++i) {
        const Sample s=samples[i];
        if (!(s.flags&kCVTimeStampHostTimeValid) || !(s.flags&kCVTimeStampVideoTimeValid) || s.scale<=0) return 5;
        if (!i) continue;
        const Sample a=samples[i-1];
        if (s.now<=a.now || s.output<=a.output || s.video<=a.video || s.scale!=a.scale) return 6;
        printf("%u %.6f %.6f %.6f\n",i,1e3*(s.now-a.now)/freq,1e3*(s.output-a.output)/freq,
               1e3*(s.video-a.video)/s.scale);
    }
    return 0;
}
