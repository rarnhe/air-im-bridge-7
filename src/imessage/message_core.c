#include "message_core.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

const char *imb_get_bridge_dir(void) {
    const char *env = getenv("IMBRIDGE_DIR");
    if (env && env[0] != '\0') {
        return env;
    }
    return IMB_DEFAULT_BRIDGE_DIR;
}

static uint16_t imb_parse_port_env(const char *env_name, uint16_t default_port) {
    const char *val = getenv(env_name);
    if (!val || val[0] == '\0') {
        return default_port;
    }
    char *end = NULL;
    long parsed = strtol(val, &end, 10);
    if (end == val || parsed <= 0 || parsed > 65535) {
        return default_port;
    }
    return (uint16_t)parsed;
}

uint16_t imb_get_daemon_port(void) {
    return imb_parse_port_env("IMBRIDGE_PORT", IMB_DEFAULT_DAEMON_PORT);
}

uint16_t imb_get_inject_port(void) {
    return imb_parse_port_env("IMBRIDGE_INJECT_PORT", IMB_DEFAULT_INJECT_PORT);
}

int imb_read_bridge_state_from_dir(const char *dir_path) {
    const char *base = (dir_path && dir_path[0] != '\0') ? dir_path : imb_get_bridge_dir();
    char path[1024];
    int n = snprintf(path, sizeof(path), "%s/state", base);
    if (n <= 0 || (size_t)n >= sizeof(path)) {
        return 0;
    }
    FILE *fp = fopen(path, "r");
    if (!fp) {
        return 0;
    }
    char buf[32];
    size_t r = fread(buf, 1, sizeof(buf) - 1, fp);
    fclose(fp);
    buf[r] = '\0';

    size_t i = 0;
    while (buf[i] != '\0' && isspace((unsigned char)buf[i])) {
        i++;
    }
    return (buf[i] == '1') ? 1 : 0;
}

void imb_eval_account_state(const imb_account_raw_state_t *raw, imb_account_effective_state_t *out) {
    if (!out) {
        return;
    }
    memset(out, 0, sizeof(*out));
    if (!raw) {
        return;
    }
    if (raw->bridge_enabled) {
        out->is_connected = true;
        out->is_active = true;
        out->registration_status = IMB_REG_STATUS_REGISTERED;
        out->login_status = IMB_LOGIN_STATUS_LOGGED_IN;
        out->can_send_imessage = true;
        out->bypass_login_wizard = true;
    } else {
        out->is_connected = raw->orig_connected;
        out->is_active = raw->orig_active;
        out->registration_status = raw->orig_reg_status;
        out->login_status = raw->orig_login_status;
        out->can_send_imessage = (raw->orig_connected &&
                                  raw->orig_active &&
                                  raw->orig_reg_status == IMB_REG_STATUS_REGISTERED &&
                                  raw->orig_login_status == IMB_LOGIN_STATUS_LOGGED_IN);
        out->bypass_login_wizard = false;
    }
}

bool imb_should_spoof_capability(bool bridge_enabled, const char *capability_name) {
    if (!bridge_enabled) {
        return false;
    }
    if (!capability_name || capability_name[0] == '\0') {
        return true;
    }
    /* Never hijack FaceTime audio/video calls, only messaging/iMessage capabilities */
    if (strstr(capability_name, "FaceTime") != NULL ||
        strstr(capability_name, "Calling") != NULL ||
        strstr(capability_name, "Video") != NULL ||
        strstr(capability_name, "Audio") != NULL) {
        return false;
    }
    return true;
}

static bool imb_ascii_iequal(const char *a, const char *b) {
    if (!a || !b) {
        return false;
    }
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) {
            return false;
        }
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static int imb_ascii_strncasecmp(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        unsigned char ca = (unsigned char)tolower((unsigned char)a[i]);
        unsigned char cb = (unsigned char)tolower((unsigned char)b[i]);
        if (ca != cb) return (int)ca - (int)cb;
        if (ca == '\0') return 0;
    }
    return 0;
}

static bool imb_ascii_icontains(const char *haystack, const char *needle) {
    if (!haystack || !needle || needle[0] == '\0') {
        return false;
    }
    size_t nlen = strlen(needle);
    size_t hlen = strlen(haystack);
    if (nlen > hlen) {
        return false;
    }
    for (size_t i = 0; i + nlen <= hlen; i++) {
        if (imb_ascii_strncasecmp(haystack + i, needle, nlen) == 0) {
            return true;
        }
    }
    return false;
}

bool imb_is_imessage_service_name(const char *service_name) {
    if (!service_name || service_name[0] == '\0') {
        return true;
    }
    if (imb_ascii_icontains(service_name, "imessage") ||
        imb_ascii_icontains(service_name, "madrid")) {
        return true;
    }
    return false;
}

static const char *imb_strip_handle_prefixes(const char *handle, char *buf, size_t buf_cap) {
    if (!handle || handle[0] == '\0' || !buf || buf_cap == 0) {
        return NULL;
    }
    const char *p = handle;
    while (*p && isspace((unsigned char)*p)) {
        p++;
    }
    size_t len = strlen(p);
    while (len > 0 && isspace((unsigned char)p[len - 1])) {
        len--;
    }
    if (len == 0 || len >= buf_cap) {
        return NULL;
    }
    memcpy(buf, p, len);
    buf[len] = '\0';

    const char *candidate = buf;
    const char *last_semi = strrchr(buf, ';');
    if (last_semi && last_semi[1] != '\0') {
        candidate = last_semi + 1;
    } else if (imb_ascii_strncasecmp(buf, "mailto:", 7) == 0) {
        candidate = buf + 7;
    } else if (imb_ascii_strncasecmp(buf, "imessage:", 9) == 0) {
        candidate = buf + 9;
    } else if (imb_ascii_strncasecmp(buf, "sms:", 4) == 0) {
        candidate = buf + 4;
    }
    while (*candidate && isspace((unsigned char)*candidate)) {
        candidate++;
    }
    return candidate;
}

bool imb_is_bot_handle(const char *handle) {
    char clean[256];
    const char *candidate = imb_strip_handle_prefixes(handle, clean, sizeof(clean));
    if (!candidate || candidate[0] == '\0') {
        return false;
    }
    return imb_ascii_iequal(candidate, IMB_BOT_HANDLE);
}

bool imb_is_local_virtual_handle(const char *handle) {
    char clean[256];
    const char *candidate = imb_strip_handle_prefixes(handle, clean, sizeof(clean));
    if (!candidate || candidate[0] == '\0') {
        return false;
    }
    if (imb_ascii_iequal(candidate, IMB_BOT_HANDLE) ||
        imb_ascii_iequal(candidate, "IMBridge@Air") ||
        imb_ascii_iequal(candidate, "bot") ||
        imb_ascii_iequal(candidate, "imbridge") ||
        imb_ascii_iequal(candidate, "imagent-bridge")) {
        return true;
    }
    size_t clen = strlen(candidate);
    if (clen > 6 && imb_ascii_iequal(candidate + clen - 6, "@local")) {
        return true;
    }
    if (clen > 6 && imb_ascii_strncasecmp(candidate, "local:", 6) == 0) {
        return true;
    }
    return false;
}

bool imb_should_intercept_outgoing(bool bridge_enabled,
                                   const char *recipient,
                                   const char *chat_guid,
                                   const char *text) {
    if (!bridge_enabled) {
        return false;
    }
    if (!text || text[0] == '\0') {
        return false;
    }
    return imb_is_bot_handle(recipient) || imb_is_bot_handle(chat_guid);
}

bool imb_should_intercept_outgoing_for_account(bool bridge_enabled,
                                               bool has_real_account,
                                               const char *recipient,
                                               const char *chat_guid,
                                               const char *text) {
    if (!bridge_enabled) {
        return false;
    }
    if (!text || text[0] == '\0') {
        return false;
    }
    if (imb_is_local_virtual_handle(recipient) || imb_is_local_virtual_handle(chat_guid)) {
        return true;
    }
    return !has_real_account;
}

uint64_t imb_compute_outgoing_delivered_flags(uint64_t existing_flags) {
    return existing_flags | IMB_FZ_FLAG_OUTGOING_DELIVERED;
}

int imb_json_escape_string(const char *src, char *dst, size_t dst_cap) {
    if (!dst || dst_cap == 0) {
        return -1;
    }
    if (!src) {
        src = "";
    }
    size_t pos = 0;
    const unsigned char *p = (const unsigned char *)src;
    while (*p != '\0') {
        unsigned char c = *p++;
        const char *esc = NULL;
        char hexbuf[7];
        size_t esc_len = 0;

        switch (c) {
            case '"': esc = "\\\""; esc_len = 2; break;
            case '\\': esc = "\\\\"; esc_len = 2; break;
            case '\b': esc = "\\b"; esc_len = 2; break;
            case '\f': esc = "\\f"; esc_len = 2; break;
            case '\n': esc = "\\n"; esc_len = 2; break;
            case '\r': esc = "\\r"; esc_len = 2; break;
            case '\t': esc = "\\t"; esc_len = 2; break;
            default:
                if (c < 0x20) {
                    snprintf(hexbuf, sizeof(hexbuf), "\\u%04x", (unsigned int)c);
                    esc = hexbuf;
                    esc_len = 6;
                } else {
                    if (pos + 1 >= dst_cap) {
                        dst[pos] = '\0';
                        return -1;
                    }
                    dst[pos++] = (char)c;
                    continue;
                }
                break;
        }

        if (pos + esc_len >= dst_cap) {
            dst[pos] = '\0';
            return -1;
        }
        memcpy(dst + pos, esc, esc_len);
        pos += esc_len;
    }
    dst[pos] = '\0';
    return (int)pos;
}

int imb_build_uplink_json(const char *recipient,
                          const char *text,
                          const char *guid,
                          char *out,
                          size_t out_cap) {
    if (!out || out_cap == 0 || !text) {
        return -1;
    }
    const char *safe_recipient = (recipient && recipient[0] != '\0') ? recipient : IMB_BOT_HANDLE;
    const char *safe_guid = (guid && guid[0] != '\0') ? guid : "";

    char esc_recipient[256];
    char esc_text[8192];
    char esc_guid[128];

    if (imb_json_escape_string(safe_recipient, esc_recipient, sizeof(esc_recipient)) < 0 ||
        imb_json_escape_string(text, esc_text, sizeof(esc_text)) < 0 ||
        imb_json_escape_string(safe_guid, esc_guid, sizeof(esc_guid)) < 0) {
        return -1;
    }

    int written = snprintf(out, out_cap,
                           "{\"recipient\":\"%s\",\"text\":\"%s\",\"guid\":\"%s\"}",
                           esc_recipient, esc_text, esc_guid);
    if (written < 0 || (size_t)written >= out_cap) {
        return -1;
    }
    return written;
}

int imb_build_http_post(const char *host,
                        uint16_t port,
                        const char *path,
                        const char *json_body,
                        char *out,
                        size_t out_cap) {
    if (!out || out_cap == 0 || !json_body) {
        return -1;
    }
    const char *safe_host = (host && host[0] != '\0') ? host : "127.0.0.1";
    const char *safe_path = (path && path[0] != '\0') ? path : "/uplink";
    size_t body_len = strlen(json_body);

    int written = snprintf(out, out_cap,
                           "POST %s HTTP/1.1\r\n"
                           "Host: %s:%u\r\n"
                           "Content-Type: application/json\r\n"
                           "Content-Length: %zu\r\n"
                           "Connection: close\r\n"
                           "\r\n"
                           "%s",
                           safe_path, safe_host, (unsigned int)port, body_len, json_body);
    if (written < 0 || (size_t)written >= out_cap) {
        return -1;
    }
    return written;
}

static int imb_hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

static int imb_parse_hex4(const char *p, uint32_t *out) {
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) {
        int d = imb_hex_digit(p[i]);
        if (d < 0) return -1;
        v = (v << 4) | (uint32_t)d;
    }
    *out = v;
    return 0;
}

static size_t imb_encode_utf8(uint32_t cp, char *dst, size_t cap) {
    if (cp <= 0x7F) {
        if (cap < 1) return 0;
        dst[0] = (char)cp;
        return 1;
    } else if (cp <= 0x7FF) {
        if (cap < 2) return 0;
        dst[0] = (char)(0xC0 | (cp >> 6));
        dst[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    } else if (cp <= 0xFFFF) {
        if (cap < 3) return 0;
        dst[0] = (char)(0xE0 | (cp >> 12));
        dst[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        dst[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    } else if (cp <= 0x10FFFF) {
        if (cap < 4) return 0;
        dst[0] = (char)(0xF0 | (cp >> 18));
        dst[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        dst[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
        dst[3] = (char)(0x80 | (cp & 0x3F));
        return 4;
    }
    return 0;
}

static const char *imb_skip_ws(const char *p, const char *end) {
    while (p < end && isspace((unsigned char)*p)) {
        p++;
    }
    return p;
}

/* Extracts a JSON string value for a given key inside a flat JSON object. */
static int imb_json_extract_string(const char *json,
                                   size_t json_len,
                                   const char *key,
                                   char *out,
                                   size_t out_cap) {
    if (!json || !key || !out || out_cap == 0) {
        return -1;
    }
    out[0] = '\0';

    const char *p = json;
    const char *end = json + json_len;
    size_t key_len = strlen(key);

    p = imb_skip_ws(p, end);
    if (p >= end || *p != '{') {
        return -1;
    }
    p++;

    while (p < end) {
        p = imb_skip_ws(p, end);
        if (p >= end || *p == '}') {
            break;
        }
        if (*p == ',') {
            p++;
            continue;
        }
        if (*p != '"') {
            return -1;
        }
        p++;
        const char *kstart = p;
        while (p < end && *p != '"') {
            if (*p == '\\' && (p + 1) < end) {
                p += 2;
            } else {
                p++;
            }
        }
        if (p >= end) {
            return -1;
        }
        size_t klen = (size_t)(p - kstart);
        bool key_match = (klen == key_len && memcmp(kstart, key, key_len) == 0);
        p++; /* skip closing quote */

        p = imb_skip_ws(p, end);
        if (p >= end || *p != ':') {
            return -1;
        }
        p++;
        p = imb_skip_ws(p, end);
        if (p >= end) {
            return -1;
        }

        if (*p == '"') {
            p++;
            size_t out_pos = 0;
            while (p < end && *p != '"') {
                if (*p == '\\') {
                    p++;
                    if (p >= end) return -1;
                    char esc = *p++;
                    char decoded = 0;
                    switch (esc) {
                        case '"': decoded = '"'; break;
                        case '\\': decoded = '\\'; break;
                        case '/': decoded = '/'; break;
                        case 'b': decoded = '\b'; break;
                        case 'f': decoded = '\f'; break;
                        case 'n': decoded = '\n'; break;
                        case 'r': decoded = '\r'; break;
                        case 't': decoded = '\t'; break;
                        case 'u': {
                            if (p + 4 > end) return -1;
                            uint32_t cp = 0;
                            if (imb_parse_hex4(p, &cp) != 0) return -1;
                            p += 4;
                            if (cp >= 0xD800 && cp <= 0xDBFF) {
                                if (p + 6 <= end && p[0] == '\\' && p[1] == 'u') {
                                    uint32_t low = 0;
                                    if (imb_parse_hex4(p + 2, &low) == 0 && low >= 0xDC00 && low <= 0xDFFF) {
                                        cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                                        p += 6;
                                    }
                                }
                            }
                            if (key_match) {
                                char utf8[4];
                                size_t ulen = imb_encode_utf8(cp, utf8, sizeof(utf8));
                                if (out_pos + ulen >= out_cap) return -1;
                                memcpy(out + out_pos, utf8, ulen);
                                out_pos += ulen;
                            }
                            continue;
                        }
                        default:
                            decoded = esc;
                            break;
                    }
                    if (key_match) {
                        if (out_pos + 1 >= out_cap) return -1;
                        out[out_pos++] = decoded;
                    }
                } else {
                    char ch = *p++;
                    if (key_match) {
                        if (out_pos + 1 >= out_cap) return -1;
                        out[out_pos++] = ch;
                    }
                }
            }
            if (p >= end) {
                return -1;
            }
            p++; /* skip closing quote */
            if (key_match) {
                out[out_pos] = '\0';
                return 0;
            }
        } else if (*p == '{' || *p == '[') {
            char open_ch = *p;
            char close_ch = (open_ch == '{') ? '}' : ']';
            int depth = 0;
            bool in_str = false;
            while (p < end) {
                if (*p == '"' && (p == json || p[-1] != '\\')) {
                    in_str = !in_str;
                } else if (!in_str) {
                    if (*p == open_ch) depth++;
                    else if (*p == close_ch) {
                        depth--;
                        if (depth == 0) {
                            p++;
                            break;
                        }
                    }
                }
                p++;
            }
        } else {
            while (p < end && *p != ',' && *p != '}') {
                p++;
            }
        }
    }

    return -1;
}

void imb_generate_uuid_v4(char *out_buf, size_t out_cap) {
    if (!out_buf || out_cap < 37) {
        if (out_buf && out_cap > 0) out_buf[0] = '\0';
        return;
    }
    static uint32_t seq = 0;
    seq++;
    uint32_t t = (uint32_t)time(NULL);
    uint32_t r1 = ((uint32_t)rand() ^ (t * 2654435761U) ^ (seq * 1013904223U));
    uint32_t r2 = ((uint32_t)rand() ^ (r1 >> 3) ^ (seq * 1664525U));
    uint32_t r3 = ((uint32_t)rand() ^ (r2 << 5) ^ t);
    uint32_t r4 = ((uint32_t)rand() ^ (r3 * 2246822519U));

    uint16_t hi_time = (uint16_t)((r2 & 0x0FFFU) | 0x4000U);
    uint16_t clk_seq = (uint16_t)((r3 & 0x3FFFU) | 0x8000U);

    snprintf(out_buf, out_cap,
             "%08X-%04X-%04X-%04X-%04X%08X",
             r1,
             (unsigned int)(r2 >> 16),
             (unsigned int)hi_time,
             (unsigned int)clk_seq,
             (unsigned int)(r3 >> 16),
             r4);
}

int imb_prepare_fz_message_spec(const char *sender,
                                const char *text,
                                const char *guid_or_null,
                                double timestamp,
                                imb_fz_message_spec_t *out_spec) {
    if (!out_spec) {
        return -1;
    }
    memset(out_spec, 0, sizeof(*out_spec));
    if (!text || text[0] == '\0') {
        return -1;
    }
    const char *safe_sender = (sender && sender[0] != '\0') ? sender : IMB_BOT_HANDLE;
    snprintf(out_spec->sender, sizeof(out_spec->sender), "%s", safe_sender);
    snprintf(out_spec->text, sizeof(out_spec->text), "%s", text);
    if (guid_or_null && guid_or_null[0] != '\0') {
        snprintf(out_spec->guid, sizeof(out_spec->guid), "%s", guid_or_null);
    } else {
        imb_generate_uuid_v4(out_spec->guid, sizeof(out_spec->guid));
    }
    out_spec->flags = IMB_FZ_FLAG_INCOMING_DEFAULT;
    out_spec->timestamp = (timestamp > 0.0) ? timestamp : (double)time(NULL);
    out_spec->valid = true;
    return 0;
}

bool imb_validate_fz_message_spec(const imb_fz_message_spec_t *spec) {
    if (!spec || !spec->valid) {
        return false;
    }
    if (spec->sender[0] == '\0' || spec->text[0] == '\0' || spec->guid[0] == '\0') {
        return false;
    }
    if ((spec->flags & IMB_FZ_FLAG_FROM_ME) != 0) {
        return false;
    }
    if ((spec->flags & IMB_FZ_FLAG_FINISHED) == 0) {
        return false;
    }
    if (spec->timestamp <= 0.0) {
        return false;
    }
    return true;
}

int imb_parse_downlink_payload(const char *raw_payload,
                               size_t len,
                               imb_fz_message_spec_t *out_spec) {
    if (!raw_payload || len == 0 || !out_spec) {
        return -1;
    }
    memset(out_spec, 0, sizeof(*out_spec));

    const char *json_start = raw_payload;
    size_t json_len = len;

    /* If payload includes an HTTP header, skip past "\r\n\r\n" */
    if (len >= 5 && (strncmp(raw_payload, "POST ", 5) == 0 ||
                     strncmp(raw_payload, "PUT ", 4) == 0 ||
                     strncmp(raw_payload, "HTTP/", 5) == 0)) {
        const char *hdr_end = NULL;
        for (size_t i = 0; i + 3 < len; i++) {
            if (raw_payload[i] == '\r' && raw_payload[i + 1] == '\n' &&
                raw_payload[i + 2] == '\r' && raw_payload[i + 3] == '\n') {
                hdr_end = raw_payload + i + 4;
                break;
            }
        }
        if (!hdr_end) {
            return -1;
        }
        json_start = hdr_end;
        json_len = len - (size_t)(hdr_end - raw_payload);
    }

    char sender[128] = {0};
    char text[4096] = {0};
    char guid[64] = {0};

    if (imb_json_extract_string(json_start, json_len, "text", text, sizeof(text)) != 0 || text[0] == '\0') {
        return -1;
    }
    if (imb_json_extract_string(json_start, json_len, "sender", sender, sizeof(sender)) != 0 || sender[0] == '\0') {
        snprintf(sender, sizeof(sender), "%s", IMB_BOT_HANDLE);
    }
    imb_json_extract_string(json_start, json_len, "guid", guid, sizeof(guid));

    return imb_prepare_fz_message_spec(sender, text, guid[0] ? guid : NULL, (double)time(NULL), out_spec);
}
