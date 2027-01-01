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

static void test_env_and_state_file(void) {
    char tmpdir[] = "/tmp/imb_msg_test_XXXXXX";
    assert(mkdtemp(tmpdir) != NULL);
    setenv("AIRIMESSAGE7_DIR", tmpdir, 1);

    assert(strcmp(imb_get_bridge_dir(), tmpdir) == 0);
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
    unsetenv("AIRIMESSAGE7_DIR");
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

    /* Account-aware outgoing interception */
    assert(imb_should_intercept_outgoing_for_account(false, false, "config@airbanner7", NULL, "hi") == false);
    assert(imb_should_intercept_outgoing_for_account(true, false, "config@airbanner7", NULL, "") == false);
    assert(imb_should_intercept_outgoing_for_account(true, true, "config@airbanner7", NULL, "hi") == true);
    assert(imb_should_intercept_outgoing_for_account(true, true, "iMessage;-;Config@AirVoice7", NULL, "hi") == true);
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

#include "typing_core.h"

static void test_typing_callback_sequence(void) {
    // Replay the five nested sends, then exercise possible callbacks before 750 ms.
    const char *chats[] = {"iMessage;-;config@airbanner7", "iMessage;-;airimessage7@air"};
    for (unsigned c = 0; c < 2; ++c) {
        TypingState s = {0};
        unsigned ticket = typing_begin(&s);
        for (unsigned hook = 1; hook < 5; ++hook) assert(typing_begin(&s) == ticket);
        assert(typing_same_chat(false, chats[c], chats[c]));
        assert(!typing_same_chat(false, chats[c], chats[1-c]));
        assert(!typing_same_chat(false, NULL, NULL));
        assert(!typing_same_chat(false, "", ""));
        assert(typing_same_chat(true, NULL, NULL));
        assert(typing_classify(true, false, true, true, false, false, true) == TypingIgnoreEcho);
        assert(typing_classify(true, false, false, true, true, false, true) == TypingIgnoreEcho);
        assert(typing_classify(true, true, false, true, false, false, true) == TypingIgnoreEcho);
        assert(typing_classify(true, false, false, true, false, false, false) == TypingIgnoreStatus);
        assert(typing_classify(true, false, false, false, false, false, true) == TypingIgnoreStatus);
        assert(typing_classify(true, false, false, true, false, true, true) == TypingIgnoreStatus);
        assert(typing_classify(false, false, false, true, false, false, true) == TypingIgnoreUnrelated);
        assert(typing_move(&s, ticket, TypingWaiting, TypingChecking));
        assert(typing_move(&s, ticket, TypingChecking, TypingLayer));
        assert(typing_classify(true, false, false, true, false, false, true) == TypingPeerMessage);
    }
}

static void test_typing(void) {
    TypingState s = {0};
    unsigned first = typing_begin(&s);
    assert(first == typing_begin(&s)); // nested IMChat and ChatKit hooks coalesce
    assert(typing_move(&s, first, TypingWaiting, TypingChecking));
    assert(!typing_move(&s, first, TypingWaiting, TypingChecking));
    assert(typing_move(&s, first, TypingChecking, TypingIdle));
    unsigned second = typing_begin(&s);
    assert(!typing_move(&s, first, TypingWaiting, TypingChecking));
    assert(typing_move(&s, second, TypingWaiting, TypingChecking));
    assert(typing_move(&s, second, TypingChecking, TypingLayer));
    assert(typing_move(&s, second, TypingLayer, TypingShrinking));
    assert(typing_move(&s, second, TypingShrinking, TypingIdle));
    unsigned third = typing_begin(&s);
    assert(typing_move(&s, third, TypingWaiting, TypingChecking));
    assert(typing_move(&s, third, TypingChecking, TypingCell));
    assert(!typing_move(&s, second, TypingCell, TypingShrinking));
    assert(typing_move(&s, third, TypingCell, TypingShrinking));
    assert(typing_move(&s, third, TypingShrinking, TypingIdle));
    for (unsigned i = 0; i < 1500; ++i)
        assert(typing_duration_ns(i) == 3000000000LL + 1000000LL * i);
}

int main(void) {
    test_typing_callback_sequence();
    test_typing();
    test_account_activation_state_machine();
    assert(!strcmp(imb_config_account("iMessage;-;mailto:Config@AirVoice7", 45), "config@airvoice7"));
    assert(!strcmp(imb_config_account("config@airbanner7", 45), "config@airbanner7"));
    assert(!imb_config_account("config@airbanner7", 43));
    assert(!imb_config_account("group;+;config@airvoice7", 45));
    assert(!imb_config_account("config@airvoice7.other", 45));
    assert(!imb_config_account("airimessage7@air", 45));
    assert(!imb_config_account("friend@local", 45));
    test_reachability_and_outgoing_account_policy();
    test_env_and_state_file();
    printf("[PASS] test_message_core: all assertions passed.\n");
    return 0;
}
