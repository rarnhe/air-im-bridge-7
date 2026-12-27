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
    assert(approx_eq(cfg.top_offset, IMB_BANNER_DEFAULT_TOP_OFFSET));
    assert(approx_eq(cfg.font_size, IMB_BANNER_DEFAULT_FONT_SIZE));
    assert(approx_eq(cfg.title_font_size, IMB_BANNER_DEFAULT_TITLE_FONT_SIZE));
    assert(strcmp(cfg.font_name, IMB_BANNER_DEFAULT_FONT_NAME) == 0);
    cfg.top_offset = -1.0;

    /* iPad Air Portrait: container bounds = 768 x 1024, banner = 768 x 66 */
    imb_size_t portrait = {768.0, 1024.0};
    imb_size_t banner_p = {768.0, 66.0};
    imb_rect_t frame_p = imb_banner_compute_shown_frame(portrait, banner_p, &cfg);
    assert(approx_eq(frame_p.x, 0.0));
    assert(approx_eq(frame_p.width, 768.0));
    assert(approx_eq(frame_p.height, 66.0));
    /* 1024 - 66 - 24 = 934 */
    assert(approx_eq(frame_p.y, 934.0));

    /* iPad Air Landscape: container bounds = 1024 x 768, banner = 560 x 66 */
    imb_size_t landscape = {1024.0, 768.0};
    imb_size_t banner_l = {560.0, 66.0};
    imb_rect_t frame_l = imb_banner_compute_shown_frame(landscape, banner_l, &cfg);
    assert(approx_eq(frame_l.x, (1024.0 - 560.0) * 0.5));
    assert(approx_eq(frame_l.width, 560.0));
    /* 768 - 66 - 24 = 678 */
    assert(approx_eq(frame_l.y, 678.0));
}

static void test_entrance_and_dismissal_transitions(void) {
    imb_banner_config_t cfg;
    imb_banner_config_init(&cfg);
    cfg.top_offset = -1.0;

    imb_size_t portrait = {768.0, 1024.0};
    imb_size_t banner = {768.0, 66.0};
    double start_y = 0.0, end_y = 0.0;

    /* Slide in from below bottom edge (1024 -> 934) */
    imb_banner_compute_transition(portrait, banner, &cfg, true, &start_y, &end_y);
    assert(approx_eq(start_y, 1024.0));
    assert(approx_eq(end_y, 934.0));

    /* Slide out downward off bottom edge (934 -> 1024) */
    imb_banner_compute_transition(portrait, banner, &cfg, false, &start_y, &end_y);
    assert(approx_eq(start_y, 934.0));
    assert(approx_eq(end_y, 1024.0));

    /* Phase target y prevents layoutSubviews from snapping back during dismiss */
    assert(approx_eq(imb_banner_target_y_for_phase(IMB_BANNER_PHASE_PRESENTING, portrait, 66.0, &cfg), 934.0));
    assert(approx_eq(imb_banner_target_y_for_phase(IMB_BANNER_PHASE_SHOWN, portrait, 66.0, &cfg), 934.0));
    assert(approx_eq(imb_banner_target_y_for_phase(IMB_BANNER_PHASE_DISMISSING, portrait, 66.0, &cfg), 1024.0));
    assert(approx_eq(imb_banner_target_y_for_phase(IMB_BANNER_PHASE_IDLE, portrait, 66.0, &cfg), 1024.0));
}

static void test_keyboard_avoidance(void) {
    imb_banner_config_t cfg;
    imb_banner_config_init(&cfg);
    cfg.top_offset = -1.0;

    imb_rect_t container = {0.0, 0.0, 768.0, 1024.0};
    imb_rect_t kb_portrait = {0.0, 760.0, 768.0, 264.0}; /* 264pt keyboard at bottom */

    double overlap = imb_banner_keyboard_overlap_height(container, kb_portrait, true);
    assert(approx_eq(overlap, 264.0));
    cfg.keyboard_height = overlap;

    imb_size_t c_size = {768.0, 1024.0};
    double shown_y = imb_banner_compute_shown_y(c_size, 66.0, &cfg);
    /* 1024 - 66 - (24 + 264) = 670 */
    assert(approx_eq(shown_y, 670.0));

    /* Keyboard dismissed */
    cfg.keyboard_height = imb_banner_keyboard_overlap_height(container, kb_portrait, false);
    assert(approx_eq(cfg.keyboard_height, 0.0));
    shown_y = imb_banner_compute_shown_y(c_size, 66.0, &cfg);
    assert(approx_eq(shown_y, 934.0));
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
    assert(approx_eq(imb_banner_clamp_drag_y(934.0, 20.0), 954.0));
    assert(approx_eq(imb_banner_clamp_drag_y(934.0, -20.0), 929.0));
}

static void test_sequential_queue_hello_ni_chenggong(void) {
    imb_banner_queue_t q;
    assert(imb_banner_queue_init(&q) == true);

    const char *seq[3] = {"hello", "你", "成功"};
    int added = imb_banner_queue_enqueue_sequence(&q, "com.apple.mobilesms-banner", seq, 3, 1200.0);
    assert(added == 3);
    assert(imb_banner_queue_pending_count(&q) == 3);

    imb_banner_item_t item;
    /* Step 1: "hello" pops immediately */
    assert(imb_banner_queue_on_ready_to_present(&q, 1000, &item) == true);
    assert(strcmp(item.message, "hello") == 0);
    assert(q.is_presenting == true);
    assert(imb_banner_queue_pending_count(&q) == 2);

    /* While "hello" is visible, "你" must NOT overlap/swallow it */
    assert(imb_banner_queue_on_ready_to_present(&q, 1500, &item) == false);
    assert(imb_banner_queue_pending_count(&q) == 2);

    /* Dismiss "hello" at t=2200 with 180ms cooldown */
    imb_banner_queue_on_dismissed(&q, 2200, 180);
    assert(q.is_presenting == false);
    /* Still within cooldown at t=2300 */
    assert(imb_banner_queue_on_ready_to_present(&q, 2300, &item) == false);

    /* Step 2: "你" pops at t=2380 */
    assert(imb_banner_queue_on_ready_to_present(&q, 2380, &item) == true);
    assert(strcmp(item.message, "你") == 0);
    assert(imb_banner_queue_pending_count(&q) == 1);

    /* Dismiss "你" at t=3600 */
    imb_banner_queue_on_dismissed(&q, 3600, 180);

    /* Step 3: "成功" pops at t=3800 */
    assert(imb_banner_queue_on_ready_to_present(&q, 3800, &item) == true);
    assert(strcmp(item.message, "成功") == 0);
    assert(imb_banner_queue_pending_count(&q) == 0);

    imb_banner_queue_on_dismissed(&q, 5000, 180);
    assert(imb_banner_queue_on_ready_to_present(&q, 5500, &item) == false);
}

static void test_remap_top_frame_to_bottom(void) {
    imb_banner_config_t cfg;
    imb_banner_config_init(&cfg);
    cfg.top_offset = -1.0;

    /* 1. iPad Air Portrait: 768 x 1024, banner 768 x 68 */
    imb_size_t portrait = {768.0, 1024.0};
    imb_rect_t hidden_top_p = {0.0, -68.0, 768.0, 68.0};
    imb_rect_t remapped_enter_p = imb_banner_remap_top_frame_to_bottom(hidden_top_p, portrait, &cfg);
    assert(approx_eq(remapped_enter_p.x, 0.0));
    assert(approx_eq(remapped_enter_p.y, 1024.0));
    assert(approx_eq(remapped_enter_p.width, 768.0));
    assert(approx_eq(remapped_enter_p.height, 68.0));

    imb_rect_t shown_top_p = {0.0, 0.0, 768.0, 68.0};
    imb_rect_t remapped_shown_p = imb_banner_remap_top_frame_to_bottom(shown_top_p, portrait, &cfg);
    /* 1024 - 68 - 24 = 932 */
    assert(approx_eq(remapped_shown_p.x, 0.0));
    assert(approx_eq(remapped_shown_p.y, 932.0));
    assert(approx_eq(remapped_shown_p.width, 768.0));
    assert(approx_eq(remapped_shown_p.height, 68.0));

    /* Idempotency when already at bottom (shown and hidden) */
    imb_rect_t idem_shown_p = imb_banner_remap_top_frame_to_bottom(remapped_shown_p, portrait, &cfg);
    assert(approx_eq(idem_shown_p.y, 932.0));
    imb_rect_t idem_hidden_p = imb_banner_remap_top_frame_to_bottom(remapped_enter_p, portrait, &cfg);
    assert(approx_eq(idem_hidden_p.y, 1024.0));
    /* Relative hidden offset CGRectOffset(shown, 0, -h) -> containerH */
    imb_rect_t rel_hidden_p = {0.0, 932.0 - 68.0, 768.0, 68.0};
    assert(approx_eq(imb_banner_remap_top_frame_to_bottom(rel_hidden_p, portrait, &cfg).y, 1024.0));

    /* 2. iPad Air Landscape: 1024 x 768, centered banner 560 x 68 */
    imb_size_t landscape = {1024.0, 768.0};
    imb_rect_t hidden_top_l = {232.0, -68.0, 560.0, 68.0};
    imb_rect_t remapped_enter_l = imb_banner_remap_top_frame_to_bottom(hidden_top_l, landscape, &cfg);
    assert(approx_eq(remapped_enter_l.x, 232.0));
    assert(approx_eq(remapped_enter_l.y, 768.0));

    imb_rect_t shown_top_l = {232.0, 0.0, 560.0, 68.0};
    imb_rect_t remapped_shown_l = imb_banner_remap_top_frame_to_bottom(shown_top_l, landscape, &cfg);
    /* 768 - 68 - 24 = 676 */
    assert(approx_eq(remapped_shown_l.x, 232.0));
    assert(approx_eq(remapped_shown_l.y, 676.0));
    assert(approx_eq(imb_banner_remap_top_frame_to_bottom(remapped_shown_l, landscape, &cfg).y, 676.0));
    imb_rect_t rel_hidden_l = {232.0, 676.0 - 68.0, 560.0, 68.0};
    assert(approx_eq(imb_banner_remap_top_frame_to_bottom(rel_hidden_l, landscape, &cfg).y, 768.0));

    /* 3. Keyboard avoidance + idempotency + relative hidden offset */
    cfg.keyboard_height = 264.0;
    imb_rect_t remapped_kb_p = imb_banner_remap_top_frame_to_bottom(shown_top_p, portrait, &cfg);
    /* 1024 - 68 - (24 + 264) = 668 */
    assert(approx_eq(remapped_kb_p.y, 668.0));
    assert(approx_eq(imb_banner_remap_top_frame_to_bottom(remapped_kb_p, portrait, &cfg).y, 668.0));
    imb_rect_t rel_hidden_kb_p = {0.0, 668.0 - 68.0, 768.0, 68.0};
    assert(approx_eq(imb_banner_remap_top_frame_to_bottom(rel_hidden_kb_p, portrait, &cfg).y, 1024.0));

    cfg.keyboard_height = 352.0;
    imb_rect_t remapped_kb_l = imb_banner_remap_top_frame_to_bottom(shown_top_l, landscape, &cfg);
    /* 768 - 68 - (24 + 352) = 324 (< 384 half height, still idempotent) */
    assert(approx_eq(remapped_kb_l.y, 324.0));
    assert(approx_eq(imb_banner_remap_top_frame_to_bottom(remapped_kb_l, landscape, &cfg).y, 324.0));
}

static void test_top_offset_and_centered_text_rect(void) {
    imb_banner_config_t cfg;
    imb_banner_config_init(&cfg);
    imb_size_t portrait = {768.0, 1024.0};
    imb_size_t landscape = {1024.0, 768.0};
    imb_size_t banner = {768.0, 68.0};

    /* Default top_offset = 900.0 */
    assert(approx_eq(imb_banner_compute_shown_y(portrait, 68.0, &cfg), 900.0));
    /* Landscape height 768 -> clamped to 768 - 68 = 700.0 */
    assert(approx_eq(imb_banner_compute_shown_y(landscape, 68.0, &cfg), 700.0));
    /* Keyboard 264 -> clamped to 1024 - 68 - 264 = 692.0 */
    cfg.keyboard_height = 264.0;
    assert(approx_eq(imb_banner_compute_shown_y(portrait, 68.0, &cfg), 692.0));
    cfg.keyboard_height = 0.0;

    /* top_offset = 0.0 preserves top edge (y=0) and top hidden state (-h) */
    cfg.top_offset = 0.0;
    assert(approx_eq(imb_banner_compute_shown_y(portrait, 68.0, &cfg), 0.0));
    double s_y = 0.0, e_y = 0.0;
    imb_banner_compute_transition(portrait, banner, &cfg, true, &s_y, &e_y);
    assert(approx_eq(s_y, -68.0) && approx_eq(e_y, 0.0));
    imb_rect_t top_hidden = {0.0, -68.0, 768.0, 68.0};
    assert(approx_eq(imb_banner_remap_top_frame_to_bottom(top_hidden, portrait, &cfg).y, -68.0));

    /* Mid-screen top_offset = 400.0 slides from bottom (1024) and handles relative hidden 400-68 */
    cfg.top_offset = 400.0;
    assert(approx_eq(imb_banner_compute_shown_y(portrait, 68.0, &cfg), 400.0));
    imb_rect_t top_shown = {0.0, 0.0, 768.0, 68.0};
    assert(approx_eq(imb_banner_remap_top_frame_to_bottom(top_shown, portrait, &cfg).y, 400.0));
    assert(approx_eq(imb_banner_remap_top_frame_to_bottom(top_hidden, portrait, &cfg).y, 1024.0));
    imb_rect_t mid_rel_hidden = {0.0, 400.0 - 68.0, 768.0, 68.0};
    assert(approx_eq(imb_banner_remap_top_frame_to_bottom(mid_rel_hidden, portrait, &cfg).y, 1024.0));
    imb_rect_t mid_shown = {0.0, 400.0, 768.0, 68.0};
    assert(approx_eq(imb_banner_remap_top_frame_to_bottom(mid_shown, portrait, &cfg).y, 400.0));

    /* Very large top_offset clamps to container_height - h */
    cfg.top_offset = 2000.0;
    assert(approx_eq(imb_banner_compute_shown_y(portrait, 68.0, &cfg), 956.0));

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

static void test_app_name_and_multi_app_store(void) {
    imb_banner_config_t cfg;
    imb_banner_config_init(&cfg);
    assert(strcmp(cfg.app_name, "com.apple.MobileSMS") == 0);
    assert(cfg.show_title == false);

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

    /* Multi-app store lookup + unconfigured app passthrough */
    imb_banner_store_t store;
    imb_banner_store_init_defaults(&store);
    assert(store.count == 2);

    const imb_banner_app_rule_t *sms = imb_banner_store_find(&store, "com.apple.mobilesms");
    assert(sms != NULL);
    assert(approx_eq(sms->top_offset, 900.0));
    assert(sms->show_title == false);
    assert(approx_eq(sms->font_size, 15.0));

    const imb_banner_app_rule_t *photos = imb_banner_store_find(&store, "com.apple.mobileslideshow");
    assert(photos != NULL);
    assert(approx_eq(photos->top_offset, 700.0));
    assert(photos->show_title == true);
    assert(approx_eq(photos->font_size, 13.0));

    assert(imb_banner_store_find(&store, "com.apple.mobilemail") == NULL);

    imb_banner_config_apply_rule(&cfg, photos);
    assert(strcmp(cfg.app_name, "com.apple.mobileslideshow") == 0);
    assert(approx_eq(cfg.top_offset, 700.0));
    assert(cfg.show_title == true);
    assert(approx_eq(cfg.font_size, 13.0));
}

int main(void) {
    test_ipad_portrait_and_landscape_layout();
    test_entrance_and_dismissal_transitions();
    test_keyboard_avoidance();
    test_swipe_down_gesture_threshold();
    test_sequential_queue_hello_ni_chenggong();
    test_remap_top_frame_to_bottom();
    test_top_offset_and_centered_text_rect();
    test_app_name_and_multi_app_store();
    printf("[PASS] test_banner_core: all assertions passed.\n");
    return 0;
}
