#import <Foundation/Foundation.h>
#include <notify.h>
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#include "daemon_core.h"

__attribute__((used, section("__TEXT,__info_plist")))
static const char kEmbeddedInfoPlist[] =
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
    "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
    "<plist version=\"1.0\">\n"
    "<dict>\n"
    "  <key>CFBundleIdentifier</key>\n"
    "  <string>com.local.imbridged</string>\n"
    "  <key>CFBundleName</key>\n"
    "  <string>imbridged</string>\n"
    "  <key>CFBundleVersion</key>\n"
    "  <string>1.0.0</string>\n"
    "</dict>\n"
    "</plist>\n";

#pragma mark - Thread-Safe Logger

static pthread_mutex_t gLogMutex = PTHREAD_MUTEX_INITIALIZER;
static char gLogPath[576] = {0};

static void ConfigureLogger(const char *logPath) {
    pthread_mutex_lock(&gLogMutex);
    if (logPath && logPath[0] != '\0') {
        snprintf(gLogPath, sizeof(gLogPath), "%s", logPath);
    }
    pthread_mutex_unlock(&gLogMutex);
}

static void AppendLogC(const char *msg) {
    if (!msg || msg[0] == '\0') return;

    struct timeval tv;
    gettimeofday(&tv, NULL);
    struct tm tmNow;
    time_t sec = tv.tv_sec;
    localtime_r(&sec, &tmNow);

    char tsBuf[32];
    snprintf(tsBuf, sizeof(tsBuf), "%04d-%02d-%02d %02d:%02d:%02d.%03d",
             tmNow.tm_year + 1900,
             tmNow.tm_mon + 1,
             tmNow.tm_mday,
             tmNow.tm_hour,
             tmNow.tm_min,
             tmNow.tm_sec,
             (int)(tv.tv_usec / 1000));

    char line[1200];
    int lineLen = snprintf(line, sizeof(line), "[%s] [imbridged] %s\n", tsBuf, msg);
    if (lineLen <= 0) return;
    if ((size_t)lineLen >= sizeof(line)) {
        lineLen = (int)(sizeof(line) - 1);
        line[lineLen - 1] = '\n';
    }

    pthread_mutex_lock(&gLogMutex);
    if (gLogPath[0] != '\0') {
        struct stat st;
        if (stat(gLogPath, &st) == 0 && st.st_size > (2 * 1024 * 1024)) {
            char backup[600];
            snprintf(backup, sizeof(backup), "%s.1", gLogPath);
            rename(gLogPath, backup);
        }
        int fd = open(gLogPath, O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (fd >= 0) {
            const uint8_t *ptr = (const uint8_t *)line;
            size_t rem = (size_t)lineLen;
            while (rem > 0) {
                ssize_t w = write(fd, ptr, rem);
                if (w <= 0) break;
                ptr += (size_t)w;
                rem -= (size_t)w;
            }
            close(fd);
        }
    }
    pthread_mutex_unlock(&gLogMutex);
}

static void AppendLogNS(NSString *msg) {
    if (!msg) return;
    AppendLogC([msg UTF8String]);
}

static NSString *NSUTF8Str(const char *s) {
    if (!s || s[0] == '\0') return @"";
    return [NSString stringWithUTF8String:s] ?: @"";
}

#pragma mark - HTTP Connection

@class MBBridgeDaemon;

@interface MBHTTPConnection : NSObject
@property (nonatomic, weak) MBBridgeDaemon *daemon;
@property (nonatomic, assign) int clientFD;
@property (nonatomic, strong) dispatch_source_t readSource;
@property (nonatomic, strong) dispatch_source_t writeSource;
@property (nonatomic, assign) int activeSources;
@property (nonatomic, strong) NSMutableData *rxBuffer;
@property (nonatomic, assign) BOOL headersParsed;
@property (nonatomic, assign) mb_http_request_head_t reqHead;
@property (nonatomic, assign) BOOL requestHandled;
@property (nonatomic, strong) NSData *txData;
@property (nonatomic, assign) NSUInteger txOffset;
@property (nonatomic, assign) BOOL closed;
- (void)closeConnection;
@end

@interface MBBridgeDaemon : NSObject {
@public
    mb_daemon_ctx_t _core;
}
@property (nonatomic, assign) int pidLockFD;
@property (nonatomic, assign) int listenFD;
@property (nonatomic, assign) int boundPort;
@property (nonatomic, strong) dispatch_queue_t serverQueue;
@property (nonatomic, strong) dispatch_queue_t notifyQueue;
@property (nonatomic, strong) dispatch_source_t listenSource;
@property (nonatomic, strong) NSMutableSet *activeConnections;

@property (nonatomic, assign) int toggleToken;
@property (nonatomic, assign) int startToken;
@property (nonatomic, assign) int stopToken;
@property (nonatomic, assign) int stateSyncToken;

- (BOOL)startWithConfig:(const mb_daemon_config_t *)cfg;
- (void)shutdown;
- (void)syncDarwinState:(int)active;
@end

@implementation MBHTTPConnection

- (instancetype)init {
    self = [super init];
    if (self) {
        _clientFD = -1;
        _rxBuffer = [[NSMutableData alloc] init];
    }
    return self;
}

- (void)dealloc {
    if (_clientFD >= 0) {
        close(_clientFD);
        _clientFD = -1;
    }
}

- (void)closeConnection {
    if (self.closed) return;
    self.closed = YES;

    if (self.readSource) {
        dispatch_source_cancel(self.readSource);
        self.readSource = nil;
    }
    if (self.writeSource) {
        dispatch_source_cancel(self.writeSource);
        self.writeSource = nil;
    }
    if (self.activeSources <= 0 && self.clientFD >= 0) {
        close(self.clientFD);
        self.clientFD = -1;
    }
    [self.daemon.activeConnections removeObject:self];
}

@end

#pragma mark - Banner Plist & /Applications Registry Foundation Helpers

static void ParseFoundationBannerFields(NSDictionary *sub,
                                        mb_banner_defaults_t *defaultsOut,
                                        mb_banner_app_override_t *overrideOut) {
    if (![sub isKindOfClass:[NSDictionary class]]) return;

    id ratioObj = sub[@"top_offset_ratio"];
    if ([ratioObj respondsToSelector:@selector(doubleValue)]) {
        double v = [ratioObj doubleValue];
        if (v >= 0.0 && v <= 1.0) {
            if (defaultsOut) defaultsOut->top_offset_ratio = v;
            if (overrideOut) {
                overrideOut->top_offset_ratio = v;
                overrideOut->field_mask |= MB_BANNER_FIELD_TOP_OFFSET_RATIO;
            }
        }
    }

    id titleObj = sub[@"show_title"] ?: sub[@"title"];
    if ([titleObj respondsToSelector:@selector(boolValue)]) {
        int b = [titleObj boolValue] ? 1 : 0;
        if (defaultsOut) defaultsOut->show_title = b;
        if (overrideOut) {
            overrideOut->show_title = b;
            overrideOut->field_mask |= MB_BANNER_FIELD_SHOW_TITLE;
        }
    }

    id sizeObj = sub[@"font_size"];
    if ([sizeObj respondsToSelector:@selector(doubleValue)]) {
        double v = [sizeObj doubleValue];
        if (v >= 0.0) {
            if (defaultsOut) defaultsOut->font_size = v;
            if (overrideOut) {
                overrideOut->font_size = v;
                overrideOut->field_mask |= MB_BANNER_FIELD_FONT_SIZE;
            }
        }
    }

    id fontObj = sub[@"font_name"];
    if ([fontObj isKindOfClass:[NSString class]]) {
        const char *fstr = [(NSString *)fontObj UTF8String];
        if (fstr && strlen(fstr) < 64) {
            if (defaultsOut) {
                snprintf(defaultsOut->font_name, sizeof(defaultsOut->font_name), "%s", fstr);
            }
            if (overrideOut) {
                snprintf(overrideOut->font_name, sizeof(overrideOut->font_name), "%s", fstr);
                overrideOut->field_mask |= MB_BANNER_FIELD_FONT_NAME;
            }
        }
    }
}

static void EnsureBannerPlistReadableAsXML(mb_daemon_ctx_t *ctx) {
    if (!ctx || ctx->banner_plist_path[0] == '\0') return;

    pthread_mutex_lock(&ctx->banner_mu);
    NSString *path = NSUTF8Str(ctx->banner_plist_path);
    if (access(ctx->banner_plist_path, F_OK) != 0) {
        mb_banner_store_t defaultStore;
        mb_banner_store_init(&defaultStore);
        if (mb_write_banner_plist(ctx->banner_plist_path, &defaultStore) == 0) {
            AppendLogNS([NSString stringWithFormat:@"Initialized default dual-layer banner.plist at %@", path]);
        } else {
            AppendLogNS([NSString stringWithFormat:@"Failed to initialize banner.plist at %@: %@",
                         path, NSUTF8Str(strerror(errno))]);
        }
        pthread_mutex_unlock(&ctx->banner_mu);
        return;
    }

    NSError *readErr = nil;
    NSData *rawData = [NSData dataWithContentsOfFile:path options:0 error:&readErr];
    if (!rawData) {
        AppendLogNS([NSString stringWithFormat:@"Failed to read banner.plist at %@: %@",
                     path, readErr.localizedDescription ?: @"unknown error"]);
        pthread_mutex_unlock(&ctx->banner_mu);
        return;
    }

    BOOL isBinaryPlist = (rawData.length >= 6 && memcmp(rawData.bytes, "bplist", 6) == 0);
    mb_banner_store_t cStore;
    int cParseRc = isBinaryPlist ? -1 : mb_read_banner_plist(ctx->banner_plist_path, &cStore);
    if (!isBinaryPlist && cParseRc == 0) {
        pthread_mutex_unlock(&ctx->banner_mu);
        return;
    }

    NSPropertyListFormat fmt = NSPropertyListXMLFormat_v1_0;
    NSError *parseErr = nil;
    id plistObj = [NSPropertyListSerialization propertyListWithData:rawData
                                                            options:NSPropertyListImmutable
                                                             format:&fmt
                                                              error:&parseErr];
    if (![plistObj isKindOfClass:[NSDictionary class]]) {
        AppendLogNS([NSString stringWithFormat:@"Failed to parse banner.plist at %@ (%@): %@",
                     path,
                     isBinaryPlist ? @"bplist00" : @"xml",
                     parseErr.localizedDescription ?: @"root is not NSDictionary"]);
        pthread_mutex_unlock(&ctx->banner_mu);
        return;
    }

    NSDictionary *rootDict = (NSDictionary *)plistObj;
    id bannerObj = rootDict[@"banner"];
    id appsObj = rootDict[@"apps"];

    mb_banner_store_t convertedStore;
    if (![bannerObj isKindOfClass:[NSDictionary class]] && ![appsObj isKindOfClass:[NSDictionary class]]) {
        mb_banner_store_init(&convertedStore);
        if (mb_write_banner_plist(ctx->banner_plist_path, &convertedStore) == 0) {
            AppendLogNS([NSString stringWithFormat:@"Migrated legacy banner.plist to dual-layer XML at %@", path]);
        } else {
            AppendLogNS([NSString stringWithFormat:@"Failed to migrate legacy banner.plist at %@", path]);
        }
        pthread_mutex_unlock(&ctx->banner_mu);
        return;
    }

    memset(&convertedStore, 0, sizeof(convertedStore));
    mb_banner_defaults_init(&convertedStore.banner);
    if ([bannerObj isKindOfClass:[NSDictionary class]]) {
        ParseFoundationBannerFields((NSDictionary *)bannerObj, &convertedStore.banner, NULL);
    }
    if ([appsObj isKindOfClass:[NSDictionary class]]) {
        NSDictionary *appsDict = (NSDictionary *)appsObj;
        for (id rawKey in appsDict) {
            if (![rawKey isKindOfClass:[NSString class]]) continue;
            id rawVal = appsDict[rawKey];
            if (![rawVal isKindOfClass:[NSDictionary class]]) continue;
            const char *appCStr = [(NSString *)rawKey UTF8String];
            if (!appCStr || appCStr[0] == '\0') continue;
            mb_banner_app_override_t *ov = mb_banner_store_upsert(&convertedStore, appCStr);
            if (!ov) continue;
            ParseFoundationBannerFields((NSDictionary *)rawVal, NULL, ov);
        }
    }

    if (mb_write_banner_plist(ctx->banner_plist_path, &convertedStore) == 0) {
        AppendLogNS([NSString stringWithFormat:@"Converted %@ banner.plist (%lu app overrides) to standard XML at %@",
                     isBinaryPlist ? @"binary (bplist00)" : @"Foundation",
                     (unsigned long)convertedStore.count,
                     path]);
    } else {
        AppendLogNS([NSString stringWithFormat:@"Failed to convert banner.plist at %@ to standard XML (apps=%lu)",
                     path, (unsigned long)convertedStore.count]);
    }
    pthread_mutex_unlock(&ctx->banner_mu);
}

static void EnsureBannerExampleJSONExists(mb_daemon_ctx_t *ctx) {
    if (!ctx || ctx->banner_example_json_path[0] == '\0') return;

    pthread_mutex_lock(&ctx->banner_mu);
    if (access(ctx->banner_example_json_path, F_OK) != 0) {
        NSString *path = NSUTF8Str(ctx->banner_example_json_path);
        if (mb_write_banner_example_json(ctx->banner_example_json_path) == 0) {
            AppendLogNS([NSString stringWithFormat:@"Initialized example banner.json at %@", path]);
        } else {
            AppendLogNS([NSString stringWithFormat:@"Failed to initialize banner.json at %@: %@",
                         path, NSUTF8Str(strerror(errno))]);
        }
    }
    pthread_mutex_unlock(&ctx->banner_mu);
}

static void RefreshAppRegistryWithFoundation(mb_daemon_ctx_t *ctx) {
    if (!ctx) return;

    const char *envAppsDir = getenv(MB_ENV_APPS_DIR);
    const char *appsDirCStr = (envAppsDir && envAppsDir[0] != '\0') ? envAppsDir : MB_DEFAULT_APPS_DIR;
    NSString *appsDir = NSUTF8Str(appsDirCStr);

    mb_app_registry_t reg;
    (void)mb_scan_applications_dir(appsDirCStr, &reg);

    NSFileManager *fm = [NSFileManager defaultManager];
    NSError *dirErr = nil;
    NSArray *entries = [fm contentsOfDirectoryAtPath:appsDir error:&dirErr];
    if (entries) {
        NSArray *lprojOrder = @[@"en.lproj", @"Base.lproj", @"zh_CN.lproj", @"zh-Hans.lproj"];
        for (id item in entries) {
            if (![item isKindOfClass:[NSString class]]) continue;
            NSString *entry = (NSString *)item;
            if (![[entry pathExtension] isEqualToString:@"app"]) continue;

            NSString *appPath = [appsDir stringByAppendingPathComponent:entry];
            BOOL isDir = NO;
            if (![fm fileExistsAtPath:appPath isDirectory:&isDir] || !isDir) continue;

            NSString *infoPath = [appPath stringByAppendingPathComponent:@"Info.plist"];
            NSData *infoData = [NSData dataWithContentsOfFile:infoPath options:0 error:nil];
            if (!infoData) continue;

            id plistObj = [NSPropertyListSerialization propertyListWithData:infoData
                                                                    options:NSPropertyListImmutable
                                                                     format:NULL
                                                                      error:nil];
            if (![plistObj isKindOfClass:[NSDictionary class]]) continue;
            NSDictionary *infoDict = (NSDictionary *)plistObj;

            id bidObj = infoDict[@"CFBundleIdentifier"];
            if (![bidObj isKindOfClass:[NSString class]] || [(NSString *)bidObj length] == 0) continue;
            const char *bidCStr = [(NSString *)bidObj UTF8String];
            if (!bidCStr || bidCStr[0] == '\0') continue;

            NSString *dirName = [entry stringByDeletingPathExtension];
            if (dirName.length > 0 && [dirName UTF8String]) {
                (void)mb_app_registry_add(&reg, bidCStr, [dirName UTF8String], 0);
            }
            id bnameObj = infoDict[@"CFBundleName"];
            if ([bnameObj isKindOfClass:[NSString class]] && [(NSString *)bnameObj length] > 0 && [(NSString *)bnameObj UTF8String]) {
                (void)mb_app_registry_add(&reg, bidCStr, [(NSString *)bnameObj UTF8String], 1);
            }
            id dnameObj = infoDict[@"CFBundleDisplayName"];
            if ([dnameObj isKindOfClass:[NSString class]] && [(NSString *)dnameObj length] > 0 && [(NSString *)dnameObj UTF8String]) {
                (void)mb_app_registry_add(&reg, bidCStr, [(NSString *)dnameObj UTF8String], 1);
            }

            for (NSString *lproj in lprojOrder) {
                NSString *stringsPath = [[appPath stringByAppendingPathComponent:lproj]
                                         stringByAppendingPathComponent:@"InfoPlist.strings"];
                NSData *strData = [NSData dataWithContentsOfFile:stringsPath options:0 error:nil];
                if (!strData) continue;
                id strObj = [NSPropertyListSerialization propertyListWithData:strData
                                                                       options:NSPropertyListImmutable
                                                                        format:NULL
                                                                         error:nil];
                if (![strObj isKindOfClass:[NSDictionary class]]) continue;
                NSDictionary *strDict = (NSDictionary *)strObj;
                id locName = strDict[@"CFBundleName"];
                if ([locName isKindOfClass:[NSString class]] && [(NSString *)locName length] > 0 && [(NSString *)locName UTF8String]) {
                    (void)mb_app_registry_add(&reg, bidCStr, [(NSString *)locName UTF8String], 1);
                }
                id locDisp = strDict[@"CFBundleDisplayName"];
                if ([locDisp isKindOfClass:[NSString class]] && [(NSString *)locDisp length] > 0 && [(NSString *)locDisp UTF8String]) {
                    (void)mb_app_registry_add(&reg, bidCStr, [(NSString *)locDisp UTF8String], 1);
                }
            }
        }
    }

    pthread_mutex_lock(&ctx->banner_mu);
    ctx->app_registry = reg;
    pthread_mutex_unlock(&ctx->banner_mu);
}

#pragma mark - Core Callbacks

static void BridgeDeliverCallback(const mb_delivery_job_t *job,
                                  const mb_daemon_config_t *cfg,
                                  void *userdata) {
    MBBridgeDaemon *daemon = (__bridge MBBridgeDaemon *)userdata;
    if (!job || !cfg || !daemon) return;

    NSString *senderStr = NSUTF8Str(job->sender);
    NSString *textStr = NSUTF8Str(job->text);

    if (job->type == MB_JOB_DOWNLINK) {
        char injectBuf[8192];
        int ilen = mb_build_inject_payload(job->sender, job->text, injectBuf, sizeof(injectBuf));
        if (ilen > 0) {
            int tcpRc = -1;
            const int maxAttempts = 3; /* initial try + up to 2 retries */
            int attemptsMade = 0;
            for (int attempt = 0; attempt < maxAttempts; attempt++) {
                if (attempt > 0) {
                    usleep(200000); /* 200ms */
                }
                attemptsMade = attempt + 1;
                tcpRc = mb_send_tcp_line("127.0.0.1", cfg->inject_port, injectBuf, (size_t)ilen, 500);
                if (tcpRc == 0) {
                    break;
                }
            }
            if (tcpRc == 0) {
                AppendLogNS([NSString stringWithFormat:@"Downlink delivered to imagent 127.0.0.1:%d (sender=%@, attempt=%d): %@",
                             cfg->inject_port, senderStr, attemptsMade, textStr]);
            } else {
                AppendLogNS([NSString stringWithFormat:@"Downlink delivery to imagent 127.0.0.1:%d failed after %d attempts (sender=%@, text=%@)",
                             cfg->inject_port, attemptsMade, senderStr, textStr]);
            }
        }
    }
}

static void BridgeStateChangeCallback(int active, void *userdata) {
    MBBridgeDaemon *daemon = (__bridge MBBridgeDaemon *)userdata;
    if (!daemon) return;
    [daemon syncDarwinState:active];
}

static void BridgeLogCallback(const char *line, void *userdata) {
    (void)userdata;
    AppendLogC(line);
}

#pragma mark - MBBridgeDaemon Implementation

@implementation MBBridgeDaemon

- (instancetype)init {
    self = [super init];
    if (self) {
        _pidLockFD = -1;
        _listenFD = -1;
        _toggleToken = NOTIFY_TOKEN_INVALID;
        _startToken = NOTIFY_TOKEN_INVALID;
        _stopToken = NOTIFY_TOKEN_INVALID;
        _stateSyncToken = NOTIFY_TOKEN_INVALID;
        _activeConnections = [[NSMutableSet alloc] init];
        _serverQueue = dispatch_queue_create("com.local.imbridge.server", DISPATCH_QUEUE_SERIAL);
        _notifyQueue = dispatch_queue_create("com.local.imbridge.notify", DISPATCH_QUEUE_SERIAL);
    }
    return self;
}

- (void)syncDarwinState:(int)active {
    uint64_t val = (active != 0) ? 1 : 0;
    if (self.toggleToken != NOTIFY_TOKEN_INVALID) {
        notify_set_state(self.toggleToken, val);
    }
    if (self.stateSyncToken == NOTIFY_TOKEN_INVALID) {
        notify_register_check(MB_NOTIFY_STATE_SYNC, &_stateSyncToken);
    }
    if (self.stateSyncToken != NOTIFY_TOKEN_INVALID) {
        notify_set_state(self.stateSyncToken, val);
    }
    notify_post(MB_NOTIFY_STATE_SYNC);
}

- (void)beginWriteForConnection:(MBHTTPConnection *)conn {
    if (conn.closed || conn.clientFD < 0 || !conn.txData) {
        [conn closeConnection];
        return;
    }

    int fd = conn.clientFD;
    dispatch_source_t wsrc = dispatch_source_create(DISPATCH_SOURCE_TYPE_WRITE, (uintptr_t)fd, 0, self.serverQueue);
    if (!wsrc) {
        [conn closeConnection];
        return;
    }
    conn.writeSource = wsrc;
    conn.activeSources++;

    __weak MBBridgeDaemon *weakSelf = self;
    __weak MBHTTPConnection *weakConn = conn;
    dispatch_source_set_cancel_handler(wsrc, ^{
        MBHTTPConnection *c = weakConn;
        if (!c) return;
        c.activeSources--;
        if (c.activeSources <= 0 && c.clientFD >= 0) {
            close(c.clientFD);
            c.clientFD = -1;
        }
    });
    dispatch_source_set_event_handler(wsrc, ^{
        MBBridgeDaemon *strong = weakSelf;
        MBHTTPConnection *c = weakConn;
        if (!strong || !c || c.closed || c.clientFD < 0) {
            if (c) [c closeConnection];
            return;
        }

        const uint8_t *bytes = (const uint8_t *)c.txData.bytes;
        NSUInteger total = c.txData.length;
        while (c.txOffset < total) {
            ssize_t w = write(c.clientFD, bytes + c.txOffset, total - c.txOffset);
            if (w > 0) {
                c.txOffset += (NSUInteger)w;
            } else if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                return;
            } else if (w < 0 && errno == EINTR) {
                continue;
            } else {
                [c closeConnection];
                return;
            }
        }
        [c closeConnection];
    });
    dispatch_resume(wsrc);
}

- (void)sendRawResponse:(MBHTTPConnection *)conn status:(int)status body:(const char *)jsonBody {
    mb_http_response_t resp;
    memset(&resp, 0, sizeof(resp));
    resp.status_code = status;
    snprintf(resp.content_type, sizeof(resp.content_type), "application/json; charset=utf-8");
    if (jsonBody) {
        size_t blen = strlen(jsonBody);
        if (blen >= sizeof(resp.body)) blen = sizeof(resp.body) - 1;
        memcpy(resp.body, jsonBody, blen);
        resp.body_len = blen;
    }

    char outBuf[16384];
    int totalLen = mb_http_format_response(&resp, outBuf, sizeof(outBuf));
    if (totalLen <= 0) {
        [conn closeConnection];
        return;
    }
    conn.txData = [NSData dataWithBytes:outBuf length:(NSUInteger)totalLen];
    conn.txOffset = 0;
    [self beginWriteForConnection:conn];
}

- (void)handleReadableConnection:(MBHTTPConnection *)conn {
    if (conn.closed || conn.requestHandled || conn.clientFD < 0) return;

    uint8_t buf[16384];
    for (int iter = 0; iter < 16; iter++) {
        if (conn.closed || conn.requestHandled || conn.clientFD < 0) return;
        ssize_t n = read(conn.clientFD, buf, sizeof(buf));
        if (n > 0) {
            [conn.rxBuffer appendBytes:buf length:(NSUInteger)n];
            if (conn.rxBuffer.length > (MB_HTTP_MAX_HEADER_BYTES + MB_HTTP_MAX_BODY_BYTES)) {
                conn.requestHandled = YES;
                if (conn.readSource) {
                    dispatch_source_cancel(conn.readSource);
                    conn.readSource = nil;
                }
                [self sendRawResponse:conn status:413 body:"{\"ok\":false,\"error\":\"payload_too_large\"}"];
                return;
            }
        } else if (n == 0) {
            [conn closeConnection];
            return;
        } else {
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            if (errno == EINTR) continue;
            [conn closeConnection];
            return;
        }

        if (!conn.headersParsed) {
            mb_http_request_head_t head;
            int prc = mb_http_parse_request_head(
                (const char *)conn.rxBuffer.bytes,
                conn.rxBuffer.length,
                &head);
            if (prc < 0) {
                conn.requestHandled = YES;
                if (conn.readSource) {
                    dispatch_source_cancel(conn.readSource);
                    conn.readSource = nil;
                }
                [self sendRawResponse:conn status:400 body:"{\"ok\":false,\"error\":\"bad_request\"}"];
                return;
            }
            if (prc == 0) {
                continue;
            }
            conn.headersParsed = YES;
            conn.reqHead = head;
            if (head.payload_too_large) {
                conn.requestHandled = YES;
                if (conn.readSource) {
                    dispatch_source_cancel(conn.readSource);
                    conn.readSource = nil;
                }
                [self sendRawResponse:conn status:413 body:"{\"ok\":false,\"error\":\"payload_too_large\"}"];
                return;
            }
        }

        if (conn.headersParsed) {
            NSUInteger needed = (NSUInteger)conn.reqHead.body_offset + (NSUInteger)conn.reqHead.content_length;
            if (conn.rxBuffer.length >= needed) {
                conn.requestHandled = YES;
                if (conn.readSource) {
                    dispatch_source_cancel(conn.readSource);
                    conn.readSource = nil;
                }

                const char *bodyPtr = NULL;
                size_t bodyLen = (size_t)conn.reqHead.content_length;
                if (bodyLen > 0) {
                    bodyPtr = (const char *)conn.rxBuffer.bytes + conn.reqHead.body_offset;
                }

                mb_http_request_head_t localHead = conn.reqHead;
                if (strcmp(localHead.path, "/uplink") == 0) {
                    EnsureBannerPlistReadableAsXML(&self->_core);
                    RefreshAppRegistryWithFoundation(&self->_core);
                } else if (strcmp(localHead.path, "/trigger") == 0) {
                    EnsureBannerPlistReadableAsXML(&self->_core);
                }
                mb_http_response_t resp;
                mb_daemon_handle_http_request(&self->_core, &localHead, bodyPtr, bodyLen, &resp);

                if (localHead.method == MB_HTTP_METHOD_HEAD) {
                    mb_http_response_t headOnly = resp;
                    char outBuf[4096];
                    headOnly.body_len = resp.body_len;
                    int hlen = snprintf(
                        outBuf, sizeof(outBuf),
                        "HTTP/1.1 %d %s\r\n"
                        "Content-Type: %s\r\n"
                        "Cache-Control: no-store\r\n"
                        "Content-Length: %zu\r\n"
                        "Connection: close\r\n"
                        "\r\n",
                        headOnly.status_code,
                        mb_http_reason_phrase(headOnly.status_code),
                        headOnly.content_type[0] ? headOnly.content_type : "application/json; charset=utf-8",
                        headOnly.body_len);
                    if (hlen > 0) {
                        conn.txData = [NSData dataWithBytes:outBuf length:(NSUInteger)hlen];
                        conn.txOffset = 0;
                        [self beginWriteForConnection:conn];
                    } else {
                        [conn closeConnection];
                    }
                    return;
                }

                char outBuf[16384];
                int totalLen = mb_http_format_response(&resp, outBuf, sizeof(outBuf));
                if (totalLen <= 0) {
                    [conn closeConnection];
                    return;
                }
                conn.txData = [NSData dataWithBytes:outBuf length:(NSUInteger)totalLen];
                conn.txOffset = 0;
                [self beginWriteForConnection:conn];
                return;
            }
        }
    }
}

- (void)acceptConnections {
    while (self.listenFD >= 0) {
        struct sockaddr_in addr;
        socklen_t addrLen = sizeof(addr);
        int clientFD = accept(self.listenFD, (struct sockaddr *)&addr, &addrLen);
        if (clientFD < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            break;
        }

        int flags = fcntl(clientFD, F_GETFL, 0);
        if (flags >= 0) {
            fcntl(clientFD, F_SETFL, flags | O_NONBLOCK);
        }
        int one = 1;
#ifdef SO_NOSIGPIPE
        setsockopt(clientFD, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
        setsockopt(clientFD, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));

        MBHTTPConnection *conn = [[MBHTTPConnection alloc] init];
        conn.daemon = self;
        conn.clientFD = clientFD;

        dispatch_source_t rsrc = dispatch_source_create(DISPATCH_SOURCE_TYPE_READ, (uintptr_t)clientFD, 0, self.serverQueue);
        if (!rsrc) {
            close(clientFD);
            continue;
        }
        conn.readSource = rsrc;
        conn.activeSources = 1;
        [self.activeConnections addObject:conn];

        __weak MBBridgeDaemon *weakSelf = self;
        __weak MBHTTPConnection *weakConn = conn;
        dispatch_source_set_cancel_handler(rsrc, ^{
            MBHTTPConnection *c = weakConn;
            if (!c) return;
            c.activeSources--;
            if (c.activeSources <= 0 && c.clientFD >= 0) {
                close(c.clientFD);
                c.clientFD = -1;
            }
        });
        dispatch_source_set_event_handler(rsrc, ^{
            MBBridgeDaemon *strong = weakSelf;
            MBHTTPConnection *c = weakConn;
            if (strong && c) {
                [strong handleReadableConnection:c];
            }
        });
        dispatch_resume(rsrc);
    }
}

- (BOOL)startHTTPServerOnPort:(int)port {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        AppendLogNS([NSString stringWithFormat:@"socket() failed: %@", NSUTF8Str(strerror(errno))]);
        return NO;
    }

    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) {
        fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    }

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr) != 1) {
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    }

    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        AppendLogNS([NSString stringWithFormat:@"bind(127.0.0.1:%d) failed: %@", port, NSUTF8Str(strerror(errno))]);
        close(fd);
        return NO;
    }

    if (listen(fd, 64) != 0) {
        AppendLogNS([NSString stringWithFormat:@"listen(127.0.0.1:%d) failed: %@", port, NSUTF8Str(strerror(errno))]);
        close(fd);
        return NO;
    }

    struct sockaddr_in boundAddr;
    socklen_t boundLen = sizeof(boundAddr);
    int actualPort = port;
    if (getsockname(fd, (struct sockaddr *)&boundAddr, &boundLen) == 0) {
        actualPort = (int)ntohs(boundAddr.sin_port);
    }

    dispatch_source_t lsrc = dispatch_source_create(DISPATCH_SOURCE_TYPE_READ, (uintptr_t)fd, 0, self.serverQueue);
    if (!lsrc) {
        close(fd);
        return NO;
    }

    self.listenFD = fd;
    self.boundPort = actualPort;
    self.listenSource = lsrc;

    __weak MBBridgeDaemon *weakSelf = self;
    dispatch_source_set_cancel_handler(lsrc, ^{
        MBBridgeDaemon *strong = weakSelf;
        if (strong && strong.listenFD >= 0) {
            close(strong.listenFD);
            strong.listenFD = -1;
        }
    });
    dispatch_source_set_event_handler(lsrc, ^{
        [weakSelf acceptConnections];
    });
    dispatch_resume(lsrc);

    AppendLogNS([NSString stringWithFormat:@"HTTP server listening on 127.0.0.1:%d (inject_port=%d, interval=%dms)",
                 actualPort, self->_core.config.inject_port, self->_core.config.notify_interval_ms]);
    return YES;
}

- (void)registerDarwinNotifications {
    __weak MBBridgeDaemon *weakSelf = self;

    uint32_t toggleStatus = notify_register_dispatch(
        MB_NOTIFY_TOGGLE, &_toggleToken, self.notifyQueue, ^(int token) {
            MBBridgeDaemon *strong = weakSelf;
            if (!strong) return;
            uint64_t rawState = 0;
            uint32_t gst = notify_get_state(token, &rawState);
            int target = (gst == NOTIFY_STATUS_OK)
                ? (rawState != 0 ? 1 : 0)
                : mb_read_state(strong->_core.state_path);
            if (target != 0) {
                EnsureBannerPlistReadableAsXML(&strong->_core);
            }
            mb_daemon_handle_toggle_sync(&strong->_core, target);
        });
    if (toggleStatus != NOTIFY_STATUS_OK) {
        AppendLogNS([NSString stringWithFormat:@"notify_register_dispatch(%@) failed: %u",
                     NSUTF8Str(MB_NOTIFY_TOGGLE), (unsigned)toggleStatus]);
    }

    uint32_t startStatus = notify_register_dispatch(
        MB_NOTIFY_START, &_startToken, self.notifyQueue, ^(int token) {
            (void)token;
            MBBridgeDaemon *strong = weakSelf;
            if (!strong) return;
            EnsureBannerPlistReadableAsXML(&strong->_core);
            mb_daemon_trigger_activation(&strong->_core, 1);
        });
    if (startStatus != NOTIFY_STATUS_OK) {
        AppendLogNS([NSString stringWithFormat:@"notify_register_dispatch(%@) failed: %u",
                     NSUTF8Str(MB_NOTIFY_START), (unsigned)startStatus]);
    }

    uint32_t stopStatus = notify_register_dispatch(
        MB_NOTIFY_STOP, &_stopToken, self.notifyQueue, ^(int token) {
            (void)token;
            MBBridgeDaemon *strong = weakSelf;
            if (!strong) return;
            mb_daemon_deactivate(&strong->_core);
        });
    if (stopStatus != NOTIFY_STATUS_OK) {
        AppendLogNS([NSString stringWithFormat:@"notify_register_dispatch(%@) failed: %u",
                     NSUTF8Str(MB_NOTIFY_STOP), (unsigned)stopStatus]);
    }

    int initialActive = mb_daemon_is_active(&self->_core);
    [self syncDarwinState:initialActive];
}

- (BOOL)startWithConfig:(const mb_daemon_config_t *)cfg {
    if (mb_ensure_dir(cfg->bridge_dir) != 0) {
        fprintf(stderr, "Failed to create bridge directory %s: %s\n", cfg->bridge_dir, strerror(errno));
        return NO;
    }

    if (mb_daemon_ctx_init(&self->_core, cfg) != 0) {
        fprintf(stderr, "Failed to initialize daemon core\n");
        return NO;
    }
    ConfigureLogger(self->_core.log_path);
    unlink(self->_core.notify_plist_path);
    EnsureBannerPlistReadableAsXML(&self->_core);
    EnsureBannerExampleJSONExists(&self->_core);
    RefreshAppRegistryWithFoundation(&self->_core);

    int lockFD = -1;
    if (mb_acquire_pid_lock(self->_core.pid_path, &lockFD) != 0) {
        AppendLogNS([NSString stringWithFormat:@"Another imbridged instance holds %@ (err=%@); exiting",
                     NSUTF8Str(self->_core.pid_path), NSUTF8Str(strerror(errno))]);
        mb_daemon_ctx_shutdown(&self->_core);
        return NO;
    }
    self.pidLockFD = lockFD;

    mb_daemon_ctx_set_callbacks(
        &self->_core,
        BridgeDeliverCallback, (__bridge void *)self,
        BridgeStateChangeCallback, (__bridge void *)self,
        BridgeLogCallback, (__bridge void *)self);

    if (mb_daemon_ctx_start_worker(&self->_core) != 0) {
        AppendLogC("Failed to start sequencer worker thread");
        mb_release_pid_lock(self.pidLockFD, self->_core.pid_path);
        self.pidLockFD = -1;
        mb_daemon_ctx_shutdown(&self->_core);
        return NO;
    }

    if (![self startHTTPServerOnPort:cfg->listen_port]) {
        mb_release_pid_lock(self.pidLockFD, self->_core.pid_path);
        self.pidLockFD = -1;
        mb_daemon_ctx_shutdown(&self->_core);
        return NO;
    }

    [self registerDarwinNotifications];

    AppendLogNS([NSString stringWithFormat:@"imbridged initialized (pid=%d, uid=%d, dir=%@, state=%d, apps=%lu)",
                 (int)getpid(), (int)getuid(), NSUTF8Str(cfg->bridge_dir), mb_daemon_is_active(&self->_core),
                 (unsigned long)self->_core.app_registry.count]);
    return YES;
}

- (void)shutdown {
    AppendLogC("Shutting down imbridged");

    if (self.toggleToken != NOTIFY_TOKEN_INVALID) {
        notify_cancel(self.toggleToken);
        self.toggleToken = NOTIFY_TOKEN_INVALID;
    }
    if (self.startToken != NOTIFY_TOKEN_INVALID) {
        notify_cancel(self.startToken);
        self.startToken = NOTIFY_TOKEN_INVALID;
    }
    if (self.stopToken != NOTIFY_TOKEN_INVALID) {
        notify_cancel(self.stopToken);
        self.stopToken = NOTIFY_TOKEN_INVALID;
    }
    if (self.stateSyncToken != NOTIFY_TOKEN_INVALID) {
        notify_cancel(self.stateSyncToken);
        self.stateSyncToken = NOTIFY_TOKEN_INVALID;
    }

    dispatch_sync(self.serverQueue, ^{
        if (self.listenSource) {
            dispatch_source_cancel(self.listenSource);
            self.listenSource = nil;
        } else if (self.listenFD >= 0) {
            close(self.listenFD);
            self.listenFD = -1;
        }
        NSArray *conns = [self.activeConnections allObjects];
        for (MBHTTPConnection *conn in conns) {
            [conn closeConnection];
        }
        [self.activeConnections removeAllObjects];
    });

    mb_daemon_ctx_shutdown(&self->_core);

    if (self.pidLockFD >= 0) {
        mb_release_pid_lock(self.pidLockFD, self->_core.pid_path);
        self.pidLockFD = -1;
    }
}

@end

#pragma mark - Daemon Entry Point

static dispatch_source_t gTermSource = nil;
static dispatch_source_t gIntSource = nil;

int main(int argc, char *argv[]) {
    (void)argc;
    (void)argv;

    @autoreleasepool {
        signal(SIGPIPE, SIG_IGN);
        signal(SIGTERM, SIG_IGN);
        signal(SIGINT, SIG_IGN);

        mb_daemon_config_t cfg;
        mb_daemon_config_init(&cfg);

        MBBridgeDaemon *daemon = [[MBBridgeDaemon alloc] init];
        if (![daemon startWithConfig:&cfg]) {
            return 1;
        }

        __block volatile BOOL shouldExit = NO;
        gTermSource = dispatch_source_create(DISPATCH_SOURCE_TYPE_SIGNAL, SIGTERM, 0, dispatch_get_main_queue());
        dispatch_source_set_event_handler(gTermSource, ^{
            shouldExit = YES;
            [daemon shutdown];
            exit(0);
        });
        dispatch_resume(gTermSource);

        gIntSource = dispatch_source_create(DISPATCH_SOURCE_TYPE_SIGNAL, SIGINT, 0, dispatch_get_main_queue());
        dispatch_source_set_event_handler(gIntSource, ^{
            shouldExit = YES;
            [daemon shutdown];
            exit(0);
        });
        dispatch_resume(gIntSource);

        NSRunLoop *mainLoop = [NSRunLoop mainRunLoop];
        [mainLoop addPort:[NSPort port] forMode:NSDefaultRunLoopMode];
        while (!shouldExit) {
            @autoreleasepool {
                [mainLoop runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:60.0]];
            }
        }
    }
    return 0;
}
