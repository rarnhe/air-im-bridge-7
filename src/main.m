#import <UIKit/UIKit.h>
#import <AudioToolbox/AudioToolbox.h>
#include <notify.h>
#include <stdlib.h>

static NSString *const kDefaultBaseDirPath = @"/var/mobile/Library/AirImessage7";

static const char *const kNotifyToggle = "com.local.airimessage7.toggle";
static const char *const kNotifyStart  = "com.local.airimessage7.start";
static const char *const kNotifyStop   = "com.local.airimessage7.stop";


static NSString *BridgeBaseDir(void) {
    const char *envDir = getenv("AIRIMESSAGE7_DIR");
    if (envDir && envDir[0] != '\0') {
        NSString *custom = [NSString stringWithUTF8String:envDir];
        if (custom.length > 0) {
            return custom;
        }
    }
    return kDefaultBaseDirPath;
}

static NSString *StateFilePath(void) {
    return [BridgeBaseDir() stringByAppendingPathComponent:@"state"];
}

static BOOL ReadDiskState(void) {
    NSString *raw = [NSString stringWithContentsOfFile:StateFilePath()
                                              encoding:NSUTF8StringEncoding
                                                 error:nil];
    if (!raw) return NO;
    NSString *trimmed = [raw stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
    return [trimmed isEqualToString:@"1"];
}

static void WriteDiskState(uint64_t state) {
    NSString *baseDir = BridgeBaseDir();
    [[NSFileManager defaultManager] createDirectoryAtPath:baseDir
                              withIntermediateDirectories:YES
                                               attributes:nil
                                                    error:nil];
    NSString *val = (state != 0) ? @"1" : @"0";
    [val writeToFile:StateFilePath()
          atomically:YES
            encoding:NSUTF8StringEncoding
               error:nil];
}

static void SuspendApplicationImmediately(UIApplication *application) {
    SEL suspendSel = NSSelectorFromString(@"suspend");
    if ([application respondsToSelector:suspendSel]) {
        IMP imp = [application methodForSelector:suspendSel];
        void (*suspendFn)(id, SEL) = (void (*)(id, SEL))imp;
        suspendFn(application, suspendSel);
    }
}

static void SuspendAndScheduleExit(UIApplication *application, double delaySec) {
    SuspendApplicationImmediately(application);
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(delaySec * NSEC_PER_SEC)),
                   dispatch_get_main_queue(), ^{
        exit(0);
    });
}

@interface AirImessage7AppDelegate : UIResponder <UIApplicationDelegate>
@end

@implementation AirImessage7AppDelegate

- (BOOL)application:(UIApplication *)application didFinishLaunchingWithOptions:(NSDictionary *)launchOptions {
    (void)launchOptions;

    int token = NOTIFY_TOKEN_INVALID;
    uint64_t currentState = ReadDiskState() ? 1 : 0;
    uint32_t regStatus = notify_register_check(kNotifyToggle, &token);
    if (regStatus == NOTIFY_STATUS_OK && token != NOTIFY_TOKEN_INVALID) {
        uint64_t nState = 0;
        if (notify_get_state(token, &nState) == NOTIFY_STATUS_OK && nState != 0) {
            currentState = 1;
        }
    }

    uint64_t nextState = (currentState == 0) ? 1 : 0;
    WriteDiskState(nextState);
    if (regStatus == NOTIFY_STATUS_OK && token != NOTIFY_TOKEN_INVALID) {
        notify_set_state(token, nextState);
        notify_cancel(token);
    }
    notify_post(nextState != 0 ? kNotifyStart : kNotifyStop);
    notify_post(kNotifyToggle);

    application.applicationIconBadgeNumber = 0;
    AudioServicesPlaySystemSound(nextState != 0 ? 1104 : 1105);

    SuspendAndScheduleExit(application, 0.10);

    return YES;
}

@end

int main(int argc, char *argv[]) {
    @autoreleasepool {
        return UIApplicationMain(argc, argv, nil, NSStringFromClass([AirImessage7AppDelegate class]));
    }
}
