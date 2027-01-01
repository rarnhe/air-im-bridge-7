#import "../ConfigChannel.h"
#import <JavaScriptCore/JavaScriptCore.h>
#include <notify.h>
#include <sys/stat.h>
#include <fcntl.h>

#define STATE @APP_RUNTIME_DIR "/state"

static NSString *HandleCommand(NSData *data, JSContext *js) {
    if (!data) return nil;
    id request = [NSJSONSerialization JSONObjectWithData:data options:0 error:nil];
    if (![request isKindOfClass:NSDictionary.class]) return nil;
    NSString *account = request[@"account"], *text = request[@"text"];
    if (![account isKindOfClass:NSString.class] || ![text isKindOfClass:NSString.class] || !text.length) return nil;
    NSString *path = (@{@"config@airbanner7": @"/var/mobile/Library/AirBanner7/config.json",
                        @"config@airvoice7": @"/var/mobile/Library/AirVoice7/config.json"})[account];
    if (!path || ![[NSString stringWithContentsOfFile:STATE encoding:NSUTF8StringEncoding error:nil] boolValue]) return nil;
    struct stat st;
    if (lstat(path.fileSystemRepresentation, &st) || !S_ISREG(st.st_mode) || st.st_size > MAX_FRAME)
        return @"配置文件不存在或无法读取。";
    NSString *current = [NSString stringWithContentsOfFile:path encoding:NSUTF8StringEncoding error:nil];
    if (!current) return @"无法读取配置。";
    NSDictionary *result = [[js[@"configCommand"] callWithArguments:@[account, text, current]] toDictionary];
    if (!result[@"write"]) return result[@"reply"] ?: result[@"error"] ?: @"配置校验失败。";
    NSData *next = [result[@"write"] dataUsingEncoding:NSUTF8StringEncoding];
    if (!next.length || next.length > MAX_FRAME) return @"配置过大，未修改。";
    // Same-directory temporary file, private until committed. Never truncate the original.
    char temp[256];
    snprintf(temp, sizeof(temp), "%s.XXXXXX", path.fileSystemRepresentation);
    int file = mkstemp(temp);
    if (file < 0) return @"保存失败。";
    BOOL ok = TransferBytes(file, (void *)next.bytes, next.length, YES) && fsync(file) == 0;
    if (close(file) || !ok || rename(temp, path.fileSystemRepresentation)) {
        unlink(temp);
        return @"保存失败。";
    }
    return @"收到！";
}

int main(void) {
    @autoreleasepool {
        JSContext *js = [JSContext new];
        static const unsigned char source[] = {
#include "config.inc"
        };
        [js evaluateScript:[NSString stringWithUTF8String:(const char *)source]];
        if (js.exception) return 1;
        int token, request;
        if (notify_register_check(APP_NOTIFY_PREFIX ".state", &token) != NOTIFY_STATUS_OK) return 1;
        __block BOOL active = [[NSString stringWithContentsOfFile:STATE encoding:NSUTF8StringEncoding error:nil] boolValue];
        notify_set_state(token, active);
        notify_post(APP_NOTIFY_PREFIX ".state");
        dispatch_queue_t queue = dispatch_queue_create(APP_NOTIFY_PREFIX ".state", DISPATCH_QUEUE_SERIAL);
        if (notify_register_dispatch(APP_NOTIFY_PREFIX ".toggle", &request, queue, ^(int t) {
            @autoreleasepool {
                BOOL next = !active;
                if (![(next ? @"1" : @"0") writeToFile:STATE atomically:YES encoding:NSUTF8StringEncoding error:nil]) {
                    NSLog(@"AirImessage7 state write failed");
                    return;
                }
                active = next;
                notify_set_state(token, active);
                notify_post(APP_NOTIFY_PREFIX ".state");
            }
        }) != NOTIFY_STATUS_OK) return 1;

        umask(0077);
        int server = socket(AF_UNIX, SOCK_STREAM, 0);
        struct sockaddr_un address = {.sun_family = AF_UNIX, .sun_path = CONFIG_SOCKET};
        unlink(CONFIG_SOCKET);
        if (server < 0 || bind(server, (struct sockaddr *)&address, sizeof(address)) || listen(server, 8)) return 1;
        for (;;) @autoreleasepool {
            int fd = accept(server, NULL, NULL);
            if (fd < 0) { if (errno == EINTR) continue; return 1; }
            SetTimeouts(fd);
            uid_t uid;
            gid_t gid;
            if (getpeereid(fd, &uid, &gid) == 0 && uid == geteuid()) {
                NSString *reply = HandleCommand(ReadFrame(fd), js);
                SendFrame(fd, [reply dataUsingEncoding:NSUTF8StringEncoding]);
            }
            close(fd);
        }
    }
}
