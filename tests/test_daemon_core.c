#define _POSIX_C_SOURCE 200809L
#include <arpa/inet.h>
#include <assert.h>
#include <errno.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include "../src/daemon/daemon_core.h"

static uint64_t now_ms(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (uint64_t)tv.tv_sec * 1000ULL + (uint64_t)(tv.tv_usec / 1000);
}

static void sleep_ms(int ms) {
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
}

typedef struct {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    int count;
    char texts[16][1024];
    char senders[16][128];
    int seq_indices[16];
    mb_job_type_t types[16];
    uint64_t times_ms[16];
} capture_log_t;

static void capture_deliver_cb(const mb_delivery_job_t *job,
                               const mb_daemon_config_t *cfg,
                               void *userdata) {
    (void)cfg;
    capture_log_t *cap = (capture_log_t *)userdata;
    pthread_mutex_lock(&cap->mu);
    if (cap->count < 16) {
        int idx = cap->count++;
        snprintf(cap->texts[idx], sizeof(cap->texts[idx]), "%s", job->text);
        snprintf(cap->senders[idx], sizeof(cap->senders[idx]), "%s", job->sender);
        cap->seq_indices[idx] = job->seq_index;
        cap->types[idx] = job->type;
        cap->times_ms[idx] = now_ms();
        pthread_cond_broadcast(&cap->cv);
    }
    pthread_mutex_unlock(&cap->mu);
}

static void test_config_pid_lock_and_state(void) {
    char tmpdir[] = "/tmp/imb_daemon_test_XXXXXX";
    assert(mkdtemp(tmpdir) != NULL);
    setenv("IMBRIDGE_DIR", tmpdir, 1);
    setenv("IMBRIDGE_PORT", "19788", 1);
    setenv("IMBRIDGE_INJECT_PORT", "19789", 1);
    setenv("IMBRIDGE_NOTIFY_INTERVAL_MS", "60", 1);

    mb_daemon_config_t cfg;
    mb_daemon_config_init(&cfg);
    assert(strcmp(cfg.bridge_dir, tmpdir) == 0);
    assert(cfg.listen_port == 19788);
    assert(cfg.inject_port == 19789);
    assert(cfg.notify_interval_ms == 60);

    char pid_path[600];
    assert(mb_build_path(pid_path, sizeof(pid_path), tmpdir, MB_PID_FILENAME) == 0);
    int fd1 = -1;
    int fd2 = -1;
    assert(mb_acquire_pid_lock(pid_path, &fd1) == 0);
    assert(fd1 >= 0);
    assert(mb_acquire_pid_lock(pid_path, &fd2) == -1);
    assert(fd2 < 0);
    mb_release_pid_lock(fd1, pid_path);

    char state_path[600];
    assert(mb_build_path(state_path, sizeof(state_path), tmpdir, MB_STATE_FILENAME) == 0);
    assert(mb_read_state(state_path) == 0);
    assert(mb_write_state(state_path, 1) == 0);
    assert(mb_read_state(state_path) == 1);
    assert(mb_write_state(state_path, 0) == 0);
    assert(mb_read_state(state_path) == 0);

    unlink(state_path);
    rmdir(tmpdir);
    unsetenv("IMBRIDGE_DIR");
    unsetenv("IMBRIDGE_PORT");
    unsetenv("IMBRIDGE_INJECT_PORT");
    unsetenv("IMBRIDGE_NOTIFY_INTERVAL_MS");
}

static void test_json_and_notify_plist(void) {
    char esc[256];
    assert(mb_json_escape("a\"b\\c\n中", esc, sizeof(esc)) == 0);
    assert(strcmp(esc, "a\\\"b\\\\c\\n中") == 0);

    const char *nested_json =
        "{\"meta\":{\"id\":123,\"arr\":[1,2]},\"recipient\":\"iMessage;-;com.apple.mobilesms-banner\",\"text\":\"\\u4f60\\\"hi\\\"\"}";
    char rec[128] = {0};
    char txt[256] = {0};
    assert(mb_json_extract_string(nested_json, strlen(nested_json), "recipient", rec, sizeof(rec)) == 0);
    assert(strcmp(rec, "iMessage;-;com.apple.mobilesms-banner") == 0);
    assert(mb_json_extract_string(nested_json, strlen(nested_json), "text", txt, sizeof(txt)) == 0);
    assert(strcmp(txt, "你\"hi\"") == 0);

    char payload[512];
    int plen = mb_build_inject_payload("com.apple.mobilesms-banner", "成功", payload, sizeof(payload));
    assert(plen > 0);
    assert(strstr(payload, "\"sender\":\"com.apple.mobilesms-banner\"") != NULL);
    assert(strstr(payload, "\"text\":\"成功\"") != NULL);
    assert(payload[plen - 1] == '\n');

    char tmpdir[] = "/tmp/imb_plist_test_XXXXXX";
    assert(mkdtemp(tmpdir) != NULL);
    char plist_path[600];
    assert(mb_build_path(plist_path, sizeof(plist_path), tmpdir, MB_NOTIFY_PLIST_FILENAME) == 0);
    assert(mb_write_notify_plist(plist_path, "com.apple.mobilesms-banner", "你 & <成功>", "com.apple.mobilesms-banner", 2, 1700000000.5) == 0);

    FILE *fp = fopen(plist_path, "r");
    assert(fp != NULL);
    char pbuf[2048];
    size_t pr = fread(pbuf, 1, sizeof(pbuf) - 1, fp);
    fclose(fp);
    pbuf[pr] = '\0';
    assert(strstr(pbuf, "<string>你 &amp; &lt;成功&gt;</string>") != NULL);
    assert(strstr(pbuf, "<integer>2</integer>") != NULL);

    unlink(plist_path);
    rmdir(tmpdir);
}

static void test_sequence_idempotency_and_stop_cancel(void) {
    char tmpdir[] = "/tmp/imb_seq_test_XXXXXX";
    assert(mkdtemp(tmpdir) != NULL);

    mb_daemon_config_t cfg;
    mb_daemon_config_init(&cfg);
    snprintf(cfg.bridge_dir, sizeof(cfg.bridge_dir), "%s", tmpdir);
    cfg.notify_interval_ms = 55;

    capture_log_t cap;
    memset(&cap, 0, sizeof(cap));
    pthread_mutex_init(&cap.mu, NULL);
    pthread_cond_init(&cap.cv, NULL);

    mb_daemon_ctx_t ctx;
    assert(mb_daemon_ctx_init(&ctx, &cfg) == 0);
    mb_daemon_ctx_set_callbacks(&ctx, capture_deliver_cb, &cap, NULL, NULL, NULL, NULL);
    assert(mb_daemon_ctx_start_worker(&ctx) == 0);

    /* Rapid duplicate triggers: idempotent, delivers hello -> 你 -> 成功 + 2 app JSON configs (5 total) */
    assert(mb_daemon_trigger_activation(&ctx, 0) == 1);
    assert(mb_daemon_trigger_activation(&ctx, 0) == 0);

    pthread_mutex_lock(&cap.mu);
    while (cap.count < 5) {
        pthread_cond_wait(&cap.cv, &cap.mu);
    }
    pthread_mutex_unlock(&cap.mu);
    sleep_ms(80);

    pthread_mutex_lock(&cap.mu);
    assert(cap.count == 5);
    assert(strcmp(cap.texts[0], "hello") == 0);
    assert(strcmp(cap.texts[1], "你") == 0);
    assert(strcmp(cap.texts[2], "成功") == 0);
    assert(strcmp(cap.senders[0], "com.apple.mobilesms-banner") == 0);
    assert(cap.seq_indices[0] == 1 && cap.seq_indices[1] == 2 && cap.seq_indices[2] == 3);
    assert(cap.times_ms[1] >= cap.times_ms[0] + 45);
    assert(cap.times_ms[2] >= cap.times_ms[1] + 45);
    assert(cap.types[3] == MB_JOB_DOWNLINK);
    assert(strcmp(cap.senders[3], "com.apple.mobilesms-banner") == 0);
    assert(strstr(cap.texts[3], "\"top_offset\"") != NULL);
    assert(cap.types[4] == MB_JOB_DOWNLINK);
    assert(strcmp(cap.senders[4], "com.apple.mobileslideshow-banner") == 0);
    assert(strstr(cap.texts[4], "\"top_offset\"") != NULL);
    pthread_mutex_unlock(&cap.mu);

    /* Mid-sequence stop cancellation */
    mb_daemon_ctx_shutdown(&ctx);
    pthread_cond_destroy(&cap.cv);
    pthread_mutex_destroy(&cap.mu);

    cfg.notify_interval_ms = 250;
    memset(&cap, 0, sizeof(cap));
    pthread_mutex_init(&cap.mu, NULL);
    pthread_cond_init(&cap.cv, NULL);
    assert(mb_daemon_ctx_init(&ctx, &cfg) == 0);
    mb_daemon_ctx_set_callbacks(&ctx, capture_deliver_cb, &cap, NULL, NULL, NULL, NULL);
    assert(mb_daemon_ctx_start_worker(&ctx) == 0);

    assert(mb_daemon_trigger_activation(&ctx, 0) == 1);
    pthread_mutex_lock(&cap.mu);
    while (cap.count < 1) {
        pthread_cond_wait(&cap.cv, &cap.mu);
    }
    pthread_mutex_unlock(&cap.mu);

    mb_daemon_deactivate(&ctx);
    sleep_ms(300);

    pthread_mutex_lock(&cap.mu);
    assert(cap.count == 1); /* Remaining sequence & config jobs were canceled before delivery */
    pthread_mutex_unlock(&cap.mu);
    assert(mb_daemon_is_active(&ctx) == 0);

    /* Verify GET /health reports active:false */
    const char *health_raw = "GET /health HTTP/1.1\r\nHost: 127.0.0.1:8788\r\n\r\n";
    mb_http_request_head_t head;
    assert(mb_http_parse_request_head(health_raw, strlen(health_raw), &head) == 1);
    mb_http_response_t resp;
    mb_daemon_handle_http_request(&ctx, &head, "", 0, &resp);
    assert(resp.status_code == 200);
    assert(strstr(resp.body, "\"active\":false") != NULL);

    mb_daemon_ctx_shutdown(&ctx);
    pthread_cond_destroy(&cap.cv);
    pthread_mutex_destroy(&cap.mu);

    unlink(ctx.state_path);
    unlink(ctx.banner_plist_path);
    rmdir(tmpdir);
}

static void test_http_routing_and_uplink(void) {
    char tmpdir[] = "/tmp/imb_http_test_XXXXXX";
    assert(mkdtemp(tmpdir) != NULL);

    mb_daemon_config_t cfg;
    mb_daemon_config_init(&cfg);
    snprintf(cfg.bridge_dir, sizeof(cfg.bridge_dir), "%s", tmpdir);
    cfg.notify_interval_ms = 10;

    capture_log_t cap;
    memset(&cap, 0, sizeof(cap));
    pthread_mutex_init(&cap.mu, NULL);

    mb_daemon_ctx_t ctx;
    assert(mb_daemon_ctx_init(&ctx, &cfg) == 0);
    mb_daemon_ctx_set_callbacks(&ctx, capture_deliver_cb, &cap, NULL, NULL, NULL, NULL);
    assert(mb_daemon_ctx_start_worker(&ctx) == 0);

    mb_http_request_head_t head;
    mb_http_response_t resp;

    /* 405 on GET /trigger */
    const char *bad_method = "GET /trigger HTTP/1.1\r\nHost: localhost\r\n\r\n";
    assert(mb_http_parse_request_head(bad_method, strlen(bad_method), &head) == 1);
    mb_daemon_handle_http_request(&ctx, &head, "", 0, &resp);
    assert(resp.status_code == 405);

    /* 404 on unknown route */
    const char *not_found = "GET /unknown HTTP/1.1\r\nHost: localhost\r\n\r\n";
    assert(mb_http_parse_request_head(not_found, strlen(not_found), &head) == 1);
    mb_daemon_handle_http_request(&ctx, &head, "", 0, &resp);
    assert(resp.status_code == 404);

    /* 400 on malformed/empty JSON POST /uplink */
    const char *bad_uplink = "POST /uplink HTTP/1.1\r\nContent-Length: 2\r\n\r\n{}";
    assert(mb_http_parse_request_head(bad_uplink, strlen(bad_uplink), &head) == 1);
    mb_daemon_handle_http_request(&ctx, &head, bad_uplink + head.body_offset, 2, &resp);
    assert(resp.status_code == 400);

    /* Non-banner recipient ignored (200 ok, forwarded:false, no downlink enqueued) */
    const char *non_banner_body = "{\"recipient\":\"alice@icloud.com\",\"text\":\"hi\"}";
    char req_buf[1024];
    int rlen = snprintf(req_buf, sizeof(req_buf),
                        "POST /uplink HTTP/1.1\r\nContent-Length: %zu\r\n\r\n%s",
                        strlen(non_banner_body), non_banner_body);
    assert(mb_http_parse_request_head(req_buf, (size_t)rlen, &head) == 1);
    mb_daemon_handle_http_request(&ctx, &head, req_buf + head.body_offset, strlen(non_banner_body), &resp);
    assert(resp.status_code == 200);
    assert(strstr(resp.body, "\"forwarded\":false") != NULL);
    assert(strstr(resp.body, "ignored_recipient") != NULL);

    /* Valid iMessage;-;com.apple.mobilesms-banner non-JSON uplink returns current JSON */
    const char *sms_body = "{\"recipient\":\"iMessage;-;com.apple.mobilesms-banner\",\"text\":\"get\"}";
    rlen = snprintf(req_buf, sizeof(req_buf),
                    "POST /uplink HTTP/1.1\r\nContent-Length: %zu\r\n\r\n%s",
                    strlen(sms_body), sms_body);
    assert(mb_http_parse_request_head(req_buf, (size_t)rlen, &head) == 1);
    mb_daemon_handle_http_request(&ctx, &head, req_buf + head.body_offset, strlen(sms_body), &resp);
    assert(resp.status_code == 200);
    assert(strstr(resp.body, "\"ok\":true") != NULL);

    for (int i = 0; i < 30; i++) {
        pthread_mutex_lock(&cap.mu);
        int cnt = cap.count;
        pthread_mutex_unlock(&cap.mu);
        if (cnt >= 1) break;
        sleep_ms(10);
    }

    pthread_mutex_lock(&cap.mu);
    assert(cap.count == 1);
    assert(cap.types[0] == MB_JOB_DOWNLINK);
    assert(strcmp(cap.senders[0], "com.apple.mobilesms-banner") == 0);
    assert(strstr(cap.texts[0], "\"top_offset\"") != NULL);
    pthread_mutex_unlock(&cap.mu);

    mb_daemon_ctx_shutdown(&ctx);
    pthread_mutex_destroy(&cap.mu);
    unlink(ctx.banner_plist_path);
    rmdir(tmpdir);
}

static void test_banner_plist_json_and_multi_app_banner(void) {
    char tmpdir[] = "/tmp/imb_banner_plist_XXXXXX";
    assert(mkdtemp(tmpdir) != NULL);

    mb_banner_store_t store;
    mb_banner_store_init(&store);
    assert(store.count == 2);
    assert(strcmp(store.apps[0].app_name, "com.apple.MobileSMS") == 0);
    assert(store.apps[0].top_offset == 900.0);
    assert(store.apps[0].show_title == 0);
    assert(store.apps[0].font_size == 15.0);
    assert(strcmp(store.apps[1].app_name, "com.apple.mobileslideshow") == 0);
    assert(store.apps[1].top_offset == 700.0);
    assert(store.apps[1].show_title == 1);
    assert(store.apps[1].font_size == 13.0);

    char plist_path[600];
    assert(mb_build_path(plist_path, sizeof(plist_path), tmpdir, MB_BANNER_PLIST_FILENAME) == 0);
    assert(mb_write_banner_plist(plist_path, &store) == 0);

    /* Standard nested XML plist must contain <false/> / <true/> (never <bool>) */
    FILE *fp = fopen(plist_path, "r");
    assert(fp != NULL);
    char xml[4096];
    size_t xr = fread(xml, 1, sizeof(xml) - 1, fp);
    fclose(fp);
    xml[xr] = '\0';
    assert(strstr(xml, "<key>com.apple.MobileSMS</key>") != NULL);
    assert(strstr(xml, "<key>com.apple.mobileslideshow</key>") != NULL);
    assert(strstr(xml, "<false/>") != NULL);
    assert(strstr(xml, "<true/>") != NULL);
    assert(strstr(xml, "<bool>") == NULL);

    mb_banner_store_t loaded;
    assert(mb_read_banner_plist(plist_path, &loaded) == 0);
    assert(loaded.count == 2);
    assert(strcmp(loaded.apps[0].app_name, "com.apple.MobileSMS") == 0);
    assert(loaded.apps[0].show_title == 0);
    assert(strcmp(loaded.apps[1].app_name, "com.apple.mobileslideshow") == 0);
    assert(loaded.apps[1].show_title == 1);

    /* Partial fenced JSON update preserves untouched fields and supports title 0/1/false/true */
    char err_buf[256] = {0};
    const char *fenced = "```json\n{\"top_offset\": 720, \"title\": 1, \"font_name\": \"HelveticaNeue\"}\n```";
    assert(mb_apply_banner_rule_json(&loaded.apps[0], fenced, strlen(fenced), err_buf, sizeof(err_buf)) == 0);
    assert(loaded.apps[0].top_offset == 720.0);
    assert(loaded.apps[0].show_title == 1);
    assert(strcmp(loaded.apps[0].font_name, "HelveticaNeue") == 0);
    assert(loaded.apps[0].font_size == 15.0);

    const char *bool_false = "{\"title\": false}";
    assert(mb_apply_banner_rule_json(&loaded.apps[0], bool_false, strlen(bool_false), err_buf, sizeof(err_buf)) == 0);
    assert(loaded.apps[0].show_title == 0);

    /* Invalid JSON does not mutate existing struct */
    assert(mb_apply_banner_rule_json(&loaded.apps[0], "{\"top_offset\": -5}", 18, err_buf, sizeof(err_buf)) == -1);
    assert(loaded.apps[0].top_offset == 720.0);
    assert(mb_apply_banner_rule_json(&loaded.apps[0], "{\"unknown_key\": 1}", 18, err_buf, sizeof(err_buf)) == -1);

    /* Multi-app <bundle_id>-banner interactive POST /uplink flow */
    mb_daemon_config_t dcfg;
    mb_daemon_config_init(&dcfg);
    snprintf(dcfg.bridge_dir, sizeof(dcfg.bridge_dir), "%s", tmpdir);
    dcfg.notify_interval_ms = 10;

    capture_log_t cap;
    memset(&cap, 0, sizeof(cap));
    pthread_mutex_init(&cap.mu, NULL);

    mb_daemon_ctx_t ctx;
    assert(mb_daemon_ctx_init(&ctx, &dcfg) == 0);
    mb_daemon_ctx_set_callbacks(&ctx, capture_deliver_cb, &cap, NULL, NULL, NULL, NULL);
    assert(mb_daemon_ctx_start_worker(&ctx) == 0);

    mb_http_request_head_t head;
    mb_http_response_t resp;
    char req_buf[2048];

    /* 1. Non-JSON "get" -> com.apple.mobileslideshow-banner returns Photos JSON */
    const char *get_body = "{\"recipient\":\"com.apple.mobileslideshow-banner\",\"text\":\"get\"}";
    int rlen = snprintf(req_buf, sizeof(req_buf),
                        "POST /uplink HTTP/1.1\r\nContent-Length: %zu\r\n\r\n%s",
                        strlen(get_body), get_body);
    assert(mb_http_parse_request_head(req_buf, (size_t)rlen, &head) == 1);
    mb_daemon_handle_http_request(&ctx, &head, req_buf + head.body_offset, strlen(get_body), &resp);
    assert(resp.status_code == 200);

    /* 2. Fenced JSON update -> com.apple.mobilesms-banner updates plist and replies "收到！" */
    const char *upd_body =
        "{\"recipient\":\"iMessage;-;com.apple.mobilesms-banner\",\"text\":\"```json\\n{\\\"top_offset\\\": 650, \\\"title\\\": 1, \\\"font_size\\\": 17}\\n```\"}";
    rlen = snprintf(req_buf, sizeof(req_buf),
                    "POST /uplink HTTP/1.1\r\nContent-Length: %zu\r\n\r\n%s",
                    strlen(upd_body), upd_body);
    assert(mb_http_parse_request_head(req_buf, (size_t)rlen, &head) == 1);
    mb_daemon_handle_http_request(&ctx, &head, req_buf + head.body_offset, strlen(upd_body), &resp);
    assert(resp.status_code == 200);

    /* 3. Invalid JSON -> replies error + current JSON */
    const char *bad_body = "{\"recipient\":\"com.apple.mobilesms-banner\",\"text\":\"{bad_json\"}";
    rlen = snprintf(req_buf, sizeof(req_buf),
                    "POST /uplink HTTP/1.1\r\nContent-Length: %zu\r\n\r\n%s",
                    strlen(bad_body), bad_body);
    assert(mb_http_parse_request_head(req_buf, (size_t)rlen, &head) == 1);
    mb_daemon_handle_http_request(&ctx, &head, req_buf + head.body_offset, strlen(bad_body), &resp);
    assert(resp.status_code == 200);

    for (int i = 0; i < 40; i++) {
        pthread_mutex_lock(&cap.mu);
        int cnt = cap.count;
        pthread_mutex_unlock(&cap.mu);
        if (cnt >= 3) break;
        sleep_ms(10);
    }

    pthread_mutex_lock(&cap.mu);
    assert(cap.count == 3);
    assert(strcmp(cap.senders[0], "com.apple.mobileslideshow-banner") == 0);
    assert(strstr(cap.texts[0], "700") != NULL);
    assert(strcmp(cap.senders[1], "com.apple.mobilesms-banner") == 0);
    assert(strcmp(cap.texts[1], "收到！") == 0);
    assert(strcmp(cap.senders[2], "com.apple.mobilesms-banner") == 0);
    assert(strstr(cap.texts[2], "\"top_offset\"") != NULL);
    assert(strstr(cap.texts[2], "收到！") == NULL);
    pthread_mutex_unlock(&cap.mu);

    mb_banner_store_t verified;
    assert(mb_read_banner_plist(plist_path, &verified) == 0);
    assert(verified.count == 2);
    assert(verified.apps[0].top_offset == 650.0);
    assert(verified.apps[0].show_title == 1);
    assert(verified.apps[0].font_size == 17.0);
    /* Photos entry remained untouched */
    assert(verified.apps[1].top_offset == 700.0);
    assert(verified.apps[1].show_title == 1);
    assert(verified.apps[1].font_size == 13.0);

    mb_daemon_ctx_shutdown(&ctx);
    pthread_mutex_destroy(&cap.mu);
    unlink(plist_path);
    rmdir(tmpdir);
}

static void test_tcp_line_delivery(void) {
    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    assert(lfd >= 0);

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    assert(bind(lfd, (struct sockaddr *)&addr, sizeof(addr)) == 0);
    assert(listen(lfd, 4) == 0);

    socklen_t alen = sizeof(addr);
    assert(getsockname(lfd, (struct sockaddr *)&addr, &alen) == 0);
    int port = ntohs(addr.sin_port);

    char payload[256];
    int plen = mb_build_inject_payload("com.apple.mobilesms-banner", "hello", payload, sizeof(payload));
    assert(plen > 0);
    assert(mb_send_tcp_line("127.0.0.1", port, payload, (size_t)plen, 500) == 0);

    int cfd = accept(lfd, NULL, NULL);
    assert(cfd >= 0);
    char rx[256];
    ssize_t r = recv(cfd, rx, sizeof(rx) - 1, 0);
    assert(r == plen);
    rx[r] = '\0';
    assert(strcmp(rx, payload) == 0);

    close(cfd);
    close(lfd);
}

int main(void) {
    test_config_pid_lock_and_state();
    test_json_and_notify_plist();
    test_sequence_idempotency_and_stop_cancel();
    test_http_routing_and_uplink();
    test_banner_plist_json_and_multi_app_banner();
    test_tcp_line_delivery();
    printf("[PASS] test_daemon_core: all assertions passed.\n");
    return 0;
}
