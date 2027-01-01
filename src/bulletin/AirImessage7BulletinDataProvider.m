#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>
#import <CoreGraphics/CoreGraphics.h>
#import <BulletinBoard/BBDataProvider.h>
#include <notify.h>
#include <dlfcn.h>
#include <objc/runtime.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

static NSString *const kMessageSectionID = @"com.local.airimessage7.bulletin";
static NSString *const kDefaultBridgeDir = @"/var/mobile/Library/AirImessage7";
static const char *kNotifySignal = "com.local.airimessage7.notify";
static const char *kNotifyBBPluginActive = "com.local.airimessage7.bbplugin";
static NSString *const kLocalhostUrl = @"http://127.0.0.1:8788/";
static const NSUInteger kMaxStoredBulletins = 32;

typedef void (*BBDataProviderAddBulletinFn)(id dataProvider, id bulletinRequest);
typedef void (*BBDataProviderAddBulletinForDestinationsFn)(id dataProvider, id bulletinRequest, unsigned long long destinations);

static NSString *GetBridgeDirPath(void) {
    const char *env = getenv("AIRIMESSAGE7_DIR");
    if (env && env[0] != '\0') {
        NSString *p = [NSString stringWithUTF8String:env];
        if (p.length > 0) return p;
    }
    return kDefaultBridgeDir;
}

static NSString *GetNotifyPlistPath(void) {
    return [GetBridgeDirPath() stringByAppendingPathComponent:@"notify.plist"];
}

static NSString *GetBulletinsStorePath(void) {
    return [GetBridgeDirPath() stringByAppendingPathComponent:@"bulletins.plist"];
}

static NSString *GetDaemonLogPath(void) {
    return [GetBridgeDirPath() stringByAppendingPathComponent:@"airimessage7d.log"];
}

static void BBPluginLog(NSString *msg) {
    if (!msg) return;
    FILE *fp = fopen([GetDaemonLogPath() UTF8String], "a");
    if (!fp) return;
    time_t now = time(NULL);
    struct tm tmBuf;
    localtime_r(&now, &tmBuf);
    char ts[32];
    strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", &tmBuf);
    fprintf(fp, "%s [airimessage7:BBPlugin] %s\n", ts, [msg UTF8String] ?: "");
    fclose(fp);
}

static void EnsureBulletinBoardLoaded(void) {
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        dlopen("/System/Library/PrivateFrameworks/BulletinBoard.framework/BulletinBoard", RTLD_LAZY);
    });
}

@interface AirImessage7BulletinDataProvider : NSObject <BBDataProvider>
@property (nonatomic, strong) NSLock *recordsLock;
@property (nonatomic, strong) NSMutableArray *records;
@property (nonatomic, strong) dispatch_queue_t deliveryQueue;
@property (nonatomic, assign) int notifyWatchToken;
@property (nonatomic, assign) int activeStateToken;
@end

@implementation AirImessage7BulletinDataProvider

- (instancetype)init {
    self = [super init];
    if (self) {
        EnsureBulletinBoardLoaded();
        _recordsLock = [[NSLock alloc] init];
        _records = [[NSMutableArray alloc] init];
        _deliveryQueue = dispatch_queue_create("com.local.airimessage7.bbdelivery", DISPATCH_QUEUE_SERIAL);
        _notifyWatchToken = NOTIFY_TOKEN_INVALID;
        _activeStateToken = NOTIFY_TOKEN_INVALID;

        [self loadRecords];

        if (notify_register_check(kNotifyBBPluginActive, &_activeStateToken) == NOTIFY_STATUS_OK) {
            notify_set_state(_activeStateToken, 1);
            notify_post(kNotifyBBPluginActive);
        }

        __weak AirImessage7BulletinDataProvider *weakSelf = self;
        notify_register_dispatch(kNotifySignal, &_notifyWatchToken, dispatch_get_main_queue(), ^(int token) {
            (void)token;
            AirImessage7BulletinDataProvider *strongSelf = weakSelf;
            if (strongSelf) {
                [strongSelf handleIncomingNotifySignal];
            }
        });

        BBPluginLog(@"initialized");
    }
    return self;
}

- (void)dealloc {
    if (_notifyWatchToken != NOTIFY_TOKEN_INVALID) {
        notify_cancel(_notifyWatchToken);
        _notifyWatchToken = NOTIFY_TOKEN_INVALID;
    }
    if (_activeStateToken != NOTIFY_TOKEN_INVALID) {
        notify_set_state(_activeStateToken, 0);
        notify_cancel(_activeStateToken);
        _activeStateToken = NOTIFY_TOKEN_INVALID;
    }
}

- (void)loadRecords {
    NSArray *saved = [NSArray arrayWithContentsOfFile:GetBulletinsStorePath()];
    [self.recordsLock lock];
    [self.records removeAllObjects];
    if (saved && [saved isKindOfClass:[NSArray class]]) {
        for (id item in saved) {
            if ([item isKindOfClass:[NSDictionary class]]) {
                [self.records addObject:item];
            }
        }
    }
    [self.recordsLock unlock];
}

- (void)saveRecordsLocked {
    [[NSFileManager defaultManager] createDirectoryAtPath:GetBridgeDirPath()
                              withIntermediateDirectories:YES
                                               attributes:nil
                                                    error:nil];
    [self.records writeToFile:GetBulletinsStorePath() atomically:YES];
}

- (NSString *)sectionIdentifier {
    return kMessageSectionID;
}

- (NSString *)sectionDisplayName {
    return @"AirImessage7";
}

- (BBSectionIcon *)sectionIcon {
    EnsureBulletinBoardLoaded();
    Class iconClass = objc_getClass("BBSectionIcon");
    Class variantClass = objc_getClass("BBSectionIconVariant");
    if (!iconClass || !variantClass) return nil;

    NSString *appPath = @"/Applications/AirImessage7.app";
    dlopen("/System/Library/Frameworks/MobileCoreServices.framework/MobileCoreServices", RTLD_LAZY);
    Class proxyCls = objc_getClass("LSApplicationProxy");
    SEL proxySel = NSSelectorFromString(@"applicationProxyForIdentifier:");
    if (proxyCls && [proxyCls respondsToSelector:proxySel]) {
        id proxy = ((id (*)(id, SEL, id))[proxyCls methodForSelector:proxySel])(proxyCls, proxySel, @"com.local.airimessage7");
        SEL urlSel = NSSelectorFromString(@"bundleURL");
        if (proxy && [proxy respondsToSelector:urlSel]) {
            NSURL *u = ((id (*)(id, SEL))[proxy methodForSelector:urlSel])(proxy, urlSel);
            if ([u isKindOfClass:[NSURL class]] && u.path.length > 0) {
                appPath = u.path;
            }
        }
    }

    NSArray *names = @[@"Icon-Small-40@2x.png", @"Icon-Small-40.png", @"Icon-76@2x.png", @"Icon-60@2x.png", @"Icon-76.png"];
    NSData *iconData = nil;
    for (NSString *name in names) {
        NSString *p = [appPath stringByAppendingPathComponent:name];
        if ([[NSFileManager defaultManager] fileExistsAtPath:p]) {
            iconData = [NSData dataWithContentsOfFile:p];
            if (iconData && iconData.length > 0) break;
        }
        NSString *fallback = [@"/Applications/AirImessage7.app" stringByAppendingPathComponent:name];
        if (![fallback isEqualToString:p] && [[NSFileManager defaultManager] fileExistsAtPath:fallback]) {
            iconData = [NSData dataWithContentsOfFile:fallback];
            if (iconData && iconData.length > 0) break;
        }
    }
    if (!iconData || iconData.length == 0) return nil;

    id icon = [[iconClass alloc] init];
    if (!icon) return nil;

    SEL varSel = NSSelectorFromString(@"variantWithFormat:imageData:");
    SEL addVarSel = NSSelectorFromString(@"addVariant:");
    if ([variantClass respondsToSelector:varSel] && [icon respondsToSelector:addVarSel]) {
        BOOL addedAny = NO;
        for (NSInteger fmt = 0; fmt <= 1; fmt++) {
            id variant = ((id (*)(id, SEL, NSInteger, id))[variantClass methodForSelector:varSel])(
                variantClass, varSel, fmt, iconData);
            if (variant) {
                ((void (*)(id, SEL, id))[icon methodForSelector:addVarSel])(icon, addVarSel, variant);
                addedAny = YES;
            }
        }
        if (addedAny) {
            return (BBSectionIcon *)icon;
        }
    }
    return nil;
}

- (NSArray *)sortDescriptors {
    return @[[NSSortDescriptor sortDescriptorWithKey:@"date" ascending:NO]];
}

- (BBSectionInfo *)defaultSectionInfo {
    EnsureBulletinBoardLoaded();
    Class infoClass = objc_getClass("BBSectionInfo");
    if (!infoClass) return nil;

    id info = nil;
    SEL defaultInfoSel = NSSelectorFromString(@"defaultSectionInfoForType:");
    if ([infoClass respondsToSelector:defaultInfoSel]) {
        info = ((id (*)(id, SEL, NSInteger))[infoClass methodForSelector:defaultInfoSel])(infoClass, defaultInfoSel, 0);
    }
    if (!info) {
        info = [[infoClass alloc] init];
    }
    if (!info) return nil;

    SEL setSectionIDSel = NSSelectorFromString(@"setSectionID:");
    SEL setDisplayNameSel = NSSelectorFromString(@"setDisplayName:");
    SEL setShowsNCSel = NSSelectorFromString(@"setShowsInNotificationCenter:");
    SEL setShowsLSSel = NSSelectorFromString(@"setShowsInLockScreen:");
    SEL setShowsPreviewSel = NSSelectorFromString(@"setShowsMessagePreview:");
    SEL setAlertTypeSel = NSSelectorFromString(@"setAlertType:");
    SEL setPushSettingsSel = NSSelectorFromString(@"setPushSettings:");
    SEL setNcLimitSel = NSSelectorFromString(@"setNotificationCenterLimit:");
    SEL setAllowsSel = NSSelectorFromString(@"setAllowsNotifications:");
    SEL setEnabledSel = NSSelectorFromString(@"setEnabled:");
    SEL setSuppressSel = NSSelectorFromString(@"setSuppressFromSettings:");
    SEL setIconSel = NSSelectorFromString(@"setIcon:");

    if ([info respondsToSelector:setSectionIDSel]) {
        ((void (*)(id, SEL, id))[info methodForSelector:setSectionIDSel])(info, setSectionIDSel, kMessageSectionID);
    }
    if ([info respondsToSelector:setDisplayNameSel]) {
        ((void (*)(id, SEL, id))[info methodForSelector:setDisplayNameSel])(info, setDisplayNameSel, @"AirImessage7");
    }
    if ([info respondsToSelector:setShowsNCSel]) {
        ((void (*)(id, SEL, BOOL))[info methodForSelector:setShowsNCSel])(info, setShowsNCSel, YES);
    }
    if ([info respondsToSelector:setShowsLSSel]) {
        ((void (*)(id, SEL, BOOL))[info methodForSelector:setShowsLSSel])(info, setShowsLSSel, YES);
    }
    if ([info respondsToSelector:setShowsPreviewSel]) {
        ((void (*)(id, SEL, BOOL))[info methodForSelector:setShowsPreviewSel])(info, setShowsPreviewSel, YES);
    }
    if ([info respondsToSelector:setAlertTypeSel]) {
        ((void (*)(id, SEL, NSUInteger))[info methodForSelector:setAlertTypeSel])(info, setAlertTypeSel, 1);
    }
    if ([info respondsToSelector:setPushSettingsSel]) {
        ((void (*)(id, SEL, NSUInteger))[info methodForSelector:setPushSettingsSel])(info, setPushSettingsSel, 7);
    }
    if ([info respondsToSelector:setNcLimitSel]) {
        ((void (*)(id, SEL, NSUInteger))[info methodForSelector:setNcLimitSel])(info, setNcLimitSel, 10);
    }
    if ([info respondsToSelector:setAllowsSel]) {
        ((void (*)(id, SEL, BOOL))[info methodForSelector:setAllowsSel])(info, setAllowsSel, YES);
    }
    if ([info respondsToSelector:setEnabledSel]) {
        ((void (*)(id, SEL, BOOL))[info methodForSelector:setEnabledSel])(info, setEnabledSel, YES);
    }
    if ([info respondsToSelector:setSuppressSel]) {
        ((void (*)(id, SEL, BOOL))[info methodForSelector:setSuppressSel])(info, setSuppressSel, NO);
    }
    BBSectionIcon *icon = [self sectionIcon];
    if (icon && [info respondsToSelector:setIconSel]) {
        ((void (*)(id, SEL, id))[info methodForSelector:setIconSel])(info, setIconSel, icon);
    }

    return (BBSectionInfo *)info;
}

- (BBSectionParameters *)sectionParameters {
    EnsureBulletinBoardLoaded();
    Class paramsClass = objc_getClass("BBSectionParameters");
    if (!paramsClass) return nil;

    id params = [[paramsClass alloc] init];
    if (!params) return nil;

    SEL setLinesSel = NSSelectorFromString(@"setMessageNumberOfLines:");
    SEL setOrderSel = NSSelectorFromString(@"setOrderSectionUsingRecencyDate:");
    SEL setSubSel = NSSelectorFromString(@"setShowsSubtitle:");
    if ([params respondsToSelector:setLinesSel]) {
        ((void (*)(id, SEL, NSUInteger))[params methodForSelector:setLinesSel])(params, setLinesSel, 4);
    }
    if ([params respondsToSelector:setOrderSel]) {
        ((void (*)(id, SEL, BOOL))[params methodForSelector:setOrderSel])(params, setOrderSel, YES);
    }
    if ([params respondsToSelector:setSubSel]) {
        ((void (*)(id, SEL, BOOL))[params methodForSelector:setSubSel])(params, setSubSel, YES);
    }
    return (BBSectionParameters *)params;
}

- (id)buildBulletinRequestFromRecord:(NSDictionary *)rec {
    EnsureBulletinBoardLoaded();
    Class reqClass = objc_getClass("BBBulletinRequest");
    Class actionClass = objc_getClass("BBAction");
    Class soundClass = objc_getClass("BBSound");
    if (!reqClass || !rec) return nil;

    id req = [[reqClass alloc] init];
    if (!req) return nil;

    NSString *bid = [rec[@"id"] isKindOfClass:[NSString class]] ? rec[@"id"] : @"";
    if (bid.length == 0) {
        bid = [NSString stringWithFormat:@"com.local.airimessage7.%llu.%u",
               (unsigned long long)([[NSDate date] timeIntervalSince1970] * 1000.0),
               (unsigned)arc4random()];
    }
    NSString *title = [rec[@"title"] isKindOfClass:[NSString class]] ? rec[@"title"] : @"airimessage7@air";
    NSString *message = [rec[@"message"] isKindOfClass:[NSString class]] ? rec[@"message"] : @"";
    double ts = [rec[@"ts"] respondsToSelector:@selector(doubleValue)] ? [rec[@"ts"] doubleValue] : [[NSDate date] timeIntervalSince1970];
    NSDate *date = [NSDate dateWithTimeIntervalSince1970:ts];

    SEL setTitleSel = NSSelectorFromString(@"setTitle:");
    SEL setMsgSel = NSSelectorFromString(@"setMessage:");
    SEL setSecIDSel = NSSelectorFromString(@"setSectionID:");
    SEL setSecSel = NSSelectorFromString(@"setSection:");
    SEL setDateSel = NSSelectorFromString(@"setDate:");
    SEL setPubDateSel = NSSelectorFromString(@"setPublicationDate:");
    SEL setLastIntSel = NSSelectorFromString(@"setLastInterruptDate:");
    SEL setRecencySel = NSSelectorFromString(@"setRecencyDate:");
    SEL setUnreadSel = NSSelectorFromString(@"setShowsUnreadIndicator:");
    SEL setClearSel = NSSelectorFromString(@"setClearable:");
    SEL setRidSel = NSSelectorFromString(@"setRecordID:");
    SEL setPidSel = NSSelectorFromString(@"setPublisherBulletinID:");
    SEL setActionSel = NSSelectorFromString(@"setDefaultAction:");
    SEL setSoundSel = NSSelectorFromString(@"setSound:");

    if ([req respondsToSelector:setTitleSel]) {
        ((void (*)(id, SEL, id))[req methodForSelector:setTitleSel])(req, setTitleSel, title);
    }
    if ([req respondsToSelector:setMsgSel]) {
        ((void (*)(id, SEL, id))[req methodForSelector:setMsgSel])(req, setMsgSel, message);
    }
    if ([req respondsToSelector:setSecIDSel]) {
        ((void (*)(id, SEL, id))[req methodForSelector:setSecIDSel])(req, setSecIDSel, kMessageSectionID);
    }
    if ([req respondsToSelector:setSecSel]) {
        ((void (*)(id, SEL, id))[req methodForSelector:setSecSel])(req, setSecSel, kMessageSectionID);
    }
    if ([req respondsToSelector:setDateSel]) {
        ((void (*)(id, SEL, id))[req methodForSelector:setDateSel])(req, setDateSel, date);
    }
    if ([req respondsToSelector:setPubDateSel]) {
        ((void (*)(id, SEL, id))[req methodForSelector:setPubDateSel])(req, setPubDateSel, date);
    }
    if ([req respondsToSelector:setLastIntSel]) {
        ((void (*)(id, SEL, id))[req methodForSelector:setLastIntSel])(req, setLastIntSel, date);
    }
    if ([req respondsToSelector:setRecencySel]) {
        ((void (*)(id, SEL, id))[req methodForSelector:setRecencySel])(req, setRecencySel, date);
    }
    if ([req respondsToSelector:setUnreadSel]) {
        ((void (*)(id, SEL, BOOL))[req methodForSelector:setUnreadSel])(req, setUnreadSel, YES);
    }
    if ([req respondsToSelector:setClearSel]) {
        ((void (*)(id, SEL, BOOL))[req methodForSelector:setClearSel])(req, setClearSel, YES);
    }
    if ([req respondsToSelector:setRidSel]) {
        ((void (*)(id, SEL, id))[req methodForSelector:setRidSel])(req, setRidSel, bid);
    }
    if ([req respondsToSelector:setPidSel]) {
        ((void (*)(id, SEL, id))[req methodForSelector:setPidSel])(req, setPidSel, bid);
    }
    if (actionClass && [req respondsToSelector:setActionSel]) {
        id act = nil;
        SEL actionUrlSel = NSSelectorFromString(@"actionWithLaunchURL:");
        SEL actionFactorySel = NSSelectorFromString(@"action");
        if ([actionClass respondsToSelector:actionUrlSel]) {
            NSURL *launchUrl = [NSURL URLWithString:@"sms://"];
            if (!launchUrl) launchUrl = [NSURL URLWithString:kLocalhostUrl];
            act = ((id (*)(id, SEL, id))[actionClass methodForSelector:actionUrlSel])(
                actionClass, actionUrlSel, launchUrl);
        }
        if (!act && [actionClass respondsToSelector:actionFactorySel]) {
            act = ((id (*)(id, SEL))[actionClass methodForSelector:actionFactorySel])(actionClass, actionFactorySel);
        }
        if (act) {
            ((void (*)(id, SEL, id))[req methodForSelector:setActionSel])(req, setActionSel, act);
        }
    }
    if (soundClass && [req respondsToSelector:setSoundSel]) {
        SEL soundSel = NSSelectorFromString(@"alertSoundWithSystemSoundID:");
        if ([soundClass respondsToSelector:soundSel]) {
            id snd = ((id (*)(id, SEL, unsigned int))[soundClass methodForSelector:soundSel])(soundClass, soundSel, 1007);
            if (snd) {
                ((void (*)(id, SEL, id))[req methodForSelector:setSoundSel])(req, setSoundSel, snd);
            }
        }
    }

    return req;
}

- (NSSet *)bulletinsFilteredBy:(NSUInteger)by count:(NSUInteger)count lastCleared:(NSDate *)lastCleared {
    (void)by;
    NSDate *clearedDate = [lastCleared isKindOfClass:[NSDate class]] ? lastCleared : nil;

    [self.recordsLock lock];
    NSArray *snapshot = [self.records copy];
    [self.recordsLock unlock];

    NSMutableSet *out = [NSMutableSet set];
    NSUInteger limit = (count > 0) ? count : kMaxStoredBulletins;
    for (NSDictionary *rec in snapshot) {
        if (out.count >= limit) break;
        double ts = [rec[@"ts"] respondsToSelector:@selector(doubleValue)] ? [rec[@"ts"] doubleValue] : 0.0;
        if (clearedDate && ts <= [clearedDate timeIntervalSince1970]) {
            continue;
        }
        id req = [self buildBulletinRequestFromRecord:rec];
        if (req) {
            [out addObject:req];
        }
    }
    return out;
}

- (NSSet *)bulletinsFilteredBy:(NSUInteger)by enabledSectionIDs:(NSSet *)sectionIDs count:(NSUInteger)count lastCleared:(NSDate *)lastCleared {
    (void)sectionIDs;
    return [self bulletinsFilteredBy:by count:count lastCleared:lastCleared];
}

- (NSSet *)bulletinsWithRequestParameters:(BBBulletinRequestParameters *)params lastCleared:(id)lastCleared {
    NSUInteger maxCount = 0;
    SEL maxSel = NSSelectorFromString(@"maximumCount");
    id paramsObj = (id)params;
    if (paramsObj && [paramsObj respondsToSelector:maxSel]) {
        maxCount = ((NSUInteger (*)(id, SEL))[paramsObj methodForSelector:maxSel])(paramsObj, maxSel);
    }
    NSDate *clearedDate = [lastCleared isKindOfClass:[NSDate class]] ? (NSDate *)lastCleared : nil;
    return [self bulletinsFilteredBy:0 count:maxCount lastCleared:clearedDate];
}

- (id)clearedInfoForBulletins:(NSSet *)bulletins lastClearedInfo:(id)lastClearedInfo {
    (void)lastClearedInfo;
    NSMutableSet *clearedIds = [NSMutableSet set];
    SEL ridSel = NSSelectorFromString(@"recordID");
    SEL bidSel = NSSelectorFromString(@"bulletinID");
    SEL pidSel = NSSelectorFromString(@"publisherBulletinID");

    if ([bulletins isKindOfClass:[NSSet class]]) {
        for (id b in bulletins) {
            if ([b respondsToSelector:ridSel]) {
                id v = ((id (*)(id, SEL))[b methodForSelector:ridSel])(b, ridSel);
                if ([v isKindOfClass:[NSString class]]) [clearedIds addObject:v];
            }
            if ([b respondsToSelector:bidSel]) {
                id v = ((id (*)(id, SEL))[b methodForSelector:bidSel])(b, bidSel);
                if ([v isKindOfClass:[NSString class]]) [clearedIds addObject:v];
            }
            if ([b respondsToSelector:pidSel]) {
                id v = ((id (*)(id, SEL))[b methodForSelector:pidSel])(b, pidSel);
                if ([v isKindOfClass:[NSString class]]) [clearedIds addObject:v];
            }
        }
    }

    if (clearedIds.count > 0) {
        [self.recordsLock lock];
        NSMutableArray *kept = [NSMutableArray array];
        for (NSDictionary *rec in self.records) {
            NSString *rid = [rec[@"id"] isKindOfClass:[NSString class]] ? rec[@"id"] : @"";
            if (rid.length == 0 || ![clearedIds containsObject:rid]) {
                [kept addObject:rec];
            }
        }
        [self.records setArray:kept];
        [self saveRecordsLocked];
        [self.recordsLock unlock];
    }

    return [NSDate date];
}

- (id)clearedInfoForClearingAllBulletinsWithLastClearedInfo:(id)lastClearedInfo {
    (void)lastClearedInfo;
    [self.recordsLock lock];
    [self.records removeAllObjects];
    [self saveRecordsLocked];
    [self.recordsLock unlock];
    return [NSDate date];
}

- (void)dataProviderDidLoad {
    BBPluginLog(@"dataProviderDidLoad (section=com.local.airimessage7.bulletin)");
}

- (void)publishSingleTitle:(NSString *)title message:(NSString *)message timestamp:(double)ts {
    if (!message || message.length == 0) return;
    NSString *safeTitle = (title && title.length > 0) ? title : @"airimessage7@air";
    NSString *uniqueId = [NSString stringWithFormat:@"com.local.airimessage7.%llu.%u",
                          (unsigned long long)(ts * 1000.0),
                          (unsigned)arc4random()];
    NSDictionary *rec = @{
        @"id": uniqueId,
        @"title": safeTitle,
        @"message": message,
        @"ts": @(ts)
    };

    [self.recordsLock lock];
    [self.records insertObject:rec atIndex:0];
    while (self.records.count > kMaxStoredBulletins) {
        [self.records removeLastObject];
    }
    [self saveRecordsLocked];
    [self.recordsLock unlock];

    id req = [self buildBulletinRequestFromRecord:rec];
    if (!req) {
        BBPluginLog(@"Failed to construct BBBulletinRequest");
        return;
    }

    EnsureBulletinBoardLoaded();
    void *addSym = dlsym(RTLD_DEFAULT, "BBDataProviderAddBulletin");
    if (addSym) {
        ((BBDataProviderAddBulletinFn)addSym)(self, req);
        BBPluginLog([NSString stringWithFormat:@"Published bulletin via BBDataProviderAddBulletin: %@ - %@", safeTitle, message]);
        return;
    }
    void *addDestSym = dlsym(RTLD_DEFAULT, "BBDataProviderAddBulletinForDestinations");
    if (addDestSym) {
        ((BBDataProviderAddBulletinForDestinationsFn)addDestSym)(self, req, 15ULL);
        BBPluginLog([NSString stringWithFormat:@"Published bulletin via BBDataProviderAddBulletinForDestinations: %@ - %@", safeTitle, message]);
        return;
    }
    void *privAddDestSym = dlsym(RTLD_DEFAULT, "_BBDataProviderAddBulletinForDestinations");
    if (privAddDestSym) {
        ((BBDataProviderAddBulletinForDestinationsFn)privAddDestSym)(self, req, 15ULL);
        BBPluginLog([NSString stringWithFormat:@"Published bulletin via _BBDataProviderAddBulletinForDestinations: %@ - %@", safeTitle, message]);
        return;
    }
    BBPluginLog(@"BBDataProviderAddBulletin symbols unavailable");
}

- (void)handleIncomingNotifySignal {
    NSString *plistPath = GetNotifyPlistPath();
    NSDictionary *payload = [NSDictionary dictionaryWithContentsOfFile:plistPath];
    if (!payload || ![payload isKindOfClass:[NSDictionary class]]) {
        return;
    }
    unlink([plistPath UTF8String]);

    NSString *title = [payload[@"title"] isKindOfClass:[NSString class]] ? payload[@"title"] : @"airimessage7@air";
    if (title.length == 0) title = @"airimessage7@air";
    double baseTs = [payload[@"ts"] respondsToSelector:@selector(doubleValue)]
        ? [payload[@"ts"] doubleValue]
        : [[NSDate date] timeIntervalSince1970];
    double intervalMs = [payload[@"interval_ms"] respondsToSelector:@selector(doubleValue)]
        ? [payload[@"interval_ms"] doubleValue]
        : 1200.0;
    if (intervalMs < 0.0) intervalMs = 0.0;

    NSMutableArray *messages = [NSMutableArray array];
    if ([payload[@"messages"] isKindOfClass:[NSArray class]]) {
        for (id item in (NSArray *)payload[@"messages"]) {
            if ([item isKindOfClass:[NSString class]] && ((NSString *)item).length > 0) {
                [messages addObject:item];
            }
        }
    } else if ([payload[@"message"] isKindOfClass:[NSString class]]) {
        NSString *single = payload[@"message"];
        if (single.length > 0) {
            [messages addObject:single];
        }
    }

    if (messages.count == 0) return;

    __weak AirImessage7BulletinDataProvider *weakSelf = self;
    dispatch_async(self.deliveryQueue, ^{
        AirImessage7BulletinDataProvider *strongSelf = weakSelf;
        if (!strongSelf) return;
        for (NSUInteger i = 0; i < messages.count; i++) {
            NSString *msgText = messages[i];
            double itemTs = baseTs + ((double)i * 0.001);
            dispatch_sync(dispatch_get_main_queue(), ^{
                [strongSelf publishSingleTitle:title message:msgText timestamp:itemTs];
            });
            if (i + 1 < messages.count && intervalMs > 0.0) {
                usleep((useconds_t)(intervalMs * 1000.0));
            }
        }
    });
}

@end
