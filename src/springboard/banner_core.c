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

static double imb_banner_clamp_ratio(double ratio) {
    if (!(ratio >= 0.0)) {
        return (ratio < 0.0) ? 0.0 : IMB_BANNER_DEFAULT_TOP_OFFSET_RATIO;
    }
    if (ratio > 1.0) {
        return 1.0;
    }
    return ratio;
}

void imb_banner_defaults_init(imb_banner_defaults_t *defaults) {
    if (!defaults) {
        return;
    }
    memset(defaults, 0, sizeof(*defaults));
    defaults->top_offset_ratio = IMB_BANNER_DEFAULT_TOP_OFFSET_RATIO;
    defaults->show_title = IMB_BANNER_DEFAULT_SHOW_TITLE;
    defaults->font_size = IMB_BANNER_DEFAULT_FONT_SIZE;
    defaults->font_name[0] = '\0';
}

void imb_banner_config_init(imb_banner_config_t *cfg) {
    if (!cfg) {
        return;
    }
    memset(cfg, 0, sizeof(*cfg));
    cfg->bottom_margin = IMB_BANNER_DEFAULT_BOTTOM_MARGIN;
    cfg->keyboard_height = 0.0;
    cfg->dismiss_swipe_threshold = IMB_BANNER_DEFAULT_SWIPE_THRESHOLD;
    snprintf(cfg->app_name, sizeof(cfg->app_name), "%s", IMB_BANNER_DEFAULT_APP_NAME);
    cfg->top_offset_ratio = IMB_BANNER_DEFAULT_TOP_OFFSET_RATIO;
    cfg->show_title = IMB_BANNER_DEFAULT_SHOW_TITLE;
    snprintf(cfg->font_name, sizeof(cfg->font_name), "%s", IMB_BANNER_DEFAULT_FONT_NAME);
    cfg->font_size = IMB_BANNER_DEFAULT_FONT_SIZE;
    cfg->title_font_size = IMB_BANNER_DEFAULT_TITLE_FONT_SIZE;
}

static bool imb_banner_rule_matches_pattern(const char *pattern, const char *section_id) {
    if (!pattern) return false;
    const char *p = pattern;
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

bool imb_banner_matches_app(const imb_banner_config_t *cfg, const char *section_id) {
    if (!cfg) {
        return true;
    }
    return imb_banner_rule_matches_pattern(cfg->app_name, section_id);
}

void imb_banner_store_init_defaults(imb_banner_store_t *store) {
    if (!store) return;
    memset(store, 0, sizeof(*store));
    imb_banner_defaults_init(&store->banner);

    imb_banner_app_override_t *a0 = &store->apps[0];
    snprintf(a0->app_name, sizeof(a0->app_name), "com.apple.MobileSMS");
    a0->field_mask = IMB_BANNER_FIELD_SHOW_TITLE;
    a0->show_title = true;

    imb_banner_app_override_t *a1 = &store->apps[1];
    snprintf(a1->app_name, sizeof(a1->app_name), "com.apple.mobileslideshow");
    a1->field_mask = IMB_BANNER_FIELD_FONT_SIZE;
    a1->font_size = 5.0;

    store->count = 2;
}

const imb_banner_app_override_t *imb_banner_store_find(const imb_banner_store_t *store, const char *section_id) {
    if (!store || store->count == 0 || !section_id || section_id[0] == '\0') {
        return NULL;
    }
    const imb_banner_app_override_t *wildcard_rule = NULL;
    for (size_t i = 0; i < store->count && i < IMB_BANNER_MAX_APPS; i++) {
        const imb_banner_app_override_t *r = &store->apps[i];
        if (strcmp(r->app_name, "*") == 0) {
            if (!wildcard_rule) wildcard_rule = r;
            continue;
        }
        if (imb_banner_rule_matches_pattern(r->app_name, section_id)) {
            return r;
        }
    }
    return wildcard_rule;
}

bool imb_banner_store_resolve(const imb_banner_store_t *store,
                              const char *section_id,
                              imb_banner_config_t *out_cfg) {
    if (!store || !out_cfg) {
        return false;
    }
    const imb_banner_app_override_t *ov = imb_banner_store_find(store, section_id);
    if (!ov) {
        return false;
    }

    imb_banner_config_init(out_cfg);
    out_cfg->top_offset_ratio = imb_banner_clamp_ratio(store->banner.top_offset_ratio);
    out_cfg->show_title = store->banner.show_title;
    out_cfg->font_size = (store->banner.font_size >= 0.0)
        ? store->banner.font_size
        : IMB_BANNER_DEFAULT_FONT_SIZE;
    snprintf(out_cfg->font_name, sizeof(out_cfg->font_name), "%s", store->banner.font_name);

    snprintf(out_cfg->app_name, sizeof(out_cfg->app_name), "%s", ov->app_name);
    if ((ov->field_mask & IMB_BANNER_FIELD_TOP_OFFSET_RATIO) != 0) {
        out_cfg->top_offset_ratio = imb_banner_clamp_ratio(ov->top_offset_ratio);
    }
    if ((ov->field_mask & IMB_BANNER_FIELD_SHOW_TITLE) != 0) {
        out_cfg->show_title = ov->show_title;
    }
    if ((ov->field_mask & IMB_BANNER_FIELD_FONT_SIZE) != 0) {
        if (ov->font_size >= 0.0) {
            out_cfg->font_size = ov->font_size;
        }
    }
    if ((ov->field_mask & IMB_BANNER_FIELD_FONT_NAME) != 0) {
        snprintf(out_cfg->font_name, sizeof(out_cfg->font_name), "%s", ov->font_name);
    }
    return true;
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
    double kb = (cfg && cfg->keyboard_height > 0.0) ? cfg->keyboard_height : 0.0;
    double usable_h = container_bounds_size.height - h - kb;
    if (usable_h < 0.0) {
        usable_h = 0.0;
    }
    double ratio = cfg ? imb_banner_clamp_ratio(cfg->top_offset_ratio) : IMB_BANNER_DEFAULT_TOP_OFFSET_RATIO;
    return ratio * usable_h;
}

double imb_banner_compute_hidden_y_for_config(imb_size_t container_bounds_size,
                                              double banner_height,
                                              const imb_banner_config_t *cfg) {
    double ratio = cfg ? imb_banner_clamp_ratio(cfg->top_offset_ratio) : IMB_BANNER_DEFAULT_TOP_OFFSET_RATIO;
    if (ratio == 0.0) {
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
    double ratio = cfg ? imb_banner_clamp_ratio(cfg->top_offset_ratio) : IMB_BANNER_DEFAULT_TOP_OFFSET_RATIO;
    if (ratio == 0.0) {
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

imb_rect_t imb_banner_compute_centered_text_rect(imb_size_t banner_size,
                                                 double content_height,
                                                 double horizontal_padding,
                                                 bool show_title) {
    imb_rect_t r = { 0.0, 0.0, 0.0, 0.0 };
    if (banner_size.width <= 0.0 || banner_size.height <= 0.0) {
        return r;
    }
    double pad = (horizontal_padding >= 0.0) ? horizontal_padding : 16.0;
    double w = banner_size.width - pad * 2.0;
    if (w < 0.0) {
        w = 0.0;
        pad = 0.0;
    }
    r.x = pad;
    r.width = w;
    if (show_title) {
        r.y = 0.0;
        r.height = banner_size.height;
    } else {
        double h = (content_height > 0.0) ? content_height : banner_size.height;
        if (h > banner_size.height) {
            h = banner_size.height;
        }
        double y = (banner_size.height - h) * 0.5;
        if (y < 0.0) y = 0.0;
        r.y = y;
        r.height = h;
    }
    return r;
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
    const char *safe_title = (title && title[0] != '\0') ? title : "airimessage7@air";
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

static bool imb_banner_icontains(const char *haystack, const char *needle) {
    if (!haystack || !needle || needle[0] == '\0') {
        return false;
    }
    size_t hlen = strlen(haystack);
    size_t nlen = strlen(needle);
    if (nlen > hlen) {
        return false;
    }
    for (size_t i = 0; i + nlen <= hlen; i++) {
        bool match = true;
        for (size_t j = 0; j < nlen; j++) {
            if (tolower((unsigned char)haystack[i + j]) != tolower((unsigned char)needle[j])) {
                match = false;
                break;
            }
        }
        if (match) {
            return true;
        }
    }
    return false;
}

static bool imb_alert_has_account_keyword(const char *text) {
    if (!text || text[0] == '\0') {
        return false;
    }
    static const char *const kAccountKeywords[] = {
        "imessage",
        "facetime",
        "apple id",
        "appleid"
    };
    for (size_t i = 0; i < sizeof(kAccountKeywords) / sizeof(kAccountKeywords[0]); i++) {
        if (imb_banner_icontains(text, kAccountKeywords[i])) {
            return true;
        }
    }
    return false;
}

static bool imb_alert_has_prompt_keyword(const char *text) {
    if (!text || text[0] == '\0') {
        return false;
    }
    static const char *const kPromptKeywords[] = {
        "\xe5\xaf\x86\xe7\xa0\x81",             /* 密码 */
        "\xe4\xbb\xa3\xe7\xa0\x81",             /* 代码 */
        "\xe9\xaa\x8c\xe8\xaf\x81",             /* 验证 */
        "\xe7\x99\xbb\xe5\xbd\x95",             /* 登录 */
        "\xe7\x99\xbb\xe5\x85\xa5",             /* 登入 */
        "\xe6\xbf\x80\xe6\xb4\xbb",             /* 激活 */
        "password",
        "code",
        "sign in",
        "signin",
        "verify",
        "verification",
        "activation",
        "activate"
    };
    for (size_t i = 0; i < sizeof(kPromptKeywords) / sizeof(kPromptKeywords[0]); i++) {
        if (imb_banner_icontains(text, kPromptKeywords[i])) {
            return true;
        }
    }
    return false;
}

bool imb_should_suppress_imessage_alert(const char *header, const char *message) {
    bool has_account = imb_alert_has_account_keyword(header) || imb_alert_has_account_keyword(message);
    if (!has_account) {
        return false;
    }
    bool has_prompt = imb_alert_has_prompt_keyword(header) || imb_alert_has_prompt_keyword(message);
    return has_prompt;
}
