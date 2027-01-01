// SPDX-License-Identifier: BSD-2-Clause
#import <Cocoa/Cocoa.h>
#import <QuartzCore/QuartzCore.h>
#import "exit.h"

// One nonactivating, click-through compositing change. Use a real, very
// low opacity instead of zero, which the compositor is free to discard.
static inline NSPanel *xeBand(NSScreen *screen) {
    NSRect display=screen.frame;
    CGFloat top=NSMaxY(screen.visibleFrame);
    if (NSMaxY(display)-top>64 || top<NSMinY(display)+XeBandHeight) return nil;
    NSRect r=NSMakeRect(NSMinX(display),top-XeBandHeight,NSWidth(display),XeBandHeight);
    NSPanel *p=[[NSPanel alloc] initWithContentRect:r
        styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
        backing:NSBackingStoreBuffered defer:NO];
    p.releasedWhenClosed=NO;
    p.restorable=NO;
    p.animationBehavior=NSWindowAnimationBehaviorNone;
    p.hidesOnDeactivate=NO;
    p.opaque=NO;
    p.hasShadow=NO;
    p.ignoresMouseEvents=YES;
    p.movable=NO;
    p.excludedFromWindowsMenu=YES;
    p.level=NSFloatingWindowLevel;
    p.collectionBehavior=NSWindowCollectionBehaviorTransient |
        NSWindowCollectionBehaviorIgnoresCycle | NSWindowCollectionBehaviorMoveToActiveSpace;
    p.backgroundColor=NSColor.blackColor;
    p.alphaValue=1.0/255.0;
    return p;
}
static inline void xeShowBand(NSPanel *panel) {
    [panel orderFrontRegardless];
    [panel displayIfNeeded];
    [CATransaction flush];
}
static inline void xeHideBand(NSPanel *panel) {
    [panel orderOut:nil];
    [panel close];
    [CATransaction flush];
}
