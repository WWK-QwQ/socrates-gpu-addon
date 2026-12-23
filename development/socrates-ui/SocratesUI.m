// SPDX-License-Identifier: BSD-2-Clause-Patent
// Socrates (Redmi K60 Pro, 1440x3200 @3x = 480x1066 pt) UI layout hooks:
// 1. Dynamic Island (ALL SystemAperture windows: SBSystemApertureWindow,
//    SBUISystemApertureSecureWindow, SBSystemApertureCurtainWindowScene):
//    Keep all internal Dynamic Island layout metrics untouched so the active pill,
//    metaball anchor, and secure curtain pill stay 100% aligned with zero double-layer.
//    Sweep existing & newly laid-out SystemAperture windows (because SocratesUI.dylib
//    loads lazily with Metal after initial boot layout) and shift their direct subviews
//    up by -8.83 pt (11.33 -> 2.5 pt) in upright portrait to cover the punch-hole camera.
// 2. Status bar (STUIStatusBar):
//    Shift leading (clock) left up to 42 pt & up 8 pt, and trailing (battery/Wi-Fi)
//    right up to 42 pt & up 8 pt in portrait, clamped to an 18 pt screen-edge margin
//    so expanding Dynamic Island never pushes clock/battery off-screen.
// 3. Keyboard dictation availability storm fix (UIDictationConnection /
//    UISystemKeyboardDockController):
//    Throttle high-frequency dictationConnnectionDidChangeAvailability: notifications
//    (2 s window) and guard/debounce updateDockItemsVisibility (250 ms + re-entrancy
//    guard) to prevent the 96-98% main-thread CPU storm in foreground apps when the
//    software keyboard is presented.
// Links ONLY Foundation + CoreGraphics so non-UIKit daemons stay untouched.
#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>
#import <objc/runtime.h>
#import <objc/message.h>
#import <dispatch/dispatch.h>
#import <mach/mach_time.h>
#import <stdlib.h>
#import <math.h>

static const CGFloat kIslandTopPt = 2.5;         // Target Dynamic Island top edge (~7.5 px)
static const CGFloat kIslandShiftYPt = -8.83;    // Uniform upward shift (11.33 -> 2.5 pt)
static const CGFloat kStatusShiftXPt = 42.0;     // Max clock left / battery right shift
static const CGFloat kStatusShiftYPt = -8.0;     // Status bar up by 8 pt to align with Island
static const CGFloat kStatusEdgeMarginPt = 18.0; // Min distance from left/right screen edge

static CGRect (*origSensorAreaRect)(id, SEL);
static void (*origStatusBarLayout)(id, SEL);
static void (*origContainerSetCenter)(id, SEL, CGPoint);
static void (*origApertureVCLayout)(id, SEL);
static void (*origCurtainVCLayout)(id, SEL);

static BOOL gStatusProviderHooked = NO;
static BOOL gStatusBarHooked = NO;
static BOOL gContainerHooked = NO;
static BOOL gApertureVCHooked = NO;
static BOOL gCurtainVCHooked = NO;

// Safely hook an instance method on `cls` ONLY (never mutating a superclass method).
static BOOL hookClassMethodSafe(Class cls, SEL sel, IMP newImp, IMP *origOut) {
    if (!cls || !sel || !newImp) return NO;
    unsigned int count = 0;
    Method *list = class_copyMethodList(cls, &count);
    Method ownMethod = NULL;
    for (unsigned int i = 0; i < count; i++) {
        if (method_getName(list[i]) == sel) {
            ownMethod = list[i];
            break;
        }
    }
    free(list);
    if (ownMethod) {
        IMP oldImp = method_setImplementation(ownMethod, newImp);
        if (origOut) *origOut = oldImp;
        return YES;
    }
    Method superMethod = class_getInstanceMethod(cls, sel);
    if (!superMethod) return NO;
    IMP oldImp = method_getImplementation(superMethod);
    const char *types = method_getTypeEncoding(superMethod);
    if (origOut) *origOut = oldImp;
    return class_addMethod(cls, sel, newImp, types);
}

static inline CGRect getBounds(id view) {
    return ((CGRect (*)(id, SEL))objc_msgSend)(view, sel_registerName("bounds"));
}
static inline CGPoint getCenter(id view) {
    return ((CGPoint (*)(id, SEL))objc_msgSend)(view, sel_registerName("center"));
}
static inline CGAffineTransform getTransform(id view) {
    return ((CGAffineTransform (*)(id, SEL))objc_msgSend)(view, sel_registerName("transform"));
}
static inline id getObj(id target, const char *selName) {
    SEL s = sel_registerName(selName);
    if (![target respondsToSelector:s]) return nil;
    return ((id (*)(id, SEL))objc_msgSend)(target, s);
}

static void applyPortraitShiftToView(id view) {
    if (!view) return;
    SEL setXfSel = sel_registerName("setTransform:");
    if (![view respondsToSelector:setXfSel]) return;
    CGRect b = getBounds(view);
    CGAffineTransform xf = getTransform(view);
    BOOL upright = (fabs(xf.a - 1.0) < 0.001 && fabs(xf.d - 1.0) < 0.001 &&
                    fabs(xf.b) < 0.001 && fabs(xf.c) < 0.001);
    if (!upright) return;
    CGFloat targetTy = (b.size.height > b.size.width && b.size.width >= 320.0)
        ? kIslandShiftYPt
        : 0.0;
    if (fabs(xf.ty - targetTy) > 0.01) {
        xf.ty = targetTy;
        ((void (*)(id, SEL, CGAffineTransform))objc_msgSend)(view, setXfSel, xf);
    }
}

static BOOL isSystemApertureWindow(id win) {
    if (!win) return NO;
    const char *wname = object_getClassName(win);
    if (wname && strstr(wname, "SystemAperture") != NULL) return YES;
    id scene = getObj(win, "windowScene");
    if (scene) {
        const char *sname = object_getClassName(scene);
        if (sname && strstr(sname, "SystemAperture") != NULL) return YES;
    }
    id rvc = getObj(win, "rootViewController");
    if (rvc) {
        const char *rname = object_getClassName(rvc);
        if (rname && strstr(rname, "SystemAperture") != NULL) return YES;
    }
    return NO;
}

static void shiftApertureWindow(id win) {
    if (!isSystemApertureWindow(win)) return;
    id subs = getObj(win, "subviews");
    if (subs && [subs respondsToSelector:@selector(countByEnumeratingWithState:objects:count:)]) {
        for (id sub in (id<NSFastEnumeration>)subs) {
            applyPortraitShiftToView(sub);
        }
    }
}

static void sweepAllSystemApertureWindows(void) {
    if (![NSThread isMainThread]) return;
    @try {
        Class winCls = objc_getClass("UIWindow");
        SEL allWinSel = sel_registerName("allWindowsIncludingInternalWindows:onlyVisibleWindows:");
        if (winCls && [winCls respondsToSelector:allWinSel]) {
            id wins = ((id (*)(Class, SEL, BOOL, BOOL))objc_msgSend)(winCls, allWinSel, YES, NO);
            if (wins && [wins respondsToSelector:@selector(countByEnumeratingWithState:objects:count:)]) {
                for (id w in (id<NSFastEnumeration>)wins) {
                    shiftApertureWindow(w);
                }
            }
        }
        Class appCls = objc_getClass("UIApplication");
        if (appCls) {
            id app = ((id (*)(Class, SEL))objc_msgSend)(appCls, sel_registerName("sharedApplication"));
            id scenes = getObj(app, "connectedScenes");
            if (scenes && [scenes respondsToSelector:@selector(countByEnumeratingWithState:objects:count:)]) {
                for (id sc in (id<NSFastEnumeration>)scenes) {
                    id wins = getObj(sc, "windows");
                    if (wins && [wins respondsToSelector:@selector(countByEnumeratingWithState:objects:count:)]) {
                        for (id w in (id<NSFastEnumeration>)wins) {
                            shiftApertureWindow(w);
                        }
                    }
                }
            }
        }
    } @catch (__unused NSException *e) {}
}

static void hookedContainerSetCenter(id self, SEL _cmd, CGPoint center) {
    origContainerSetCenter(self, _cmd, center);
    sweepAllSystemApertureWindows();
}

static void hookedApertureVCLayout(id self, SEL _cmd) {
    origApertureVCLayout(self, _cmd);
    sweepAllSystemApertureWindows();
}

static void hookedCurtainVCLayout(id self, SEL _cmd) {
    origCurtainVCLayout(self, _cmd);
    sweepAllSystemApertureWindows();
}

static CGRect rawRectInView(id v, id targetView) {
    CGRect b = getBounds(v);
    CGPoint c = getCenter(v);
    CGRect raw = CGRectMake(c.x - b.size.width * 0.5,
                            c.y - b.size.height * 0.5,
                            b.size.width,
                            b.size.height);
    id sv = getObj(v, "superview");
    if (!sv || sv == targetView) return raw;
    SEL convSel = sel_registerName("convertRect:toView:");
    if ([sv respondsToSelector:convSel]) {
        return ((CGRect (*)(id, SEL, CGRect, id))objc_msgSend)(sv, convSel, raw, targetView);
    }
    return raw;
}

static void shiftDisplayItemsClamped(id statusBar, NSDictionary *regions, NSString *key,
                                     CGFloat desiredDx, CGFloat dy, CGFloat barWidth) {
    id region = [regions objectForKey:key];
    if (!region) return;
    id items = getObj(region, "enabledDisplayItems");
    if (!items) items = getObj(region, "displayItems");
    if (!items || ![items respondsToSelector:@selector(countByEnumeratingWithState:objects:count:)]) return;

    NSMutableArray *views = [NSMutableArray array];
    CGFloat unionMinX = 1e9;
    CGFloat unionMaxX = -1e9;
    for (id item in (id<NSFastEnumeration>)items) {
        id v = getObj(item, "view");
        if (!v) continue;
        [views addObject:v];
        CGRect r = rawRectInView(v, statusBar);
        if (r.size.width > 0.5 && r.size.height > 0.5) {
            if (CGRectGetMinX(r) < unionMinX) unionMinX = CGRectGetMinX(r);
            if (CGRectGetMaxX(r) > unionMaxX) unionMaxX = CGRectGetMaxX(r);
        }
    }
    if (views.count == 0) return;

    CGFloat dx = desiredDx;
    if (desiredDx < 0.0 && unionMinX < 1e8) {
        CGFloat minAllowedDx = kStatusEdgeMarginPt - unionMinX;
        if (dx < minAllowedDx) dx = minAllowedDx;
        if (dx > 0.0) dx = 0.0;
    } else if (desiredDx > 0.0 && unionMaxX > -1e8 && barWidth > 0.0) {
        CGFloat maxAllowedDx = (barWidth - kStatusEdgeMarginPt) - unionMaxX;
        if (dx > maxAllowedDx) dx = maxAllowedDx;
        if (dx < 0.0) dx = 0.0;
    }

    CGAffineTransform xf = (dx == 0.0 && dy == 0.0)
        ? CGAffineTransformIdentity
        : CGAffineTransformMakeTranslation(dx, dy);
    SEL setXfSel = sel_registerName("setTransform:");
    for (id v in views) {
        if ([v respondsToSelector:setXfSel]) {
            ((void (*)(id, SEL, CGAffineTransform))objc_msgSend)(v, setXfSel, xf);
        }
    }
}

static void hookedStatusBarLayout(id self, SEL _cmd) {
    origStatusBarLayout(self, _cmd);
    @try {
        CGSize sz = getBounds(self).size;
        id regionsObj = getObj(self, "regions");
        if (![regionsObj isKindOfClass:[NSDictionary class]]) return;
        NSDictionary *regions = (NSDictionary *)regionsObj;
        if (sz.width >= 320.0 && sz.width <= 540.0) {
            shiftDisplayItemsClamped(self, regions, @"leading", -kStatusShiftXPt, kStatusShiftYPt, sz.width);
            shiftDisplayItemsClamped(self, regions, @"trailing", kStatusShiftXPt, kStatusShiftYPt, sz.width);
        } else {
            shiftDisplayItemsClamped(self, regions, @"leading", 0.0, 0.0, sz.width);
            shiftDisplayItemsClamped(self, regions, @"trailing", 0.0, 0.0, sz.width);
        }
    } @catch (__unused NSException *e) {}
}

static CGRect hookedSensorAreaRect(id self, SEL _cmd) {
    CGRect r = origSensorAreaRect(self, _cmd);
    if (r.origin.y > kIslandTopPt && r.size.width > 0.0) {
        r.origin.y = kIslandTopPt;
    }
    return r;
}

// ---------- Fix iOS 27 UIDictationConnection / UISystemKeyboardDockController CPU storm ----------
static mach_timebase_info_data_t gDictTb;
static void (*origDictAvailChanged)(id, SEL, id);
static void (*origDockUpdateVis)(id, SEL);
static BOOL gDictHooked = NO;
static uint64_t gLastDictNs = 0;
static uint64_t gLastDockNs = 0;
static BOOL gInDockUpdate = NO;

static inline uint64_t dictNowNs(void) {
    return mach_absolute_time() * gDictTb.numer / gDictTb.denom;
}

static void hookedDictAvailChanged(id self, SEL _cmd, id arg) {
    uint64_t now = dictNowNs();
    if (gLastDictNs != 0 && (now - gLastDictNs) < 2000000000ULL) return;
    gLastDictNs = now;
    origDictAvailChanged(self, _cmd, arg);
}

static void hookedDockUpdateVis(id self, SEL _cmd) {
    if (gInDockUpdate) return;
    uint64_t now = dictNowNs();
    if (gLastDockNs != 0 && (now - gLastDockNs) < 250000000ULL) return;
    gLastDockNs = now;
    gInDockUpdate = YES;
    origDockUpdateVis(self, _cmd);
    gInDockUpdate = NO;
}

static void installDictationStormFix(void) {
    if (gDictHooked) return;
    mach_timebase_info(&gDictTb);
    Class dc = objc_getClass("UIDictationConnection");
    Class dctrl = objc_getClass("UIDictationController");
    Class dock = objc_getClass("UISystemKeyboardDockController");
    BOOL ok1 = NO, ok2 = NO;
    SEL availSel = sel_registerName("dictationConnnectionDidChangeAvailability:");
    if (dc && class_getInstanceMethod(dc, availSel)) {
        ok1 = hookClassMethodSafe(dc, availSel, (IMP)hookedDictAvailChanged, (IMP *)&origDictAvailChanged);
    } else if (dctrl && class_getInstanceMethod(dctrl, availSel)) {
        ok1 = hookClassMethodSafe(dctrl, availSel, (IMP)hookedDictAvailChanged, (IMP *)&origDictAvailChanged);
    }
    if (dock) {
        ok2 = hookClassMethodSafe(dock, sel_registerName("updateDockItemsVisibility"),
                                  (IMP)hookedDockUpdateVis, (IMP *)&origDockUpdateVis);
    }
    if (ok1 || ok2) gDictHooked = YES;
}

static void installHooks(void) {
    if (!gStatusProviderHooked) {
        Class cls = objc_getClass("STUIStatusBarVisualProvider_DynamicSplit");
        if (cls) {
            hookClassMethodSafe(cls, sel_registerName("sensorAreaRect"),
                                (IMP)hookedSensorAreaRect, (IMP *)&origSensorAreaRect);
            gStatusProviderHooked = YES;
        }
    }
    if (!gStatusBarHooked) {
        Class cls = objc_getClass("STUIStatusBar");
        if (cls) {
            hookClassMethodSafe(cls, sel_registerName("layoutSubviews"),
                                (IMP)hookedStatusBarLayout, (IMP *)&origStatusBarLayout);
            gStatusBarHooked = YES;
        }
    }
    if (!gContainerHooked) {
        Class cls = objc_getClass("SBSystemApertureContainerView");
        if (cls) {
            hookClassMethodSafe(cls, sel_registerName("setCenter:"),
                                (IMP)hookedContainerSetCenter, (IMP *)&origContainerSetCenter);
            gContainerHooked = YES;
        }
    }
    if (!gApertureVCHooked) {
        Class cls = objc_getClass("SBSystemApertureViewController");
        if (cls) {
            hookClassMethodSafe(cls, sel_registerName("viewDidLayoutSubviews"),
                                (IMP)hookedApertureVCLayout, (IMP *)&origApertureVCLayout);
            gApertureVCHooked = YES;
        }
    }
    if (!gCurtainVCHooked) {
        Class cls = objc_getClass("SBSystemApertureCurtainViewController");
        if (cls) {
            hookClassMethodSafe(cls, sel_registerName("viewDidLayoutSubviews"),
                                (IMP)hookedCurtainVCLayout, (IMP *)&origCurtainVCLayout);
            gCurtainVCHooked = YES;
        }
    }
    installDictationStormFix();
    sweepAllSystemApertureWindows();
}

__attribute__((constructor)) static void socratesUIInit(void) {
    @autoreleasepool {
        if (!objc_getClass("UIWindow")) return;
        dispatch_async(dispatch_get_main_queue(), ^{
            installHooks();
        });
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(500 * NSEC_PER_MSEC)),
                       dispatch_get_main_queue(), ^{
            installHooks();
        });
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(2000 * NSEC_PER_MSEC)),
                       dispatch_get_main_queue(), ^{
            installHooks();
        });
    }
}
