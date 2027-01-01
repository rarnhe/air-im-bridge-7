#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../src/springboard/banner_core.h"

static bool approx_eq(double a, double b) {
    return fabs(a - b) < 1e-6;
}

static void test_ipad_portrait_and_landscape_layout(void) {
    imb_banner_config_t cfg;
    imb_banner_config_init(&cfg);
    assert(approx_eq(cfg.bottom_margin, 24.0));
    assert(approx_eq(cfg.keyboard_height, 0.0));
    assert(approx_eq(cfg.top_offset_ratio, IMB_BANNER_DEFAULT_TOP_OFFSET_RATIO));
    assert(approx_eq(cfg.font_size, IMB_BANNER_DEFAULT_FONT_SIZE));
    assert(approx_eq(cfg.title_font_size, IMB_BANNER_DEFAULT_TITLE_FONT_SIZE));
    assert(strcmp(cfg.font_name, IMB_BANNER_DEFAULT_FONT_NAME) == 0);
    cfg.top_offset_ratio = 1.0;

    /* iPad Air Portrait: container bounds = 768 x 1024, banner = 768 x 66 */
    imb_size_t portrait = {768.0, 1024.0};
    imb_size_t banner_p = {768.0, 66.0};
    imb_rect_t frame_p = imb_banner_compute_shown_frame(portrait, banner_p, &cfg);
    assert(approx_eq(frame_p.x, 0.0));
    assert(approx_eq(frame_p.width, 768.0));
    assert(approx_eq(frame_p.height, 66.0));
    /* usable_h = 1024 - 66 = 958; 1.0 * 958 = 958 */
    assert(approx_eq(frame_p.y, 958.0));

    /* iPad Air Landscape: container bounds = 1024 x 768, banner = 560 x 66 */
    imb_size_t landscape = {1024.0, 768.0};
    imb_size_t banner_l = {560.0, 66.0};
    imb_rect_t frame_l = imb_banner_compute_shown_frame(landscape, banner_l, &cfg);
    assert(approx_eq(frame_l.x, (1024.0 - 560.0) * 0.5));
    assert(approx_eq(frame_l.width, 560.0));
    /* usable_h = 768 - 66 = 702; 1.0 * 702 = 702 */
    assert(approx_eq(frame_l.y, 702.0));
}

static void test_entrance_and_dismissal_transitions(void) {
    imb_banner_config_t cfg;
    imb_banner_config_init(&cfg);
    cfg.top_offset_ratio = 0.9;

    imb_size_t portrait = {768.0, 1024.0};
    imb_size_t banner = {768.0, 66.0};
    double start_y = 0.0, end_y = 0.0;
    /* usable_h = 1024 - 66 = 958; 0.9 * 958 = 862.2 */
    double expected_shown = 0.9 * (1024.0 - 66.0);

    /* Slide in from below bottom edge (1024 -> 862.2) */
    imb_banner_compute_transition(portrait, banner, &cfg, true, &start_y, &end_y);
    assert(approx_eq(start_y, 1024.0));
    assert(approx_eq(end_y, expected_shown));

    /* Slide out downward off bottom edge (862.2 -> 1024) */
    imb_banner_compute_transition(portrait, banner, &cfg, false, &start_y, &end_y);
    assert(approx_eq(start_y, expected_shown));
    assert(approx_eq(end_y, 1024.0));

    /* Phase target y prevents layoutSubviews from snapping back during dismiss */
    assert(approx_eq(imb_banner_target_y_for_phase(IMB_BANNER_PHASE_PRESENTING, portrait, 66.0, &cfg), expected_shown));
    assert(approx_eq(imb_banner_target_y_for_phase(IMB_BANNER_PHASE_SHOWN, portrait, 66.0, &cfg), expected_shown));
    assert(approx_eq(imb_banner_target_y_for_phase(IMB_BANNER_PHASE_DISMISSING, portrait, 66.0, &cfg), 1024.0));
    assert(approx_eq(imb_banner_target_y_for_phase(IMB_BANNER_PHASE_IDLE, portrait, 66.0, &cfg), 1024.0));
}

static void test_keyboard_avoidance(void) {
    imb_banner_config_t cfg;
    imb_banner_config_init(&cfg);
    cfg.top_offset_ratio = 0.9;

    imb_rect_t container = {0.0, 0.0, 768.0, 1024.0};
    imb_rect_t kb_portrait = {0.0, 760.0, 768.0, 264.0}; /* 264pt keyboard at bottom */

    double overlap = imb_banner_keyboard_overlap_height(container, kb_portrait, true);
    assert(approx_eq(overlap, 264.0));
    cfg.keyboard_height = overlap;

    imb_size_t c_size = {768.0, 1024.0};
    double shown_y = imb_banner_compute_shown_y(c_size, 66.0, &cfg);
    /* usable_h = 1024 - 66 - 264 = 694; 0.9 * 694 = 624.6 */
    assert(approx_eq(shown_y, 0.9 * 694.0));

    /* Keyboard dismissed */
    cfg.keyboard_height = imb_banner_keyboard_overlap_height(container, kb_portrait, false);
    assert(approx_eq(cfg.keyboard_height, 0.0));
    shown_y = imb_banner_compute_shown_y(c_size, 66.0, &cfg);
    assert(approx_eq(shown_y, 0.9 * 958.0));
}

static void test_swipe_down_gesture_threshold(void) {
    /* Upward swipe (negative translation.y) must NOT dismiss */
    assert(imb_banner_should_dismiss_for_pan(-35.0, -500.0, 20.0) == false);
    assert(imb_banner_should_dismiss_for_pan(0.0, 0.0, 20.0) == false);

    /* Small downward nudge below threshold & low velocity -> snap back */
    assert(imb_banner_should_dismiss_for_pan(10.0, 50.0, 20.0) == false);

    /* Downward swipe >= threshold -> dismiss */
    assert(imb_banner_should_dismiss_for_pan(24.0, 100.0, 20.0) == true);

    /* Fast downward flick (> 4pt and velocity >= 300) -> dismiss */
    assert(imb_banner_should_dismiss_for_pan(8.0, 350.0, 20.0) == true);

    /* Drag clamping */
    assert(approx_eq(imb_banner_clamp_drag_y(860.4, 20.0), 880.4));
    assert(approx_eq(imb_banner_clamp_drag_y(860.4, -20.0), 855.4));
}

static void test_sequential_queue(void) {
    imb_banner_queue_t q;
    assert(imb_banner_queue_init(&q) == true);

    const char *seq[3] = {"alpha", "beta", "gamma"};
    int added = imb_banner_queue_enqueue_sequence(&q, "airimessage7@air", seq, 3, 1200.0);
    assert(added == 3);
    assert(imb_banner_queue_pending_count(&q) == 3);

    imb_banner_item_t item;
    assert(imb_banner_queue_on_ready_to_present(&q, 1000, &item) == true);
    assert(strcmp(item.title, "airimessage7@air") == 0);
    assert(strcmp(item.message, "alpha") == 0);
    assert(q.is_presenting == true);
    assert(imb_banner_queue_pending_count(&q) == 2);

    assert(imb_banner_queue_on_ready_to_present(&q, 1500, &item) == false);
    assert(imb_banner_queue_pending_count(&q) == 2);

    imb_banner_queue_on_dismissed(&q, 2200, 180);
    assert(q.is_presenting == false);
    assert(imb_banner_queue_on_ready_to_present(&q, 2300, &item) == false);

    assert(imb_banner_queue_on_ready_to_present(&q, 2380, &item) == true);
    assert(strcmp(item.message, "beta") == 0);
    assert(imb_banner_queue_pending_count(&q) == 1);

    imb_banner_queue_on_dismissed(&q, 3600, 180);

    assert(imb_banner_queue_on_ready_to_present(&q, 3800, &item) == true);
    assert(strcmp(item.message, "gamma") == 0);
    assert(imb_banner_queue_pending_count(&q) == 0);

    imb_banner_queue_on_dismissed(&q, 5000, 180);
    assert(imb_banner_queue_on_ready_to_present(&q, 5500, &item) == false);
}

static void test_remap_top_frame_to_bottom(void) {
    imb_banner_config_t cfg;
    imb_banner_config_init(&cfg);
    cfg.top_offset_ratio = 0.9;

    /* 1. iPad Air Portrait: 768 x 1024, banner 768 x 68 -> usable_h = 956, shown = 860.4 */
    imb_size_t portrait = {768.0, 1024.0};
    double p_shown = 0.9 * (1024.0 - 68.0);
    imb_rect_t hidden_top_p = {0.0, -68.0, 768.0, 68.0};
    imb_rect_t remapped_enter_p = imb_banner_remap_top_frame_to_bottom(hidden_top_p, portrait, &cfg);
    assert(approx_eq(remapped_enter_p.x, 0.0));
    assert(approx_eq(remapped_enter_p.y, 1024.0));
    assert(approx_eq(remapped_enter_p.width, 768.0));
    assert(approx_eq(remapped_enter_p.height, 68.0));

    imb_rect_t shown_top_p = {0.0, 0.0, 768.0, 68.0};
    imb_rect_t remapped_shown_p = imb_banner_remap_top_frame_to_bottom(shown_top_p, portrait, &cfg);
    assert(approx_eq(remapped_shown_p.x, 0.0));
    assert(approx_eq(remapped_shown_p.y, p_shown));
    assert(approx_eq(remapped_shown_p.width, 768.0));
    assert(approx_eq(remapped_shown_p.height, 68.0));

    /* Idempotency when already at bottom (shown and hidden) */
    imb_rect_t idem_shown_p = imb_banner_remap_top_frame_to_bottom(remapped_shown_p, portrait, &cfg);
    assert(approx_eq(idem_shown_p.y, p_shown));
    imb_rect_t idem_hidden_p = imb_banner_remap_top_frame_to_bottom(remapped_enter_p, portrait, &cfg);
    assert(approx_eq(idem_hidden_p.y, 1024.0));
    /* Relative hidden offset CGRectOffset(shown, 0, -h) -> containerH */
    imb_rect_t rel_hidden_p = {0.0, p_shown - 68.0, 768.0, 68.0};
    assert(approx_eq(imb_banner_remap_top_frame_to_bottom(rel_hidden_p, portrait, &cfg).y, 1024.0));

    /* 2. iPad Air Landscape: 1024 x 768, centered banner 560 x 68 -> usable_h = 700, shown = 630 */
    imb_size_t landscape = {1024.0, 768.0};
    double l_shown = 0.9 * (768.0 - 68.0);
    imb_rect_t hidden_top_l = {232.0, -68.0, 560.0, 68.0};
    imb_rect_t remapped_enter_l = imb_banner_remap_top_frame_to_bottom(hidden_top_l, landscape, &cfg);
    assert(approx_eq(remapped_enter_l.x, 232.0));
    assert(approx_eq(remapped_enter_l.y, 768.0));

    imb_rect_t shown_top_l = {232.0, 0.0, 560.0, 68.0};
    imb_rect_t remapped_shown_l = imb_banner_remap_top_frame_to_bottom(shown_top_l, landscape, &cfg);
    assert(approx_eq(remapped_shown_l.x, 232.0));
    assert(approx_eq(remapped_shown_l.y, l_shown));
    assert(approx_eq(imb_banner_remap_top_frame_to_bottom(remapped_shown_l, landscape, &cfg).y, l_shown));
    imb_rect_t rel_hidden_l = {232.0, l_shown - 68.0, 560.0, 68.0};
    assert(approx_eq(imb_banner_remap_top_frame_to_bottom(rel_hidden_l, landscape, &cfg).y, 768.0));

    /* 3. Keyboard avoidance + idempotency + relative hidden offset */
    cfg.keyboard_height = 264.0;
    double kb_p_shown = 0.9 * (1024.0 - 68.0 - 264.0);
    imb_rect_t remapped_kb_p = imb_banner_remap_top_frame_to_bottom(shown_top_p, portrait, &cfg);
    assert(approx_eq(remapped_kb_p.y, kb_p_shown));
    assert(approx_eq(imb_banner_remap_top_frame_to_bottom(remapped_kb_p, portrait, &cfg).y, kb_p_shown));
    imb_rect_t rel_hidden_kb_p = {0.0, kb_p_shown - 68.0, 768.0, 68.0};
    assert(approx_eq(imb_banner_remap_top_frame_to_bottom(rel_hidden_kb_p, portrait, &cfg).y, 1024.0));

    cfg.keyboard_height = 352.0;
    double kb_l_shown = 0.9 * (768.0 - 68.0 - 352.0);
    imb_rect_t remapped_kb_l = imb_banner_remap_top_frame_to_bottom(shown_top_l, landscape, &cfg);
    assert(approx_eq(remapped_kb_l.y, kb_l_shown));
    assert(approx_eq(imb_banner_remap_top_frame_to_bottom(remapped_kb_l, landscape, &cfg).y, kb_l_shown));
}

static void test_top_offset_ratio_and_centered_text_rect(void) {
    imb_banner_config_t cfg;
    imb_banner_config_init(&cfg);
    imb_size_t portrait = {768.0, 1024.0};
    imb_size_t landscape = {1024.0, 768.0};
    imb_size_t banner = {768.0, 68.0};

    /* Default top_offset_ratio = 0.9 */
    /* Portrait: 0.9 * (1024 - 68) = 860.4 */
    assert(approx_eq(imb_banner_compute_shown_y(portrait, 68.0, &cfg), 860.4));
    /* Landscape: 0.9 * (768 - 68) = 630.0 */
    assert(approx_eq(imb_banner_compute_shown_y(landscape, 68.0, &cfg), 630.0));
    /* Keyboard 264 in portrait: 0.9 * (1024 - 68 - 264) = 622.8 */
    cfg.keyboard_height = 264.0;
    assert(approx_eq(imb_banner_compute_shown_y(portrait, 68.0, &cfg), 622.8));
    cfg.keyboard_height = 0.0;

    /* top_offset_ratio = 0.0 preserves top edge (y=0) and top hidden state (-h) */
    cfg.top_offset_ratio = 0.0;
    assert(approx_eq(imb_banner_compute_shown_y(portrait, 68.0, &cfg), 0.0));
    assert(approx_eq(imb_banner_compute_shown_y(landscape, 68.0, &cfg), 0.0));
    double s_y = 0.0, e_y = 0.0;
    imb_banner_compute_transition(portrait, banner, &cfg, true, &s_y, &e_y);
    assert(approx_eq(s_y, -68.0) && approx_eq(e_y, 0.0));
    imb_rect_t top_hidden = {0.0, -68.0, 768.0, 68.0};
    assert(approx_eq(imb_banner_remap_top_frame_to_bottom(top_hidden, portrait, &cfg).y, -68.0));

    /* Mid-screen top_offset_ratio = 0.5 slides from bottom (1024) */
    cfg.top_offset_ratio = 0.5;
    assert(approx_eq(imb_banner_compute_shown_y(portrait, 68.0, &cfg), 0.5 * 956.0));
    assert(approx_eq(imb_banner_compute_shown_y(landscape, 68.0, &cfg), 0.5 * 700.0));
    imb_rect_t top_shown = {0.0, 0.0, 768.0, 68.0};
    assert(approx_eq(imb_banner_remap_top_frame_to_bottom(top_shown, portrait, &cfg).y, 478.0));
    assert(approx_eq(imb_banner_remap_top_frame_to_bottom(top_hidden, portrait, &cfg).y, 1024.0));
    imb_rect_t mid_rel_hidden = {0.0, 478.0 - 68.0, 768.0, 68.0};
    assert(approx_eq(imb_banner_remap_top_frame_to_bottom(mid_rel_hidden, portrait, &cfg).y, 1024.0));
    imb_rect_t mid_shown = {0.0, 478.0, 768.0, 68.0};
    assert(approx_eq(imb_banner_remap_top_frame_to_bottom(mid_shown, portrait, &cfg).y, 478.0));

    /* top_offset_ratio = 1.0 places banner flush at bottom usable_h */
    cfg.top_offset_ratio = 1.0;
    assert(approx_eq(imb_banner_compute_shown_y(portrait, 68.0, &cfg), 956.0));
    assert(approx_eq(imb_banner_compute_shown_y(landscape, 68.0, &cfg), 700.0));

    /* Out-of-range ratios clamp cleanly to [0.0, 1.0] */
    cfg.top_offset_ratio = 1.8;
    assert(approx_eq(imb_banner_compute_shown_y(portrait, 68.0, &cfg), 956.0));
    cfg.top_offset_ratio = -0.3;
    assert(approx_eq(imb_banner_compute_shown_y(portrait, 68.0, &cfg), 0.0));
    imb_banner_compute_transition(portrait, banner, &cfg, true, &s_y, &e_y);
    assert(approx_eq(s_y, -68.0) && approx_eq(e_y, 0.0));

    /* Centered text rect when show_title == false vs show_title == true */
    imb_size_t b_size = {560.0, 68.0};
    imb_rect_t no_title_rect = imb_banner_compute_centered_text_rect(b_size, 24.0, 16.0, false);
    assert(approx_eq(no_title_rect.x, 16.0));
    assert(approx_eq(no_title_rect.width, 528.0));
    assert(approx_eq(no_title_rect.height, 24.0));
    assert(approx_eq(no_title_rect.y, 22.0)); /* (68 - 24) / 2 */

    imb_rect_t with_title_rect = imb_banner_compute_centered_text_rect(b_size, 24.0, 16.0, true);
    assert(approx_eq(with_title_rect.x, 16.0));
    assert(approx_eq(with_title_rect.y, 0.0));
    assert(approx_eq(with_title_rect.width, 528.0));
    assert(approx_eq(with_title_rect.height, 68.0));
}

static void test_two_layer_banner_defaults_and_apps_inheritance(void) {
    imb_banner_config_t cfg;
    imb_banner_config_init(&cfg);
    assert(strcmp(cfg.app_name, "com.apple.MobileSMS") == 0);
    assert(cfg.show_title == false);
    assert(approx_eq(cfg.top_offset_ratio, 0.9));

    assert(imb_banner_matches_app(&cfg, "com.apple.MobileSMS") == true);
    assert(imb_banner_matches_app(&cfg, "com.apple.mobilesms") == true);
    assert(imb_banner_matches_app(&cfg, "com.apple.mobilemail") == false);
    assert(imb_banner_matches_app(&cfg, NULL) == false);
    assert(imb_banner_matches_app(&cfg, "") == false);

    /* Wildcards "" and "*" match every app */
    cfg.app_name[0] = '\0';
    assert(imb_banner_matches_app(&cfg, "com.apple.mobilemail") == true);
    snprintf(cfg.app_name, sizeof(cfg.app_name), "*");
    assert(imb_banner_matches_app(&cfg, "com.apple.mobilemail") == true);

    /* Default two-layer store: banner defaults + MobileSMS (show_title=true) + mobileslideshow (font_size=5.0) */
    imb_banner_store_t store;
    imb_banner_store_init_defaults(&store);
    assert(approx_eq(store.banner.top_offset_ratio, 0.9));
    assert(store.banner.show_title == false);
    assert(approx_eq(store.banner.font_size, 15.0));
    assert(store.count == 2);

    /* com.apple.MobileSMS: only overrides show_title=true; inherits top_offset_ratio=0.9 & font_size=15.0 */
    imb_banner_config_t resolved_sms;
    assert(imb_banner_store_resolve(&store, "com.apple.mobilesms", &resolved_sms) == true);
    assert(strcmp(resolved_sms.app_name, "com.apple.MobileSMS") == 0);
    assert(approx_eq(resolved_sms.top_offset_ratio, 0.9));
    assert(resolved_sms.show_title == true);
    assert(approx_eq(resolved_sms.font_size, 15.0));

    /* com.apple.mobileslideshow: only overrides font_size=5.0; inherits top_offset_ratio=0.9 & show_title=false */
    imb_banner_config_t resolved_photos;
    assert(imb_banner_store_resolve(&store, "com.apple.mobileslideshow", &resolved_photos) == true);
    assert(strcmp(resolved_photos.app_name, "com.apple.mobileslideshow") == 0);
    assert(approx_eq(resolved_photos.top_offset_ratio, 0.9));
    assert(resolved_photos.show_title == false);
    assert(approx_eq(resolved_photos.font_size, 5.0));

    /* Unconfigured app returns false -> keeps native system banner */
    imb_banner_config_t resolved_mail;
    assert(imb_banner_store_resolve(&store, "com.apple.mobilemail", &resolved_mail) == false);

    /* Updating global banner defaults automatically propagates to non-overridden fields */
    store.banner.top_offset_ratio = 0.75;
    store.banner.font_size = 18.0;
    snprintf(store.banner.font_name, sizeof(store.banner.font_name), "HelveticaNeue");
    assert(imb_banner_store_resolve(&store, "com.apple.MobileSMS", &resolved_sms) == true);
    assert(approx_eq(resolved_sms.top_offset_ratio, 0.75));
    assert(resolved_sms.show_title == true); /* still overridden */
    assert(approx_eq(resolved_sms.font_size, 18.0)); /* inherited */
    assert(strcmp(resolved_sms.font_name, "HelveticaNeue") == 0);

    assert(imb_banner_store_resolve(&store, "com.apple.mobileslideshow", &resolved_photos) == true);
    assert(approx_eq(resolved_photos.top_offset_ratio, 0.75)); /* inherited */
    assert(resolved_photos.show_title == false); /* inherited */
    assert(approx_eq(resolved_photos.font_size, 5.0)); /* still overridden */
    assert(strcmp(resolved_photos.font_name, "HelveticaNeue") == 0);

    /* Wildcard "*" override merges with banner defaults for otherwise unconfigured apps */
    snprintf(store.apps[2].app_name, sizeof(store.apps[2].app_name), "*");
    store.apps[2].field_mask = IMB_BANNER_FIELD_TOP_OFFSET_RATIO;
    store.apps[2].top_offset_ratio = 0.85;
    store.count = 3;
    assert(imb_banner_store_resolve(&store, "com.apple.mobilemail", &resolved_mail) == true);
    assert(approx_eq(resolved_mail.top_offset_ratio, 0.85));
    assert(resolved_mail.show_title == false);
    assert(approx_eq(resolved_mail.font_size, 18.0));
}

static void test_imessage_alert_suppression(void) {
    /* Positive cases: Chinese & English iMessage / FaceTime / Apple ID password/code/verify/sign-in/activation alerts */
    assert(imb_should_suppress_imessage_alert("输入 iMessage 密码", "请输入“user@icloud.com”的密码") == true);
    assert(imb_should_suppress_imessage_alert("iMessage", "请输入您的 Apple ID 密码以登录") == true);
    assert(imb_should_suppress_imessage_alert("需要 Apple ID 代码", "输入发送给您其他设备的验证码") == true);
    assert(imb_should_suppress_imessage_alert("FaceTime 激活", "无法激活 FaceTime，请验证账户") == true);
    assert(imb_should_suppress_imessage_alert("Sign In to iMessage", "Enter the password for your Apple ID.") == true);
    assert(imb_should_suppress_imessage_alert("Apple ID Verification", "Enter verification code sent to your device.") == true);
    assert(imb_should_suppress_imessage_alert("iMessage Activation", "Could not sign in. Please check your network.") == true);
    assert(imb_should_suppress_imessage_alert("AppleID", "Please verify your account") == true);

    /* Negative cases: must NEVER suppress unrelated system alerts */
    assert(imb_should_suppress_imessage_alert("电池电量不足", "还剩 20% 电量") == false);
    assert(imb_should_suppress_imessage_alert("Low Battery", "10% of battery remaining") == false);
    assert(imb_should_suppress_imessage_alert("输入 Wi-Fi 密码", "请输入网络“Home”的密码") == false);
    assert(imb_should_suppress_imessage_alert("Enter Password", "Enter the password for Wi-Fi network Corp") == false);
    assert(imb_should_suppress_imessage_alert("软件更新", "iOS 7.1.2 已准备好安装") == false);
    assert(imb_should_suppress_imessage_alert("iCloud 备份", "此 iPad 已有两周未备份") == false);
    assert(imb_should_suppress_imessage_alert("Apple ID", "设置已更新") == false);
    assert(imb_should_suppress_imessage_alert(NULL, NULL) == false);
    assert(imb_should_suppress_imessage_alert("", "") == false);
}

int main(void) {
    test_ipad_portrait_and_landscape_layout();
    test_entrance_and_dismissal_transitions();
    test_keyboard_avoidance();
    test_swipe_down_gesture_threshold();
    test_sequential_queue();
    test_remap_top_frame_to_bottom();
    test_top_offset_ratio_and_centered_text_rect();
    test_two_layer_banner_defaults_and_apps_inheritance();
    test_imessage_alert_suppression();
    printf("[PASS] test_banner_core: all assertions passed.\n");
    return 0;
}
