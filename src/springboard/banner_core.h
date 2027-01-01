#ifndef AIRIMESSAGE7_BANNER_CORE_H
#define AIRIMESSAGE7_BANNER_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define IMB_BANNER_DEFAULT_BOTTOM_MARGIN 24.0
#define IMB_BANNER_DEFAULT_APP_NAME "com.apple.MobileSMS"
#define IMB_BANNER_DEFAULT_TOP_OFFSET_RATIO 0.9
#define IMB_BANNER_DEFAULT_SHOW_TITLE false
#define IMB_BANNER_DEFAULT_FONT_NAME ""
#define IMB_BANNER_DEFAULT_FONT_SIZE 15.0
#define IMB_BANNER_DEFAULT_TITLE_FONT_SIZE 16.0
#define IMB_BANNER_DEFAULT_SWIPE_THRESHOLD 20.0
#define IMB_BANNER_DEFAULT_FLICK_VELOCITY 300.0
#define IMB_BANNER_QUEUE_CAPACITY 32
#define IMB_BANNER_MAX_APPS 32

#define IMB_BANNER_FIELD_TOP_OFFSET_RATIO (1U << 0)
#define IMB_BANNER_FIELD_SHOW_TITLE       (1U << 1)
#define IMB_BANNER_FIELD_FONT_SIZE        (1U << 2)
#define IMB_BANNER_FIELD_FONT_NAME        (1U << 3)

typedef struct {
    double width;
    double height;
} imb_size_t;

typedef struct {
    double x;
    double y;
    double width;
    double height;
} imb_rect_t;

typedef struct {
    double bottom_margin;
    double keyboard_height;
    double dismiss_swipe_threshold;
    char app_name[128];
    double top_offset_ratio;
    bool show_title;
    char font_name[64];
    double font_size;
    double title_font_size;
} imb_banner_config_t;

typedef struct {
    double top_offset_ratio;
    bool show_title;
    double font_size;
    char font_name[64];
} imb_banner_defaults_t;

typedef struct {
    char app_name[128];
    unsigned int field_mask;
    double top_offset_ratio;
    bool show_title;
    double font_size;
    char font_name[64];
} imb_banner_app_override_t;

typedef struct {
    imb_banner_defaults_t banner;
    imb_banner_app_override_t apps[IMB_BANNER_MAX_APPS];
    size_t count;
} imb_banner_store_t;

typedef struct {
    char title[128];
    char message[1024];
    double delay_ms;
} imb_banner_item_t;

typedef struct {
    imb_banner_item_t items[IMB_BANNER_QUEUE_CAPACITY];
    size_t head;
    size_t tail;
    size_t count;
    bool is_presenting;
    uint64_t next_eligible_ms;
} imb_banner_queue_t;

typedef enum {
    IMB_BANNER_PHASE_IDLE = 0,
    IMB_BANNER_PHASE_PRESENTING = 1,
    IMB_BANNER_PHASE_SHOWN = 2,
    IMB_BANNER_PHASE_DISMISSING = 3
} imb_banner_phase_t;

/* Default config & two-layer multi-app store */
void imb_banner_defaults_init(imb_banner_defaults_t *defaults);
void imb_banner_config_init(imb_banner_config_t *cfg);
double imb_banner_effective_margin(const imb_banner_config_t *cfg);
bool imb_banner_matches_app(const imb_banner_config_t *cfg, const char *section_id);
void imb_banner_store_init_defaults(imb_banner_store_t *store);
const imb_banner_app_override_t *imb_banner_store_find(const imb_banner_store_t *store, const char *section_id);
bool imb_banner_store_resolve(const imb_banner_store_t *store,
                              const char *section_id,
                              imb_banner_config_t *out_cfg);

/* Layout & animation coordinate calculations (uses container bounds, not UIScreen) */
double imb_banner_compute_shown_y(imb_size_t container_bounds_size,
                                    double banner_height,
                                    const imb_banner_config_t *cfg);
double imb_banner_target_y_for_phase(imb_banner_phase_t phase,
                                     imb_size_t container_bounds_size,
                                     double banner_height,
                                     const imb_banner_config_t *cfg);
imb_rect_t imb_banner_compute_shown_frame(imb_size_t container_bounds_size,
                                          imb_size_t banner_size,
                                          const imb_banner_config_t *cfg);
double imb_banner_compute_hidden_y(imb_size_t container_bounds_size);
double imb_banner_compute_hidden_y_for_config(imb_size_t container_bounds_size,
                                              double banner_height,
                                              const imb_banner_config_t *cfg);
void imb_banner_compute_transition(imb_size_t container_bounds_size,
                                   imb_size_t banner_size,
                                   const imb_banner_config_t *cfg,
                                   bool presenting,
                                   double *out_start_y,
                                   double *out_end_y);
imb_rect_t imb_banner_remap_top_frame_to_bottom(imb_rect_t proposed,
                                                imb_size_t container_size,
                                                const imb_banner_config_t *cfg);
imb_rect_t imb_banner_compute_centered_text_rect(imb_size_t banner_size,
                                                 double content_height,
                                                 double horizontal_padding,
                                                 bool show_title);

/* Keyboard overlap calculation */
double imb_banner_keyboard_overlap_height(imb_rect_t container_bounds,
                                          imb_rect_t keyboard_frame_in_container,
                                          bool is_showing);

/* Swipe-down-to-dismiss gesture logic (translation.y > 0) */
bool imb_banner_should_dismiss_for_pan(double translation_y,
                                       double velocity_y,
                                       double threshold);
double imb_banner_clamp_drag_y(double shown_y, double translation_y);

/* Sequential presentation queue ("hello" -> "你" -> "成功") */
bool imb_banner_queue_init(imb_banner_queue_t *q);
void imb_banner_queue_clear(imb_banner_queue_t *q);
size_t imb_banner_queue_pending_count(const imb_banner_queue_t *q);
bool imb_banner_queue_enqueue(imb_banner_queue_t *q,
                              const char *title,
                              const char *message,
                              double delay_ms);
int imb_banner_queue_enqueue_sequence(imb_banner_queue_t *q,
                                      const char *title,
                                      const char **messages,
                                      size_t count,
                                      double interval_ms);
bool imb_banner_queue_on_ready_to_present(imb_banner_queue_t *q,
                                          uint64_t now_ms,
                                          imb_banner_item_t *out_item);
void imb_banner_queue_on_dismissed(imb_banner_queue_t *q,
                                   uint64_t now_ms,
                                   uint64_t cooldown_ms);

/* iMessage / Apple ID password & verification alert suppression */
bool imb_should_suppress_imessage_alert(const char *header, const char *message);

#ifdef __cplusplus
}
#endif

#endif /* AIRIMESSAGE7_BANNER_CORE_H */
