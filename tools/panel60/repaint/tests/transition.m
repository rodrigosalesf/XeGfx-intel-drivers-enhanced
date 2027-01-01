// SPDX-License-Identifier: BSD-2-Clause
// Opt-in pixel experiment, limited to two local windows on the internal panel.
// Never saves a screenshot. The few counters below describe synthetic pixels.
#import <Cocoa/Cocoa.h>
#import <QuartzCore/QuartzCore.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>
#import <sys/sysctl.h>
#import <unistd.h>
#include <stdatomic.h>
#include <math.h>
enum { W=1920, H=1080, LINES=90 };
#import <CoreVideo/CoreVideo.h>
static CVDisplayLinkRef pulses;
static atomic_int heart;
static CVReturn beat(CVDisplayLinkRef link,const CVTimeStamp *in,const CVTimeStamp *out,CVOptionFlags flags,CVOptionFlags *o,void *u) {
    (void)link;(void)in;(void)out;(void)flags;(void)o;(void)u;
    atomic_fetch_add(&heart,1);return kCVReturnSuccess;
}
static NSWindow *base,*movie;
static NSRect region;
static int entered,left,bad,active,cycles,high,spaces;
static void watchSpaces(void){
    [NSWorkspace.sharedWorkspace.notificationCenter addObserverForName:NSWorkspaceActiveSpaceDidChangeNotification object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification *n){
        (void)n;
        printf("space %d %.6f active %d frame %d %d menu %.1f options %lu\n",++spaces,CACurrentMediaTime(),NSApp.active,(int)NSApp.keyWindow.frame.size.width,(int)NSApp.keyWindow.frame.size.height,H-NSMaxY(NSScreen.screens.firstObject.visibleFrame),(unsigned long)NSApp.currentSystemPresentationOptions);
    }];
    [NSWorkspace.sharedWorkspace.notificationCenter addObserverForName:NSWorkspaceDidActivateApplicationNotification object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification *n){
        (void)n;printf("activation %.6f current %d\n",CACurrentMediaTime(),NSApp.active);
    }];
}
static void pump(double duration){
    double end=CACurrentMediaTime()+duration;
    [CATransaction flush];
    do {@autoreleasepool{
        NSEvent *ev=[NSApp nextEventMatchingMask:NSEventMaskAny untilDate:[NSDate dateWithTimeIntervalSinceNow:.006] inMode:NSDefaultRunLoopMode dequeue:YES];
        if(ev){ if(ev.type==NSEventTypeKeyDown && ev.keyCode==53) exit(130); [NSApp sendEvent:ev]; }
        [NSApp updateWindows];[CATransaction flush];
    }}while(CACurrentMediaTime()<end);
}
static void require(int ok,const char *why){
    if(ok)return;
    fprintf(stderr,"stop %s\n",why); exit(2);
}
static int mode(void){
    int n=-1; size_t bytes=sizeof(n);
    if(sysctlbyname("debug.xeaccel_vblank_lab",&n,&bytes,NULL,0))return -1;
    return n;
}
static void solid(NSView *host,NSColor *col){
    host.wantsLayer=YES;
    host.layer.backgroundColor=col.CGColor;
}
// An overlapping window (e.g. a banner) may affect the pixel check.
// Record clipped geometry only. Never relax the pixel threshold.
static int foreignOverlay(void) {
    NSArray *list=CFBridgingRelease(CGWindowListCopyWindowInfo(
        kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements,kCGNullWindowID));
    if(!list)return -1;
    int count=0;
    for (NSDictionary *entry in list) {
        if([entry[(id)kCGWindowOwnerPID] intValue]==getpid() ||
           [entry[(id)kCGWindowLayer] intValue]<=0 ||
           [entry[(id)kCGWindowAlpha] doubleValue]<=.01) continue;
        CGRect frame={0};
        if(!CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)
                  entry[(id)kCGWindowBounds],&frame))continue;
        CGRect cut=CGRectIntersection(frame,region);
        if(CGRectIsNull(cut) || CGRectIsEmpty(cut))continue;
        if(!high || CGRectGetMinX(cut)<340 || CGRectGetMaxX(cut)>1830) {
            count++;
            printf("clip %.0f %.0f %.0f %.0f\n",cut.origin.x,cut.origin.y,cut.size.width,cut.size.height);
        }
    }
    return count;
}
static void sample(int epoch,const char *phase,int control){
    int above=foreignOverlay();
    require(CGPreflightScreenCaptureAccess(),"screen permission");
    require(base.isVisible && base.isOnActiveSpace && movie.isOnActiveSpace &&
        !(movie.styleMask&NSWindowStyleMaskFullScreen) &&
        (high?(NSMinX(movie.frame)>=410 && NSMaxX(movie.frame)<=1760 && NSMaxY(movie.frame)==H-region.origin.y):NSMaxY(movie.frame)<H-region.origin.y-LINES-40),
        "window geometry");
    require(NSApp.active,"different application active");
    __block atomic_int ready=0;
    __block int count=0,wrong=0,magenta=0,top=LINES,last=-1,first=W,right=-1,err=0;
    __block uint64_t badLeft=0,badRight=0;
    [SCScreenshotManager captureImageInRect:region completionHandler:^(CGImageRef img, NSError *error){
        if(!img || error || CGImageGetWidth(img)!=W || CGImageGetHeight(img)!=LINES){
            err=(int)error.code ?: -1;
            atomic_store(&ready,1);return;
        }
        uint8_t *pixels=calloc((size_t)W*LINES,4);
        CGColorSpaceRef cs=CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        CGContextRef c=CGBitmapContextCreate(pixels,W,LINES,8,W*4,cs,kCGBitmapByteOrder32Little|kCGImageAlphaPremultipliedFirst);
        if(!c || !pixels){err=-2;} else{
            CGContextDrawImage(c,CGRectMake(0,0,W,LINES),img);
            for(int y=0;y<LINES;y++)for(int x=3;x<W-3;x++){
                if(high&&x>=340&&x<1830)continue;
                const uint8_t *p=pixels+4*(y*W+x);count++;
                if(control==1 && x==934 && (y==0 || y==40 || y==89)) printf("calibration %d %d %d %d %d\n",y,p[2],p[1],p[0],p[3]);
                if(p[1]>170 && p[2]<129 && p[0]>72 && p[0]<145 && p[1]>p[0]+50)continue;
                wrong++; if(p[2]>165 && p[0]>115 && p[1]<125)magenta++;
                if(y<top)top=y; if(y>last)last=y; if(x<first)first=x; if(x>right)right=x;
                if(x<420)badLeft++; if(x>=W-420)badRight++;
            }
        }
        if(c)CGContextRelease(c);
        CGColorSpaceRelease(cs);free(pixels);atomic_store(&ready,1);
    }];
    double until=CACurrentMediaTime()+4;
    while(!atomic_load(&ready) && CACurrentMediaTime()<until)pump(.007);
    require(atomic_load(&ready),"sample deadline");
    if(err)fprintf(stderr,"capture error %d\n",err);
    int after=foreignOverlay();
    printf("overlap %d %s %d %d\n",epoch,phase,above,after);
    require(!err && count==(W-6-(high?1490:0))*LINES,"sample");
    printf("band %d %s %d %d %d %d %d %d %d %llu %llu %.6f\n",epoch,phase,count,wrong,magenta,first,last<0?-1:top+(int)region.origin.y,right,last<0?-1:last+(int)region.origin.y,badLeft,badRight,CACurrentMediaTime());
    require(above>=0 && after>=0,"overlay observation unavailable");
    if(!control && wrong)bad++;
    if(control==1)require(!wrong,"background not covered");
    if(control==2)require(magenta==(high?330:790)*26 && magenta==wrong,"positive control");
}
static NSColor *ink(CGFloat r,CGFloat g,CGFloat b){
    return [NSColor colorWithSRGBRed:r green:g blue:b alpha:1];}
static NSWindow *makeWindow(NSRect rect,NSUInteger style,NSColor *color){
    NSWindow *w=[[NSWindow alloc]initWithContentRect:rect styleMask:style backing:NSBackingStoreBuffered defer:NO];
    w.releasedWhenClosed=NO;w.opaque=YES;w.hasShadow=style!=0;w.backgroundColor=color;
    w.restorable=NO;
    solid(w.contentView,color);return w;
}

#import <WebKit/WebKit.h>
static WKWebView *web;
static id js(NSString *code) {
    __block id value=nil;
    __block int ok=0;
    [web evaluateJavaScript:code completionHandler:^(id result,NSError *err) {
        if(!result && !err && [code containsString:@"getVideoPlaybackQuality"])fprintf(stderr,"no js result\n");
        if(err)fprintf(stderr,"js error %ld\n",(long)err.code);
        ok=err?-1:1;value=result;
    }];
    double end=CACurrentMediaTime()+5;
    while(!ok && end>CACurrentMediaTime())pump(.01);
    require(ok==1,"web document");return value;
}
static void webstart(void) {
    WKWebViewConfiguration *cfg=[WKWebViewConfiguration new];
    cfg.websiteDataStore=WKWebsiteDataStore.nonPersistentDataStore;
    cfg.mediaTypesRequiringUserActionForPlayback=WKAudiovisualMediaTypeNone;
    cfg.preferences.elementFullscreenEnabled=YES;
    web=[[WKWebView alloc]initWithFrame:movie.contentView.bounds configuration:cfg];
    web.autoresizingMask=NSViewWidthSizable|NSViewHeightSizable;
    movie.contentView=[[NSView alloc]initWithFrame:movie.contentView.bounds];
    [movie.contentView addSubview:web];
    [movie makeFirstResponder:web];
    NSURL *dir=[NSURL fileURLWithPath:[NSFileManager.defaultManager.currentDirectoryPath stringByAppendingPathComponent:@"media"] isDirectory:YES];
    [web loadFileURL:[dir URLByAppendingPathComponent:@"index.html"] allowingReadAccessToURL:dir];
    double end=CACurrentMediaTime()+7;
    while(web.isLoading && CACurrentMediaTime()<end)pump(.05);
    int count=0;
    do{
        pump(.22);count=[js(@"document.querySelector('video').getVideoPlaybackQuality().totalVideoFrames") intValue];
    }while(count<6 && CACurrentMediaTime()<end);
    require(count>=6,"video not decoding");
    printf("web first %d\n",count);
    js(@"window.paints=0;function tick(){++window.paints;requestAnimationFrame(tick)};tick();window.played=0;function pushed(){++window.played;document.getElementById('v').requestVideoFrameCallback(pushed)};pushed();void 0");
    pump(.24);
}
static int videoFrames(void){
    NSString *q=js(@"(()=>{const v=document.getElementById('v');return JSON.stringify([v.currentTime,v.duration,v.readyState,v.paused,v.videoWidth,v.videoHeight,v.getVideoPlaybackQuality().totalVideoFrames,v.error?.code,document.fullscreenElement?.id,document.visibilityState,innerWidth,innerHeight,window.played,window.paints])})()");
    if([q isKindOfClass:NSString.class])printf("WebKit state %s\n",q.UTF8String);
    printf("web geometry %d %d %d %d %d\n", (int)web.window.frame.size.width,(int)web.window.frame.size.height,web.window==movie,(int)web.fullscreenState,(int)web.window.isVisible);
    return [js(@"window.played") intValue];
}
static void later(double t,void(^block)(void)){
    [NSTimer scheduledTimerWithTimeInterval:t repeats:NO block:^(NSTimer *timer){ (void)timer; block(); }];
}
static int kind;
static NSWindow *tag;
static void startCycle(int i);
static BOOL fullShape(int want) {
    BOOL dom=[js(@"!!document.fullscreenElement") boolValue];
    BOOL frame=web.window && web.window.isVisible && (want ? (web.window!=movie && web.window.frame.size.width==W && web.window.frame.size.height==H) : (web.window==movie && web.window.frame.size.width<W));
    return (dom==!!want && frame);
}
static void checkState(int i,int step,int tries,int prev){
    BOOL want=step==0;
    BOOL ok=kind==2 ? (web.fullscreenState==(want?WKFullscreenStateInFullscreen:WKFullscreenStateNotInFullscreen)&&fullShape(want)) :
             ((want?entered:left)==i);
    if(!ok && tries){
        if(tries%24==0&&kind){printf("pulse %d %d\n",atomic_load(&heart),tries);videoFrames();}
        later(.16,^{checkState(i,step,tries-1,prev);});return;
    }
    if(!ok && kind){videoFrames(); printf("frameReady %d %d %.2f\n",(int)movie.isKeyWindow,(int)movie.isVisible, movie.alphaValue);
    for(NSWindow *w in NSApp.windows)printf("w %s %d %d %d %d\n",NSStringFromClass(w.class).UTF8String,(int)w.frame.size.width,(int)w.frame.size.height,w.isVisible,w.isOnActiveSpace);}
    require(ok,"transition deadline");
    if(kind==2){if(want)entered++;else left++;}
    printf("transition %d %d %.6f %d menu %.1f options %lu\n",i,want,CACurrentMediaTime(),atomic_load(&heart),H-NSMaxY(NSScreen.screens.firstObject.visibleFrame),(unsigned long)NSApp.currentSystemPresentationOptions);
    later(want?.92:.40,^{
        if(!want)sample(i,"returned",0);
        int current=kind?videoFrames():0;
        if(kind){
            printf("progress %d %d %d %d\n",i,want,prev,current);
            require(current>prev,"video playback");
        }
        if(want){
            if(kind==2)[web evaluateJavaScript:@"void document.exitFullscreen()" completionHandler:nil];else [movie toggleFullScreen:nil];
            later(.25,^{checkState(i,1,104,current);});
        }else{
            later(.66,^{
                sample(i,"settled",0);
                [tag orderFront:nil];
                later(.15,^{[tag orderOut:nil];later(.25,^{
                    sample(i,"repaint",0);
                    startCycle(i+1);
                });});
            });
        }
    });
}
static void startCycle(int i){
    require(NSApp.active && mode()==active,"focus or driver changed");
    if(i>cycles){
        require(left==entered && left==cycles,"incomplete");
        [movie orderOut:nil];[base orderOut:nil];
        printf("finished %d exits suspect %d\n",left,bad);exit(bad?3:0);
    }
    int prev=kind?videoFrames():0;
    if(kind==2) [web evaluateJavaScript:@"void document.getElementById('player').requestFullscreen().catch(e=>window.reason=e.name)" completionHandler:nil];
    else [movie toggleFullScreen:nil];
    later(.30,^{checkState(i,0,104,prev);});
}
int main(int argc,char**argv){@autoreleasepool{
    setvbuf(stdout,NULL,_IONBF,0);alarm(115);
    if(geteuid()==0)return 77;
    kind=argc==3?atoi(argv[2]):0;
    require(kind>=0 && kind<=3,"kind 0..3");
    high=kind==3;if(high)kind=2;
    require((argc==2 || argc==3) && (cycles=atoi(argv[1]))>=1 && cycles<=8,"usage: transition 1..8");
    require(CGPreflightScreenCaptureAccess(),"screen permission required");
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    NSMenu *menu=[NSMenu new];NSMenuItem *item=[menu addItemWithTitle:@"App" action:nil keyEquivalent:@""];
    NSMenu *main=[NSMenu new];[main addItemWithTitle:@"Sair do teste" action:@selector(terminate:) keyEquivalent:@"q"];
    item.submenu=main;NSApp.mainMenu=menu;
    [NSTimer scheduledTimerWithTimeInterval:.12 repeats:NO block:^(NSTimer *timer) {
    (void)timer;
    NSScreen *display=NSScreen.screens.firstObject;
    require(NSScreen.screens.count==1 && display.backingScaleFactor==1 &&
            NSEqualRects(display.frame,NSMakeRect(0,0,W,H)),"expected one native 1080p panel");
    CGDirectDisplayID panel=CGMainDisplayID();
    require(CVDisplayLinkCreateWithCGDisplay(panel,&pulses)==0 && CVDisplayLinkSetOutputCallback(pulses,beat,NULL)==0&&CVDisplayLinkStart(pulses)==0,"display link");
    active=mode();require(active==0 || active==1,"unexpected VBlank mode");
    int edge=MAX(25,H-(int)NSMaxY(display.visibleFrame));
    require(edge<=46,"menu bar too large");region=NSMakeRect(0,edge,W,LINES);
    printf("panel %d %d mode %d band %d %d\n",W,H,active,edge,LINES);
    NSColor *green=ink(.035,.79,.42), *pink=ink(.96,.03,.74);
    base=makeWindow(NSMakeRect(0,H-edge-245,W,245),NSWindowStyleMaskBorderless,green);
    movie=makeWindow(NSMakeRect(336,145,1232,680),NSWindowStyleMaskTitled|NSWindowStyleMaskResizable|NSWindowStyleMaskClosable|NSWindowStyleMaskMiniaturizable,pink);
    movie.title=@"XeGfx · teste local de saída de tela cheia";
    movie.collectionBehavior=NSWindowCollectionBehaviorFullScreenPrimary;
    if(high){
        movie.styleMask|=NSWindowStyleMaskFullSizeContentView;
        movie.titlebarAppearsTransparent=YES;
        movie.titleVisibility=NSWindowTitleHidden;
        [movie setFrame:NSMakeRect(418,H-edge-921,1334,921) display:YES];
    }
    CALayer *bar=[CALayer layer];bar.frame=CGRectMake(0,160,240,180);bar.backgroundColor=ink(.12,.21,.58).CGColor;
    [movie.contentView.layer addSublayer:bar];
    CABasicAnimation *pan=[CABasicAnimation animationWithKeyPath:@"position.x"];
    pan.fromValue=@140;pan.toValue=@1100;pan.duration=1.3;pan.autoreverses=YES;pan.repeatCount=HUGE_VALF;
    [bar addAnimation:pan forKey:@"move"];
    NSNotificationCenter *nc=NSNotificationCenter.defaultCenter;
    [nc addObserverForName:NSWindowDidEnterFullScreenNotification object:movie queue:nil usingBlock:^(NSNotification *n){ (void)n;entered++; }];
    [nc addObserverForName:NSWindowDidExitFullScreenNotification object:movie queue:nil usingBlock:^(NSNotification *n){ (void)n;left++; }];
    watchSpaces();
    [base orderFront:nil];[movie makeKeyAndOrderFront:nil];[NSApp activate];pump(.6);
    if(kind)webstart();
    pump(.25);sample(0,"plain",1);
    tag=makeWindow(NSMakeRect(10,H-edge-38,790,26),NSWindowStyleMaskBorderless,pink);
    { [tag orderFront:nil];pump(.24);sample(0,"injected",2);
    [tag orderOut:nil];pump(.3);sample(0,"clean",1);}
    later(1.5,^{startCycle(1);});
    }];
    [NSApp run];return 1;
}}
