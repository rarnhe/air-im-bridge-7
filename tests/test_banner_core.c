#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../src/tweak/banner_core.h"

static bool approx_eq(double a, double b) {
    return fabs(a - b) < 1e-6;
}

static void test_ipad_portrait_and_landscape_layout(void) {
    imb_banner_config_t cfg;
    imb_banner_config_init(&cfg);
    assert(approx_eq(cfg.bottom_margin, 24.0));
    assert(approx_eq(cfg.keyboard_height, 0.0));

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
    int added = imb_banner_queue_enqueue_sequence(&q, "bot@local", seq, 3, 1200.0);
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

int main(void) {
    test_ipad_portrait_and_landscape_layout();
    test_entrance_and_dismissal_transitions();
    test_keyboard_avoidance();
    test_swipe_down_gesture_threshold();
    test_sequential_queue_hello_ni_chenggong();
    printf("[PASS] test_banner_core: all assertions passed.\n");
    return 0;
}
