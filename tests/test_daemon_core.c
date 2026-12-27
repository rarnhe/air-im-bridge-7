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
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#include "../src/daemon/daemon_core.h"

static void sleep_ms(int ms) {
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
}

static int approx_eq(double a, double b) {
    double diff = (a > b) ? (a - b) : (b - a);
    return diff < 1e-6;
}

typedef struct {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    int count;
    char texts[16][4096];
    char senders[16][128];
    mb_job_type_t types[16];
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
        cap->types[idx] = job->type;
        pthread_cond_broadcast(&cap->cv);
    }
    pthread_mutex_unlock(&cap->mu);
}

static void create_mock_app(const char *apps_dir,
                            const char *dir_name,
                            const char *bundle_id,
                            const char *display_name,
                            const char *bundle_name) {
    char app_path[700];
    assert(mb_build_path(app_path, sizeof(app_path), apps_dir, dir_name) == 0);
    assert(mkdir(app_path, 0755) == 0);

    char plist_path[800];
    assert(mb_build_path(plist_path, sizeof(plist_path), app_path, "Info.plist") == 0);
    FILE *fp = fopen(plist_path, "w");
    assert(fp != NULL);
    fprintf(fp,
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" "
            "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
            "<plist version=\"1.0\">\n"
            "<dict>\n"
            "  <key>CFBundleIdentifier</key>\n"
            "  <string>%s</string>\n"
            "  <key>CFBundleDisplayName</key>\n"
            "  <string>%s</string>\n"
            "  <key>CFBundleName</key>\n"
            "  <string>%s</string>\n"
            "</dict>\n"
            "</plist>\n",
            bundle_id, display_name, bundle_name);
    fclose(fp);
}

static void remove_mock_app(const char *apps_dir, const char *dir_name) {
    char app_path[700];
    char plist_path[800];
    if (mb_build_path(app_path, sizeof(app_path), apps_dir, dir_name) == 0) {
        if (mb_build_path(plist_path, sizeof(plist_path), app_path, "Info.plist") == 0) {
            unlink(plist_path);
        }
        rmdir(app_path);
    }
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

static void test_bridge_recipient_and_json_helpers(void) {
    char norm[128] = {0};
    assert(mb_is_bridge_recipient("imbridge@air", norm, sizeof(norm)) == 1);
    assert(strcmp(norm, "imbridge@air") == 0);
    assert(mb_is_bridge_recipient("IMBridge@Air", norm, sizeof(norm)) == 1);
    assert(strcmp(norm, "imbridge@air") == 0);
    assert(mb_is_bridge_recipient("iMessage;-;imbridge@air", norm, sizeof(norm)) == 1);
    assert(strcmp(norm, "imbridge@air") == 0);
    assert(mb_is_bridge_recipient("SMS;-;IMBRIDGE@AIR", norm, sizeof(norm)) == 1);
    assert(strcmp(norm, "imbridge@air") == 0);
    assert(mb_is_bridge_recipient("mailto:imbridge@air", norm, sizeof(norm)) == 1);
    assert(strcmp(norm, "imbridge@air") == 0);
    assert(mb_is_bridge_recipient("imessage:IMBridge@Air", norm, sizeof(norm)) == 1);
    assert(strcmp(norm, "imbridge@air") == 0);
    assert(mb_is_bridge_recipient("sms:imbridge@air", norm, sizeof(norm)) == 1);
    assert(strcmp(norm, "imbridge@air") == 0);

    assert(mb_is_bridge_recipient("imbridge", norm, sizeof(norm)) == 0);
    assert(mb_is_bridge_recipient("alice@icloud.com", norm, sizeof(norm)) == 0);
    assert(mb_is_bridge_recipient("", norm, sizeof(norm)) == 0);
    assert(mb_is_bridge_recipient(NULL, norm, sizeof(norm)) == 0);

    char esc[256];
    assert(mb_json_escape("a\"b\\c\n中", esc, sizeof(esc)) == 0);
    assert(strcmp(esc, "a\\\"b\\\\c\\n中") == 0);

    const char *nested_json =
        "{\"meta\":{\"id\":123,\"arr\":[1,2]},\"recipient\":\"iMessage;-;imbridge@air\",\"text\":\"\\u4f60\\\"hi\\\"\"}";
    char rec[128] = {0};
    char txt[256] = {0};
    assert(mb_json_extract_string(nested_json, strlen(nested_json), "recipient", rec, sizeof(rec)) == 0);
    assert(strcmp(rec, "iMessage;-;imbridge@air") == 0);
    assert(mb_json_extract_string(nested_json, strlen(nested_json), "text", txt, sizeof(txt)) == 0);
    assert(strcmp(txt, "你\"hi\"") == 0);

    char payload[512];
    int plen = mb_build_inject_payload("imbridge@air", "收到！", payload, sizeof(payload));
    assert(plen > 0);
    assert(strstr(payload, "\"sender\":\"imbridge@air\"") != NULL);
    assert(strstr(payload, "\"text\":\"收到！\"") != NULL);
    assert(payload[plen - 1] == '\n');

    char tmpdir[] = "/tmp/imb_plist_test_XXXXXX";
    assert(mkdtemp(tmpdir) != NULL);
    char plist_path[600];
    assert(mb_build_path(plist_path, sizeof(plist_path), tmpdir, MB_NOTIFY_PLIST_FILENAME) == 0);
    assert(mb_write_notify_plist(plist_path, "IMBridge", "你 & <收到>", "imbridge@air", 1, 1700000000.5) == 0);

    FILE *fp = fopen(plist_path, "r");
    assert(fp != NULL);
    char pbuf[2048];
    size_t pr = fread(pbuf, 1, sizeof(pbuf) - 1, fp);
    fclose(fp);
    pbuf[pr] = '\0';
    assert(strstr(pbuf, "<string>你 &amp; &lt;收到&gt;</string>") != NULL);
    assert(strstr(pbuf, "<integer>1</integer>") != NULL);

    unlink(plist_path);
    rmdir(tmpdir);
}

static void test_quiet_activation_without_spam_messages(void) {
    char tmpdir[] = "/tmp/imb_quiet_test_XXXXXX";
    assert(mkdtemp(tmpdir) != NULL);

    mb_daemon_config_t cfg;
    mb_daemon_config_init(&cfg);
    snprintf(cfg.bridge_dir, sizeof(cfg.bridge_dir), "%s", tmpdir);

    capture_log_t cap;
    memset(&cap, 0, sizeof(cap));
    pthread_mutex_init(&cap.mu, NULL);
    pthread_cond_init(&cap.cv, NULL);

    mb_daemon_ctx_t ctx;
    assert(mb_daemon_ctx_init(&ctx, &cfg) == 0);
    mb_daemon_ctx_set_callbacks(&ctx, capture_deliver_cb, &cap, NULL, NULL, NULL, NULL);
    assert(mb_daemon_ctx_start_worker(&ctx) == 0);

    /* Activation must quietly set state=1 and NEVER send "hello"/"你"/"成功" or auto-push JSON */
    assert(mb_daemon_trigger_activation(&ctx, 0) == 1);
    assert(mb_daemon_trigger_activation(&ctx, 0) == 0);
    assert(mb_daemon_is_active(&ctx) == 1);
    assert(mb_read_state(ctx.state_path) == 1);

    sleep_ms(120);
    pthread_mutex_lock(&cap.mu);
    assert(cap.count == 0);
    pthread_mutex_unlock(&cap.mu);

    /* HTTP POST /trigger also activates quietly */
    mb_http_request_head_t head;
    mb_http_response_t resp;
    const char *trig_raw = "POST /trigger HTTP/1.1\r\nHost: 127.0.0.1:8788\r\nContent-Length: 0\r\n\r\n";
    assert(mb_http_parse_request_head(trig_raw, strlen(trig_raw), &head) == 1);
    mb_daemon_handle_http_request(&ctx, &head, "", 0, &resp);
    assert(resp.status_code == 200);
    assert(strstr(resp.body, "\"active\":true") != NULL);

    sleep_ms(80);
    pthread_mutex_lock(&cap.mu);
    assert(cap.count == 0);
    pthread_mutex_unlock(&cap.mu);

    /* Deactivate and verify GET /health reports active:false */
    mb_daemon_deactivate(&ctx);
    assert(mb_daemon_is_active(&ctx) == 0);
    assert(mb_read_state(ctx.state_path) == 0);

    const char *health_raw = "GET /health HTTP/1.1\r\nHost: 127.0.0.1:8788\r\n\r\n";
    assert(mb_http_parse_request_head(health_raw, strlen(health_raw), &head) == 1);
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

static void test_applications_scanner_and_reverse_resolve(void) {
    char appsdir[] = "/tmp/imb_apps_test_XXXXXX";
    assert(mkdtemp(appsdir) != NULL);

    create_mock_app(appsdir, "MobileSlideShow.app", "com.apple.mobileslideshow", "照片", "Photos");
    create_mock_app(appsdir, "MobileSMS.app", "com.apple.MobileSMS", "信息", "Messages");

    mb_app_registry_t reg;
    assert(mb_scan_applications_dir(appsdir, &reg) == 0);
    assert(reg.count == 2);

    char out_id[128] = {0};
    assert(mb_resolve_app_identifier(&reg, "MobileSlideShow", out_id, sizeof(out_id)) == 0);
    assert(strcmp(out_id, "com.apple.mobileslideshow") == 0);
    assert(mb_resolve_app_identifier(&reg, "mobileslideshow", out_id, sizeof(out_id)) == 0);
    assert(strcmp(out_id, "com.apple.mobileslideshow") == 0);
    assert(mb_resolve_app_identifier(&reg, "照片", out_id, sizeof(out_id)) == 0);
    assert(strcmp(out_id, "com.apple.mobileslideshow") == 0);
    assert(mb_resolve_app_identifier(&reg, "Photos", out_id, sizeof(out_id)) == 0);
    assert(strcmp(out_id, "com.apple.mobileslideshow") == 0);
    assert(mb_resolve_app_identifier(&reg, "com.apple.mobileslideshow", out_id, sizeof(out_id)) == 0);
    assert(strcmp(out_id, "com.apple.mobileslideshow") == 0);

    assert(mb_resolve_app_identifier(&reg, "信息", out_id, sizeof(out_id)) == 0);
    assert(strcmp(out_id, "com.apple.MobileSMS") == 0);
    assert(mb_resolve_app_identifier(&reg, "MobileSMS", out_id, sizeof(out_id)) == 0);
    assert(strcmp(out_id, "com.apple.MobileSMS") == 0);

    assert(mb_resolve_app_identifier(&reg, "NoSuchApp", out_id, sizeof(out_id)) == -1);

    char list_buf[1024] = {0};
    int ln = mb_format_app_registry_list(&reg, list_buf, sizeof(list_buf));
    assert(ln > 0);
    assert(strstr(list_buf, "照片 -> com.apple.mobileslideshow") != NULL);
    assert(strstr(list_buf, "信息 -> com.apple.MobileSMS") != NULL);

    remove_mock_app(appsdir, "MobileSlideShow.app");
    remove_mock_app(appsdir, "MobileSMS.app");
    rmdir(appsdir);
}

static void test_dual_layer_banner_plist_json_and_uplink(void) {
    char tmpdir[] = "/tmp/imb_banner_plist_XXXXXX";
    char appsdir[] = "/tmp/imb_apps_uplink_XXXXXX";
    assert(mkdtemp(tmpdir) != NULL);
    assert(mkdtemp(appsdir) != NULL);

    create_mock_app(appsdir, "MobileSlideShow.app", "com.apple.mobileslideshow", "照片", "Photos");
    create_mock_app(appsdir, "MobileSMS.app", "com.apple.MobileSMS", "信息", "Messages");
    setenv("IMBRIDGE_APPS_DIR", appsdir, 1);

    mb_banner_store_t store;
    mb_banner_store_init(&store);
    assert(approx_eq(store.banner.top_offset_ratio, 0.9));
    assert(store.banner.show_title == 0);
    assert(approx_eq(store.banner.font_size, 15.0));
    assert(store.count == 2);
    assert(strcmp(store.apps[0].app_name, "com.apple.MobileSMS") == 0);
    assert(store.apps[0].field_mask == MB_BANNER_FIELD_SHOW_TITLE);
    assert(store.apps[0].show_title == 1);
    assert(strcmp(store.apps[1].app_name, "com.apple.mobileslideshow") == 0);
    assert(store.apps[1].field_mask == MB_BANNER_FIELD_FONT_SIZE);
    assert(approx_eq(store.apps[1].font_size, 5.0));

    char plist_path[600];
    assert(mb_build_path(plist_path, sizeof(plist_path), tmpdir, MB_BANNER_PLIST_FILENAME) == 0);
    assert(mb_write_banner_plist(plist_path, &store) == 0);

    FILE *fp = fopen(plist_path, "r");
    assert(fp != NULL);
    char xml[4096];
    size_t xr = fread(xml, 1, sizeof(xml) - 1, fp);
    fclose(fp);
    xml[xr] = '\0';
    assert(strstr(xml, "<key>banner</key>") != NULL);
    assert(strstr(xml, "<key>top_offset_ratio</key>") != NULL);
    assert(strstr(xml, "<key>apps</key>") != NULL);
    assert(strstr(xml, "<key>com.apple.MobileSMS</key>") != NULL);
    assert(strstr(xml, "<key>com.apple.mobileslideshow</key>") != NULL);
    assert(strstr(xml, "<false/>") != NULL);
    assert(strstr(xml, "<true/>") != NULL);
    assert(strstr(xml, "<bool>") == NULL);

    /* Standard example banner.json side-by-side with banner.plist */
    char example_json_path[600];
    assert(mb_build_path(example_json_path, sizeof(example_json_path), tmpdir, MB_BANNER_EXAMPLE_JSON_FILE) == 0);
    assert(mb_write_banner_example_json(example_json_path) == 0);
    fp = fopen(example_json_path, "r");
    assert(fp != NULL);
    char ex_json[2048];
    size_t ejr = fread(ex_json, 1, sizeof(ex_json) - 1, fp);
    fclose(fp);
    ex_json[ejr] = '\0';
    assert(strstr(ex_json, "\"banner\"") != NULL);
    assert(strstr(ex_json, "\"top_offset_ratio\": 0.9") != NULL);
    assert(strstr(ex_json, "\"show_title\": false") != NULL);
    assert(strstr(ex_json, "\"font_size\": 15.0") != NULL);
    assert(strstr(ex_json, "\"com.apple.MobileSMS\"") != NULL);
    assert(strstr(ex_json, "\"show_title\": true") != NULL);
    assert(strstr(ex_json, "\"com.apple.mobileslideshow\"") != NULL);
    assert(strstr(ex_json, "\"font_size\": 5") != NULL);

    mb_banner_store_t loaded;
    assert(mb_read_banner_plist(plist_path, &loaded) == 0);
    assert(approx_eq(loaded.banner.top_offset_ratio, 0.9));
    assert(loaded.banner.show_title == 0);
    assert(approx_eq(loaded.banner.font_size, 15.0));
    assert(loaded.count == 2);
    assert(loaded.apps[0].field_mask == MB_BANNER_FIELD_SHOW_TITLE);
    assert(loaded.apps[0].show_title == 1);
    assert(loaded.apps[1].field_mask == MB_BANNER_FIELD_FONT_SIZE);
    assert(approx_eq(loaded.apps[1].font_size, 5.0));

    mb_app_registry_t reg;
    assert(mb_scan_applications_dir(appsdir, &reg) == 0);

    /* Example banner.json itself must be accepted cleanly by mb_apply_banner_store_json */
    char err_buf[256] = {0};
    mb_banner_store_t example_parsed;
    mb_banner_store_init(&example_parsed);
    assert(mb_apply_banner_store_json(&example_parsed, &reg, ex_json, ejr, err_buf, sizeof(err_buf)) == 0);
    assert(approx_eq(example_parsed.apps[1].font_size, 5.0));

    /* Partial fenced JSON update with app icon name resolution preserves untouched fields */
    const char *fenced =
        "```json\n"
        "{\"banner\": {\"top_offset_ratio\": 0.8}, "
        "\"apps\": {\"照片\": {\"font_size\": 12}, \"MobileSMS\": {\"font_name\": \"HelveticaNeue\"}}}\n"
        "```";
    assert(mb_apply_banner_store_json(&loaded, &reg, fenced, strlen(fenced), err_buf, sizeof(err_buf)) == 0);
    assert(approx_eq(loaded.banner.top_offset_ratio, 0.8));
    assert(loaded.banner.show_title == 0);
    assert(approx_eq(loaded.apps[0].font_size, 15.0) || loaded.apps[0].field_mask == (MB_BANNER_FIELD_SHOW_TITLE | MB_BANNER_FIELD_FONT_NAME));
    assert(loaded.apps[0].show_title == 1);
    assert(strcmp(loaded.apps[0].font_name, "HelveticaNeue") == 0);
    assert(approx_eq(loaded.apps[1].font_size, 12.0));
    assert(loaded.apps[1].field_mask == MB_BANNER_FIELD_FONT_SIZE);

    /* Invalid JSON must fail without mutating loaded */
    assert(mb_apply_banner_store_json(&loaded, &reg, "{\"banner\":{\"top_offset_ratio\": 1.5}}", 35, err_buf, sizeof(err_buf)) == -1);
    assert(approx_eq(loaded.banner.top_offset_ratio, 0.8));
    assert(mb_apply_banner_store_json(&loaded, &reg, "{\"unknown_key\": 1}", 18, err_buf, sizeof(err_buf)) == -1);

    /* Full HTTP POST /uplink flow with unified imbridge@air recipient */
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
    char req_buf[4096];

    /* 405 on GET /trigger, 404 on unknown route, 400 on empty JSON POST /uplink */
    const char *bad_method = "GET /trigger HTTP/1.1\r\nHost: localhost\r\n\r\n";
    assert(mb_http_parse_request_head(bad_method, strlen(bad_method), &head) == 1);
    mb_daemon_handle_http_request(&ctx, &head, "", 0, &resp);
    assert(resp.status_code == 405);

    const char *not_found = "GET /unknown HTTP/1.1\r\nHost: localhost\r\n\r\n";
    assert(mb_http_parse_request_head(not_found, strlen(not_found), &head) == 1);
    mb_daemon_handle_http_request(&ctx, &head, "", 0, &resp);
    assert(resp.status_code == 404);

    const char *bad_uplink = "POST /uplink HTTP/1.1\r\nContent-Length: 2\r\n\r\n{}";
    assert(mb_http_parse_request_head(bad_uplink, strlen(bad_uplink), &head) == 1);
    mb_daemon_handle_http_request(&ctx, &head, bad_uplink + head.body_offset, 2, &resp);
    assert(resp.status_code == 400);

    /* External recipient ignored */
    const char *ext_body = "{\"recipient\":\"alice@icloud.com\",\"text\":\"hi\"}";
    int rlen = snprintf(req_buf, sizeof(req_buf),
                        "POST /uplink HTTP/1.1\r\nContent-Length: %zu\r\n\r\n%s",
                        strlen(ext_body), ext_body);
    assert(mb_http_parse_request_head(req_buf, (size_t)rlen, &head) == 1);
    mb_daemon_handle_http_request(&ctx, &head, req_buf + head.body_offset, strlen(ext_body), &resp);
    assert(resp.status_code == 200);
    assert(strstr(resp.body, "\"forwarded\":false") != NULL);
    assert(strstr(resp.body, "ignored_recipient") != NULL);

    /* 1. "apps" query -> replies with scanned /Applications list */
    const char *apps_body = "{\"recipient\":\"imbridge@air\",\"text\":\"apps\"}";
    rlen = snprintf(req_buf, sizeof(req_buf),
                    "POST /uplink HTTP/1.1\r\nContent-Length: %zu\r\n\r\n%s",
                    strlen(apps_body), apps_body);
    assert(mb_http_parse_request_head(req_buf, (size_t)rlen, &head) == 1);
    mb_daemon_handle_http_request(&ctx, &head, req_buf + head.body_offset, strlen(apps_body), &resp);
    assert(resp.status_code == 200);

    /* 2. "get" query -> replies with dual-layer JSON */
    const char *get_body = "{\"recipient\":\"iMessage;-;IMBridge@Air\",\"text\":\"get\"}";
    rlen = snprintf(req_buf, sizeof(req_buf),
                    "POST /uplink HTTP/1.1\r\nContent-Length: %zu\r\n\r\n%s",
                    strlen(get_body), get_body);
    assert(mb_http_parse_request_head(req_buf, (size_t)rlen, &head) == 1);
    mb_daemon_handle_http_request(&ctx, &head, req_buf + head.body_offset, strlen(get_body), &resp);
    assert(resp.status_code == 200);

    /* 3. Dual-layer JSON with Chinese app display name ("照片") -> updates banner.plist and replies "收到！" */
    const char *upd_body =
        "{\"recipient\":\"SMS;-;imbridge@air\",\"text\":\"```json\\n{\\\"banner\\\":{\\\"top_offset_ratio\\\":0.75},\\\"apps\\\":{\\\"照片\\\":{\\\"font_size\\\":11}}}\\n```\"}";
    rlen = snprintf(req_buf, sizeof(req_buf),
                    "POST /uplink HTTP/1.1\r\nContent-Length: %zu\r\n\r\n%s",
                    strlen(upd_body), upd_body);
    assert(mb_http_parse_request_head(req_buf, (size_t)rlen, &head) == 1);
    mb_daemon_handle_http_request(&ctx, &head, req_buf + head.body_offset, strlen(upd_body), &resp);
    assert(resp.status_code == 200);

    /* 4. Invalid JSON -> replies error + current JSON (never "收到！") */
    const char *bad_body = "{\"recipient\":\"imbridge@air\",\"text\":\"{bad_json\"}";
    rlen = snprintf(req_buf, sizeof(req_buf),
                    "POST /uplink HTTP/1.1\r\nContent-Length: %zu\r\n\r\n%s",
                    strlen(bad_body), bad_body);
    assert(mb_http_parse_request_head(req_buf, (size_t)rlen, &head) == 1);
    mb_daemon_handle_http_request(&ctx, &head, req_buf + head.body_offset, strlen(bad_body), &resp);
    assert(resp.status_code == 200);

    for (int i = 0; i < 50; i++) {
        pthread_mutex_lock(&cap.mu);
        int cnt = cap.count;
        pthread_mutex_unlock(&cap.mu);
        if (cnt >= 4) break;
        sleep_ms(10);
    }

    pthread_mutex_lock(&cap.mu);
    assert(cap.count == 4);
    assert(strcmp(cap.senders[0], "imbridge@air") == 0);
    assert(strstr(cap.texts[0], "com.apple.mobileslideshow") != NULL);
    assert(strstr(cap.texts[0], "com.apple.MobileSMS") != NULL);

    assert(strcmp(cap.senders[1], "imbridge@air") == 0);
    assert(strstr(cap.texts[1], "\"banner\"") != NULL);
    assert(strstr(cap.texts[1], "\"apps\"") != NULL);
    assert(strstr(cap.texts[1], "\"top_offset_ratio\"") != NULL);

    assert(strcmp(cap.senders[2], "imbridge@air") == 0);
    assert(strcmp(cap.texts[2], "收到！") == 0);

    assert(strcmp(cap.senders[3], "imbridge@air") == 0);
    assert(strstr(cap.texts[3], "配置无效") != NULL);
    assert(strstr(cap.texts[3], "\"top_offset_ratio\"") != NULL);
    assert(strstr(cap.texts[3], "收到！") == NULL);
    pthread_mutex_unlock(&cap.mu);

    mb_banner_store_t verified;
    assert(mb_read_banner_plist(plist_path, &verified) == 0);
    assert(approx_eq(verified.banner.top_offset_ratio, 0.75));
    assert(verified.count == 2);
    assert(verified.apps[0].show_title == 1);
    assert(approx_eq(verified.apps[1].font_size, 11.0));

    mb_daemon_ctx_shutdown(&ctx);
    pthread_mutex_destroy(&cap.mu);
    unsetenv("IMBRIDGE_APPS_DIR");
    unlink(plist_path);
    unlink(example_json_path);
    rmdir(tmpdir);
    remove_mock_app(appsdir, "MobileSlideShow.app");
    remove_mock_app(appsdir, "MobileSMS.app");
    rmdir(appsdir);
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
    int plen = mb_build_inject_payload("imbridge@air", "hello", payload, sizeof(payload));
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
    test_bridge_recipient_and_json_helpers();
    test_quiet_activation_without_spam_messages();
    test_applications_scanner_and_reverse_resolve();
    test_dual_layer_banner_plist_json_and_uplink();
    test_tcp_line_delivery();
    printf("[PASS] test_daemon_core: all assertions passed.\n");
    return 0;
}
