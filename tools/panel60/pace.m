// SPDX-License-Identifier: BSD-2-Clause
// Local presentation probe, not a driver or a global compositor setting.
// A visible, click-through test window clears a drawable once per refresh.
// The optional composition uses moving translucent layers and an in-window
// effect. It never captures the desktop or drives another application.
#import <AppKit/AppKit.h>
#import <CoreVideo/CoreVideo.h>
#import <QuartzCore/QuartzCore.h>
#import <Metal/Metal.h>
#include <mach-o/dyld.h>
#include <uuid/uuid.h>
#include <sys/sysctl.h>
#include <stdatomic.h>
#include <math.h>
#include <stdlib.h>
#include <unistd.h>

enum { Warm = 30, Count = 240, Total = Count + Warm };
typedef struct {
    unsigned tick;
    NSUInteger identifier;
    uint64_t acquire, encode;
    double begin, when;
    atomic_uint complete, presented;
} Frame;
static Frame frames[Total];
static dispatch_semaphore_t refresh;
static atomic_uint pulses, callbacks;
static atomic_bool finished, stop, measuring;
static int result;

// Verify the normal system bundle in this process, without changing plugin
// search paths. An integrated GPU can legitimately advertise lowPower = NO.
static BOOL provider(void) {
    const char *expected = "/Library/GPUBundles/NVMTLDriverXe.bundle/Contents/MacOS/NVMTLDriverXe";
    for (uint32_t i=0; i<_dyld_image_count(); ++i) {
        const char *name = _dyld_get_image_name(i);
        if (!name || strcmp(name,expected)) continue;
        const struct mach_header_64 *header = (const void *)_dyld_get_image_header(i);
        if (!header || header->magic!=MH_MAGIC_64) return NO;
        const uint8_t *p = (const uint8_t *)(header+1);
        size_t left = header->sizeofcmds;
        for (uint32_t k=0; k<header->ncmds; ++k) {
            if (left<sizeof(struct load_command)) return NO;
            const struct load_command *cmd = (const void *)p;
            if (cmd->cmdsize<sizeof *cmd || cmd->cmdsize>left) return NO;
            if (cmd->cmd==LC_UUID && cmd->cmdsize==sizeof(struct uuid_command)) {
                uuid_string_t identifier;
                uuid_unparse_upper(((const struct uuid_command *)cmd)->uuid,identifier);
                printf("provider %s\n",identifier);
                return YES;
            }
            left-=cmd->cmdsize;
            p+=cmd->cmdsize;
        }
    }
    return NO;
}
static uint64_t now(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }

static CVReturn pulse(CVDisplayLinkRef link, const CVTimeStamp *in, const CVTimeStamp *out,
                      CVOptionFlags flags, CVOptionFlags *unused, void *ctx) {
    (void)link; (void)in; (void)out; (void)flags; (void)unused; (void)ctx;
    atomic_fetch_add(&pulses, 1);
    dispatch_semaphore_signal(refresh);
    return kCVReturnSuccess;
}

static void move(CALayer *layer, NSString *key, CGFloat lo, CGFloat hi, double duration) {
    CABasicAnimation *a = [CABasicAnimation animationWithKeyPath:key];
    a.fromValue = @(lo); a.toValue = @(hi);
    a.duration = duration; a.autoreverses = YES; a.repeatCount = HUGE_VALF;
    a.timingFunction = [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseInEaseOut];
    [layer addAnimation:a forKey:key];
}

static void addLayers(NSView *container) {
    // Clip all compositing to the client. Keep this sibling separate from
    // the CAMetalLayer so the presentation mechanism stays identical.
    NSVisualEffectView *overlay = [[NSVisualEffectView alloc] initWithFrame:NSInsetRect(container.bounds,22,18)];
    overlay.blendingMode = NSVisualEffectBlendingModeWithinWindow;
    overlay.material = NSVisualEffectMaterialSidebar;
    overlay.state = NSVisualEffectStateActive;
    [container addSubview:overlay];
    NSView *cards = [[NSView alloc] initWithFrame:container.bounds];
    cards.wantsLayer = YES;
    cards.layer.masksToBounds = YES;
    [container addSubview:cards];
    for (unsigned i=0; i<28; ++i) {
        CALayer *card = [CALayer layer];
        card.bounds = CGRectMake(0,0,150 + (i%4)*29,65 + (i%5)*9);
        card.position = CGPointMake(110, 37 + 41*(i%8));
        card.cornerRadius = 15; card.borderWidth = 1;
        card.borderColor = [NSColor colorWithWhite:1 alpha:0.36].CGColor;
        card.backgroundColor = [NSColor colorWithHue:0.47+(i%7)*0.035 saturation:0.66
                                          brightness:0.50+(i%4)*0.11 alpha:0.32].CGColor;
        card.shadowColor = NSColor.blackColor.CGColor;
        card.shadowRadius = 7; card.shadowOpacity = 0.17;
        card.shadowOffset = CGSizeMake(0,-3);
        [cards.layer addSublayer:card];
        const CGFloat left = 55 + 6*(i%7), right = 565 - 6*(i%7);
        move(card,@"position.x",i%2 ? left : right,i%2 ? right : left,1.3+i*0.047);
        move(card,@"bounds.size.width",130,240,0.85+i*0.05);
        move(card,@"opacity",0.42,0.97,1.1+i*0.03);
    }
}

// Global counters bracket 239 submission intervals, without polling the
// system or tracing WindowServer. The ACI ledger is optional. Other versions
// report -1 if no live-confirmation count exists.
static void globalSample(unsigned index) {
    char buf[2048] = {};
    size_t length = sizeof(buf)-1;
    long long live = -1, copied = -1, failed = -1, dropped = -1;
    const double t = CACurrentMediaTime();
    if (!sysctlbyname("debug.xeaccel_aci_timing",buf,&length,NULL,0) &&
        strstr(buf,"v=1 enabled=1 ")==buf) {
        const char *p = strstr(buf," live=");
        const char *q = strstr(buf," dropped=");
        if (!p || !q || sscanf(p," live=%lld unconfirmed=%*u copied=%lld failed=%lld",
                                &live,&copied,&failed)!=3 || sscanf(q," dropped=%lld",&dropped)!=1)
            live=copied=failed=dropped=-1;
    }
    printf("system %u %.9f %lld %lld %lld %lld\n",index,t,live,copied,failed,dropped);
}

static int measure(CAMetalLayer *layer, id<MTLCommandQueue> queue, BOOL latest) {
    unsigned seen = 0;
    for (unsigned i=0; i<Total; ++i) @autoreleasepool {
        if (atomic_load(&stop)) return 75;
        // "fresh" waits for a new tick even if one arrived during a late
        // commit. "latest" consumes the most recent tick once. Never run a
        // catch-up loop for stale ticks or manufacture a display timestamp.
        if (!latest) seen = atomic_load(&pulses);
        while (seen == atomic_load(&pulses)) {
            if (dispatch_semaphore_wait(refresh,dispatch_time(DISPATCH_TIME_NOW,2*NSEC_PER_SEC))) return 21;
        }
        seen = atomic_load(&pulses);
        if (i==Warm) atomic_store(&measuring,true);
        if (i==Warm || i==Total-1) globalSample(i);
        Frame *f = &frames[i]; f->tick = seen;
        f->begin = CACurrentMediaTime();
        const uint64_t t0 = now();
        id<CAMetalDrawable> d = [layer nextDrawable];
        if (!d || !d.texture) return 22;
        f->acquire = now()-t0;
        f->identifier = d.drawableID;
        const double phase = 0.5-0.5*cos(2*M_PI*i/120.0);
        MTLRenderPassDescriptor *desc = [MTLRenderPassDescriptor renderPassDescriptor];
        desc.colorAttachments[0].texture = d.texture;
        desc.colorAttachments[0].loadAction = MTLLoadActionClear;
        desc.colorAttachments[0].clearColor = MTLClearColorMake(0.06,0.18+0.14*phase,0.26+0.18*phase,1);
        desc.colorAttachments[0].storeAction = MTLStoreActionStore;
        id<MTLCommandBuffer> cb = [queue commandBuffer];
        id<MTLRenderCommandEncoder> enc = [cb renderCommandEncoderWithDescriptor:desc];
        if (!enc) return 23;
        [enc endEncoding];
        [d addPresentedHandler:^(id<MTLDrawable> item) {
            f->when = item.presentedTime;
            atomic_fetch_add(&f->presented,1);
            atomic_fetch_add(&callbacks,1);
        }];
        [cb addCompletedHandler:^(id<MTLCommandBuffer> item) {
            atomic_store(&f->complete,(item.status==MTLCommandBufferStatusCompleted && !item.error) ? 1 : 2);
        }];
        [cb presentDrawable:d]; [cb commit];
        f->encode = now()-t0;
    }
    atomic_store(&measuring,false);
    for (unsigned i=0; i<250 && (atomic_load(&callbacks)<Total ||
         !atomic_load(&frames[Total-1].complete)); ++i) usleep(10000);
    unsigned ok=0, visible=0;
    for (unsigned i=0;i<Total;++i) {
        Frame *f = &frames[i];
        const unsigned n = atomic_load(&f->presented);
        const double stamp = n ? f->when : 0;
        const unsigned done = atomic_load(&f->complete);
        printf("frame %u %u %lu %llu %llu %u %u %.9f %.9f\n",i,f->tick,
               (unsigned long)f->identifier,f->acquire,f->encode,done,n,stamp,f->begin);
        if (i>=Warm) {
            ok += (done == 1);
            visible += (n==1 && isfinite(stamp) && stamp>0);
        }
    }
    printf("measured %u completed %u presented %u\n",Count,ok,visible);
    return ok == Count && visible == Count ? 0 : 25;
}

int main(int argc, char **argv) { @autoreleasepool {
    if (argc != 4 || (strcmp(argv[1],"2") && strcmp(argv[1],"3")) ||
        (strcmp(argv[2],"flat") && strcmp(argv[2],"layers") && strcmp(argv[2],"glass") &&
         strcmp(argv[2],"resize") && strcmp(argv[2],"glassresize")) ||
        (strcmp(argv[3],"fresh") && strcmp(argv[3],"latest"))) {
        fprintf(stderr,"usage: pace 2|3 flat|layers|glass|resize|glassresize fresh|latest\n"); return 64;
    }
    if (!geteuid()) return 75;
    const BOOL layered = strcmp(argv[2],"flat")!=0, latest = !strcmp(argv[3],"latest");
    const BOOL glass = !strcmp(argv[2],"glass") || !strcmp(argv[2],"glassresize");
    const BOOL resize = !strcmp(argv[2],"resize") || !strcmp(argv[2],"glassresize");
    alarm(25); setbuf(stdout,NULL);
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
    [NSApp finishLaunching];
    CGDirectDisplayID display = CGMainDisplayID();
    if (!CGDisplayIsActive(display) || CGDisplayIsAsleep(display) || !CGDisplayIsBuiltin(display) ||
        CGDisplayPixelsWide(display)!=1920 || CGDisplayPixelsHigh(display)!=1080 ||
        NSProcessInfo.processInfo.thermalState >= NSProcessInfoThermalStateSerious) return 75;
    id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
    id<MTLCommandQueue> queue = [dev newCommandQueue];
    if (!queue || !provider()) return 11;
    NSScreen *screen = NSScreen.screens.firstObject;
    if ([screen.deviceDescription[@"NSScreenNumber"] unsignedIntValue] != display) return 75;
    const NSRect available = screen.visibleFrame;
    const NSRect rect = NSMakeRect(NSMaxX(available)-660,NSMinY(available)+20,640,360);
    if (!NSContainsRect(available,rect)) return 75;
    NSWindow *window = [[NSWindow alloc] initWithContentRect:rect styleMask:NSWindowStyleMaskTitled
                                                   backing:NSBackingStoreBuffered defer:NO];
    window.releasedWhenClosed = NO; window.ignoresMouseEvents = YES; window.hidesOnDeactivate = NO;
    window.title = @"XeGfx · apresentação 60 Hz";
    NSView *root = window.contentView; root.wantsLayer = YES;
    NSView *base = [[NSView alloc] initWithFrame:root.bounds];
    CAMetalLayer *layer = [CAMetalLayer layer];
    layer.device = dev; layer.opaque = YES; layer.pixelFormat = MTLPixelFormatBGRA8Unorm;
    layer.framebufferOnly = YES; layer.displaySyncEnabled = YES;
    layer.maximumDrawableCount = (NSUInteger)atoi(argv[1]); layer.allowsNextDrawableTimeout = YES;
    base.wantsLayer = YES; base.layer = layer; [root addSubview:base];
    layer.drawableSize = CGSizeMake(640,360);
    if (layered) addLayers(root);
    // Additional native glass, over the same moving cards. No screenshots
    // or accessibility actions. Record the system preferences as observed.
    NSGlassEffectView *effect = nil;
    if (glass) {
        effect = [[NSGlassEffectView alloc] initWithFrame:NSMakeRect(100,108,356,108)];
        effect.style = NSGlassEffectViewStyleRegular;
        effect.cornerRadius = 24;
        effect.contentView = [[NSView alloc] initWithFrame:effect.bounds];
        [root addSubview:effect];
    }
    [window orderFrontRegardless]; [CATransaction flush];
    printf("config %lu %s %s warm %u frames %u\n",(unsigned long)layer.maximumDrawableCount,
           argv[2],argv[3],Warm,Count);
    CVDisplayLinkRef clock = NULL;
    refresh = dispatch_semaphore_create(0);
    if (CVDisplayLinkCreateWithCGDisplay(display,&clock) || !clock) return 17;
    const CVTime period = CVDisplayLinkGetNominalOutputVideoRefreshPeriod(clock);
    printf("period %lld %d\n",period.timeValue,period.timeScale);
    if (period.timeScale<=0 || period.timeValue<=0 ||
        fabs((double)period.timeScale/period.timeValue-60)>1 ||
        CVDisplayLinkSetOutputCallback(clock,pulse,NULL) || CVDisplayLinkStart(clock)) return 18;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED,0),^{ @autoreleasepool {
        result = measure(layer,queue,latest); atomic_store(&finished,true);
    }});
    unsigned visible=0,checks=0,hidden=0;
    unsigned changed=0, minWidth=640, maxWidth=640, lastWidth=640, lastPulse=0;
    const NSRect initial = window.frame;
    while (!atomic_load(&finished)) @autoreleasepool {
        NSEvent *e = [NSApp nextEventMatchingMask:NSEventMaskAny
                       untilDate:[NSDate dateWithTimeIntervalSinceNow:0.01]
                          inMode:NSDefaultRunLoopMode dequeue:YES];
        if (e) [NSApp sendEvent:e];
        if (resize && atomic_load(&measuring)) {
            const unsigned tick = atomic_load(&pulses);
            if (tick != lastPulse) {
                lastPulse = tick;
                // Change the real NSWindow once at most per display pulse.
                // Clip the 640x360 base instead of reallocating its storage.
                const double factor = 0.5-0.5*cos(2*M_PI*(tick%90)/90.0);
                const double dw = round(96*factor), dh = round(54*factor);
                NSRect next = initial;
                next.origin.x += dw; next.size.width -= dw; next.size.height -= dh;
                [window setFrame:next display:YES];
                const unsigned width = (unsigned)llround(NSWidth(root.bounds));
                if (width != lastWidth) ++changed;
                lastWidth = width;
                minWidth = MIN(width,minWidth); maxWidth = MAX(width,maxWidth);
            }
        }
        [NSApp updateWindows]; [CATransaction flush];
        ++checks;
        if (window.occlusionState & NSWindowOcclusionStateVisible) { ++visible; hidden=0; }
        else if (++hidden>50) atomic_store(&stop,true);
        if (!(checks%30) && (NSProcessInfo.processInfo.thermalState>=NSProcessInfoThermalStateSerious ||
            CGMainDisplayID()!=display || CGDisplayIsAsleep(display))) atomic_store(&stop,true);
    }
    const BOOL active = CGMainDisplayID()==display && !CGDisplayIsAsleep(display) && !atomic_load(&stop);
    printf("visible %u checks %u active %u\n",visible,checks,(unsigned)active);
    if (glass || resize) {
        NSWorkspace *ws = NSWorkspace.sharedWorkspace;
        const BOOL live = effect && effect.window==window && effect.contentView && !effect.hidden;
        printf("composition %s resize %u changes %u width_min %u width_max %u reduced_transparency %u reduced_motion %u\n",
               live ? "glass" : "material", (unsigned)resize, changed, minWidth, maxWidth,
               (unsigned)ws.accessibilityDisplayShouldReduceTransparency, (unsigned)ws.accessibilityDisplayShouldReduceMotion);
        if (glass != live || (resize && (changed < 60 || minWidth>550 || maxWidth!=640))) result=75;
    }
    CVDisplayLinkStop(clock); CVDisplayLinkRelease(clock);
    [window orderOut:nil]; [window close];
    return active && visible && visible*100>=checks*95 ? result : 75;
}}
