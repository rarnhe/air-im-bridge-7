#import <UIKit/UIKit.h>
#import <AudioToolbox/AudioToolbox.h>
#include <notify.h>
#include <stdlib.h>
#include <spawn.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <sys/time.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <string.h>
#include <stdio.h>

extern char **environ;

static NSString *const kDefaultBaseDirPath = @"/var/mobile/MessageBridge";
static NSString *const kDaemonBinPath = @"/usr/local/bin/message_bulletin_daemon";

static const char *const kNotifyToggle = "com.local.imagentbridge.toggle";
static const char *const kNotifyStart  = "com.local.imagentbridge.start";
static const char *const kNotifyStop   = "com.local.imagentbridge.stop";

static const uint16_t kDefaultDaemonPort = 8788;

static NSString *BridgeBaseDir(void) {
    const char *envDir = getenv("MESSAGE_BRIDGE_DIR");
    if (envDir && envDir[0] != '\0') {
        NSString *custom = [NSString stringWithUTF8String:envDir];
        if (custom.length > 0) {
            return custom;
        }
    }
    return kDefaultBaseDirPath;
}

static NSString *StateFilePath(void) {
    return [BridgeBaseDir() stringByAppendingPathComponent:@".state"];
}

static NSString *DaemonPidFilePath(void) {
    return [BridgeBaseDir() stringByAppendingPathComponent:@"daemon.pid"];
}

static uint16_t DaemonControlPort(void) {
    const char *envPort = getenv("MESSAGE_BRIDGE_PORT");
    if (envPort && envPort[0] != '\0') {
        long parsed = strtol(envPort, NULL, 10);
        if (parsed > 0 && parsed <= 65535) {
            return (uint16_t)parsed;
        }
    }
    return kDefaultDaemonPort;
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

static int ConnectLoopbackPort(uint16_t port, int timeoutUsec) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;

    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) {
        fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    }

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    int rc = connect(fd, (struct sockaddr *)&addr, sizeof(addr));
    BOOL ok = NO;
    if (rc == 0) {
        ok = YES;
    } else if (rc < 0 && errno == EINPROGRESS) {
        fd_set wfds;
        FD_ZERO(&wfds);
        FD_SET(fd, &wfds);
        struct timeval tv;
        tv.tv_sec = timeoutUsec / 1000000;
        tv.tv_usec = timeoutUsec % 1000000;
        int sel = select(fd + 1, NULL, &wfds, NULL, &tv);
        if (sel > 0) {
            int soErr = 0;
            socklen_t len = sizeof(soErr);
            if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &soErr, &len) == 0 && soErr == 0) {
                ok = YES;
            }
        }
    }

    if (!ok) {
        close(fd);
        return -1;
    }

    if (flags >= 0) {
        fcntl(fd, F_SETFL, flags & ~O_NONBLOCK);
    }
    return fd;
}

static BOOL ProbeDaemonPort(uint16_t port) {
    int fd = ConnectLoopbackPort(port, 80000);
    if (fd < 0) return NO;
    close(fd);
    return YES;
}

static BOOL IsDaemonProcessAlive(void) {
    NSString *raw = [NSString stringWithContentsOfFile:DaemonPidFilePath()
                                              encoding:NSUTF8StringEncoding
                                                 error:nil];
    if (!raw) return NO;
    int pid = [raw intValue];
    if (pid <= 1) return NO;
    return (kill((pid_t)pid, 0) == 0 || errno == EPERM);
}

static void EnsureDaemonRunning(uint16_t port) {
    if (ProbeDaemonPort(port) || IsDaemonProcessAlive()) {
        return;
    }

    NSString *bundledBin = [[[NSBundle mainBundle] bundlePath]
        stringByAppendingPathComponent:@"daemon/message_bulletin_daemon"];
    const char *candidates[2] = {
        [kDaemonBinPath UTF8String],
        [bundledBin UTF8String]
    };

    for (int i = 0; i < 2; i++) {
        const char *binPath = candidates[i];
        if (!binPath || access(binPath, X_OK) != 0) continue;
        pid_t pid = 0;
        char *argv[] = { (char *)binPath, NULL };
        if (posix_spawn(&pid, binPath, NULL, NULL, argv, environ) == 0) {
            return;
        }
    }
}

static BOOL PostDaemonTriggerRequest(uint16_t port) {
    int fd = ConnectLoopbackPort(port, 120000);
    if (fd < 0) {
        return NO;
    }

    struct timeval tv;
    tv.tv_sec = 0;
    tv.tv_usec = 150000;
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    char req[256];
    int reqLen = snprintf(req, sizeof(req),
                          "POST /trigger HTTP/1.1\r\n"
                          "Host: 127.0.0.1:%u\r\n"
                          "Content-Type: application/json\r\n"
                          "Content-Length: 2\r\n"
                          "Connection: close\r\n"
                          "\r\n"
                          "{}",
                          (unsigned)port);
    if (reqLen <= 0 || reqLen >= (int)sizeof(req)) {
        close(fd);
        return NO;
    }

    ssize_t sent = 0;
    while (sent < reqLen) {
        ssize_t n = send(fd, req + sent, (size_t)(reqLen - sent), 0);
        if (n <= 0) break;
        sent += n;
    }

    char respBuf[128];
    (void)recv(fd, respBuf, sizeof(respBuf), 0);
    close(fd);
    return (sent == reqLen);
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

@interface ImagentBridgeAppDelegate : UIResponder <UIApplicationDelegate>
@end

@implementation ImagentBridgeAppDelegate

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

    if (nextState == 1) {
        /* Pure headless execution: immediately suspend back to SpringBoard (never create UIWindow or open Safari). */
        SuspendApplicationImmediately(application);

        uint16_t port = DaemonControlPort();
        dispatch_async(dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
            EnsureDaemonRunning(port);
            for (int attempt = 0; attempt < 10; attempt++) {
                if (ProbeDaemonPort(port)) {
                    break;
                }
                usleep(40000);
            }
            (void)PostDaemonTriggerRequest(port);

            dispatch_async(dispatch_get_main_queue(), ^{
                SuspendAndScheduleExit(application, 0.08);
            });
        });

        /* Safety exit fallback so the headless process never lingers in background. */
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(0.85 * NSEC_PER_SEC)),
                       dispatch_get_main_queue(), ^{
            exit(0);
        });
    } else {
        dispatch_async(dispatch_get_main_queue(), ^{
            SuspendAndScheduleExit(application, 0.10);
        });
    }

    return YES;
}

@end

int main(int argc, char *argv[]) {
    @autoreleasepool {
        return UIApplicationMain(argc, argv, nil, NSStringFromClass([ImagentBridgeAppDelegate class]));
    }
}
