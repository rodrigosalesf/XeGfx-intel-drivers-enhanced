// SPDX-License-Identifier: BSD-2-Clause
#import "band.h"
#import <ScreenCaptureKit/ScreenCaptureKit.h>
#import <unistd.h>
#include <stdatomic.h>

static void spin(double duration) {
    NSDate *until=[NSDate dateWithTimeIntervalSinceNow:duration];
    [CATransaction flush];
    while(until.timeIntervalSinceNow>0) {
        NSEvent *ev=[NSApp nextEventMatchingMask:NSEventMaskAny untilDate:[NSDate dateWithTimeIntervalSinceNow:.004] inMode:NSDefaultRunLoopMode dequeue:YES];
        if(ev)[NSApp sendEvent:ev]; [NSApp updateWindows]; [CATransaction flush];
    }
}
enum {H=72,W=1920};
static uint8_t ref[H][W][4];
static int probe(const char *state,int check){
    __block atomic_int ready=0;
    __block int changed=0, outside=0, max=0, invalid=0, left=0,right=0, low=H,high=-1;
    int top=NSMaxY(NSScreen.mainScreen.frame)-NSMaxY(NSScreen.mainScreen.visibleFrame);
    [SCScreenshotManager captureImageInRect:CGRectMake(0,top,W,H) completionHandler:^(CGImageRef img, NSError *err){
        if(!img||err||CGImageGetWidth(img)!=W||CGImageGetHeight(img)!=H){atomic_store(&ready,-1);return;}
        uint8_t (*pix)[W][4]=calloc(H,W*4);
        CGColorSpaceRef cs=CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        CGContextRef ctx=CGBitmapContextCreate(pix,W,H,8,W*4,cs,kCGBitmapByteOrder32Little|kCGImageAlphaPremultipliedFirst);
        if(!ctx||!pix)exit(41);
        CGContextDrawImage(ctx,CGRectMake(0,0,W,H),img);
        if(!check)memcpy(ref,pix,sizeof(ref));
        for(int y=0;y<H;y++)for(int x=0;x<W;x++){
            if(pix[y][x][1]<150||pix[y][x][2]>149)invalid++;
            int change=0;
            for(int k=0;k<3;k++){
                int d=abs((int)pix[y][x][k]-ref[y][x][k]);
                if(d>max)max=d;if(d)change=1;
            }
            if(change){
                if(y>=XeBandHeight)outside++;else changed++;
                if(x<=319)left++;if(x>=1800)right++;
                if(y<low)low=y;if(y>high)high=y;
            }
        }
        CGContextRelease(ctx);CGColorSpaceRelease(cs);free(pix);atomic_store(&ready,1);
    }];
    double until=CACurrentMediaTime()+2;
    while(!atomic_load(&ready)&&CACurrentMediaTime()<until)spin(.005);
    if(atomic_load(&ready)!=1)exit(24);
    printf("%s %.6f changed %d outside %d max %d left %d right %d y %d..%d invalid %d active %d\n",state,CACurrentMediaTime(),changed,outside,max,left,right,low,high,invalid,NSApp.active);
    if(invalid || outside || !NSApp.active)exit(2);
    if(check==1 && (changed!=W*XeBandHeight || max>4 || left!=320*XeBandHeight || right!=120*XeBandHeight))return 3;
    if(check!=1 && changed)return 4;
    return 0;
}
int main(){@autoreleasepool{
    if(geteuid()==0)return 77;
    alarm(30);setbuf(stdout,NULL);
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    [NSApp finishLaunching];
    if(!CGPreflightScreenCaptureAccess())return 10;
    NSScreen *d=NSScreen.screens.firstObject;
    NSRect r=d.frame;
    if(NSScreen.screens.count!=1 || NSWidth(r)!=W||NSHeight(r)!=1080)return 15;
    r=NSMakeRect(NSMinX(r),NSMaxY(d.visibleFrame)-180,W,180);
    NSWindow *base=[[NSWindow alloc]initWithContentRect:r styleMask:NSWindowStyleMaskBorderless backing:NSBackingStoreBuffered defer:NO];
    base.hasShadow=NO;base.backgroundColor=[NSColor colorWithSRGBRed:.05 green:.88 blue:.45 alpha:1];
    [base orderFront:nil]; [NSApp activate];spin(.55);
    int v=probe("baseline",0);
    spin(.13);v|=probe("control",2);
    for(int i=0;i<3;i++){
        NSPanel *b=xeBand(d);
        if(!b || !b.ignoresMouseEvents || !NSEqualRects(b.frame,NSMakeRect(0,NSMaxY(d.visibleFrame)-XeBandHeight,W,XeBandHeight)))return 13;
        xeShowBand(b);spin(.09);
        if(!b.isVisible || b.isKeyWindow)return 14;
        v|=probe("panel",1);
        xeHideBand(b);spin(.10);
        if(b.isVisible)return 16;
        v|=probe("restore",2);
    }
    [base orderOut:nil];
    printf("finished %d\n",v);return v;
}}
