// SPDX-License-Identifier: GPL-2.0-only
#ifndef SHENG_PEN_DOCK_CAPSULE_H
#define SHENG_PEN_DOCK_CAPSULE_H
#import <AppKit/AppKit.h>
// An app-owned, nonactivating transient HUD. No notification permission,
// accessibility input interception, persistent animation or global event tap.
@interface PenDockCapsule : NSPanel {
    NSTextField *headline,*detail;
    NSImageView *symbol;
    NSTimer *dismissTimer;
    BOOL attached;
}
- (void)showDocked:(BOOL)docked battery:(NSNumber *)battery;
- (void)configureDocked:(BOOL)docked battery:(NSNumber *)battery;
- (void)updateBattery:(NSNumber *)battery;
- (void)dismiss;
@end
@implementation PenDockCapsule
- (instancetype)init {
    if((self=[super initWithContentRect:NSMakeRect(0,0,340,76)
        styleMask:NSWindowStyleMaskBorderless|NSWindowStyleMaskNonactivatingPanel
        backing:NSBackingStoreBuffered defer:NO])) {
        self.opaque=NO;self.backgroundColor=NSColor.clearColor;self.hasShadow=YES;
        self.level=NSStatusWindowLevel;self.ignoresMouseEvents=YES;self.hidesOnDeactivate=NO;
        self.floatingPanel=YES;self.releasedWhenClosed=NO;
        self.collectionBehavior=NSWindowCollectionBehaviorCanJoinAllSpaces|NSWindowCollectionBehaviorFullScreenAuxiliary|NSWindowCollectionBehaviorIgnoresCycle;
        NSView *body=[[NSView alloc] initWithFrame:NSMakeRect(0,0,340,76)];body.wantsLayer=YES;
        body.layer.backgroundColor=[NSColor colorWithWhite:0.035 alpha:0.96].CGColor;body.layer.cornerRadius=26;
        symbol=[[NSImageView alloc] initWithFrame:NSMakeRect(22,23,30,30)];symbol.contentTintColor=NSColor.whiteColor;
        headline=[NSTextField labelWithString:@""];headline.frame=NSMakeRect(70,40,248,22);
        headline.font=[NSFont systemFontOfSize:16 weight:NSFontWeightSemibold];headline.textColor=NSColor.whiteColor;
        detail=[NSTextField labelWithString:@""];detail.frame=NSMakeRect(70,17,248,19);
        detail.font=[NSFont systemFontOfSize:12];detail.textColor=[NSColor colorWithWhite:0.8 alpha:1];
        [body addSubview:symbol];[body addSubview:headline];[body addSubview:detail];self.contentView=body;
    }
    return self;
}
- (BOOL)canBecomeKeyWindow {return NO;}
- (BOOL)canBecomeMainWindow {return NO;}
- (void)showDocked:(BOOL)docked battery:(NSNumber *)battery {
    [dismissTimer invalidate];dismissTimer=nil;
    [self configureDocked:docked battery:battery];
    NSScreen *screen=NSScreen.mainScreen?:NSScreen.screens.firstObject;
    if(!screen)return;
    NSRect visible=screen.visibleFrame;
    [self setFrameOrigin:NSMakePoint(NSMidX(visible)-self.frame.size.width/2,NSMaxY(visible)-self.frame.size.height-8)];
    [self orderFrontRegardless];
    __weak PenDockCapsule *weakSelf=self;
    dismissTimer=[NSTimer timerWithTimeInterval:3 repeats:NO block:^(NSTimer *timer){(void)timer;[weakSelf dismiss];}];
    [[NSRunLoop mainRunLoop] addTimer:dismissTimer forMode:NSRunLoopCommonModes];
}
- (void)configureDocked:(BOOL)docked battery:(NSNumber *)battery {
    attached=docked;
    headline.stringValue=docked?@"触控笔已吸附":@"触控笔已取出";
    symbol.image=[NSImage imageWithSystemSymbolName:docked?@"pencil.tip.crop.circle.badge.plus":@"pencil.tip" accessibilityDescription:@"触控笔"];
    detail.stringValue=docked?(battery?[NSString stringWithFormat:@"电量 %@%%",battery]:@"正在读取电量…"):@"已离开磁吸位置";
}

- (void)updateBattery:(NSNumber *)battery {
    if(!self.visible || !attached || !battery)return;
    NSString *text=[NSString stringWithFormat:@"电量 %@%%",battery];
    if(![detail.stringValue isEqual:text])detail.stringValue=text;
}
- (void)dismiss { [dismissTimer invalidate];dismissTimer=nil;[self orderOut:nil]; }
@end
#endif
