#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

#include "../src/imessage/message_core.h"

static void test_account_activation_state_machine(void) {
    imb_account_raw_state_t raw;
    imb_account_effective_state_t eff;

    /* Case 1: iPad Air without Apple ID, bridge OFF -> remains unauthenticated */
    raw.bridge_enabled = false;
    raw.orig_connected = false;
    raw.orig_active = false;
    raw.orig_reg_status = 0;
    raw.orig_login_status = 0;
    imb_eval_account_state(&raw, &eff);
    assert(eff.is_connected == false);
    assert(eff.is_active == false);
    assert(eff.registration_status == 0);
    assert(eff.login_status == 0);
    assert(eff.can_send_imessage == false);
    assert(eff.bypass_login_wizard == false);

    /* Case 2: iPad Air without Apple ID, bridge ON -> spoofed active/registered/logged-in */
    raw.bridge_enabled = true;
    imb_eval_account_state(&raw, &eff);
    assert(eff.is_connected == true);
    assert(eff.is_active == true);
    assert(eff.registration_status == 5);
    assert(eff.login_status == 4);
    assert(eff.can_send_imessage == true);
    assert(eff.bypass_login_wizard == true);

    /* Case 3: Native Apple ID already logged in, bridge OFF -> preserved */
    raw.bridge_enabled = false;
    raw.orig_connected = true;
    raw.orig_active = true;
    raw.orig_reg_status = 5;
    raw.orig_login_status = 4;
    imb_eval_account_state(&raw, &eff);
    assert(eff.is_connected == true);
    assert(eff.is_active == true);
    assert(eff.registration_status == 5);
    assert(eff.login_status == 4);
    assert(eff.can_send_imessage == true);
    assert(eff.bypass_login_wizard == false);

    /* Capability spoofing checks */
    assert(imb_should_spoof_capability(true, "iMessage") == true);
    assert(imb_should_spoof_capability(true, "Chat") == true);
    assert(imb_should_spoof_capability(true, "FaceTimeAudio") == false);
    assert(imb_should_spoof_capability(false, "iMessage") == false);
}

static void test_bridge_handle_and_outgoing_routing(void) {
    assert(imb_is_bridge_handle("imbridge@air") == true);
    assert(imb_is_bridge_handle("IMBridge@Air") == true);
    assert(imb_is_bridge_handle("IMBRIDGE@AIR") == true);
    assert(imb_is_bridge_handle("  ImBridge@Air  ") == true);
    assert(imb_is_bridge_handle("iMessage;-;imbridge@air") == true);
    assert(imb_is_bridge_handle("SMS;-;IMBRIDGE@AIR") == true);
    assert(imb_is_bridge_handle("mailto:imbridge@air") == true);
    assert(imb_is_bridge_handle("imessage:IMBridge@Air") == true);
    assert(imb_is_bridge_handle("sms:imbridge@air") == true);
    assert(imb_is_bridge_handle("iMessage;-;mailto:imbridge@air") == true);

    assert(imb_is_bridge_handle("imbridge") == false);
    assert(imb_is_bridge_handle("com.apple.mobilesms") == false);
    assert(imb_is_bridge_handle("friend@icloud.com") == false);
    assert(imb_is_bridge_handle("+15551234567") == false);
    assert(imb_is_bridge_handle("") == false);
    assert(imb_is_bridge_handle(NULL) == false);

    /* Intercept when bridge enabled + imbridge@air + non-empty text */
    assert(imb_should_intercept_outgoing(true, "imbridge@air", NULL, "hello") == true);
    assert(imb_should_intercept_outgoing(true, NULL, "iMessage;-;IMBridge@Air", "ping") == true);
    assert(imb_should_intercept_outgoing(true, "SMS;-;imbridge@air", NULL, "ping") == true);

    /* Pass through normal recipients */
    assert(imb_should_intercept_outgoing(true, "friend@icloud.com", "iMessage;-;friend@icloud.com", "hello") == false);
    /* Pass through when bridge disabled */
    assert(imb_should_intercept_outgoing(false, "imbridge@air", "iMessage;-;imbridge@air", "hello") == false);
    /* Do not intercept empty message */
    assert(imb_should_intercept_outgoing(true, "imbridge@air", NULL, "") == false);
}

static void test_uplink_json_and_http_post(void) {
    char json[1024];
    int n = imb_build_uplink_json("imbridge@air", "你好 \"imagent\"\nline2\\end", "GUID-123", json, sizeof(json));
    assert(n > 0);
    assert(strstr(json, "\"recipient\":\"imbridge@air\"") != NULL);
    assert(strstr(json, "\\\"imagent\\\"\\nline2\\\\end") != NULL);
    assert(strstr(json, "你好") != NULL);
    assert(strstr(json, "\"guid\":\"GUID-123\"") != NULL);

    char http[2048];
    int hn = imb_build_http_post("127.0.0.1", 8788, "/uplink", json, http, sizeof(http));
    assert(hn > 0);
    assert(strncmp(http, "POST /uplink HTTP/1.1\r\n", 23) == 0);
    assert(strstr(http, "Host: 127.0.0.1:8788\r\n") != NULL);
    assert(strstr(http, "Content-Type: application/json\r\n") != NULL);
    char cl_hdr[64];
    snprintf(cl_hdr, sizeof(cl_hdr), "Content-Length: %zu\r\n", strlen(json));
    assert(strstr(http, cl_hdr) != NULL);
    assert(strstr(http, "\r\n\r\n") != NULL);
}

static void test_downlink_json_parsing_and_fz_message_spec(void) {
    imb_fz_message_spec_t spec;

    /* 1. Standard raw JSON */
    const char *raw1 = "{\"sender\":\"imbridge@air\",\"text\":\"hello\"}\n";
    assert(imb_parse_downlink_payload(raw1, strlen(raw1), &spec) == 0);
    assert(imb_validate_fz_message_spec(&spec) == true);
    assert(strcmp(spec.sender, "imbridge@air") == 0);
    assert(strcmp(spec.text, "hello") == 0);
    assert(strlen(spec.guid) == 36);
    assert((spec.flags & IMB_FZ_FLAG_FROM_ME) == 0);
    assert((spec.flags & IMB_FZ_FLAG_FINISHED) != 0);

    /* 2. Chinese UTF-8 & unicode escape sequences (\u4f60 -> 你, \u6210\u529f -> 成功) */
    const char *raw2 = "{\"sender\":\"imbridge@air\",\"text\":\"\\u4f60 \\u6210\\u529f\"}";
    assert(imb_parse_downlink_payload(raw2, strlen(raw2), &spec) == 0);
    assert(imb_validate_fz_message_spec(&spec) == true);
    assert(strcmp(spec.text, "你 成功") == 0);

    /* 3. HTTP-wrapped JSON payload */
    const char *raw3 =
        "POST / HTTP/1.1\r\n"
        "Host: 127.0.0.1:8789\r\n"
        "Content-Type: application/json\r\n"
        "Content-Length: 43\r\n"
        "\r\n"
        "{\"sender\":\"imbridge@air\",\"text\":\"成功\"}";
    assert(imb_parse_downlink_payload(raw3, strlen(raw3), &spec) == 0);
    assert(imb_validate_fz_message_spec(&spec) == true);
    assert(strcmp(spec.text, "成功") == 0);

    /* 4. Reject missing or empty text */
    const char *bad1 = "{\"sender\":\"imbridge@air\",\"text\":\"\"}";
    assert(imb_parse_downlink_payload(bad1, strlen(bad1), &spec) != 0);
    const char *bad2 = "{\"sender\":\"imbridge@air\"}";
    assert(imb_parse_downlink_payload(bad2, strlen(bad2), &spec) != 0);

    /* 5. Reject fromMe flag on incoming spec */
    assert(imb_prepare_fz_message_spec("imbridge@air", "ok", "ABC-123", 1700000000.0, &spec) == 0);
    assert(imb_validate_fz_message_spec(&spec) == true);
    spec.flags |= IMB_FZ_FLAG_FROM_ME;
    assert(imb_validate_fz_message_spec(&spec) == false);
}

static void test_env_and_state_file(void) {
    char tmpdir[] = "/tmp/imb_msg_test_XXXXXX";
    assert(mkdtemp(tmpdir) != NULL);
    setenv("IMBRIDGE_DIR", tmpdir, 1);
    setenv("IMBRIDGE_PORT", "18788", 1);
    setenv("IMBRIDGE_INJECT_PORT", "18789", 1);

    assert(strcmp(imb_get_bridge_dir(), tmpdir) == 0);
    assert(imb_get_daemon_port() == 18788);
    assert(imb_get_inject_port() == 18789);
    assert(imb_read_bridge_state_from_dir(NULL) == 0);

    char state_path[512];
    snprintf(state_path, sizeof(state_path), "%s/state", tmpdir);
    FILE *fp = fopen(state_path, "w");
    assert(fp != NULL);
    fprintf(fp, "1\n");
    fclose(fp);
    assert(imb_read_bridge_state_from_dir(NULL) == 1);

    fp = fopen(state_path, "w");
    assert(fp != NULL);
    fprintf(fp, "0\n");
    fclose(fp);
    assert(imb_read_bridge_state_from_dir(NULL) == 0);

    unlink(state_path);
    rmdir(tmpdir);
    unsetenv("IMBRIDGE_DIR");
    unsetenv("IMBRIDGE_PORT");
    unsetenv("IMBRIDGE_INJECT_PORT");
}

static void test_reachability_and_outgoing_account_policy(void) {
    /* iMessage/Madrid vs FaceTime/SMS/Alloy/GameCenter service filtering */
    assert(imb_is_imessage_service_name("com.apple.madrid") == true);
    assert(imb_is_imessage_service_name("iMessage") == true);
    assert(imb_is_imessage_service_name(NULL) == true);
    assert(imb_is_imessage_service_name("") == true);
    assert(imb_is_imessage_service_name("com.apple.ess") == false);
    assert(imb_is_imessage_service_name("FaceTime") == false);
    assert(imb_is_imessage_service_name("SMS") == false);
    assert(imb_is_imessage_service_name("com.apple.private.alloy.photostream") == false);
    assert(imb_is_imessage_service_name("GameCenter") == false);

    /* Local virtual handle detection */
    assert(imb_is_local_virtual_handle("imbridge@air") == true);
    assert(imb_is_local_virtual_handle("IMBridge@Air") == true);
    assert(imb_is_local_virtual_handle("iMessage;-;imbridge@air") == true);
    assert(imb_is_local_virtual_handle("SMS;-;IMBridge@Air") == true);
    assert(imb_is_local_virtual_handle("mailto:imbridge@air") == true);
    assert(imb_is_local_virtual_handle("alice@local") == true);
    assert(imb_is_local_virtual_handle("local:assistant") == true);
    assert(imb_is_local_virtual_handle("@local") == false);
    assert(imb_is_local_virtual_handle("friend@icloud.com") == false);

    /* Account-aware outgoing interception */
    assert(imb_should_intercept_outgoing_for_account(false, false, "imbridge@air", NULL, "hi") == false);
    assert(imb_should_intercept_outgoing_for_account(true, false, "imbridge@air", NULL, "") == false);
    assert(imb_should_intercept_outgoing_for_account(true, true, "imbridge@air", NULL, "hi") == true);
    assert(imb_should_intercept_outgoing_for_account(true, true, "iMessage;-;IMBridge@Air", NULL, "hi") == true);
    assert(imb_should_intercept_outgoing_for_account(true, true, "friend@icloud.com", NULL, "hi") == false);
    /* No real Apple ID logged in -> intercept any virtual recipient locally instead of failing */
    assert(imb_should_intercept_outgoing_for_account(true, false, "friend@icloud.com", NULL, "hi") == true);

    /* Outgoing delivered FZMessage flags preserve existing bits */
    uint64_t f = imb_compute_outgoing_delivered_flags(1ULL << 15);
    assert((f & (1ULL << 15)) != 0);
    assert((f & IMB_FZ_FLAG_FINISHED) != 0);
    assert((f & IMB_FZ_FLAG_DELIVERED) != 0);
    assert((f & IMB_FZ_FLAG_FROM_ME) != 0);
}

int main(void) {
    test_account_activation_state_machine();
    test_bridge_handle_and_outgoing_routing();
    test_reachability_and_outgoing_account_policy();
    test_uplink_json_and_http_post();
    test_downlink_json_parsing_and_fz_message_spec();
    test_env_and_state_file();
    printf("[PASS] test_message_core: all assertions passed.\n");
    return 0;
}
