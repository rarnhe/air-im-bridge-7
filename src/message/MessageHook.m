#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>
#import <objc/runtime.h>
#include <substrate.h>
#include <notify.h>
#include <dlfcn.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <unistd.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "message_core.h"

static const char *kNotifyToggle = "com.local.imagentbridge.toggle";
static const char *kNotifyStart  = "com.local.imagentbridge.start";
static const char *kNotifyStop   = "com.local.imagentbridge.stop";

static BOOL gBridgeEnabled = NO;
static int gToggleToken = NOTIFY_TOKEN_INVALID;
static int gToggleWatchToken = NOTIFY_TOKEN_INVALID;
static int gStartWatchToken = NOTIFY_TOKEN_INVALID;
static int gStopWatchToken = NOTIFY_TOKEN_INVALID;
static int gDownlinkListenFd = -1;

static __weak id gActiveSession = nil;
static unsigned char gLastChatStyle = 45; /* '-' for 1-on-1 iMessage */

static void MsgHookLog(NSString *msg) {
    if (!msg) return;
    const char *dir = imb_get_bridge_dir();
    NSString *logPath = [NSString stringWithFormat:@"%s/daemon.log", dir];
    FILE *fp = fopen([logPath UTF8String], "a");
    if (!fp) return;
    time_t now = time(NULL);
    struct tm tmBuf;
    localtime_r(&now, &tmBuf);
    char ts[32];
    strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", &tmBuf);
    NSString *proc = [[NSProcessInfo processInfo] processName] ?: @"unknown";
    fprintf(fp, "%s [MessageHook:%s] %s\n", ts, [proc UTF8String], [msg UTF8String] ?: "");
    fclose(fp);
}

static void RefreshBridgeStateFromDiskAndNotify(void) {
    BOOL enabled = (imb_read_bridge_state_from_dir(NULL) != 0);
    if (!enabled && gToggleToken != NOTIFY_TOKEN_INVALID) {
        uint64_t val = 0;
        if (notify_get_state(gToggleToken, &val) == NOTIFY_STATUS_OK && val != 0) {
            enabled = YES;
        }
    }
    gBridgeEnabled = enabled;
}

static BOOL IsBridgeEnabledNow(void) {
    int disk = imb_read_bridge_state_from_dir(NULL);
    if (disk != 0) {
        gBridgeEnabled = YES;
    } else if (gToggleToken != NOTIFY_TOKEN_INVALID) {
        uint64_t val = 0;
        if (notify_get_state(gToggleToken, &val) == NOTIFY_STATUS_OK) {
            gBridgeEnabled = (val != 0);
        } else {
            gBridgeEnabled = NO;
        }
    } else {
        gBridgeEnabled = NO;
    }
    return gBridgeEnabled;
}

@interface NSObject (ImagentBridgePrivate)
- (NSString *)serviceName;
- (id)service;
- (NSString *)name;
- (NSString *)uniqueID;
- (NSString *)guid;
- (NSString *)chatIdentifier;
- (NSArray *)participants;
- (NSString *)ID;
- (NSString *)sender;
- (NSAttributedString *)body;
- (NSString *)plainBody;
- (NSString *)text;
- (void)setSender:(NSString *)sender;
- (void)setHandle:(NSString *)handle;
- (void)setAccount:(NSString *)account;
- (void)setAccountID:(NSString *)accountID;
- (void)setService:(NSString *)service;
- (void)setBody:(NSAttributedString *)body;
- (void)setPlainBody:(NSString *)plainBody;
- (void)setTime:(NSDate *)time;
- (void)setGuid:(NSString *)guid;
- (void)setFlags:(unsigned long long)flags;
- (void)setIsFromMe:(BOOL)isFromMe;
- (void)setIsFinished:(BOOL)isFinished;
- (void)setIsDelivered:(BOOL)isDelivered;
- (void)setRoomName:(NSString *)roomName;
- (void)didSendMessage:(id)message forChat:(id)chat style:(unsigned char)style;
- (void)didReceiveMessage:(id)message forChat:(id)chat style:(unsigned char)style;
- (void)dismissViewControllerAnimated:(BOOL)flag completion:(void (^)(void))completion;
- (id)delegate;
- (id)navigationController;
- (NSArray *)activeAccounts;
- (NSArray *)accounts;
- (id)sessionForAccount:(id)account;
@end

static BOOL IsIMessageServiceObject(id obj) {
    if (!obj) return YES;
    NSString *svcName = nil;
    if ([obj respondsToSelector:@selector(serviceName)]) {
        svcName = [obj serviceName];
    } else if ([obj respondsToSelector:@selector(service)]) {
        id svc = [obj service];
        if ([svc isKindOfClass:[NSString class]]) {
            svcName = (NSString *)svc;
        } else if ([svc respondsToSelector:@selector(internalName)]) {
            svcName = [svc performSelector:@selector(internalName)];
        } else if ([svc respondsToSelector:@selector(name)]) {
            svcName = [svc name];
        }
    } else if ([obj respondsToSelector:@selector(name)]) {
        svcName = [obj name];
    }
    if (!svcName || svcName.length == 0) return YES;
    return ([svcName rangeOfString:@"iMessage" options:NSCaseInsensitiveSearch].location != NSNotFound ||
            [svcName rangeOfString:@"Madrid" options:NSCaseInsensitiveSearch].location != NSNotFound);
}

static void EvalCurrentAccountState(BOOL origConn, BOOL origAct, int origReg, int origLogin,
                                    imb_account_effective_state_t *outState) {
    imb_account_raw_state_t raw;
    raw.bridge_enabled = IsBridgeEnabledNow();
    raw.orig_connected = origConn;
    raw.orig_active = origAct;
    raw.orig_reg_status = origReg;
    raw.orig_login_status = origLogin;
    imb_eval_account_state(&raw, outState);
}

/* ==================== Stage 1: IMAccount / IMDAccount / CNFRegWizardController ==================== */

static BOOL (*orig_IMAccount_isConnected)(id, SEL) = NULL;
static BOOL (*orig_IMAccount_isActive)(id, SEL) = NULL;
static BOOL (*orig_IMAccount_isRegistered)(id, SEL) = NULL;
static BOOL (*orig_IMAccount_isOperational)(id, SEL) = NULL;
static long long (*orig_IMAccount_registrationStatus)(id, SEL) = NULL;
static long long (*orig_IMAccount_loginStatus)(id, SEL) = NULL;
static BOOL (*orig_IMAccount_hasCapability)(id, SEL, unsigned long long) = NULL;
static BOOL (*orig_IMAccount_canSendMessages)(id, SEL) = NULL;

static BOOL hook_IMAccount_isConnected(id self, SEL _cmd) {
    BOOL orig = orig_IMAccount_isConnected ? orig_IMAccount_isConnected(self, _cmd) : NO;
    if (!IsIMessageServiceObject(self)) return orig;
    imb_account_effective_state_t st;
    EvalCurrentAccountState(orig, orig, 0, 0, &st);
    return st.is_connected;
}

static BOOL hook_IMAccount_isActive(id self, SEL _cmd) {
    BOOL orig = orig_IMAccount_isActive ? orig_IMAccount_isActive(self, _cmd) : NO;
    if (!IsIMessageServiceObject(self)) return orig;
    imb_account_effective_state_t st;
    EvalCurrentAccountState(orig, orig, 0, 0, &st);
    return st.is_active;
}

static BOOL hook_IMAccount_isRegistered(id self, SEL _cmd) {
    BOOL orig = orig_IMAccount_isRegistered ? orig_IMAccount_isRegistered(self, _cmd) : NO;
    if (!IsIMessageServiceObject(self)) return orig;
    return IsBridgeEnabledNow() ? YES : orig;
}

static BOOL hook_IMAccount_isOperational(id self, SEL _cmd) {
    BOOL orig = orig_IMAccount_isOperational ? orig_IMAccount_isOperational(self, _cmd) : NO;
    if (!IsIMessageServiceObject(self)) return orig;
    return IsBridgeEnabledNow() ? YES : orig;
}

static long long hook_IMAccount_registrationStatus(id self, SEL _cmd) {
    long long orig = orig_IMAccount_registrationStatus ? orig_IMAccount_registrationStatus(self, _cmd) : 0;
    if (!IsIMessageServiceObject(self)) return orig;
    imb_account_effective_state_t st;
    EvalCurrentAccountState(NO, NO, (int)orig, 0, &st);
    return (long long)st.registration_status;
}

static long long hook_IMAccount_loginStatus(id self, SEL _cmd) {
    long long orig = orig_IMAccount_loginStatus ? orig_IMAccount_loginStatus(self, _cmd) : 0;
    if (!IsIMessageServiceObject(self)) return orig;
    imb_account_effective_state_t st;
    EvalCurrentAccountState(NO, NO, 0, (int)orig, &st);
    return (long long)st.login_status;
}

static BOOL hook_IMAccount_hasCapability(id self, SEL _cmd, unsigned long long cap) {
    BOOL orig = orig_IMAccount_hasCapability ? orig_IMAccount_hasCapability(self, _cmd, cap) : NO;
    if (!IsIMessageServiceObject(self)) return orig;
    if (IsBridgeEnabledNow() && imb_should_spoof_capability(true, "iMessage")) {
        return YES;
    }
    return orig;
}

static BOOL hook_IMAccount_canSendMessages(id self, SEL _cmd) {
    BOOL orig = orig_IMAccount_canSendMessages ? orig_IMAccount_canSendMessages(self, _cmd) : NO;
    if (!IsIMessageServiceObject(self)) return orig;
    return IsBridgeEnabledNow() ? YES : orig;
}

static BOOL (*orig_IMDAccount_isConnected)(id, SEL) = NULL;
static BOOL (*orig_IMDAccount_isActive)(id, SEL) = NULL;
static BOOL (*orig_IMDAccount_isRegistered)(id, SEL) = NULL;
static BOOL (*orig_IMDAccount_isDisabled)(id, SEL) = NULL;
static BOOL (*orig_IMDAccount_canSend)(id, SEL) = NULL;
static long long (*orig_IMDAccount_registrationStatus)(id, SEL) = NULL;
static long long (*orig_IMDAccount_loginStatus)(id, SEL) = NULL;

static BOOL hook_IMDAccount_isConnected(id self, SEL _cmd) {
    BOOL orig = orig_IMDAccount_isConnected ? orig_IMDAccount_isConnected(self, _cmd) : NO;
    if (!IsIMessageServiceObject(self)) return orig;
    return IsBridgeEnabledNow() ? YES : orig;
}

static BOOL hook_IMDAccount_isActive(id self, SEL _cmd) {
    BOOL orig = orig_IMDAccount_isActive ? orig_IMDAccount_isActive(self, _cmd) : NO;
    if (!IsIMessageServiceObject(self)) return orig;
    return IsBridgeEnabledNow() ? YES : orig;
}

static BOOL hook_IMDAccount_isRegistered(id self, SEL _cmd) {
    BOOL orig = orig_IMDAccount_isRegistered ? orig_IMDAccount_isRegistered(self, _cmd) : NO;
    if (!IsIMessageServiceObject(self)) return orig;
    return IsBridgeEnabledNow() ? YES : orig;
}

static BOOL hook_IMDAccount_isDisabled(id self, SEL _cmd) {
    BOOL orig = orig_IMDAccount_isDisabled ? orig_IMDAccount_isDisabled(self, _cmd) : NO;
    if (!IsIMessageServiceObject(self)) return orig;
    return IsBridgeEnabledNow() ? NO : orig;
}

static BOOL hook_IMDAccount_canSend(id self, SEL _cmd) {
    BOOL orig = orig_IMDAccount_canSend ? orig_IMDAccount_canSend(self, _cmd) : NO;
    if (!IsIMessageServiceObject(self)) return orig;
    return IsBridgeEnabledNow() ? YES : orig;
}

static long long hook_IMDAccount_registrationStatus(id self, SEL _cmd) {
    long long orig = orig_IMDAccount_registrationStatus ? orig_IMDAccount_registrationStatus(self, _cmd) : 0;
    if (!IsIMessageServiceObject(self)) return orig;
    return IsBridgeEnabledNow() ? IMB_REG_STATUS_REGISTERED : orig;
}

static long long hook_IMDAccount_loginStatus(id self, SEL _cmd) {
    long long orig = orig_IMDAccount_loginStatus ? orig_IMDAccount_loginStatus(self, _cmd) : 0;
    if (!IsIMessageServiceObject(self)) return orig;
    return IsBridgeEnabledNow() ? IMB_LOGIN_STATUS_LOGGED_IN : orig;
}

static BOOL (*orig_IMServiceImpl_isEnabled)(id, SEL) = NULL;
static BOOL hook_IMServiceImpl_isEnabled(id self, SEL _cmd) {
    BOOL orig = orig_IMServiceImpl_isEnabled ? orig_IMServiceImpl_isEnabled(self, _cmd) : NO;
    if (!IsIMessageServiceObject(self)) return orig;
    return IsBridgeEnabledNow() ? YES : orig;
}

static BOOL (*orig_CNFRegWizard_shouldShowFirstRun)(id, SEL) = NULL;
static void (*orig_CNFRegWizard_viewDidAppear)(id, SEL, BOOL) = NULL;
static BOOL (*orig_CNFRegController_isServiceSupported)(id, SEL) = NULL;

static BOOL hook_CNFRegWizard_shouldShowFirstRun(id self, SEL _cmd) {
    if (IsBridgeEnabledNow()) {
        return NO;
    }
    return orig_CNFRegWizard_shouldShowFirstRun ? orig_CNFRegWizard_shouldShowFirstRun(self, _cmd) : YES;
}

static void hook_CNFRegWizard_viewDidAppear(id self, SEL _cmd, BOOL animated) {
    if (orig_CNFRegWizard_viewDidAppear) {
        orig_CNFRegWizard_viewDidAppear(self, _cmd, animated);
    }
    if (IsBridgeEnabledNow()) {
        dispatch_async(dispatch_get_main_queue(), ^{
            SEL finishSel = NSSelectorFromString(@"firstRunControllerDidFinish:finished:");
            id del = [self respondsToSelector:@selector(delegate)] ? [self delegate] : nil;
            if (del && [del respondsToSelector:finishSel]) {
                ((void (*)(id, SEL, id, BOOL))[del methodForSelector:finishSel])(del, finishSel, self, YES);
            }
            if ([self respondsToSelector:@selector(dismissViewControllerAnimated:completion:)]) {
                [self dismissViewControllerAnimated:NO completion:nil];
            }
        });
    }
}

static BOOL hook_CNFRegController_isServiceSupported(id self, SEL _cmd) {
    if (IsBridgeEnabledNow()) {
        return YES;
    }
    return orig_CNFRegController_isServiceSupported ? orig_CNFRegController_isServiceSupported(self, _cmd) : NO;
}

/* ==================== Stage 2: IMDServiceSession Uplink Intercept ==================== */

typedef void (*IMDServiceSessionSendFn)(id, SEL, id, id, unsigned char);
typedef void (*IMDServiceSessionSendAcctFn)(id, SEL, id, id, unsigned char, id);

#define MAX_HOOKED_SESSION_CLASSES 16
typedef struct {
    Class cls;
    IMDServiceSessionSendFn orig_send;
    IMDServiceSessionSendAcctFn orig_send_acct;
} SessionHookSlot;

static SessionHookSlot gSessionHooks[MAX_HOOKED_SESSION_CLASSES];
static int gSessionHookCount = 0;
static pthread_mutex_t gSessionHookLock = PTHREAD_MUTEX_INITIALIZER;

static IMDServiceSessionSendFn LookupOrigSend(id selfObj) {
    Class c = object_getClass(selfObj);
    pthread_mutex_lock(&gSessionHookLock);
    while (c) {
        for (int i = 0; i < gSessionHookCount; i++) {
            if (gSessionHooks[i].cls == c && gSessionHooks[i].orig_send != NULL) {
                IMDServiceSessionSendFn fn = gSessionHooks[i].orig_send;
                pthread_mutex_unlock(&gSessionHookLock);
                return fn;
            }
        }
        c = class_getSuperclass(c);
    }
    pthread_mutex_unlock(&gSessionHookLock);
    return NULL;
}

static IMDServiceSessionSendAcctFn LookupOrigSendAcct(id selfObj) {
    Class c = object_getClass(selfObj);
    pthread_mutex_lock(&gSessionHookLock);
    while (c) {
        for (int i = 0; i < gSessionHookCount; i++) {
            if (gSessionHooks[i].cls == c && gSessionHooks[i].orig_send_acct != NULL) {
                IMDServiceSessionSendAcctFn fn = gSessionHooks[i].orig_send_acct;
                pthread_mutex_unlock(&gSessionHookLock);
                return fn;
            }
        }
        c = class_getSuperclass(c);
    }
    pthread_mutex_unlock(&gSessionHookLock);
    return NULL;
}

static NSString *ExtractChatIdentifier(id chat) {
    if (!chat) return @"";
    if ([chat isKindOfClass:[NSString class]]) {
        return (NSString *)chat;
    }
    if ([chat respondsToSelector:@selector(chatIdentifier)]) {
        NSString *cid = [chat chatIdentifier];
        if ([cid isKindOfClass:[NSString class]] && cid.length > 0) return cid;
    }
    if ([chat respondsToSelector:@selector(guid)]) {
        NSString *g = [chat guid];
        if ([g isKindOfClass:[NSString class]] && g.length > 0) return g;
    }
    if ([chat respondsToSelector:@selector(participants)]) {
        NSArray *parts = [chat participants];
        if ([parts isKindOfClass:[NSArray class]] && parts.count == 1) {
            id p = parts[0];
            if ([p isKindOfClass:[NSString class]]) return (NSString *)p;
            if ([p respondsToSelector:@selector(ID)]) {
                NSString *pid = [p ID];
                if ([pid isKindOfClass:[NSString class]]) return pid;
            }
        }
    }
    return [chat description] ?: @"";
}

static NSString *ExtractMessageText(id message) {
    if (!message) return @"";
    if ([message isKindOfClass:[NSString class]]) {
        return (NSString *)message;
    }
    if ([message respondsToSelector:@selector(plainBody)]) {
        NSString *pb = [message plainBody];
        if ([pb isKindOfClass:[NSString class]] && pb.length > 0) return pb;
    }
    if ([message respondsToSelector:@selector(body)]) {
        id b = [message body];
        if ([b isKindOfClass:[NSAttributedString class]]) {
            NSString *s = [(NSAttributedString *)b string];
            if (s.length > 0) return s;
        } else if ([b isKindOfClass:[NSString class]]) {
            return (NSString *)b;
        }
    }
    if ([message respondsToSelector:@selector(text)]) {
        id t = [message text];
        if ([t isKindOfClass:[NSAttributedString class]]) return [(NSAttributedString *)t string];
        if ([t isKindOfClass:[NSString class]]) return (NSString *)t;
    }
    return @"";
}

static NSString *ExtractMessageGuid(id message) {
    if (message && [message respondsToSelector:@selector(guid)]) {
        NSString *g = [message guid];
        if ([g isKindOfClass:[NSString class]] && g.length > 0) return g;
    }
    return [[NSUUID UUID] UUIDString];
}

static void SendUplinkAsync(NSString *recipient, NSString *text, NSString *guid) {
    NSString *rCopy = [recipient copy] ?: @IMB_BOT_HANDLE;
    NSString *tCopy = [text copy] ?: @"";
    NSString *gCopy = [guid copy] ?: @"";

    dispatch_async(dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
        char jsonBuf[16384];
        if (imb_build_uplink_json([rCopy UTF8String], [tCopy UTF8String], [gCopy UTF8String],
                                  jsonBuf, sizeof(jsonBuf)) < 0) {
            return;
        }
        uint16_t port = imb_get_daemon_port();
        char httpBuf[18432];
        int httpLen = imb_build_http_post("127.0.0.1", port, "/uplink", jsonBuf, httpBuf, sizeof(httpBuf));
        if (httpLen <= 0) {
            return;
        }

        int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) {
            return;
        }
        struct timeval tv;
        tv.tv_sec = 2;
        tv.tv_usec = 0;
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

        struct sockaddr_in addr;
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_port = htons(port);
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

        if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0) {
            size_t totalSent = 0;
            while (totalSent < (size_t)httpLen) {
                ssize_t w = send(fd, httpBuf + totalSent, (size_t)httpLen - totalSent, 0);
                if (w <= 0) break;
                totalSent += (size_t)w;
            }
            char sink[256];
            recv(fd, sink, sizeof(sink), 0);
            MsgHookLog([NSString stringWithFormat:@"Uplink forwarded to 127.0.0.1:%u (%@)", port, tCopy]);
        } else {
            MsgHookLog([NSString stringWithFormat:@"Uplink connect failed 127.0.0.1:%u errno=%d", port, errno]);
        }
        close(fd);
    });
}

static BOOL TryInterceptOutgoing(id session, id message, id chat, unsigned char style) {
    gActiveSession = session;
    gLastChatStyle = style;

    NSString *chatIdent = ExtractChatIdentifier(chat);
    NSString *msgText = ExtractMessageText(message);
    NSString *msgGuid = ExtractMessageGuid(message);

    if (!imb_should_intercept_outgoing(IsBridgeEnabledNow(),
                                       [chatIdent UTF8String],
                                       [chatIdent UTF8String],
                                       [msgText UTF8String])) {
        return NO;
    }

    /* Mark message locally delivered without hitting Apple servers */
    if ([message respondsToSelector:@selector(setIsDelivered:)]) {
        [message setIsDelivered:YES];
    }
    if ([message respondsToSelector:@selector(setIsFinished:)]) {
        [message setIsFinished:YES];
    }
    if ([session respondsToSelector:@selector(didSendMessage:forChat:style:)]) {
        [session didSendMessage:message forChat:chat style:style];
    }

    SendUplinkAsync(@IMB_BOT_HANDLE, msgText, msgGuid);
    return YES;
}

static void hook_IMDServiceSession_sendMessage(id self, SEL _cmd, id message, id chat, unsigned char style) {
    if (TryInterceptOutgoing(self, message, chat, style)) {
        return;
    }
    IMDServiceSessionSendFn orig = LookupOrigSend(self);
    if (orig) {
        orig(self, _cmd, message, chat, style);
    }
}

static void hook_IMDServiceSession_sendMessageAccount(id self, SEL _cmd, id message, id chat, unsigned char style, id account) {
    (void)account;
    if (TryInterceptOutgoing(self, message, chat, style)) {
        return;
    }
    IMDServiceSessionSendAcctFn orig = LookupOrigSendAcct(self);
    if (orig) {
        orig(self, _cmd, message, chat, style, account);
    }
}

static void HookServiceSessionClassIfNeeded(Class cls) {
    if (!cls) return;
    Class baseCls = objc_getClass("IMDServiceSession");
    if (!baseCls) return;

    /* Verify cls is IMDServiceSession or a subclass */
    BOOL isSessionCls = NO;
    for (Class cur = cls; cur != Nil; cur = class_getSuperclass(cur)) {
        if (cur == baseCls) {
            isSessionCls = YES;
            break;
        }
    }
    if (!isSessionCls) return;

    pthread_mutex_lock(&gSessionHookLock);
    for (int i = 0; i < gSessionHookCount; i++) {
        if (gSessionHooks[i].cls == cls) {
            pthread_mutex_unlock(&gSessionHookLock);
            return;
        }
    }
    if (gSessionHookCount >= MAX_HOOKED_SESSION_CLASSES) {
        pthread_mutex_unlock(&gSessionHookLock);
        return;
    }

    int slotIdx = gSessionHookCount++;
    gSessionHooks[slotIdx].cls = cls;
    gSessionHooks[slotIdx].orig_send = NULL;
    gSessionHooks[slotIdx].orig_send_acct = NULL;
    pthread_mutex_unlock(&gSessionHookLock);

    SEL sendSel = @selector(sendMessage:toChat:style:);
    SEL sendAcctSel = @selector(sendMessage:toChat:style:account:);
    Class superCls = class_getSuperclass(cls);

    Method mSend = class_getInstanceMethod(cls, sendSel);
    Method superSend = superCls ? class_getInstanceMethod(superCls, sendSel) : NULL;
    if (mSend && mSend != superSend && method_getImplementation(mSend) != (IMP)hook_IMDServiceSession_sendMessage) {
        IMP origImp = NULL;
        MSHookMessageEx(cls, sendSel, (IMP)hook_IMDServiceSession_sendMessage, &origImp);
        pthread_mutex_lock(&gSessionHookLock);
        gSessionHooks[slotIdx].orig_send = (IMDServiceSessionSendFn)origImp;
        pthread_mutex_unlock(&gSessionHookLock);
    }

    Method mSendAcct = class_getInstanceMethod(cls, sendAcctSel);
    Method superSendAcct = superCls ? class_getInstanceMethod(superCls, sendAcctSel) : NULL;
    if (mSendAcct && mSendAcct != superSendAcct && method_getImplementation(mSendAcct) != (IMP)hook_IMDServiceSession_sendMessageAccount) {
        IMP origImp = NULL;
        MSHookMessageEx(cls, sendAcctSel, (IMP)hook_IMDServiceSession_sendMessageAccount, &origImp);
        pthread_mutex_lock(&gSessionHookLock);
        gSessionHooks[slotIdx].orig_send_acct = (IMDServiceSessionSendAcctFn)origImp;
        pthread_mutex_unlock(&gSessionHookLock);
    }
}

/* ==================== Stage 3: imagent Downlink FZMessage Injection ==================== */

static void HookAllLoadedSessionSubclasses(void) {
    Class baseCls = objc_getClass("IMDServiceSession");
    if (!baseCls) return;
    HookServiceSessionClassIfNeeded(baseCls);

    int numClasses = objc_getClassList(NULL, 0);
    if (numClasses <= 0) return;
    Class *classes = (Class *)malloc(sizeof(Class) * (size_t)numClasses);
    if (!classes) return;
    int actual = objc_getClassList(classes, numClasses);
    for (int i = 0; i < actual; i++) {
        HookServiceSessionClassIfNeeded(classes[i]);
    }
    free(classes);
}

static void (*orig_IMDServiceSession_sessionDidBecomeActive)(id, SEL) = NULL;
static void hook_IMDServiceSession_sessionDidBecomeActive(id self, SEL _cmd) {
    HookServiceSessionClassIfNeeded(object_getClass(self));
    gActiveSession = self;
    if (orig_IMDServiceSession_sessionDidBecomeActive) {
        orig_IMDServiceSession_sessionDidBecomeActive(self, _cmd);
    }
}

static id FindActiveIMessageSession(void) {
    if (gActiveSession) {
        HookServiceSessionClassIfNeeded(object_getClass(gActiveSession));
        return gActiveSession;
    }
    Class acctCtrlClass = objc_getClass("IMDAccountController");
    Class svcCtrlClass = objc_getClass("IMDServiceController");
    id acctCtrl = (acctCtrlClass && [acctCtrlClass respondsToSelector:@selector(sharedInstance)])
        ? [acctCtrlClass performSelector:@selector(sharedInstance)] : nil;
    id svcCtrl = (svcCtrlClass && [svcCtrlClass respondsToSelector:@selector(sharedInstance)])
        ? [svcCtrlClass performSelector:@selector(sharedInstance)] : nil;

    if (acctCtrl && [acctCtrl respondsToSelector:@selector(accounts)]) {
        NSArray *accounts = [acctCtrl accounts];
        for (id acct in accounts) {
            if (!IsIMessageServiceObject(acct)) continue;
            if ([acct respondsToSelector:@selector(session)]) {
                id sess = [acct performSelector:@selector(session)];
                if (sess) {
                    HookServiceSessionClassIfNeeded(object_getClass(sess));
                    gActiveSession = sess;
                    return sess;
                }
            }
        }
    }
    if (svcCtrl && [svcCtrl respondsToSelector:@selector(allServices)]) {
        NSArray *services = [svcCtrl performSelector:@selector(allServices)];
        for (id svc in services) {
            if (!IsIMessageServiceObject(svc)) continue;
            if (acctCtrl && [acctCtrl respondsToSelector:@selector(sessionForAccount:)]) {
                NSArray *accts = [acctCtrl respondsToSelector:@selector(accounts)] ? [acctCtrl accounts] : nil;
                for (id acct in accts) {
                    id sess = [acctCtrl sessionForAccount:acct];
                    if (sess) {
                        HookServiceSessionClassIfNeeded(object_getClass(sess));
                        gActiveSession = sess;
                        return sess;
                    }
                }
            }
        }
    }
    return nil;
}

static void InjectFZMessageOnMainThread(const imb_fz_message_spec_t *specCopy) {
    if (!imb_validate_fz_message_spec(specCopy)) {
        return;
    }
    NSString *sender = [NSString stringWithUTF8String:specCopy->sender] ?: @IMB_BOT_HANDLE;
    NSString *text = [NSString stringWithUTF8String:specCopy->text] ?: @"";
    NSString *guid = [NSString stringWithUTF8String:specCopy->guid] ?: [[NSUUID UUID] UUIDString];
    uint64_t flags = specCopy->flags;
    NSDate *msgDate = [NSDate dateWithTimeIntervalSince1970:specCopy->timestamp];

    dispatch_async(dispatch_get_main_queue(), ^{
        dlopen("/System/Library/PrivateFrameworks/IMFoundation.framework/IMFoundation", RTLD_LAZY);
        dlopen("/System/Library/PrivateFrameworks/IMDaemonCore.framework/IMDaemonCore", RTLD_LAZY);

        Class fzClass = objc_getClass("FZMessage");
        id session = FindActiveIMessageSession();
        if (!fzClass || !session) {
            MsgHookLog([NSString stringWithFormat:@"Downlink drop: fzClass=%p session=%p", fzClass, session]);
            return;
        }

        id msg = [[fzClass alloc] init];
        if (!msg) return;

        NSAttributedString *attrBody = [[NSAttributedString alloc] initWithString:text];
        if ([msg respondsToSelector:@selector(setSender:)]) [msg setSender:sender];
        if ([msg respondsToSelector:@selector(setHandle:)]) [msg setHandle:sender];
        if ([msg respondsToSelector:@selector(setService:)]) [msg setService:@"iMessage"];
        if ([msg respondsToSelector:@selector(setBody:)]) [msg setBody:attrBody];
        if ([msg respondsToSelector:@selector(setPlainBody:)]) [msg setPlainBody:text];
        if ([msg respondsToSelector:@selector(setTime:)]) [msg setTime:msgDate];
        if ([msg respondsToSelector:@selector(setGuid:)]) [msg setGuid:guid];
        if ([msg respondsToSelector:@selector(setFlags:)]) [msg setFlags:(unsigned long long)flags];
        if ([msg respondsToSelector:@selector(setIsFromMe:)]) [msg setIsFromMe:NO];
        if ([msg respondsToSelector:@selector(setIsFinished:)]) [msg setIsFinished:YES];
        if ([msg respondsToSelector:@selector(setIsDelivered:)]) [msg setIsDelivered:YES];

        if ([session respondsToSelector:@selector(didReceiveMessage:forChat:style:)]) {
            [session didReceiveMessage:msg forChat:sender style:gLastChatStyle];
            MsgHookLog([NSString stringWithFormat:@"Injected FZMessage from %@: %@", sender, text]);
        } else {
            MsgHookLog(@"Active IMDServiceSession missing didReceiveMessage:forChat:style:");
        }
    });
}

static void *DownlinkServerThread(void *arg) {
    (void)arg;
    uint16_t port = imb_get_inject_port();
    int listenFd = socket(AF_INET, SOCK_STREAM, 0);
    if (listenFd < 0) {
        MsgHookLog(@"Failed to create downlink socket");
        return NULL;
    }

    int yes = 1;
    setsockopt(listenFd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    if (bind(listenFd, (struct sockaddr *)&addr, sizeof(addr)) != 0 ||
        listen(listenFd, 16) != 0) {
        MsgHookLog([NSString stringWithFormat:@"Downlink bind/listen failed on 127.0.0.1:%u errno=%d", port, errno]);
        close(listenFd);
        return NULL;
    }

    gDownlinkListenFd = listenFd;
    MsgHookLog([NSString stringWithFormat:@"Downlink FZMessage listener started on 127.0.0.1:%u", port]);

    while (1) {
        int clientFd = accept(listenFd, NULL, NULL);
        if (clientFd < 0) {
            if (errno == EINTR) continue;
            break;
        }

        struct timeval tv;
        tv.tv_sec = 2;
        tv.tv_usec = 0;
        setsockopt(clientFd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

        char buf[16384];
        size_t total = 0;
        while (total + 1 < sizeof(buf)) {
            ssize_t r = recv(clientFd, buf + total, sizeof(buf) - 1 - total, 0);
            if (r <= 0) break;
            total += (size_t)r;
            buf[total] = '\0';
            if (strchr(buf, '\n') != NULL && strncmp(buf, "POST ", 5) != 0) {
                break;
            }
            if (strchr(buf, '}') != NULL && strncmp(buf, "POST ", 5) != 0) {
                break;
            }
        }

        imb_fz_message_spec_t spec;
        int rc = imb_parse_downlink_payload(buf, total, &spec);
        if (rc == 0 && imb_validate_fz_message_spec(&spec)) {
            InjectFZMessageOnMainThread(&spec);
            const char *okResp = (strncmp(buf, "POST ", 5) == 0)
                ? "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: 11\r\nConnection: close\r\n\r\n{\"ok\":true}"
                : "{\"ok\":true}\n";
            send(clientFd, okResp, strlen(okResp), 0);
        } else {
            const char *errResp = (strncmp(buf, "POST ", 5) == 0)
                ? "HTTP/1.1 400 Bad Request\r\nContent-Type: application/json\r\nContent-Length: 12\r\nConnection: close\r\n\r\n{\"ok\":false}"
                : "{\"ok\":false}\n";
            send(clientFd, errResp, strlen(errResp), 0);
        }
        close(clientFd);
    }

    return NULL;
}

static void InstallHookIfPresent(Class cls, SEL sel, IMP hookImp, IMP *origOut) {
    if (!cls || !sel || !hookImp) return;
    if (class_getInstanceMethod(cls, sel)) {
        MSHookMessageEx(cls, sel, hookImp, origOut);
    }
}

__attribute__((constructor))
static void ImagentMessageInit(void) {
    NSString *procName = [[NSProcessInfo processInfo] processName] ?: @"";
    NSString *bundleId = [[NSBundle mainBundle] bundleIdentifier] ?: @"";
    BOOL isMobileSMS = ([bundleId isEqualToString:@"com.apple.MobileSMS"] ||
                        [procName isEqualToString:@"MobileSMS"]);
    BOOL isImagent = [procName isEqualToString:@"imagent"];

    if (!isMobileSMS && !isImagent) {
        return;
    }

    notify_register_check(kNotifyToggle, &gToggleToken);
    RefreshBridgeStateFromDiskAndNotify();

    notify_register_dispatch(kNotifyToggle, &gToggleWatchToken, dispatch_get_main_queue(), ^(int token) {
        (void)token;
        RefreshBridgeStateFromDiskAndNotify();
    });
    notify_register_dispatch(kNotifyStart, &gStartWatchToken, dispatch_get_main_queue(), ^(int token) {
        (void)token;
        gBridgeEnabled = YES;
    });
    notify_register_dispatch(kNotifyStop, &gStopWatchToken, dispatch_get_main_queue(), ^(int token) {
        (void)token;
        gBridgeEnabled = NO;
    });

    dlopen("/System/Library/PrivateFrameworks/IMFoundation.framework/IMFoundation", RTLD_LAZY);
    dlopen("/System/Library/PrivateFrameworks/IMCore.framework/IMCore", RTLD_LAZY);

    Class imAccountCls = objc_getClass("IMAccount");
    if (imAccountCls) {
        InstallHookIfPresent(imAccountCls, @selector(isConnected), (IMP)hook_IMAccount_isConnected, (IMP *)&orig_IMAccount_isConnected);
        InstallHookIfPresent(imAccountCls, @selector(isActive), (IMP)hook_IMAccount_isActive, (IMP *)&orig_IMAccount_isActive);
        InstallHookIfPresent(imAccountCls, @selector(isRegistered), (IMP)hook_IMAccount_isRegistered, (IMP *)&orig_IMAccount_isRegistered);
        InstallHookIfPresent(imAccountCls, @selector(isOperational), (IMP)hook_IMAccount_isOperational, (IMP *)&orig_IMAccount_isOperational);
        InstallHookIfPresent(imAccountCls, @selector(registrationStatus), (IMP)hook_IMAccount_registrationStatus, (IMP *)&orig_IMAccount_registrationStatus);
        InstallHookIfPresent(imAccountCls, @selector(loginStatus), (IMP)hook_IMAccount_loginStatus, (IMP *)&orig_IMAccount_loginStatus);
        InstallHookIfPresent(imAccountCls, @selector(hasCapability:), (IMP)hook_IMAccount_hasCapability, (IMP *)&orig_IMAccount_hasCapability);
        InstallHookIfPresent(imAccountCls, @selector(canSendMessages), (IMP)hook_IMAccount_canSendMessages, (IMP *)&orig_IMAccount_canSendMessages);
    }

    Class imServiceCls = objc_getClass("IMServiceImpl");
    if (imServiceCls) {
        InstallHookIfPresent(imServiceCls, @selector(isEnabled), (IMP)hook_IMServiceImpl_isEnabled, (IMP *)&orig_IMServiceImpl_isEnabled);
    }

    if (isMobileSMS) {
        dlopen("/System/Library/PrivateFrameworks/CommunicationsSetupUI.framework/CommunicationsSetupUI", RTLD_LAZY);
        Class wizardCls = objc_getClass("CNFRegWizardController");
        if (wizardCls) {
            if (class_getClassMethod(wizardCls, @selector(shouldShowFirstRunController))) {
                Class meta = object_getClass(wizardCls);
                MSHookMessageEx(meta, @selector(shouldShowFirstRunController),
                                (IMP)hook_CNFRegWizard_shouldShowFirstRun,
                                (IMP *)&orig_CNFRegWizard_shouldShowFirstRun);
            }
            InstallHookIfPresent(wizardCls, @selector(viewDidAppear:),
                                 (IMP)hook_CNFRegWizard_viewDidAppear,
                                 (IMP *)&orig_CNFRegWizard_viewDidAppear);
        }
        Class regCtrlCls = objc_getClass("CNFRegController");
        if (regCtrlCls) {
            InstallHookIfPresent(regCtrlCls, @selector(isServiceSupported),
                                 (IMP)hook_CNFRegController_isServiceSupported,
                                 (IMP *)&orig_CNFRegController_isServiceSupported);
        }
    }

    if (isImagent) {
        dlopen("/System/Library/PrivateFrameworks/IMDaemonCore.framework/IMDaemonCore", RTLD_LAZY);

        Class imdAccountCls = objc_getClass("IMDAccount");
        if (imdAccountCls) {
            InstallHookIfPresent(imdAccountCls, @selector(isConnected), (IMP)hook_IMDAccount_isConnected, (IMP *)&orig_IMDAccount_isConnected);
            InstallHookIfPresent(imdAccountCls, @selector(isActive), (IMP)hook_IMDAccount_isActive, (IMP *)&orig_IMDAccount_isActive);
            InstallHookIfPresent(imdAccountCls, @selector(isRegistered), (IMP)hook_IMDAccount_isRegistered, (IMP *)&orig_IMDAccount_isRegistered);
            InstallHookIfPresent(imdAccountCls, @selector(isDisabled), (IMP)hook_IMDAccount_isDisabled, (IMP *)&orig_IMDAccount_isDisabled);
            InstallHookIfPresent(imdAccountCls, @selector(canSend), (IMP)hook_IMDAccount_canSend, (IMP *)&orig_IMDAccount_canSend);
            InstallHookIfPresent(imdAccountCls, @selector(registrationStatus), (IMP)hook_IMDAccount_registrationStatus, (IMP *)&orig_IMDAccount_registrationStatus);
            InstallHookIfPresent(imdAccountCls, @selector(loginStatus), (IMP)hook_IMDAccount_loginStatus, (IMP *)&orig_IMDAccount_loginStatus);
        }

        HookAllLoadedSessionSubclasses();
        Class sessionCls = objc_getClass("IMDServiceSession");
        if (sessionCls) {
            InstallHookIfPresent(sessionCls, @selector(sessionDidBecomeActive),
                                 (IMP)hook_IMDServiceSession_sessionDidBecomeActive,
                                 (IMP *)&orig_IMDServiceSession_sessionDidBecomeActive);
        }

        [[NSNotificationCenter defaultCenter] addObserverForName:NSBundleDidLoadNotification
                                                          object:nil
                                                           queue:nil
                                                      usingBlock:^(NSNotification *note) {
            NSArray *loaded = note.userInfo[NSLoadedClasses];
            if ([loaded isKindOfClass:[NSArray class]]) {
                for (id nameObj in loaded) {
                    if ([nameObj isKindOfClass:[NSString class]]) {
                        Class loadedCls = NSClassFromString((NSString *)nameObj);
                        HookServiceSessionClassIfNeeded(loadedCls);
                    }
                }
            }
            HookAllLoadedSessionSubclasses();
        }];

        pthread_t tid;
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        pthread_create(&tid, &attr, DownlinkServerThread, NULL);
        pthread_attr_destroy(&attr);
    }
}
