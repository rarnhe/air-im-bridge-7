#import "Hooks.h"
#import <QuartzCore/QuartzCore.h>
#include "typing_core.h"

// ChatKit is loaded dynamically by MobileSMS. No sender state is sent over IMCore.
@interface NSObject (AirChatKit)
- (id)conversation;
- (id)chat;
- (id)entryView;
- (id)collectionViewController;
- (id)collectionView;
- (id)guid;
- (id)IMMessage;
- (id)_newInitialTypingIndicatorChatItem;
- (id)message;
- (BOOL)isTypingMessage;
- (BOOL)isFromMe;
- (BOOL)_chatSupportsTypingIndicators;
- (BOOL)isIgnoringTypingUpdates;
- (id)incomingTypingMessage;
- (void)setIncomingTypingMessage:(id)message;
- (BOOL)_handleTypingIndicationMessage:(id)message;
- (void)refreshTranscriptWithAnimation:(BOOL)animated;
@end

@interface CALayer (AirTypingLayer)
+ (CGSize)defaultSize;
- (void)startGrowAnimation;
- (void)startPulseAnimation;
- (void)startShrinkAnimation;
- (void)stopAnimation;
@end

// All lifecycle mutations run on the main queue. A delayed callback owns only its ticket.
static __weak UIViewController *screen;
static __weak id owner;
static id ownerChat, ownedMessage;
static CALayer *indicator;
static NSMutableSet *guids;
static TypingState state;

static id Current(void) {
    if (!screen.isViewLoaded || !screen.view.window || ![screen respondsToSelector:@selector(conversation)]) return nil;
    return [screen conversation];
}

static id Chat(id conversation) {
    return [conversation respondsToSelector:@selector(chat)] ? [conversation chat] : nil;
}

static BOOL StillVisible(void) {
    return owner && Current() == owner && Chat(owner) == ownerChat && IsBridgeEnabledNow();
}

static void Refresh(void) {
    if (owner && Current() == owner && [screen respondsToSelector:@selector(refreshTranscriptWithAnimation:)])
        [screen refreshTranscriptWithAnimation:YES];
}

static void ReleaseMessage(void) {
    id message = ownedMessage;
    ownedMessage = nil;
    if (message && [owner incomingTypingMessage] == message) {
        [owner setIncomingTypingMessage:nil];
        Refresh();
    }
}

static void Finish(NSString *reason) {
    if (state.phase == TypingIdle) return;
    state.phase = TypingIdle;
    ReleaseMessage();
    if ([indicator respondsToSelector:@selector(stopAnimation)]) [indicator stopAnimation];
    [indicator removeFromSuperlayer];
    indicator = nil;
    MsgHookLog([@"typing end: " stringByAppendingString:reason]);
    for (NSString *guid in guids) notify_post(TypingDone(guid).UTF8String);
    guids = nil;
    owner = nil;
    ownerChat = nil;
}

void CancelTyping(void) { Finish(@"cancelled"); }

static UICollectionView *Transcript(void) {
    id vc = [screen respondsToSelector:@selector(collectionViewController)] ? [screen collectionViewController] : nil;
    id list = [vc respondsToSelector:@selector(collectionView)] ? [vc collectionView] : nil;
    return [list isKindOfClass:UICollectionView.class] ? list : nil;
}

static BOOL HasVisibleCell(void) {
    Class cellClass = NSClassFromString(@"CKTranscriptTypingIndicatorCell");
    for (UICollectionViewCell *cell in Transcript().visibleCells)
        if ([cell isKindOfClass:cellClass] && cell.window && !cell.hidden && cell.alpha > 0) return YES;
    return NO;
}

static void PositionLayer(void) {
    UIView *view = screen.view;
    UIView *entry = [screen respondsToSelector:@selector(entryView)] ? [screen entryView] : nil;
    CGFloat bottom = CGRectGetMaxY(view.bounds) - 48;
    if ([entry isKindOfClass:UIView.class] && entry.window && !entry.hidden)
        bottom = CGRectGetMinY([entry convertRect:entry.bounds toView:view]);
    CGSize size = indicator.bounds.size;
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    indicator.position = CGPointMake(12 + size.width / 2, bottom - 8 - size.height / 2);
    [CATransaction commit];
}

static BOOL DisplayNativeLayer(void) {
    Class cls = NSClassFromString(@"CKTypingIndicatorLayer");
    if (![cls isSubclassOfClass:CALayer.class]) return NO;
    CALayer *layer = [[cls alloc] init];
    if (![layer respondsToSelector:@selector(startPulseAnimation)]) return NO;
    CGSize size = [cls respondsToSelector:@selector(defaultSize)] ? [cls defaultSize] : layer.bounds.size;
    if (size.width <= 0 || size.height <= 0) return NO;
    layer.bounds = (CGRect){CGPointZero, size};
    indicator = layer;
    PositionLayer();
    [screen.view.layer addSublayer:layer];
    if ([layer respondsToSelector:@selector(startGrowAnimation)]) [layer startGrowAnimation];
    [layer startPulseAnimation];
    return layer.superlayer == screen.view.layer && !layer.hidden;
}

static BOOL HasOtherTyping(void) {
    id incoming = [owner respondsToSelector:@selector(incomingTypingMessage)] ? [owner incomingTypingMessage] : nil;
    return incoming && incoming != ownedMessage;
}

static void TryConversation(void) {
    BOOL supported = [owner respondsToSelector:@selector(_chatSupportsTypingIndicators)] && [owner _chatSupportsTypingIndicators];
    BOOL ignoring = [owner respondsToSelector:@selector(isIgnoringTypingUpdates)] && [owner isIgnoringTypingUpdates];
    MsgHookLog([NSString stringWithFormat:@"typing support=%d ignoring=%d", supported, ignoring]);
    if (!supported || ignoring || ![owner respondsToSelector:@selector(incomingTypingMessage)] ||
        ![owner respondsToSelector:@selector(setIncomingTypingMessage:)] ||
        ![ownerChat respondsToSelector:@selector(_newInitialTypingIndicatorChatItem)]) return;

    // Borrow only a native typing message. Never append a chat item or fabricate flags.
    id item = [ownerChat _newInitialTypingIndicatorChatItem];
    id msg = [item respondsToSelector:@selector(message)] ? [item message] : nil;
    if (![msg respondsToSelector:@selector(isTypingMessage)] || ![msg isTypingMessage] ||
        ![msg respondsToSelector:@selector(isFromMe)] || [msg isFromMe]) {
        MsgHookLog(@"typing: no usable incoming IMMessage");
        return;
    }
    ownedMessage = msg;
    if ([owner respondsToSelector:@selector(_handleTypingIndicationMessage:)])
        [owner _handleTypingIndicationMessage:msg];
    if (![owner incomingTypingMessage]) [owner setIncomingTypingMessage:msg];
    if ([owner incomingTypingMessage] == msg) {
        MsgHookLog(@"typing: conversation accepted");
        Refresh();
    }
}

static void CheckDisplay(unsigned ticket) {
    if (ticket != state.generation || state.phase != TypingChecking) return;
    if (!StillVisible() || HasOtherTyping()) { CancelTyping(); return; }
    if (ownedMessage && HasVisibleCell()) {
        if (!typing_move(&state, ticket, TypingChecking, TypingCell)) return;
        MsgHookLog(@"typing: native cell visible");
    } else {
        ReleaseMessage();
        if (ticket != state.generation || state.phase != TypingChecking) return;
        if (!StillVisible() || HasOtherTyping() || HasVisibleCell()) { CancelTyping(); return; }
        if (!DisplayNativeLayer()) { Finish(@"native layer unavailable"); return; }
        if (!typing_move(&state, ticket, TypingChecking, TypingLayer)) return;
        MsgHookLog(@"typing: native layer attached");
    }
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, typing_duration_ns(arc4random_uniform(1500))),
                   dispatch_get_main_queue(), ^{
        if (ticket != state.generation || state.phase == TypingIdle) return;
        if (!StillVisible()) { CancelTyping(); return; }
        if (!typing_move(&state, ticket, TypingLayer, TypingShrinking) &&
            !typing_move(&state, ticket, TypingCell, TypingShrinking)) return;
        if ([indicator respondsToSelector:@selector(startShrinkAnimation)]) [indicator startShrinkAnimation];
        ReleaseMessage();
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 250 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
            if (ticket == state.generation && state.phase == TypingShrinking) Finish(@"completed");
        });
    });
}

static void Sent(id chat, id message, SEL selector, Class source) {
    if (!IsBridgeEnabledNow()) return;
    if ([message respondsToSelector:@selector(IMMessage)]) message = [message IMMessage];
    if ([message respondsToSelector:@selector(isTypingMessage)] && [message isTypingMessage]) return;
    NSString *guid = [message respondsToSelector:@selector(guid)] ? [message guid] : nil;
    dispatch_async(dispatch_get_main_queue(), ^{
        static NSMutableDictionary *counts;
        if (!counts) counts = [NSMutableDictionary dictionary];
        NSString *key = [NSString stringWithFormat:@"%@ %@", NSStringFromClass(source), NSStringFromSelector(selector)];
        counts[key] = @([counts[key] unsignedIntegerValue] + 1);
        MsgHookLog([NSString stringWithFormat:@"typing send: %@ hit=%@", key, counts[key]]);
        id conversation = Current();
        if (!chat || Chat(conversation) != chat || !IsBridgeEnabledNow()) {
            MsgHookLog(@"typing: no matching visible conversation");
            return;
        }
        if (ownerChat != chat || owner != conversation || state.phase == TypingShrinking) CancelTyping();
        BOOL start = state.phase == TypingIdle;
        unsigned ticket = typing_begin(&state);
        if (start) {
            owner = conversation;
            ownerChat = chat;
            guids = [NSMutableSet set];
        }
        if ([guid isKindOfClass:NSString.class] && guid.length) [guids addObject:guid];
        if (!start) return;
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 750 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
            if (!typing_move(&state, ticket, TypingWaiting, TypingChecking)) return;
            if (!StillVisible() || HasOtherTyping() || HasVisibleCell()) { CancelTyping(); return; }
            TryConversation();
            dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 200 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
                CheckDisplay(ticket);
            });
        });
    });
}

static void (*appeared)(id,SEL,BOOL), (*gone)(id,SEL,BOOL), (*layout)(id,SEL);
static void (*changed)(id,SEL,id), (*sendIM)(id,SEL,id), (*sendAdjusted)(id,SEL,id,BOOL);
static void (*sendCK)(id,SEL,id,BOOL), (*sendService)(id,SEL,id,id,BOOL);
static BOOL (*incoming)(id,SEL,id);

static void Appeared(id self, SEL cmd, BOOL animated) {
    appeared(self,cmd,animated);
    if (screen != self) CancelTyping();
    screen = self;
}
static void Gone(id self, SEL cmd, BOOL animated) {
    if (screen == self) { CancelTyping(); screen = nil; }
    gone(self,cmd,animated);
}
static void Layout(id self, SEL cmd) {
    layout(self,cmd);
    if (screen == self && indicator) PositionLayer();
}
static void Changed(id self, SEL cmd, id next) {
    if (screen == self && next != owner) CancelTyping();
    changed(self,cmd,next);
    if ([self isViewLoaded] && [self view].window) screen = self;
}
static BOOL Incoming(id self, SEL cmd, id message) {
    if ([NSThread isMainThread]) {
        if (self == ownerChat && message != ownedMessage) CancelTyping();
    } else dispatch_async(dispatch_get_main_queue(), ^{
        if (self == ownerChat && message != ownedMessage) CancelTyping();
    });
    return incoming(self,cmd,message);
}
static void (*sendTranscript)(id,SEL,id);
static void SendTranscript(id self, SEL cmd, id msg) {
    sendTranscript(self,cmd,msg);
    UIViewController *controller = self;
    if (![NSThread isMainThread] || !controller.isViewLoaded || !controller.view.window) return;
    screen = controller;
    Sent(Chat(Current()),msg,cmd,[self class]);
}
static void SendIM(id self, SEL cmd, id msg) {
    sendIM(self,cmd,msg);
    Sent(self,msg,cmd,[self class]);
}
static void SendAdjusted(id self, SEL cmd, id msg, BOOL adjusting) {
    sendAdjusted(self,cmd,msg,adjusting);
    Sent(self,msg,cmd,[self class]);
}
static void SendCK(id self, SEL cmd, id msg, BOOL compose) {
    sendCK(self,cmd,msg,compose);
    Sent(Chat(self),msg,cmd,[self class]);
}
static void SendService(id self, SEL cmd, id msg, id service, BOOL compose) {
    sendService(self,cmd,msg,service,compose);
    Sent(Chat(self),msg,cmd,[self class]);
}

#define HOOK(cls,name,fn,old,sig) InstallChecked(cls, NSSelectorFromString(@name), (IMP)fn, (IMP *)&old, sig)
void InstallTypingHooks(void) {
    Class vc = NSClassFromString(@"CKTranscriptController");
    Class ck = NSClassFromString(@"CKConversation");
    Class chat = NSClassFromString(@"IMChat");
    HOOK(vc,"sendMessage:",SendTranscript,sendTranscript,"v@");
    HOOK(vc,"viewDidAppear:",Appeared,appeared,"vB");
    HOOK(vc,"viewDidDisappear:",Gone,gone,"vB");
    HOOK(vc,"viewDidLayoutSubviews",Layout,layout,"v");
    HOOK(vc,"setConversation:",Changed,changed,"v@");
    HOOK(ck,"sendMessage:newComposition:",SendCK,sendCK,"v@B");
    HOOK(ck,"sendMessage:onService:newComposition:",SendService,sendService,"v@@B");
    HOOK(chat,"sendMessage:",SendIM,sendIM,"v@");
    HOOK(chat,"_sendMessage:adjustingSender:",SendAdjusted,sendAdjusted,"v@B");
    HOOK(chat,"_handleIncomingMessage:",Incoming,incoming,"B@");
}
