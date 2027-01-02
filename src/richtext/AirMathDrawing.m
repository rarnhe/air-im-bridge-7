#import "AirMathDrawing.h"
#import "AirMathAttachment.h"
#include "air_math_layout_core.h"
#import "../../vendor/iosMath/render/MTMathListDisplay.h"

#import <objc/runtime.h>
#include <substrate.h>
#include <math.h>
#include <pthread.h>
#include <stdlib.h>

#define AIR_MAX_HOOKED_LAYOUT_MANAGERS 16
#define AIR_MAX_ACTIVE_DRAW_DEPTH 16

typedef void (*AirDrawGlyphsIMP)(id, SEL, NSRange, CGPoint);

typedef struct {
    __unsafe_unretained Class cls;
    AirDrawGlyphsIMP origImp;
} AirLayoutManagerHookEntry;

typedef struct {
    uintptr_t managers[AIR_MAX_ACTIVE_DRAW_DEPTH];
    NSUInteger depth;
} AirActiveDrawStack;

static AirLayoutManagerHookEntry gHookEntries[AIR_MAX_HOOKED_LAYOUT_MANAGERS];
static NSUInteger gHookEntryCount = 0;
static pthread_mutex_t gDrawingMutex = PTHREAD_MUTEX_INITIALIZER;
static AirMathDrawingStats gDrawingStats = {0, 0, 0, 0};

static const void *kAirLayoutManagerEnabledKey = &kAirLayoutManagerEnabledKey;
static pthread_key_t gActiveDrawStackKey;
static pthread_once_t gActiveDrawStackKeyOnce = PTHREAD_ONCE_INIT;

static AirLayoutManagerDrawState AirGetLayoutManagerDrawState(NSLayoutManager *layoutManager) {
    if (![layoutManager isKindOfClass:[NSLayoutManager class]]) {
        return AIR_LM_DRAW_STATE_DISABLED;
    }
    id val = objc_getAssociatedObject(layoutManager, kAirLayoutManagerEnabledKey);
    if (val == nil) {
        return AIR_LM_DRAW_STATE_UNSET;
    }
    return [val boolValue] ? AIR_LM_DRAW_STATE_ENABLED : AIR_LM_DRAW_STATE_DISABLED;
}

static const char *AirLayoutManagerDrawStateName(AirLayoutManagerDrawState state) {
    switch (state) {
        case AIR_LM_DRAW_STATE_ENABLED: return "enabled";
        case AIR_LM_DRAW_STATE_DISABLED: return "disabled";
        case AIR_LM_DRAW_STATE_UNSET:
        default: return "unset";
    }
}

static void AirDestroyActiveDrawStack(void *ptr) {
    if (ptr) {
        free(ptr);
    }
}

static void AirInitActiveDrawStackKey(void) {
    pthread_key_create(&gActiveDrawStackKey, AirDestroyActiveDrawStack);
}

static AirActiveDrawStack *AirGetActiveDrawStack(BOOL createIfMissing) {
    pthread_once(&gActiveDrawStackKeyOnce, AirInitActiveDrawStackKey);
    AirActiveDrawStack *stack = (AirActiveDrawStack *)pthread_getspecific(gActiveDrawStackKey);
    if (!stack && createIfMissing) {
        stack = (AirActiveDrawStack *)calloc(1, sizeof(AirActiveDrawStack));
        if (stack) {
            pthread_setspecific(gActiveDrawStackKey, stack);
        }
    }
    return stack;
}

static BOOL AirActiveDrawStackContains(AirActiveDrawStack *stack, id manager) {
    if (!stack || !manager) {
        return NO;
    }
    uintptr_t addr = (uintptr_t)(__bridge void *)manager;
    for (NSUInteger i = 0; i < stack->depth; i++) {
        if (stack->managers[i] == addr) {
            return YES;
        }
    }
    return NO;
}

static BOOL AirActiveDrawStackPush(AirActiveDrawStack *stack, id manager) {
    if (!stack || !manager || stack->depth >= AIR_MAX_ACTIVE_DRAW_DEPTH) {
        return NO;
    }
    stack->managers[stack->depth++] = (uintptr_t)(__bridge void *)manager;
    return YES;
}

static void AirActiveDrawStackPop(AirActiveDrawStack *stack) {
    if (stack && stack->depth > 0) {
        stack->depth--;
        stack->managers[stack->depth] = 0;
    }
}

static BOOL AirIsMobileSMSProcess(void) {
    static BOOL isMobileSMS = NO;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        NSString *bundleId = [[NSBundle mainBundle] bundleIdentifier] ?: @"";
        NSString *procName = [[NSProcessInfo processInfo] processName] ?: @"";
        isMobileSMS = ([bundleId isEqualToString:@"com.apple.MobileSMS"] ||
                       [procName isEqualToString:@"MobileSMS"]);
    });
    return isMobileSMS;
}

static BOOL AirValidateDrawGlyphsMethodABI(Class cls, SEL sel) {
    Method m = cls ? class_getInstanceMethod(cls, sel) : NULL;
    if (!m || method_getNumberOfArguments(m) != 4) {
        return NO;
    }
    char retType[32] = {0};
    char arg2Type[64] = {0};
    char arg3Type[64] = {0};
    method_getReturnType(m, retType, sizeof(retType));
    method_getArgumentType(m, 2, arg2Type, sizeof(arg2Type));
    method_getArgumentType(m, 3, arg3Type, sizeof(arg3Type));
    return (retType[0] == 'v' && arg2Type[0] == '{' && arg3Type[0] == '{');
}

static void AirDrawMathAttachmentsInGlyphRange(NSLayoutManager *lm,
                                                NSRange glyphsToShow,
                                                CGPoint origin,
                                                AirLayoutManagerDrawState lmState) {
    if (![NSThread isMainThread] || !lm || glyphsToShow.location == NSNotFound || glyphsToShow.length == 0) {
        return;
    }

    NSTextStorage *ts = lm.textStorage;
    if (!ts || ts.length == 0) {
        return;
    }

    /* Fast path: non-attachment text (contact list, nav titles, plain messages) never touches glyph APIs */
    NSString *rawStr = ts.string;
    if (![rawStr isKindOfClass:[NSString class]] ||
        rawStr.length == 0 ||
        [rawStr rangeOfString:@"\uFFFC"].location == NSNotFound) {
        return;
    }

    NSArray *containers = lm.textContainers;
    if (![containers isKindOfClass:[NSArray class]] || containers.count == 0) {
        return;
    }

    NSUInteger totalGlyphs = lm.numberOfGlyphs;
    if (totalGlyphs == 0 || glyphsToShow.location >= totalGlyphs) {
        return;
    }
    NSRange clampedGlyphs = glyphsToShow;
    if (NSMaxRange(clampedGlyphs) > totalGlyphs) {
        clampedGlyphs.length = totalGlyphs - clampedGlyphs.location;
    }
    if (clampedGlyphs.length == 0) {
        return;
    }

    NSRange actualGlyphRange = NSMakeRange(NSNotFound, 0);
    NSRange charRange = [lm characterRangeForGlyphRange:clampedGlyphs actualGlyphRange:&actualGlyphRange];
    if (charRange.location == NSNotFound || charRange.length == 0 || charRange.location >= ts.length) {
        return;
    }
    NSUInteger safeStrLen = MIN(ts.length, rawStr.length);
    NSRange clampedCharRange = NSIntersectionRange(charRange, NSMakeRange(0, safeStrLen));
    if (clampedCharRange.length == 0) {
        return;
    }

    __block CGContextRef ctx = NULL;
    __block BOOL checkedCtx = NO;
    __block BOOL ctxValid = NO;
    __block CGAffineTransform ctxCTM = CGAffineTransformIdentity;
    __block NSUInteger drawnInCall = 0;

    [ts enumerateAttribute:NSAttachmentAttributeName
                   inRange:clampedCharRange
                   options:0
                usingBlock:^(id value, NSRange attrRange, BOOL *stop) {
        if (![value isKindOfClass:[AirMathAttachment class]]) {
            return;
        }
        AirMathAttachment *attachment = (AirMathAttachment *)value;
        MTMathListDisplay *display = attachment.mathDisplay;
        if (!display) {
            return;
        }

        if (!checkedCtx) {
            checkedCtx = YES;
            ctx = UIGraphicsGetCurrentContext();
            if (!ctx) {
                pthread_mutex_lock(&gDrawingMutex);
                gDrawingStats.skippedNilContext++;
                NSUInteger nilCount = gDrawingStats.skippedNilContext;
                pthread_mutex_unlock(&gDrawingMutex);
                if (nilCount <= 12 || (nilCount % 50) == 0) {
                    AirRichTextDiagLog(AIR_LOG_TAG_MATH_DRAW,
                                       @"skip draw: nil CGContext lm=%@ state=%s glyphRange=(%lu,%lu) origin=(%.2f,%.2f)",
                                       NSStringFromClass([lm class]),
                                       AirLayoutManagerDrawStateName(lmState),
                                       (unsigned long)clampedGlyphs.location,
                                       (unsigned long)clampedGlyphs.length,
                                       (double)origin.x,
                                       (double)origin.y);
                }
                *stop = YES;
                return;
            }
            ctxCTM = CGContextGetCTM(ctx);
            CGFloat det = ctxCTM.a * ctxCTM.d - ctxCTM.b * ctxCTM.c;
            ctxValid = isfinite(ctxCTM.a) && isfinite(ctxCTM.b) &&
                       isfinite(ctxCTM.c) && isfinite(ctxCTM.d) &&
                       isfinite(ctxCTM.tx) && isfinite(ctxCTM.ty) &&
                       fabs(det) > 1e-8;
            if (!ctxValid) {
                pthread_mutex_lock(&gDrawingMutex);
                gDrawingStats.skippedNilContext++;
                NSUInteger nilCount = gDrawingStats.skippedNilContext;
                pthread_mutex_unlock(&gDrawingMutex);
                if (nilCount <= 12 || (nilCount % 50) == 0) {
                    AirRichTextDiagLog(AIR_LOG_TAG_MATH_DRAW,
                                       @"skip draw: invalid CTM lm=%@ state=%s glyphRange=(%lu,%lu)",
                                       NSStringFromClass([lm class]),
                                       AirLayoutManagerDrawStateName(lmState),
                                       (unsigned long)clampedGlyphs.location,
                                       (unsigned long)clampedGlyphs.length);
                }
                *stop = YES;
                return;
            }
        }
        if (!ctx || !ctxValid) {
            *stop = YES;
            return;
        }

        NSUInteger curStrLen = MIN(ts.length, ts.string.length);
        NSUInteger attrEnd = MIN(NSMaxRange(attrRange), curStrLen);
        for (NSUInteger charIdx = attrRange.location; charIdx < attrEnd; charIdx++) {
            if ([ts.string characterAtIndex:charIdx] != (unichar)NSAttachmentCharacter) {
                continue;
            }

            NSUInteger curGlyphTotal = lm.numberOfGlyphs;
            if (curGlyphTotal == 0) {
                break;
            }

            NSRange singleCharRange = NSMakeRange(charIdx, 1);
            NSRange actualCharRange = NSMakeRange(NSNotFound, 0);
            NSRange attGlyphRange = [lm glyphRangeForCharacterRange:singleCharRange
                                               actualCharacterRange:&actualCharRange];
            if (attGlyphRange.location == NSNotFound || attGlyphRange.length == 0) {
                continue;
            }

            NSUInteger glyphIdx = attGlyphRange.location;
            if (glyphIdx >= curGlyphTotal) {
                continue;
            }
            BOOL notShown = [lm notShownAttributeForGlyphAtIndex:glyphIdx];
            if (!air_math_drawing_should_render_glyph((size_t)glyphIdx,
                                                      (size_t)curGlyphTotal,
                                                      (size_t)clampedGlyphs.location,
                                                      (size_t)clampedGlyphs.length,
                                                      display != nil,
                                                      notShown ? true : false)) {
                continue;
            }

            NSTextContainer *container = [lm textContainerForGlyphAtIndex:glyphIdx effectiveRange:NULL];
            if (!container) {
                continue;
            }
            NSRange lineGlyphRange = NSMakeRange(NSNotFound, 0);
            CGRect lineFragRect = [lm lineFragmentRectForGlyphAtIndex:glyphIdx effectiveRange:&lineGlyphRange];
            CGRect usedFragRect = [lm lineFragmentUsedRectForGlyphAtIndex:glyphIdx effectiveRange:NULL];
            CGPoint glyphLoc = [lm locationForGlyphAtIndex:glyphIdx];

            if (!isfinite(lineFragRect.origin.x) || !isfinite(lineFragRect.origin.y) ||
                !isfinite(glyphLoc.x) || !isfinite(glyphLoc.y)) {
                continue;
            }

            /*
             * iOS 7 TextKit may place glyphLoc.y near (ascent + descent) for attachments
             * with negative bounds.origin.y = -descent. Compute a clamped baseline using
             * lineFragmentUsedRect height (excluding trailing paragraphSpacing) so display
             * formulas center cleanly and inline formulas never overlap the next line.
             */
            double usedLineH = (isfinite(usedFragRect.size.height) && usedFragRect.size.height > 0.0)
                ? (double)usedFragRect.size.height
                : (double)lineFragRect.size.height;
            double lineTop = (double)origin.y + (double)lineFragRect.origin.y;
            BOOL isDisplayMode = (attachment.displayMode == AIR_MATH_MODE_DISPLAY);
            CGFloat baselineX = origin.x + lineFragRect.origin.x + glyphLoc.x;
            CGFloat baselineY = (CGFloat)air_math_compute_clamped_baseline_y(lineTop,
                                                                             usedLineH,
                                                                             (double)glyphLoc.y,
                                                                             (double)attachment.mathAscent,
                                                                             (double)attachment.mathDescent,
                                                                             isDisplayMode ? true : false);
            if (!isfinite(baselineX) || !isfinite(baselineY)) {
                continue;
            }

            CGAffineTransform savedTextMatrix = CGContextGetTextMatrix(ctx);
            CGPoint savedTextPosition = CGContextGetTextPosition(ctx);
            CGContextSaveGState(ctx);

            CGContextTranslateCTM(ctx, baselineX, baselineY);
            CGContextScaleCTM(ctx, 1.0, -1.0);

            CGFloat scale = attachment.mathScale;
            if (isfinite(scale) && scale > 0.0 && fabs(scale - 1.0) > 1e-4) {
                CGContextScaleCTM(ctx, scale, scale);
            }

            /* Keep cached display.position untouched; compensate locally in CTM if non-zero */
            CGPoint displayPos = display.position;
            if (isfinite(displayPos.x) && isfinite(displayPos.y) &&
                (fabs(displayPos.x) > 1e-4 || fabs(displayPos.y) > 1e-4)) {
                CGContextTranslateCTM(ctx, -displayPos.x, -displayPos.y);
            }

            UIColor *drawColor = attachment.textColor ?: [UIColor blackColor];
            if (drawColor) {
                CGContextSetFillColorWithColor(ctx, drawColor.CGColor);
                CGContextSetStrokeColorWithColor(ctx, drawColor.CGColor);
            }

            CGContextSetTextMatrix(ctx, CGAffineTransformIdentity);
            CGContextSetTextPosition(ctx, 0.0, 0.0);

            [display draw:ctx];

            CGContextRestoreGState(ctx);
            CGContextSetTextMatrix(ctx, savedTextMatrix);
            CGContextSetTextPosition(ctx, savedTextPosition.x, savedTextPosition.y);

            drawnInCall++;
            pthread_mutex_lock(&gDrawingMutex);
            gDrawingStats.mathAttachmentsDrawn++;
            NSUInteger totalHits = gDrawingStats.mathAttachmentsDrawn;
            pthread_mutex_unlock(&gDrawingMutex);

            if (AirRichTextDiagnosticsEnabled() && (totalHits <= 24 || (totalHits % 50) == 0)) {
                CGRect glyphBoundsRect = [lm boundingRectForGlyphRange:attGlyphRange inTextContainer:container];
                AirRichTextDiagLog(AIR_LOG_TAG_MATH_DRAW,
                                   @"draw hit=%lu lm=%@ state=%s disp=%d notShown=%d subDisplays=%lu lineFrag=(%.2f,%.2f,%.2f,%.2f) usedH=%.2f glyphLoc=(%.2f,%.2f) a=%.2f d=%.2f bounds=(%.2f,%.2f,%.2f,%.2f) baseline=(%.2f,%.2f) scale=%.3f ctm=[%.2f,%.2f,%.2f,%.2f,%.1f,%.1f]",
                                   (unsigned long)totalHits,
                                   NSStringFromClass([lm class]),
                                   AirLayoutManagerDrawStateName(lmState),
                                   isDisplayMode ? 1 : 0,
                                   notShown ? 1 : 0,
                                   (unsigned long)display.subDisplays.count,
                                   (double)lineFragRect.origin.x,
                                   (double)lineFragRect.origin.y,
                                   (double)lineFragRect.size.width,
                                   (double)lineFragRect.size.height,
                                   usedLineH,
                                   (double)glyphLoc.x,
                                   (double)glyphLoc.y,
                                   (double)attachment.mathAscent,
                                   (double)attachment.mathDescent,
                                   (double)glyphBoundsRect.origin.x,
                                   (double)glyphBoundsRect.origin.y,
                                   (double)glyphBoundsRect.size.width,
                                   (double)glyphBoundsRect.size.height,
                                   (double)baselineX,
                                   (double)baselineY,
                                   (double)scale,
                                   (double)ctxCTM.a, (double)ctxCTM.b,
                                   (double)ctxCTM.c, (double)ctxCTM.d,
                                   (double)ctxCTM.tx, (double)ctxCTM.ty);
            }
        }
    }];

    if (drawnInCall > 0) {
        pthread_mutex_lock(&gDrawingMutex);
        NSUInteger calls = gDrawingStats.drawCalls;
        pthread_mutex_unlock(&gDrawingMutex);
        if (calls <= 16 || (calls % 50) == 0) {
            AirRichTextDiagLog(AIR_LOG_TAG_MATH_DRAW,
                               @"frame complete lm=%@ state=%s drawnInCall=%lu requestedGlyphs=(%lu,%lu) mappedChars=(%lu,%lu)",
                               NSStringFromClass([lm class]),
                               AirLayoutManagerDrawStateName(lmState),
                               (unsigned long)drawnInCall,
                               (unsigned long)clampedGlyphs.location,
                               (unsigned long)clampedGlyphs.length,
                               (unsigned long)clampedCharRange.location,
                               (unsigned long)clampedCharRange.length);
        }
    }
}

static void AirHandleDrawGlyphsSlot(NSUInteger slotIndex,
                                    id self,
                                    SEL _cmd,
                                    NSRange glyphsToShow,
                                    CGPoint origin) {
    AirDrawGlyphsIMP origImp = NULL;
    pthread_mutex_lock(&gDrawingMutex);
    if (slotIndex < gHookEntryCount) {
        origImp = gHookEntries[slotIndex].origImp;
    }
    pthread_mutex_unlock(&gDrawingMutex);

    if (!origImp) {
        return;
    }

    if (![NSThread isMainThread]) {
        origImp(self, _cmd, glyphsToShow, origin);
        return;
    }

    AirLayoutManagerDrawState lmState = [self isKindOfClass:[NSLayoutManager class]]
        ? AirGetLayoutManagerDrawState((NSLayoutManager *)self)
        : AIR_LM_DRAW_STATE_DISABLED;

    if (!air_math_drawing_should_allow_layout_manager(AirIsMobileSMSProcess() ? true : false,
                                                      AirRichTextIsEnabled() ? true : false,
                                                      lmState)) {
        origImp(self, _cmd, glyphsToShow, origin);
        return;
    }

    AirActiveDrawStack *stack = AirGetActiveDrawStack(YES);
    if (AirActiveDrawStackContains(stack, self)) {
        /* Subclass called [super drawGlyphsForGlyphRange:atPoint:]; forward orig once without re-drawing math */
        origImp(self, _cmd, glyphsToShow, origin);
        return;
    }

    pthread_mutex_lock(&gDrawingMutex);
    gDrawingStats.drawCalls++;
    pthread_mutex_unlock(&gDrawingMutex);

    BOOL pushed = AirActiveDrawStackPush(stack, self);
    origImp(self, _cmd, glyphsToShow, origin);
    AirDrawMathAttachmentsInGlyphRange((NSLayoutManager *)self, glyphsToShow, origin, lmState);
    if (pushed) {
        AirActiveDrawStackPop(stack);
    }
}

#define AIR_DEFINE_DRAW_SLOT(IDX) \
    static void AirDrawGlyphsHook_##IDX(id self, SEL _cmd, NSRange glyphsToShow, CGPoint origin) { \
        AirHandleDrawGlyphsSlot((IDX), self, _cmd, glyphsToShow, origin); \
    }

AIR_DEFINE_DRAW_SLOT(0)
AIR_DEFINE_DRAW_SLOT(1)
AIR_DEFINE_DRAW_SLOT(2)
AIR_DEFINE_DRAW_SLOT(3)
AIR_DEFINE_DRAW_SLOT(4)
AIR_DEFINE_DRAW_SLOT(5)
AIR_DEFINE_DRAW_SLOT(6)
AIR_DEFINE_DRAW_SLOT(7)
AIR_DEFINE_DRAW_SLOT(8)
AIR_DEFINE_DRAW_SLOT(9)
AIR_DEFINE_DRAW_SLOT(10)
AIR_DEFINE_DRAW_SLOT(11)
AIR_DEFINE_DRAW_SLOT(12)
AIR_DEFINE_DRAW_SLOT(13)
AIR_DEFINE_DRAW_SLOT(14)
AIR_DEFINE_DRAW_SLOT(15)

static const AirDrawGlyphsIMP kDrawSlotHooks[AIR_MAX_HOOKED_LAYOUT_MANAGERS] = {
    AirDrawGlyphsHook_0,
    AirDrawGlyphsHook_1,
    AirDrawGlyphsHook_2,
    AirDrawGlyphsHook_3,
    AirDrawGlyphsHook_4,
    AirDrawGlyphsHook_5,
    AirDrawGlyphsHook_6,
    AirDrawGlyphsHook_7,
    AirDrawGlyphsHook_8,
    AirDrawGlyphsHook_9,
    AirDrawGlyphsHook_10,
    AirDrawGlyphsHook_11,
    AirDrawGlyphsHook_12,
    AirDrawGlyphsHook_13,
    AirDrawGlyphsHook_14,
    AirDrawGlyphsHook_15
};

static BOOL AirClassIsHookedLocked(Class cls) {
    for (NSUInteger i = 0; i < gHookEntryCount; i++) {
        if (gHookEntries[i].cls == cls) {
            return YES;
        }
    }
    return NO;
}

static BOOL AirInstallHookForSingleClass(Class cls, BOOL isSubclass) {
    if (!cls) {
        return NO;
    }
    SEL sel = @selector(drawGlyphsForGlyphRange:atPoint:);
    if (!AirValidateDrawGlyphsMethodABI(cls, sel)) {
        return NO;
    }

    pthread_mutex_lock(&gDrawingMutex);
    if (AirClassIsHookedLocked(cls)) {
        pthread_mutex_unlock(&gDrawingMutex);
        return YES;
    }
    if (gHookEntryCount >= AIR_MAX_HOOKED_LAYOUT_MANAGERS) {
        pthread_mutex_unlock(&gDrawingMutex);
        AirRichTextDiagLog(AIR_LOG_TAG_MATH_DRAW,
                           @"hook table full, skipping class=%@",
                           NSStringFromClass(cls));
        return NO;
    }
    NSUInteger slot = gHookEntryCount;
    gHookEntries[slot].cls = cls;
    gHookEntries[slot].origImp = NULL;
    gHookEntryCount++;
    pthread_mutex_unlock(&gDrawingMutex);

    IMP orig = NULL;
    MSHookMessageEx(cls, sel, (IMP)kDrawSlotHooks[slot], &orig);

    pthread_mutex_lock(&gDrawingMutex);
    gHookEntries[slot].origImp = (AirDrawGlyphsIMP)orig;
    if (isSubclass && orig != NULL) {
        gDrawingStats.subclassHooksInstalled++;
    }
    pthread_mutex_unlock(&gDrawingMutex);

    AirRichTextDiagLog(AIR_LOG_TAG_MATH_DRAW,
                       @"hooked %@ -drawGlyphsForGlyphRange:atPoint: slot=%lu subclass=%d orig=%p",
                       NSStringFromClass(cls),
                       (unsigned long)slot,
                       isSubclass ? 1 : 0,
                       (void *)orig);
    return (orig != NULL);
}

static BOOL AirClassInheritsFrom(Class candidate, Class baseCls) {
    for (Class cur = candidate; cur != Nil; cur = class_getSuperclass(cur)) {
        if (cur == baseCls) {
            return YES;
        }
    }
    return NO;
}

static void AirHookOverridesInClassChain(Class leafClass, Class baseCls) {
    if (!leafClass || !baseCls) {
        return;
    }
    SEL sel = @selector(drawGlyphsForGlyphRange:atPoint:);

    /* Walk from leafClass up to baseCls, hooking only classes that override drawGlyphsForGlyphRange:atPoint: */
    Class chain[AIR_MAX_HOOKED_LAYOUT_MANAGERS];
    NSUInteger chainLen = 0;
    for (Class cur = leafClass; cur != Nil && cur != baseCls && chainLen < AIR_MAX_HOOKED_LAYOUT_MANAGERS; cur = class_getSuperclass(cur)) {
        chain[chainLen++] = cur;
    }

    /* Install from superclass toward subclass so orig chains remain clean */
    for (NSUInteger rev = chainLen; rev > 0; rev--) {
        Class cls = chain[rev - 1];
        Class sup = class_getSuperclass(cls);
        Method m = class_getInstanceMethod(cls, sel);
        Method supM = sup ? class_getInstanceMethod(sup, sel) : NULL;
        if (m && m != supM) {
            AirInstallHookForSingleClass(cls, YES);
        }
    }
}

static void AirProbeLoadedLayoutManagerSubclasses(Class baseCls) {
    int numClasses = objc_getClassList(NULL, 0);
    if (numClasses <= 0) {
        return;
    }
    Class *classes = (Class *)calloc((size_t)numClasses, sizeof(Class));
    if (!classes) {
        return;
    }
    numClasses = objc_getClassList(classes, numClasses);
    for (int i = 0; i < numClasses; i++) {
        Class c = classes[i];
        if (!c || c == baseCls) {
            continue;
        }
        /* Uses pure C class_getSuperclass traversal; never triggers +initialize */
        if (AirClassInheritsFrom(c, baseCls)) {
            AirHookOverridesInClassChain(c, baseCls);
        }
    }
    free(classes);
}

void AirMathDrawingInstallHooks(void) {
    if (!AirIsMobileSMSProcess()) {
        return;
    }
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        Class baseCls = [NSLayoutManager class];
        AirInstallHookForSingleClass(baseCls, NO);
        AirProbeLoadedLayoutManagerSubclasses(baseCls);
    });
}

void AirMathDrawingEnsureHookForLayoutManager(NSLayoutManager *layoutManager) {
    if (!AirIsMobileSMSProcess() || ![layoutManager isKindOfClass:[NSLayoutManager class]]) {
        return;
    }
    AirMathDrawingInstallHooks();

    Class baseCls = [NSLayoutManager class];
    Class runtimeCls = object_getClass(layoutManager);
    if (runtimeCls && runtimeCls != baseCls && AirClassInheritsFrom(runtimeCls, baseCls)) {
        AirHookOverridesInClassChain(runtimeCls, baseCls);
    }
}

void AirMathDrawingMarkLayoutManagerEnabled(NSLayoutManager *layoutManager, BOOL enabled) {
    if (!AirIsMobileSMSProcess() || ![layoutManager isKindOfClass:[NSLayoutManager class]]) {
        return;
    }
    objc_setAssociatedObject(layoutManager,
                             kAirLayoutManagerEnabledKey,
                             enabled ? @YES : @NO,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    if (enabled) {
        AirMathDrawingEnsureHookForLayoutManager(layoutManager);
    }
}

void AirMathDrawingClearLayoutManagerState(NSLayoutManager *layoutManager) {
    if (!AirIsMobileSMSProcess() || ![layoutManager isKindOfClass:[NSLayoutManager class]]) {
        return;
    }
    objc_setAssociatedObject(layoutManager,
                             kAirLayoutManagerEnabledKey,
                             nil,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

BOOL AirMathDrawingIsLayoutManagerEnabled(NSLayoutManager *layoutManager) {
    if (![layoutManager isKindOfClass:[NSLayoutManager class]]) {
        return NO;
    }
    return AirGetLayoutManagerDrawState(layoutManager) != AIR_LM_DRAW_STATE_DISABLED;
}

AirMathDrawingStats AirMathDrawingGetStats(void) {
    pthread_mutex_lock(&gDrawingMutex);
    AirMathDrawingStats copy = gDrawingStats;
    pthread_mutex_unlock(&gDrawingMutex);
    return copy;
}
