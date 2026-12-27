#include "banner_core.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

static bool imb_banner_iequal_span(const char *a, size_t a_len, const char *b) {
    if (!a || !b) return false;
    size_t b_len = strlen(b);
    if (a_len != b_len) return false;
    for (size_t i = 0; i < a_len; i++) {
        if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) {
            return false;
        }
    }
    return true;
}

void imb_banner_config_init(imb_banner_config_t *cfg) {
    if (!cfg) {
        return;
    }
    cfg->bottom_margin = IMB_BANNER_DEFAULT_BOTTOM_MARGIN;
    cfg->keyboard_height = 0.0;
    cfg->dismiss_swipe_threshold = IMB_BANNER_DEFAULT_SWIPE_THRESHOLD;
    snprintf(cfg->app_name, sizeof(cfg->app_name), "%s", IMB_BANNER_DEFAULT_APP_NAME);
    cfg->top_offset = IMB_BANNER_DEFAULT_TOP_OFFSET;
    snprintf(cfg->font_name, sizeof(cfg->font_name), "%s", IMB_BANNER_DEFAULT_FONT_NAME);
    cfg->font_size = IMB_BANNER_DEFAULT_FONT_SIZE;
    cfg->title_font_size = IMB_BANNER_DEFAULT_TITLE_FONT_SIZE;
}

bool imb_banner_matches_app(const imb_banner_config_t *cfg, const char *section_id) {
    if (!cfg) {
        return true;
    }
    const char *p = cfg->app_name;
    while (*p && isspace((unsigned char)*p)) p++;
    size_t total_len = strlen(p);
    while (total_len > 0 && isspace((unsigned char)p[total_len - 1])) total_len--;
    if (total_len == 0 || (total_len == 1 && p[0] == '*')) {
        return true;
    }
    if (!section_id || section_id[0] == '\0') {
        return false;
    }
    const char *cur = p;
    const char *end = p + total_len;
    while (cur < end) {
        const char *comma = (const char *)memchr(cur, ',', (size_t)(end - cur));
        const char *tok_end = comma ? comma : end;
        while (cur < tok_end && isspace((unsigned char)*cur)) cur++;
        while (tok_end > cur && isspace((unsigned char)tok_end[-1])) tok_end--;
        size_t tok_len = (size_t)(tok_end - cur);
        if (tok_len > 0) {
            if ((tok_len == 1 && cur[0] == '*') || imb_banner_iequal_span(cur, tok_len, section_id)) {
                return true;
            }
        }
        if (!comma) break;
        cur = comma + 1;
    }
    return false;
}

double imb_banner_effective_margin(const imb_banner_config_t *cfg) {
    if (!cfg) {
        return IMB_BANNER_DEFAULT_BOTTOM_MARGIN;
    }
    double margin = (cfg->bottom_margin >= 0.0) ? cfg->bottom_margin : IMB_BANNER_DEFAULT_BOTTOM_MARGIN;
    double kb = (cfg->keyboard_height > 0.0) ? cfg->keyboard_height : 0.0;
    return margin + kb;
}

double imb_banner_compute_shown_y(imb_size_t container_bounds_size,
                                    double banner_height,
                                    const imb_banner_config_t *cfg) {
    double h = (banner_height > 0.0) ? banner_height : 0.0;
    if (cfg && cfg->top_offset >= 0.0) {
        double kb = (cfg->keyboard_height > 0.0) ? cfg->keyboard_height : 0.0;
        double max_y = container_bounds_size.height - h - kb;
        if (max_y < 0.0) {
            max_y = 0.0;
        }
        double y = cfg->top_offset;
        if (y < 0.0) {
            y = 0.0;
        }
        if (y > max_y) {
            y = max_y;
        }
        return y;
    }
    double effective_margin = imb_banner_effective_margin(cfg);
    double y = container_bounds_size.height - h - effective_margin;
    if (y < 0.0) {
        y = 0.0;
    }
    return y;
}

double imb_banner_compute_hidden_y_for_config(imb_size_t container_bounds_size,
                                              double banner_height,
                                              const imb_banner_config_t *cfg) {
    if (cfg && cfg->top_offset == 0.0) {
        double h = (banner_height > 0.0) ? banner_height : 0.0;
        return -h;
    }
    return imb_banner_compute_hidden_y(container_bounds_size);
}

double imb_banner_target_y_for_phase(imb_banner_phase_t phase,
                                     imb_size_t container_bounds_size,
                                     double banner_height,
                                     const imb_banner_config_t *cfg) {
    if (phase == IMB_BANNER_PHASE_DISMISSING || phase == IMB_BANNER_PHASE_IDLE) {
        return imb_banner_compute_hidden_y_for_config(container_bounds_size, banner_height, cfg);
    }
    return imb_banner_compute_shown_y(container_bounds_size, banner_height, cfg);
}

imb_rect_t imb_banner_compute_shown_frame(imb_size_t container_bounds_size,
                                          imb_size_t banner_size,
                                          const imb_banner_config_t *cfg) {
    imb_rect_t rect;
    rect.width = (banner_size.width > 0.0) ? banner_size.width : container_bounds_size.width;
    if (container_bounds_size.width > 0.0 && rect.width > container_bounds_size.width) {
        rect.width = container_bounds_size.width;
    }
    rect.height = (banner_size.height > 0.0) ? banner_size.height : 0.0;
    rect.x = (container_bounds_size.width > rect.width)
        ? (container_bounds_size.width - rect.width) * 0.5
        : 0.0;
    rect.y = imb_banner_compute_shown_y(container_bounds_size, rect.height, cfg);
    return rect;
}

double imb_banner_compute_hidden_y(imb_size_t container_bounds_size) {
    return (container_bounds_size.height > 0.0) ? container_bounds_size.height : 0.0;
}

void imb_banner_compute_transition(imb_size_t container_bounds_size,
                                   imb_size_t banner_size,
                                   const imb_banner_config_t *cfg,
                                   bool presenting,
                                   double *out_start_y,
                                   double *out_end_y) {
    double hidden_y = imb_banner_compute_hidden_y_for_config(container_bounds_size, banner_size.height, cfg);
    double shown_y = imb_banner_compute_shown_y(container_bounds_size, banner_size.height, cfg);
    if (presenting) {
        if (out_start_y) *out_start_y = hidden_y;
        if (out_end_y) *out_end_y = shown_y;
    } else {
        if (out_start_y) *out_start_y = shown_y;
        if (out_end_y) *out_end_y = hidden_y;
    }
}

imb_rect_t imb_banner_remap_top_frame_to_bottom(imb_rect_t proposed,
                                                imb_size_t container_size,
                                                const imb_banner_config_t *cfg) {
    imb_rect_t out = proposed;
    if (container_size.height <= 0.0 || proposed.height <= 0.0) {
        return out;
    }
    if (cfg && cfg->top_offset == 0.0) {
        return out;
    }
    double shown_y = imb_banner_compute_shown_y(container_size, proposed.height, cfg);
    double hidden_y = imb_banner_compute_hidden_y_for_config(container_size, proposed.height, cfg);
    if (proposed.y < 0.0) {
        out.y = hidden_y;
    } else if (proposed.y <= 20.0) {
        out.y = shown_y;
    } else if (proposed.y < shown_y - proposed.height * 0.5) {
        if (proposed.y < container_size.height * 0.5 && shown_y >= container_size.height * 0.5) {
            out.y = shown_y;
        } else {
            out.y = hidden_y;
        }
    }
    return out;
}

bool imb_banner_next_icon_is_on(uint64_t *seq) {
    if (!seq) {
        return false;
    }
    uint64_t idx = (*seq)++;
    return (idx % 2ULL) == 1ULL;
}

double imb_banner_keyboard_overlap_height(imb_rect_t container_bounds,
                                          imb_rect_t keyboard_frame_in_container,
                                          bool is_showing) {
    if (!is_showing || container_bounds.height <= 0.0 || keyboard_frame_in_container.height <= 0.0) {
        return 0.0;
    }
    double c_top = container_bounds.y;
    double c_bottom = container_bounds.y + container_bounds.height;
    double k_top = keyboard_frame_in_container.y;
    double k_bottom = keyboard_frame_in_container.y + keyboard_frame_in_container.height;

    double overlap_top = (k_top > c_top) ? k_top : c_top;
    double overlap_bottom = (k_bottom < c_bottom) ? k_bottom : c_bottom;
    if (overlap_bottom <= overlap_top) {
        return 0.0;
    }
    return overlap_bottom - overlap_top;
}

bool imb_banner_should_dismiss_for_pan(double translation_y,
                                       double velocity_y,
                                       double threshold) {
    double safe_threshold = (threshold > 0.0) ? threshold : IMB_BANNER_DEFAULT_SWIPE_THRESHOLD;
    if (translation_y <= 0.0) {
        /* Bottom banner: upward swipe must NEVER dismiss */
        return false;
    }
    if (translation_y >= safe_threshold) {
        return true;
    }
    if (velocity_y >= IMB_BANNER_DEFAULT_FLICK_VELOCITY && translation_y > 4.0) {
        return true;
    }
    return false;
}

double imb_banner_clamp_drag_y(double shown_y, double translation_y) {
    if (translation_y < 0.0) {
        /* Slight upward rubber-band resistance above resting position */
        return shown_y + translation_y * 0.25;
    }
    return shown_y + translation_y;
}

bool imb_banner_queue_init(imb_banner_queue_t *q) {
    if (!q) {
        return false;
    }
    memset(q, 0, sizeof(*q));
    return true;
}

void imb_banner_queue_clear(imb_banner_queue_t *q) {
    if (!q) {
        return;
    }
    q->head = 0;
    q->tail = 0;
    q->count = 0;
    q->is_presenting = false;
    q->next_eligible_ms = 0;
}

size_t imb_banner_queue_pending_count(const imb_banner_queue_t *q) {
    return q ? q->count : 0;
}

bool imb_banner_queue_enqueue(imb_banner_queue_t *q,
                              const char *title,
                              const char *message,
                              double delay_ms) {
    if (!q || !message || message[0] == '\0') {
        return false;
    }
    if (q->count >= IMB_BANNER_QUEUE_CAPACITY) {
        return false;
    }
    imb_banner_item_t *slot = &q->items[q->tail];
    memset(slot, 0, sizeof(*slot));
    const char *safe_title = (title && title[0] != '\0') ? title : "bot@local";
    snprintf(slot->title, sizeof(slot->title), "%s", safe_title);
    snprintf(slot->message, sizeof(slot->message), "%s", message);
    slot->delay_ms = (delay_ms >= 0.0) ? delay_ms : 0.0;

    q->tail = (q->tail + 1) % IMB_BANNER_QUEUE_CAPACITY;
    q->count++;
    return true;
}

int imb_banner_queue_enqueue_sequence(imb_banner_queue_t *q,
                                      const char *title,
                                      const char **messages,
                                      size_t count,
                                      double interval_ms) {
    if (!q || !messages || count == 0) {
        return 0;
    }
    int added = 0;
    for (size_t i = 0; i < count; i++) {
        if (!messages[i] || messages[i][0] == '\0') {
            continue;
        }
        double d = (i == 0) ? 0.0 : interval_ms;
        if (imb_banner_queue_enqueue(q, title, messages[i], d)) {
            added++;
        } else {
            break;
        }
    }
    return added;
}

bool imb_banner_queue_on_ready_to_present(imb_banner_queue_t *q,
                                          uint64_t now_ms,
                                          imb_banner_item_t *out_item) {
    if (!q || q->is_presenting || q->count == 0) {
        return false;
    }
    if (now_ms < q->next_eligible_ms) {
        return false;
    }
    imb_banner_item_t item = q->items[q->head];
    q->head = (q->head + 1) % IMB_BANNER_QUEUE_CAPACITY;
    q->count--;
    q->is_presenting = true;
    if (out_item) {
        *out_item = item;
    }
    return true;
}

void imb_banner_queue_on_dismissed(imb_banner_queue_t *q,
                                   uint64_t now_ms,
                                   uint64_t cooldown_ms) {
    if (!q) {
        return;
    }
    q->is_presenting = false;
    q->next_eligible_ms = now_ms + cooldown_ms;
}
