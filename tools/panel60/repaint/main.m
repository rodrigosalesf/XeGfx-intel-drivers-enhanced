// SPDX-License-Identifier: BSD-2-Clause
// Opt-in, event-driven redraw of the area vacated by the native fullscreen
// title bar. The normal path sleeps on workspace notifications. No capture.
#import "band.h"
#import <ServiceManagement/ServiceManagement.h>
#import <sys/sysctl.h>
#import <unistd.h>

static BOOL trace;
static uint64_t nowMS(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW)/1000000; }
static BOOL matches(const char *name,int expected) {
    int value=-1;
    size_t len=sizeof value;
    return sysctlbyname(name,&value,&len,NULL,0)==0 && len==sizeof value && value==expected;
}
static BOOL available(void) {
    CGDirectDisplayID display=CGMainDisplayID();
    NSScreen *screen=NSScreen.screens.firstObject;
    if (!screen || NSScreen.screens.count!=1 || !CGDisplayIsBuiltin(display) ||
        !CGDisplayIsActive(display) || CGDisplayIsAsleep(display) || CGDisplayIsInMirrorSet(display) ||
        screen.backingScaleFactor!=1 || !NSEqualRects(screen.frame,NSMakeRect(0,0,XeWidth,XeHeight)) ||
        CGDisplayPixelsWide(display)!=XeWidth || CGDisplayPixelsHigh(display)!=XeHeight) return NO;
    return matches("debug.xegfx_stage",7) && matches("debug.xeaccel_vblank_lab",1) &&
           matches("debug.xefb_power",0);
}
static BOOL supported(void) {
    if (!available()) return NO;
    char profile[4096]={0}; size_t n=sizeof(profile)-1;
    if (sysctlbyname("debug.xefb_visual",profile,&n,NULL,0)!=0) return NO;
    return strstr(profile,"device=46a3 display=13") && strstr(profile,"qualified=1") &&
           strstr(profile,"vendor=0dae product=15f5 bpc=6 iface=5") &&
           strstr(profile,"checksum=1 reference=1") && strstr(profile,"faults=0");
}
static XeView frontShape(void) {
    NSRunningApplication *app=NSWorkspace.sharedWorkspace.frontmostApplication;
    if (!app || app.activationPolicy!=NSApplicationActivationPolicyRegular) return (XeView){0};
    XeView s={.pid=app.processIdentifier};
    NSArray *windows=CFBridgingRelease(CGWindowListCopyWindowInfo(
        kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements,kCGNullWindowID));
    if (!windows) return (XeView){0};
    for (NSDictionary *w in windows) {
        if ([w[(id)kCGWindowOwnerPID] intValue]!=s.pid || !w[(id)kCGWindowLayer]) continue;
        CGRect r=CGRectZero;
        NSDictionary *bounds=w[(id)kCGWindowBounds];
        if (![bounds isKindOfClass:NSDictionary.class] ||
            !CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)bounds,&r)) continue;
        xeObserve(&s,s.pid,[w[(id)kCGWindowLayer] intValue],[w[(id)kCGWindowAlpha] doubleValue],
                  r.origin.x,r.origin.y,r.size.width,r.size.height);
    }
    return s;
}

// Login is a per-user choice. Merely building, opening or tracing this app
// must not modify the user's login items or override a disabled registration.
static const char *loginState(SMAppServiceStatus status) {
    switch (status) {
        case SMAppServiceStatusNotRegistered: return "not-registered";
        case SMAppServiceStatusEnabled: return "enabled";
        case SMAppServiceStatusRequiresApproval: return "requires-approval";
        case SMAppServiceStatusNotFound: return "not-found";
    }
    return "unknown";
}
static BOOL setLogin(BOOL enable,NSError **error) {
    SMAppService *service=SMAppService.mainAppService;
    SMAppServiceStatus before=service.status;
    if (enable) {
        if (before==SMAppServiceStatusEnabled || before==SMAppServiceStatusRequiresApproval) return YES;
        return [service registerAndReturnError:error];
    }
    if (before==SMAppServiceStatusNotRegistered) return YES;
    return [service unregisterAndReturnError:error];
}

@interface ExitRepaint : NSObject <NSApplicationDelegate,NSMenuDelegate> {
    XeExit state;
    NSPanel *band;
    NSStatusItem *item;
    NSMenuItem *counter, *pause, *manual, *login;
    unsigned generation, pulses;
    BOOL paused, asleep, inactive, eligible;
}
@end

@implementation ExitRepaint
- (void)status {
    BOOL ready=eligible && !paused && !asleep && !inactive;
    counter.title=[NSString stringWithFormat:@"Redesenhos nesta sessão  %u",pulses];
    pause.title=paused?@"Retomar":@"Pausar";
    manual.enabled=ready;
    NSString *msg=ready?@"Ativo":paused?@"Pausado":@"Aguardando painel compatível";
    item.button.toolTip=[NSString stringWithFormat:@"XeGfx Repaint · %@",msg];
    item.button.image=[NSImage imageWithSystemSymbolName:ready?@"rectangle.topthird.inset.filled":@"pause.rectangle"
                              accessibilityDescription:@"XeGfx Repaint"];
    if (!item.button.image) item.button.title=@"Xe";
}
- (void)menuWillOpen:(NSMenu *)menu {
    (void)menu;
    SMAppServiceStatus s=SMAppService.mainAppService.status;
    login.title=s==SMAppServiceStatusRequiresApproval?
        @"Autorizar nos Itens de Início…":@"Abrir ao iniciar sessão";
    login.state=s==SMAppServiceStatusEnabled?NSControlStateValueOn:NSControlStateValueOff;
}
- (void)loginToggle:(id)sender {
    (void)sender;
    SMAppService *service=SMAppService.mainAppService;
    if (service.status==SMAppServiceStatusRequiresApproval) {
        [SMAppService openSystemSettingsLoginItems];
        return;
    }
    NSError *error=nil;
    if (!setLogin(service.status!=SMAppServiceStatusEnabled,&error)) {
        NSAlert *alert=[NSAlert new];
        alert.messageText=@"O macOS não alterou os Itens de Início.";
        alert.informativeText=error.localizedDescription ?: @"Verifique os Ajustes do Sistema.";
        [alert runModal];
    } else if (service.status==SMAppServiceStatusRequiresApproval) {
        [SMAppService openSystemSettingsLoginItems];
    }
}
- (void)cancel {
    ++generation;
    xeReset(&state);
    if (band) { xeHideBand(band); band=nil; }
}
- (void)repaint:(BOOL)user {
    if (!eligible || asleep || inactive || paused || band || !available()) return;
    NSScreen *screen=NSScreen.screens.firstObject;
    band=xeBand(screen);
    if (!band) return;
    NSPanel *current=band;
    xeShowBand(current);
    if (trace) printf("show %s %llu visible=%d key=%d active=%d pass=%d y=%.0f h=%.0f\n",
        user?"manual":"exit",nowMS(),current.isVisible,current.isKeyWindow,NSApp.active,
        current.ignoresMouseEvents,NSMinY(current.frame),NSHeight(current.frame));
    // Enough time for two or three refreshes, also on a busy desktop.
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,50*NSEC_PER_MSEC),dispatch_get_main_queue(),^{
        if (self->band!=current) return;
        xeHideBand(current); self->band=nil;
        self->pulses++;
        self->counter.title=[NSString stringWithFormat:@"Redesenhos nesta sessão  %u",self->pulses];
        if (trace) printf("hide %llu count=%u visible=%d active=%d\n",nowMS(),self->pulses,current.isVisible,NSApp.active);
    });
}
- (void)refresh:(id)sender {
    (void)sender;
    [self cancel];
    unsigned current=generation;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,180*NSEC_PER_MSEC),dispatch_get_main_queue(),^{
        if (current==self->generation) [self repaint:YES];
    });
}
- (void)resync {
    [self cancel];
    eligible=NO;
    if (!inactive && !asleep && !paused && supported()) {
        eligible=YES;
        xeReturned(&state,frontShape(),nowMS());
    }
    [self status];
}
- (void)toggle:(id)sender { (void)sender; paused=!paused; [self resync]; }
- (void)space:(NSNotification *)note {
    (void)note;
    if (paused || asleep || inactive) return;
    ++generation;
    if (band) { xeHideBand(band); band=nil; }
    if (!eligible || !available()) { [self resync]; return; }
    const unsigned current=generation;
    const uint64_t start=nowMS();
    state.settledOwner=0;
    // The Space notification can precede AppKit's removal of the toolbar.
    // Bounded rechecks of geometry, never a polling loop in the desktop.
    static const unsigned times[]={0,110,270,445,660,930,1310,1920};
    if (trace) printf("space %u %llu\n",current,start);
    for (unsigned i=0;i<sizeof(times)/sizeof(*times);i++) {
        const unsigned delay=times[i];
        void (^sample)(void)=^{
            if (current!=self->generation) return;
            if (!available() || nowMS()-start>2400) { [self cancel]; return; }
            XeView v=frontShape();
            if (trace) printf("sample %u %llu full=%d regular=%d bar=%d\n",
                              current,nowMS(),v.full,v.regular,v.toolbar);
            if (xeReturned(&self->state,v,nowMS())) {
                ++self->generation;
                [self repaint:NO];
            }
        };
        if (delay) dispatch_after(dispatch_time(DISPATCH_TIME_NOW,(int64_t)delay*NSEC_PER_MSEC),
                                  dispatch_get_main_queue(),sample);
        else sample();
    }
}
- (void)availability:(NSNotification *)n {
    if ([n.name isEqual:NSWorkspaceScreensDidSleepNotification]) asleep=YES;
    if ([n.name isEqual:NSWorkspaceScreensDidWakeNotification]) asleep=NO;
    if ([n.name isEqual:NSWorkspaceSessionDidResignActiveNotification]) inactive=YES;
    if ([n.name isEqual:NSWorkspaceSessionDidBecomeActiveNotification]) inactive=NO;
    [self resync];
}
- (void)applicationDidFinishLaunching:(NSNotification *)n {
    (void)n;
    item=[NSStatusBar.systemStatusBar statusItemWithLength:NSSquareStatusItemLength];
    NSMenu *menu=[NSMenu new];menu.autoenablesItems=NO;menu.delegate=self;
    NSMenuItem *title=[menu addItemWithTitle:@"XeGfx Repaint" action:nil keyEquivalent:@""];
    title.enabled=NO;
    counter=[menu addItemWithTitle:@"Redesenhos" action:nil keyEquivalent:@""];counter.enabled=NO;
    [menu addItem:NSMenuItem.separatorItem];
    manual=[menu addItemWithTitle:@"Redesenhar faixa agora" action:@selector(refresh:) keyEquivalent:@""];
    manual.target=self;
    pause=[menu addItemWithTitle:@"Pausar" action:@selector(toggle:) keyEquivalent:@""];pause.target=self;
    login=[menu addItemWithTitle:@"Abrir ao iniciar sessão" action:@selector(loginToggle:) keyEquivalent:@""];
    login.target=self;
    [menu addItem:NSMenuItem.separatorItem];
    [menu addItemWithTitle:@"Encerrar XeGfx Repaint" action:@selector(terminate:) keyEquivalent:@"q"].target=NSApp;
    item.menu=menu;
    NSNotificationCenter *ws=NSWorkspace.sharedWorkspace.notificationCenter;
    [ws addObserver:self selector:@selector(space:) name:NSWorkspaceActiveSpaceDidChangeNotification object:nil];
    for (NSString *name in @[NSWorkspaceSessionDidBecomeActiveNotification, NSWorkspaceSessionDidResignActiveNotification,
              NSWorkspaceScreensDidSleepNotification, NSWorkspaceScreensDidWakeNotification])
        [ws addObserver:self selector:@selector(availability:) name:name object:nil];
    [NSNotificationCenter.defaultCenter addObserver:self selector:@selector(availability:)
       name:NSApplicationDidChangeScreenParametersNotification object:nil];
    [self resync];
    // Login can precede display initialization. Never keep polling on an
    // unsupported desktop. Subsequent display notifications also resync.
    if (!eligible) {
        for (NSNumber *delay in @[@1,@3,@10,@30]) {
            dispatch_after(dispatch_time(DISPATCH_TIME_NOW,delay.longLongValue*NSEC_PER_SEC),
                           dispatch_get_main_queue(),^{
                if (!self->eligible && !self->inactive && !self->asleep && !self->paused) [self resync];
            });
        }
    }
    if (trace) printf("ready %llu eligible=%d\n",nowMS(),eligible);
}
- (void)applicationWillTerminate:(NSNotification *)n {
    (void)n; [self cancel];
    [NSWorkspace.sharedWorkspace.notificationCenter removeObserver:self];
    [NSNotificationCenter.defaultCenter removeObserver:self];
    [NSStatusBar.systemStatusBar removeStatusItem:item];
}
@end

int main(int argc,char **argv) { @autoreleasepool {
    if (geteuid()==0) return 77;
    if (argc==2 && (!strcmp(argv[1],"--login-status") || !strcmp(argv[1],"--enable-login") ||
                     !strcmp(argv[1],"--disable-login"))) {
        BOOL change=strcmp(argv[1],"--login-status")!=0;
        BOOL enable=!strcmp(argv[1],"--enable-login");
        NSError *error=nil;
        BOOL ok=!change || setLogin(enable,&error);
        SMAppServiceStatus s=SMAppService.mainAppService.status;
        printf("login=%s\n",loginState(s));
        if (!ok) { fprintf(stderr,"%s\n",error.localizedDescription.UTF8String ?: "Login item error");return 1; }
        return !change || s==(enable?SMAppServiceStatusEnabled:SMAppServiceStatusNotRegistered)?0:2;
    }
    if (argc==2 && !strcmp(argv[1],"--check")) {
        [NSApplication sharedApplication];
        BOOL ready=supported();
        printf("eligible=%d\n",ready);
        return ready?0:4;
    }
    trace=argc==2 && !strcmp(argv[1],"--trace");
    if (argc!=1 && !trace && !(argc==2 && !strncmp(argv[1],"-psn_",5))) return 64;
    if (trace) setbuf(stdout,NULL);
    [NSApplication sharedApplication];
    NSString *bundle=NSBundle.mainBundle.bundleIdentifier;
    if (bundle && [NSRunningApplication runningApplicationsWithBundleIdentifier:bundle].count>1) return 0;
    if (trace && !supported()) { fprintf(stderr,"Acer 46A3 com painel VBlank ativo necessário.\n");return 4; }
    [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
    static ExitRepaint *delegate;delegate=[ExitRepaint new];NSApp.delegate=delegate;
    [NSApp run];return 0;
}}
