#ifndef AIRIMESSAGE7_MATH_DRAWING_H
#define AIRIMESSAGE7_MATH_DRAWING_H

#import "AirRichTextTypes.h"

typedef struct {
    NSUInteger drawCalls;
    NSUInteger mathAttachmentsDrawn;
    NSUInteger skippedNilContext;
    NSUInteger subclassHooksInstalled;
} AirMathDrawingStats;

/*
 * Installs MobileSMS-only NSLayoutManager vector math drawing hooks.
 * Safe to call repeatedly; no-op outside MobileSMS.
 */
void AirMathDrawingInstallHooks(void);

/*
 * Ensures the runtime class of a balloon's NSLayoutManager is hooked if it
 * overrides drawGlyphsForGlyphRange:atPoint: in a private subclass.
 */
void AirMathDrawingEnsureHookForLayoutManager(NSLayoutManager *layoutManager);

/*
 * Marks an NSLayoutManager as belonging to a message balloon (CKBalloonTextView).
 * Unmarked layout managers (e.g. entry composer, search bar) bypass math drawing.
 */
void AirMathDrawingMarkLayoutManagerEnabled(NSLayoutManager *layoutManager, BOOL enabled);
BOOL AirMathDrawingIsLayoutManagerEnabled(NSLayoutManager *layoutManager);

AirMathDrawingStats AirMathDrawingGetStats(void);

#endif /* AIRIMESSAGE7_MATH_DRAWING_H */
