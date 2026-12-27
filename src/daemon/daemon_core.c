#if !defined(__APPLE__) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "daemon_core.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

static uint64_t now_monotonic_ms(void) {
    struct timeval tv;
    if (gettimeofday(&tv, NULL) != 0) {
        return 0;
    }
    return (uint64_t)tv.tv_sec * 1000ULL + (uint64_t)(tv.tv_usec / 1000);
}

static int parse_env_int(const char *name, int fallback, int min_val, int max_val) {
    const char *raw = getenv(name);
    if (!raw || raw[0] == '\0') {
        return fallback;
    }
    char *end = NULL;
    long val = strtol(raw, &end, 10);
    if (!end || *end != '\0') {
        return fallback;
    }
    if (val < (long)min_val || val > (long)max_val) {
        return fallback;
    }
    return (int)val;
}

static int ascii_strncasecmp(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        unsigned char ca = (unsigned char)tolower((unsigned char)a[i]);
        unsigned char cb = (unsigned char)tolower((unsigned char)b[i]);
        if (ca != cb) return (int)ca - (int)cb;
        if (ca == '\0') return 0;
    }
    return 0;
}

static int ascii_strcasecmp_full(const char *a, const char *b) {
    if (!a || !b) return (a == b) ? 0 : -1;
    while (*a && *b) {
        unsigned char ca = (unsigned char)tolower((unsigned char)*a);
        unsigned char cb = (unsigned char)tolower((unsigned char)*b);
        if (ca != cb) return (int)ca - (int)cb;
        a++;
        b++;
    }
    return (int)(unsigned char)tolower((unsigned char)*a) - (int)(unsigned char)tolower((unsigned char)*b);
}

static int trim_copy(const char *src, char *dst, size_t dst_cap) {
    if (!src || !dst || dst_cap == 0) return -1;
    while (*src != '\0' && isspace((unsigned char)*src)) {
        src++;
    }
    size_t len = strlen(src);
    while (len > 0 && isspace((unsigned char)src[len - 1])) {
        len--;
    }
    if (len >= dst_cap) {
        return -1;
    }
    if (len > 0) {
        memcpy(dst, src, len);
    }
    dst[len] = '\0';
    return 0;
}

void mb_daemon_config_init(mb_daemon_config_t *cfg) {
    if (!cfg) return;
    memset(cfg, 0, sizeof(*cfg));

    const char *dir = getenv(MB_ENV_BRIDGE_DIR);
    if (!dir || dir[0] == '\0') {
        dir = MB_DEFAULT_BRIDGE_DIR;
    }
    snprintf(cfg->bridge_dir, sizeof(cfg->bridge_dir), "%s", dir);
    size_t dlen = strlen(cfg->bridge_dir);
    while (dlen > 1 && cfg->bridge_dir[dlen - 1] == '/') {
        cfg->bridge_dir[--dlen] = '\0';
    }

    cfg->listen_port = parse_env_int(MB_ENV_LISTEN_PORT, MB_DEFAULT_LISTEN_PORT, 0, 65535);
    cfg->inject_port = parse_env_int(MB_ENV_INJECT_PORT, MB_DEFAULT_INJECT_PORT, 1, 65535);
    cfg->notify_interval_ms = parse_env_int(
        MB_ENV_NOTIFY_INTERVAL_MS, MB_DEFAULT_NOTIFY_INTERVAL_MS, 0, 60000);
}

int mb_build_path(char *out, size_t out_cap, const char *dir, const char *filename) {
    if (!out || out_cap == 0 || !dir || !filename || dir[0] == '\0' || filename[0] == '\0') {
        return -1;
    }
    size_t dlen = strlen(dir);
    int n;
    if (dlen > 0 && dir[dlen - 1] == '/') {
        n = snprintf(out, out_cap, "%s%s", dir, filename);
    } else {
        n = snprintf(out, out_cap, "%s/%s", dir, filename);
    }
    if (n < 0 || (size_t)n >= out_cap) {
        return -1;
    }
    return 0;
}

int mb_ensure_dir(const char *dir) {
    if (!dir || dir[0] == '\0') {
        return -1;
    }
    char tmp[512];
    size_t len = strlen(dir);
    if (len >= sizeof(tmp)) {
        return -1;
    }
    memcpy(tmp, dir, len + 1);
    while (len > 1 && tmp[len - 1] == '/') {
        tmp[--len] = '\0';
    }

    for (char *p = tmp + 1; *p != '\0'; p++) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(tmp, 0755) != 0 && errno != EEXIST) {
                return -1;
            }
            *p = '/';
        }
    }
    if (mkdir(tmp, 0755) != 0) {
        if (errno != EEXIST) {
            return -1;
        }
        struct stat st;
        if (stat(tmp, &st) != 0 || !S_ISDIR(st.st_mode)) {
            return -1;
        }
    }
    return 0;
}

static int write_all_fd(int fd, const void *data, size_t len) {
    const uint8_t *ptr = (const uint8_t *)data;
    size_t rem = len;
    while (rem > 0) {
        ssize_t w = write(fd, ptr, rem);
        if (w < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (w == 0) {
            return -1;
        }
        ptr += (size_t)w;
        rem -= (size_t)w;
    }
    return 0;
}

static int write_file_atomic(const char *path, const void *data, size_t len) {
    if (!path || !data) return -1;
    char tmp_path[640];
    int n = snprintf(tmp_path, sizeof(tmp_path), "%s.tmp.%ld", path, (long)getpid());
    if (n < 0 || (size_t)n >= sizeof(tmp_path)) {
        return -1;
    }
    int fd = open(tmp_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        return -1;
    }
    int rc = write_all_fd(fd, data, len);
    if (close(fd) != 0) {
        rc = -1;
    }
    if (rc != 0) {
        unlink(tmp_path);
        return -1;
    }
    if (rename(tmp_path, path) != 0) {
        unlink(tmp_path);
        return -1;
    }
    return 0;
}

static char *read_file_limited(const char *path, size_t max_bytes, size_t *out_len) {
    if (!path || max_bytes == 0 || !out_len) return NULL;
    *out_len = 0;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return NULL;

    struct stat st;
    if (fstat(fd, &st) == 0 && st.st_size > (off_t)max_bytes) {
        close(fd);
        return NULL;
    }

    size_t cap = 4096;
    if (fstat(fd, &st) == 0 && st.st_size > 0 && (size_t)st.st_size < max_bytes) {
        cap = (size_t)st.st_size + 1;
        if (cap < 256) cap = 256;
    }
    char *buf = (char *)malloc(cap);
    if (!buf) {
        close(fd);
        return NULL;
    }

    size_t total = 0;
    for (;;) {
        if (total + 1 >= cap) {
            if (cap >= max_bytes + 1) {
                free(buf);
                close(fd);
                return NULL;
            }
            size_t next_cap = cap * 2;
            if (next_cap > max_bytes + 1) next_cap = max_bytes + 1;
            char *nb = (char *)realloc(buf, next_cap);
            if (!nb) {
                free(buf);
                close(fd);
                return NULL;
            }
            buf = nb;
            cap = next_cap;
        }
        ssize_t r = read(fd, buf + total, cap - 1 - total);
        if (r < 0) {
            if (errno == EINTR) continue;
            free(buf);
            close(fd);
            return NULL;
        }
        if (r == 0) break;
        total += (size_t)r;
    }
    close(fd);
    buf[total] = '\0';
    *out_len = total;
    return buf;
}

int mb_acquire_pid_lock(const char *pid_path, int *out_fd) {
    if (!pid_path || !out_fd) {
        errno = EINVAL;
        return -1;
    }
    *out_fd = -1;
    int flags = O_CREAT | O_RDWR;
#ifdef O_CLOEXEC
    flags |= O_CLOEXEC;
#endif
    int fd = open(pid_path, flags, 0644);
    if (fd < 0) {
        return -1;
    }
#ifndef O_CLOEXEC
    int fd_flags = fcntl(fd, F_GETFD, 0);
    if (fd_flags >= 0) {
        (void)fcntl(fd, F_SETFD, fd_flags | FD_CLOEXEC);
    }
#endif
    if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        int saved = errno;
        close(fd);
        errno = saved;
        return -1;
    }
    if (ftruncate(fd, 0) != 0 || lseek(fd, 0, SEEK_SET) < 0) {
        int saved = errno;
        flock(fd, LOCK_UN);
        close(fd);
        errno = saved;
        return -1;
    }
    char pid_buf[32];
    int plen = snprintf(pid_buf, sizeof(pid_buf), "%ld\n", (long)getpid());
    if (plen <= 0 || write_all_fd(fd, pid_buf, (size_t)plen) != 0) {
        int saved = errno;
        flock(fd, LOCK_UN);
        close(fd);
        errno = saved;
        return -1;
    }
    *out_fd = fd;
    return 0;
}

void mb_release_pid_lock(int fd, const char *pid_path) {
    if (fd >= 0) {
        if (pid_path && pid_path[0] != '\0') {
            unlink(pid_path);
        }
        flock(fd, LOCK_UN);
        close(fd);
    }
}

int mb_read_state(const char *state_path) {
    if (!state_path) return 0;
    int fd = open(state_path, O_RDONLY);
    if (fd < 0) return 0;
    char buf[64];
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return 0;
    buf[n] = '\0';

    const char *p = buf;
    while (*p != '\0' && isspace((unsigned char)*p)) {
        p++;
    }
    if (p[0] == '1' && (p[1] == '\0' || isspace((unsigned char)p[1]))) {
        return 1;
    }
    return 0;
}

int mb_write_state(const char *state_path, int active) {
    const char *val = active ? "1" : "0";
    return write_file_atomic(state_path, val, 1);
}

int mb_is_bridge_recipient(const char *recipient, char *out_normalized, size_t out_cap) {
    if (out_normalized && out_cap > 0) {
        out_normalized[0] = '\0';
    }
    if (!recipient || recipient[0] == '\0') {
        return 0;
    }

    char clean[256];
    if (trim_copy(recipient, clean, sizeof(clean)) != 0 || clean[0] == '\0') {
        return 0;
    }

    const char *p = clean;
    const char *last_semi = strrchr(p, ';');
    if (last_semi && last_semi[1] != '\0') {
        p = last_semi + 1;
    } else if (ascii_strncasecmp(p, "mailto:", 7) == 0) {
        p += 7;
    } else if (ascii_strncasecmp(p, "imessage:", 9) == 0) {
        p += 9;
    } else if (ascii_strncasecmp(p, "sms:", 4) == 0) {
        p += 4;
    }

    char final_handle[128];
    if (trim_copy(p, final_handle, sizeof(final_handle)) != 0 || final_handle[0] == '\0') {
        return 0;
    }

    if (ascii_strcasecmp_full(final_handle, MB_DEFAULT_BRIDGE_HANDLE) != 0) {
        return 0;
    }

    if (out_normalized && out_cap > 0) {
        snprintf(out_normalized, out_cap, "%s", MB_DEFAULT_BRIDGE_HANDLE);
    }
    return 1;
}

static int append_xml_escaped(char *dst, size_t cap, size_t *pos, const char *src) {
    if (!src) return 0;
    for (const char *p = src; *p != '\0'; p++) {
        const char *rep = NULL;
        char ch_buf[2] = {*p, '\0'};
        switch (*p) {
            case '&': rep = "&amp;"; break;
            case '<': rep = "&lt;"; break;
            case '>': rep = "&gt;"; break;
            case '"': rep = "&quot;"; break;
            case '\'': rep = "&apos;"; break;
            default: rep = ch_buf; break;
        }
        size_t rlen = strlen(rep);
        if (*pos + rlen >= cap) {
            return -1;
        }
        memcpy(dst + *pos, rep, rlen);
        *pos += rlen;
    }
    dst[*pos] = '\0';
    return 0;
}

int mb_write_notify_plist(const char *plist_path,
                          const char *title,
                          const char *message,
                          const char *sender,
                          int seq_index,
                          double timestamp_sec) {
    if (!plist_path || !message || message[0] == '\0') {
        return -1;
    }
    const char *safe_title = (title && title[0] != '\0') ? title : MB_DEFAULT_BRIDGE_HANDLE;
    const char *safe_sender = (sender && sender[0] != '\0') ? sender : MB_DEFAULT_BRIDGE_HANDLE;

    char esc_title[512];
    char esc_msg[4096];
    char esc_sender[512];
    size_t p1 = 0, p2 = 0, p3 = 0;

    if (append_xml_escaped(esc_title, sizeof(esc_title), &p1, safe_title) != 0) return -1;
    if (append_xml_escaped(esc_msg, sizeof(esc_msg), &p2, message) != 0) return -1;
    if (append_xml_escaped(esc_sender, sizeof(esc_sender), &p3, safe_sender) != 0) return -1;

    char xml[8192];
    int n = snprintf(
        xml, sizeof(xml),
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" "
        "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
        "<plist version=\"1.0\">\n"
        "<dict>\n"
        "\t<key>title</key>\n"
        "\t<string>%s</string>\n"
        "\t<key>message</key>\n"
        "\t<string>%s</string>\n"
        "\t<key>sender</key>\n"
        "\t<string>%s</string>\n"
        "\t<key>seq</key>\n"
        "\t<integer>%d</integer>\n"
        "\t<key>ts</key>\n"
        "\t<real>%.3f</real>\n"
        "</dict>\n"
        "</plist>\n",
        esc_title, esc_msg, esc_sender, seq_index, timestamp_sec);

    if (n < 0 || (size_t)n >= sizeof(xml)) {
        return -1;
    }
    return write_file_atomic(plist_path, xml, (size_t)n);
}

int mb_json_escape(const char *src, char *dst, size_t dst_cap) {
    if (!dst || dst_cap == 0) return -1;
    if (!src) {
        dst[0] = '\0';
        return 0;
    }
    size_t pos = 0;
    for (const unsigned char *p = (const unsigned char *)src; *p != '\0'; p++) {
        unsigned char c = *p;
        char seq[8];
        size_t slen = 0;
        switch (c) {
            case '"': memcpy(seq, "\\\"", 2); slen = 2; break;
            case '\\': memcpy(seq, "\\\\", 2); slen = 2; break;
            case '\b': memcpy(seq, "\\b", 2); slen = 2; break;
            case '\f': memcpy(seq, "\\f", 2); slen = 2; break;
            case '\n': memcpy(seq, "\\n", 2); slen = 2; break;
            case '\r': memcpy(seq, "\\r", 2); slen = 2; break;
            case '\t': memcpy(seq, "\\t", 2); slen = 2; break;
            default:
                if (c < 0x20) {
                    snprintf(seq, sizeof(seq), "\\u%04x", (unsigned)c);
                    slen = 6;
                } else {
                    seq[0] = (char)c;
                    slen = 1;
                }
                break;
        }
        if (pos + slen >= dst_cap) {
            dst[pos] = '\0';
            return -1;
        }
        memcpy(dst + pos, seq, slen);
        pos += slen;
    }
    dst[pos] = '\0';
    return 0;
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

static int parse_hex4(const char *p, uint32_t *out) {
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) {
        int hv = hex_val(p[i]);
        if (hv < 0) return -1;
        v = (v << 4) | (uint32_t)hv;
    }
    *out = v;
    return 0;
}

static int encode_utf8(uint32_t cp, char *out, size_t cap, size_t *pos) {
    if (cp <= 0x7F) {
        if (*pos + 1 >= cap) return -1;
        out[(*pos)++] = (char)cp;
    } else if (cp <= 0x7FF) {
        if (*pos + 2 >= cap) return -1;
        out[(*pos)++] = (char)(0xC0 | (cp >> 6));
        out[(*pos)++] = (char)(0x80 | (cp & 0x3F));
    } else if (cp <= 0xFFFF) {
        if (*pos + 3 >= cap) return -1;
        out[(*pos)++] = (char)(0xE0 | (cp >> 12));
        out[(*pos)++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[(*pos)++] = (char)(0x80 | (cp & 0x3F));
    } else if (cp <= 0x10FFFF) {
        if (*pos + 4 >= cap) return -1;
        out[(*pos)++] = (char)(0xF0 | (cp >> 18));
        out[(*pos)++] = (char)(0x80 | ((cp >> 12) & 0x3F));
        out[(*pos)++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[(*pos)++] = (char)(0x80 | (cp & 0x3F));
    } else {
        return -1;
    }
    return 0;
}

static void skip_ws(const char *s, size_t len, size_t *idx) {
    while (*idx < len) {
        char c = s[*idx];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            (*idx)++;
        } else {
            break;
        }
    }
}

static int parse_json_string(const char *s, size_t len, size_t *idx, char *out, size_t out_cap) {
    if (*idx >= len || s[*idx] != '"') return -1;
    (*idx)++;
    size_t pos = 0;

    while (*idx < len) {
        unsigned char c = (unsigned char)s[*idx];
        if (c == '"') {
            (*idx)++;
            if (out && out_cap > 0) {
                out[pos] = '\0';
            }
            return 0;
        }
        if (c < 0x20) {
            return -1;
        }
        if (c == '\\') {
            (*idx)++;
            if (*idx >= len) return -1;
            char esc = s[(*idx)++];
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
                    if (*idx + 4 > len) return -1;
                    uint32_t cp = 0;
                    if (parse_hex4(s + *idx, &cp) != 0) return -1;
                    *idx += 4;
                    if (cp >= 0xD800 && cp <= 0xDBFF) {
                        if (*idx + 6 <= len && s[*idx] == '\\' && s[*idx + 1] == 'u') {
                            uint32_t low = 0;
                            if (parse_hex4(s + *idx + 2, &low) == 0 && low >= 0xDC00 && low <= 0xDFFF) {
                                cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                                *idx += 6;
                            }
                        }
                    }
                    if (out) {
                        if (encode_utf8(cp, out, out_cap, &pos) != 0) return -1;
                    }
                    continue;
                }
                default:
                    return -1;
            }
            if (out) {
                if (pos + 1 >= out_cap) return -1;
                out[pos++] = decoded;
            }
        } else {
            (*idx)++;
            if (out) {
                if (pos + 1 >= out_cap) return -1;
                out[pos++] = (char)c;
            }
        }
    }
    return -1;
}

static int skip_json_value(const char *s, size_t len, size_t *idx, int depth) {
    if (depth > 32) return -1;
    skip_ws(s, len, idx);
    if (*idx >= len) return -1;
    char c = s[*idx];
    if (c == '"') {
        return parse_json_string(s, len, idx, NULL, 0);
    }
    if (c == '{') {
        (*idx)++;
        skip_ws(s, len, idx);
        if (*idx < len && s[*idx] == '}') {
            (*idx)++;
            return 0;
        }
        while (*idx < len) {
            skip_ws(s, len, idx);
            if (parse_json_string(s, len, idx, NULL, 0) != 0) return -1;
            skip_ws(s, len, idx);
            if (*idx >= len || s[*idx] != ':') return -1;
            (*idx)++;
            if (skip_json_value(s, len, idx, depth + 1) != 0) return -1;
            skip_ws(s, len, idx);
            if (*idx >= len) return -1;
            if (s[*idx] == ',') {
                (*idx)++;
                continue;
            }
            if (s[*idx] == '}') {
                (*idx)++;
                return 0;
            }
            return -1;
        }
        return -1;
    }
    if (c == '[') {
        (*idx)++;
        skip_ws(s, len, idx);
        if (*idx < len && s[*idx] == ']') {
            (*idx)++;
            return 0;
        }
        while (*idx < len) {
            if (skip_json_value(s, len, idx, depth + 1) != 0) return -1;
            skip_ws(s, len, idx);
            if (*idx >= len) return -1;
            if (s[*idx] == ',') {
                (*idx)++;
                continue;
            }
            if (s[*idx] == ']') {
                (*idx)++;
                return 0;
            }
            return -1;
        }
        return -1;
    }
    size_t start = *idx;
    while (*idx < len) {
        char ch = s[*idx];
        if (ch == ',' || ch == '}' || ch == ']' || ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') {
            break;
        }
        (*idx)++;
    }
    return (*idx > start) ? 0 : -1;
}

int mb_json_extract_string(const char *json,
                           size_t json_len,
                           const char *key,
                           char *out,
                           size_t out_cap) {
    if (!json || !key || !out || out_cap == 0) {
        return -1;
    }
    out[0] = '\0';

    size_t idx = 0;
    skip_ws(json, json_len, &idx);
    if (idx >= json_len || json[idx] != '{') {
        return -1;
    }
    idx++;
    skip_ws(json, json_len, &idx);
    if (idx < json_len && json[idx] == '}') {
        return 1;
    }

    char cur_key[128];
    while (idx < json_len) {
        skip_ws(json, json_len, &idx);
        if (idx >= json_len || json[idx] != '"') {
            return -1;
        }
        if (parse_json_string(json, json_len, &idx, cur_key, sizeof(cur_key)) != 0) {
            return -1;
        }
        skip_ws(json, json_len, &idx);
        if (idx >= json_len || json[idx] != ':') {
            return -1;
        }
        idx++;
        skip_ws(json, json_len, &idx);
        if (idx >= json_len) {
            return -1;
        }

        if (strcmp(cur_key, key) == 0) {
            if (json[idx] == '"') {
                return parse_json_string(json, json_len, &idx, out, out_cap);
            }
            if (idx + 4 <= json_len && memcmp(json + idx, "null", 4) == 0) {
                return 1;
            }
            return 1;
        }

        if (skip_json_value(json, json_len, &idx, 0) != 0) {
            return -1;
        }
        skip_ws(json, json_len, &idx);
        if (idx >= json_len) return -1;
        if (json[idx] == ',') {
            idx++;
            continue;
        }
        if (json[idx] == '}') {
            return 1;
        }
        return -1;
    }
    return -1;
}

int mb_build_inject_payload(const char *sender,
                            const char *text,
                            char *out,
                            size_t out_cap) {
    if (!text || !out || out_cap == 0) return -1;
    const char *safe_sender = (sender && sender[0] != '\0') ? sender : MB_DEFAULT_BRIDGE_HANDLE;
    char esc_sender[256];
    char esc_text[6144];
    if (mb_json_escape(safe_sender, esc_sender, sizeof(esc_sender)) != 0) return -1;
    if (mb_json_escape(text, esc_text, sizeof(esc_text)) != 0) return -1;
    int n = snprintf(out, out_cap, "{\"sender\":\"%s\",\"text\":\"%s\"}\n", esc_sender, esc_text);
    if (n < 0 || (size_t)n >= out_cap) return -1;
    return n;
}

int mb_send_tcp_line(const char *host,
                     int port,
                     const char *data,
                     size_t len,
                     int timeout_ms) {
    if (!host || port <= 0 || port > 65535 || !data || len == 0) {
        return -1;
    }
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        return -1;
    }

#ifdef SO_NOSIGPIPE
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
    int nodelay = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));

    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) {
        (void)fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    }

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, host, &addr.sin_addr) != 1) {
        close(fd);
        return -1;
    }

    int rc = connect(fd, (struct sockaddr *)&addr, sizeof(addr));
    if (rc < 0 && errno != EINPROGRESS) {
        close(fd);
        return -1;
    }
    if (rc != 0) {
        struct pollfd pfd;
        pfd.fd = fd;
        pfd.events = POLLOUT;
        pfd.revents = 0;
        int pr = poll(&pfd, 1, timeout_ms > 0 ? timeout_ms : 500);
        if (pr <= 0) {
            close(fd);
            return -1;
        }
        int so_err = 0;
        socklen_t slen = sizeof(so_err);
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_err, &slen) != 0 || so_err != 0) {
            close(fd);
            return -1;
        }
    }

    size_t sent = 0;
    while (sent < len) {
        struct pollfd pfd;
        pfd.fd = fd;
        pfd.events = POLLOUT;
        pfd.revents = 0;
        int pr = poll(&pfd, 1, timeout_ms > 0 ? timeout_ms : 500);
        if (pr <= 0) {
            close(fd);
            return -1;
        }
        int send_flags = 0;
#ifdef MSG_NOSIGNAL
        send_flags = MSG_NOSIGNAL;
#endif
        ssize_t w = send(fd, data + sent, len - sent, send_flags);
        if (w < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) continue;
            close(fd);
            return -1;
        }
        if (w == 0) {
            close(fd);
            return -1;
        }
        sent += (size_t)w;
    }

    close(fd);
    return 0;
}

static void format_banner_real(double v, char *out, size_t cap) {
    if (!out || cap == 0) return;
    if (!(v == v) || (v - v) != 0.0 || v < 0.0) {
        snprintf(out, cap, "0.0");
        return;
    }
    if (v <= 1000000.0 && (double)(long long)v == v) {
        snprintf(out, cap, "%.1f", v);
    } else {
        snprintf(out, cap, "%.6g", v);
    }
}

static int decode_xml_entities(const char *src, size_t src_len, char *dst, size_t dst_cap) {
    if (!dst || dst_cap == 0) return -1;
    size_t pos = 0;
    size_t i = 0;
    while (i < src_len) {
        if (src[i] == '&') {
            const char *semi = memchr(src + i + 1, ';', src_len - (i + 1));
            if (semi) {
                size_t elen = (size_t)(semi - (src + i + 1));
                char decoded_buf[8];
                size_t dlen = 0;
                if (elen == 3 && memcmp(src + i + 1, "amp", 3) == 0) {
                    decoded_buf[0] = '&';
                    dlen = 1;
                } else if (elen == 2 && memcmp(src + i + 1, "lt", 2) == 0) {
                    decoded_buf[0] = '<';
                    dlen = 1;
                } else if (elen == 2 && memcmp(src + i + 1, "gt", 2) == 0) {
                    decoded_buf[0] = '>';
                    dlen = 1;
                } else if (elen == 4 && memcmp(src + i + 1, "quot", 4) == 0) {
                    decoded_buf[0] = '"';
                    dlen = 1;
                } else if (elen == 4 && memcmp(src + i + 1, "apos", 4) == 0) {
                    decoded_buf[0] = '\'';
                    dlen = 1;
                } else if (elen >= 2 && src[i + 1] == '#') {
                    uint32_t cp = 0;
                    int ok = 1;
                    if (src[i + 2] == 'x' || src[i + 2] == 'X') {
                        if (elen <= 2) ok = 0;
                        for (size_t j = 3; j < elen && ok; j++) {
                            int hv = hex_val(src[i + 1 + j]);
                            if (hv < 0) ok = 0;
                            else cp = (cp << 4) | (uint32_t)hv;
                        }
                    } else {
                        for (size_t j = 2; j < elen && ok; j++) {
                            char ch = src[i + 1 + j];
                            if (ch < '0' || ch > '9') ok = 0;
                            else cp = cp * 10U + (uint32_t)(ch - '0');
                        }
                    }
                    if (ok && cp > 0 && encode_utf8(cp, decoded_buf, sizeof(decoded_buf), &dlen) == 0) {
                        /* encoded */
                    } else {
                        dlen = 0;
                    }
                }
                if (dlen > 0) {
                    if (pos + dlen >= dst_cap) return -1;
                    memcpy(dst + pos, decoded_buf, dlen);
                    pos += dlen;
                    i = (size_t)(semi - src) + 1;
                    continue;
                }
            }
        }
        if (pos + 1 >= dst_cap) return -1;
        dst[pos++] = src[i++];
    }
    dst[pos] = '\0';
    return 0;
}

static int parse_nonneg_real_str(const char *s, double *out_val) {
    if (!s || !out_val) return -1;
    while (*s != '\0' && isspace((unsigned char)*s)) s++;
    if (*s == '\0') return -1;
    char *end = NULL;
    double v = strtod(s, &end);
    if (!end || end == s) return -1;
    while (*end != '\0' && isspace((unsigned char)*end)) end++;
    if (*end != '\0') return -1;
    if (!(v == v) || (v - v) != 0.0 || v < 0.0) return -1;
    *out_val = v;
    return 0;
}

static int parse_unit_ratio_str(const char *s, double *out_val) {
    double v = 0.0;
    if (parse_nonneg_real_str(s, &v) != 0) return -1;
    if (v < 0.0 || v > 1.0) return -1;
    *out_val = v;
    return 0;
}

static int parse_bool_str(const char *s, int *out_bool) {
    if (!s || !out_bool) return -1;
    while (*s != '\0' && isspace((unsigned char)*s)) s++;
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1])) len--;
    if ((len == 4 && ascii_strncasecmp(s, "true", 4) == 0) ||
        (len == 1 && s[0] == '1')) {
        *out_bool = 1;
        return 0;
    }
    if ((len == 5 && ascii_strncasecmp(s, "false", 5) == 0) ||
        (len == 1 && s[0] == '0')) {
        *out_bool = 0;
        return 0;
    }
    double dv = 0.0;
    if (parse_nonneg_real_str(s, &dv) == 0) {
        if (dv == 1.0) {
            *out_bool = 1;
            return 0;
        }
        if (dv == 0.0) {
            *out_bool = 0;
            return 0;
        }
    }
    return -1;
}

static void skip_xml_ws_and_comments(const char *s, size_t len, size_t *idx) {
    while (*idx < len) {
        skip_ws(s, len, idx);
        if (*idx + 4 <= len && memcmp(s + *idx, "<!--", 4) == 0) {
            size_t end_c = *idx + 4;
            while (end_c + 3 <= len && memcmp(s + end_c, "-->", 3) != 0) {
                end_c++;
            }
            if (end_c + 3 <= len) {
                *idx = end_c + 3;
                continue;
            }
            *idx = len;
            return;
        }
        if (*idx + 2 <= len && memcmp(s + *idx, "<?", 2) == 0) {
            size_t end_pi = *idx + 2;
            while (end_pi + 2 <= len && memcmp(s + end_pi, "?>", 2) != 0) {
                end_pi++;
            }
            if (end_pi + 2 <= len) {
                *idx = end_pi + 2;
                continue;
            }
            *idx = len;
            return;
        }
        if (*idx + 2 <= len && memcmp(s + *idx, "<!", 2) == 0) {
            size_t end_dt = *idx + 2;
            while (end_dt < len && s[end_dt] != '>') {
                end_dt++;
            }
            if (end_dt < len) {
                *idx = end_dt + 1;
                continue;
            }
            *idx = len;
            return;
        }
        break;
    }
}

static int read_plist_tag_header(const char *s,
                                 size_t len,
                                 size_t *idx,
                                 char *tag_name,
                                 size_t tag_cap,
                                 int *out_is_closing,
                                 int *out_self_closing) {
    if (out_is_closing) *out_is_closing = 0;
    if (out_self_closing) *out_self_closing = 0;
    skip_xml_ws_and_comments(s, len, idx);
    if (*idx >= len || s[*idx] != '<') return -1;
    (*idx)++;
    const char *gt = memchr(s + *idx, '>', len - *idx);
    if (!gt) return -1;

    size_t inside_len = (size_t)(gt - (s + *idx));
    const char *inside = s + *idx;
    *idx = (size_t)(gt - s) + 1;

    while (inside_len > 0 && isspace((unsigned char)*inside)) {
        inside++;
        inside_len--;
    }
    if (inside_len == 0) return -1;

    int is_close = 0;
    if (inside[0] == '/') {
        is_close = 1;
        inside++;
        inside_len--;
    }
    int self_closing = 0;
    if (!is_close && inside_len > 0 && inside[inside_len - 1] == '/') {
        self_closing = 1;
        inside_len--;
    }
    while (inside_len > 0 && isspace((unsigned char)inside[inside_len - 1])) inside_len--;
    for (size_t i = 0; i < inside_len; i++) {
        if (isspace((unsigned char)inside[i])) {
            inside_len = i;
            break;
        }
    }
    if (inside_len == 0 || inside_len >= tag_cap) return -1;
    memcpy(tag_name, inside, inside_len);
    tag_name[inside_len] = '\0';

    if (out_is_closing) *out_is_closing = is_close;
    if (out_self_closing) *out_self_closing = self_closing;
    return 0;
}

static int read_plist_scalar_body(const char *s,
                                  size_t len,
                                  size_t *idx,
                                  const char *tag_name,
                                  char *val_out,
                                  size_t val_cap) {
    char close_tag[64];
    int clen = snprintf(close_tag, sizeof(close_tag), "</%s>", tag_name);
    if (clen <= 0 || (size_t)clen >= sizeof(close_tag)) return -1;

    size_t body_start = *idx;
    size_t pos = body_start;
    int found_close = 0;
    while (pos + (size_t)clen <= len) {
        if (memcmp(s + pos, close_tag, (size_t)clen) == 0) {
            found_close = 1;
            break;
        }
        pos++;
    }
    if (!found_close) return -1;

    if (val_out && val_cap > 0) {
        if (decode_xml_entities(s + body_start, pos - body_start, val_out, val_cap) != 0) {
            return -1;
        }
    }
    *idx = pos + (size_t)clen;
    return 0;
}

static int skip_plist_value(const char *s, size_t len, size_t *idx, int depth) {
    if (depth > 24) return -1;
    char tag[32];
    int is_close = 0;
    int self_close = 0;
    if (read_plist_tag_header(s, len, idx, tag, sizeof(tag), &is_close, &self_close) != 0) {
        return -1;
    }
    if (is_close) return -1;
    if (self_close) return 0;

    if (strcmp(tag, "dict") == 0 || strcmp(tag, "array") == 0) {
        while (*idx < len) {
            size_t peek = *idx;
            char next_tag[32];
            int nclose = 0;
            int nself = 0;
            if (read_plist_tag_header(s, len, &peek, next_tag, sizeof(next_tag), &nclose, &nself) != 0) {
                return -1;
            }
            if (nclose && strcmp(next_tag, tag) == 0) {
                *idx = peek;
                return 0;
            }
            if (strcmp(tag, "dict") == 0) {
                if (nclose || nself || strcmp(next_tag, "key") != 0) return -1;
                *idx = peek;
                if (read_plist_scalar_body(s, len, idx, "key", NULL, 0) != 0) return -1;
                if (skip_plist_value(s, len, idx, depth + 1) != 0) return -1;
            } else {
                if (skip_plist_value(s, len, idx, depth + 1) != 0) return -1;
            }
        }
        return -1;
    }
    return read_plist_scalar_body(s, len, idx, tag, NULL, 0);
}

static int find_plist_root_dict(const char *s,
                                size_t len,
                                size_t *out_idx,
                                int *out_empty_self_closing) {
    if (!s || !out_idx || !out_empty_self_closing) return -1;
    *out_empty_self_closing = 0;
    size_t idx = 0;
    char tag[32];
    int is_close = 0;
    int self_close = 0;

    if (read_plist_tag_header(s, len, &idx, tag, sizeof(tag), &is_close, &self_close) != 0) {
        return -1;
    }
    if (is_close) return -1;

    if (strcmp(tag, "plist") == 0) {
        if (self_close) {
            *out_empty_self_closing = 1;
            *out_idx = idx;
            return 0;
        }
        if (read_plist_tag_header(s, len, &idx, tag, sizeof(tag), &is_close, &self_close) != 0) {
            return -1;
        }
        if (is_close) return -1;
    }

    if (strcmp(tag, "dict") != 0) {
        return -1;
    }
    *out_empty_self_closing = self_close;
    *out_idx = idx;
    return 0;
}

/* ==================== /Applications Reverse Scanner ==================== */

void mb_app_registry_init(mb_app_registry_t *reg) {
    if (!reg) return;
    memset(reg, 0, sizeof(*reg));
}

int mb_app_registry_add(mb_app_registry_t *reg,
                        const char *bundle_id,
                        const char *alias,
                        int is_primary_display_name) {
    if (!reg || !bundle_id || bundle_id[0] == '\0') {
        return -1;
    }
    char clean_id[128];
    if (trim_copy(bundle_id, clean_id, sizeof(clean_id)) != 0 || clean_id[0] == '\0') {
        return -1;
    }

    mb_app_entry_t *entry = NULL;
    for (size_t i = 0; i < reg->count && i < MB_APP_MAX_ENTRIES; i++) {
        if (ascii_strcasecmp_full(reg->apps[i].bundle_id, clean_id) == 0) {
            entry = &reg->apps[i];
            break;
        }
    }
    if (!entry) {
        if (reg->count >= MB_APP_MAX_ENTRIES) {
            return -1;
        }
        entry = &reg->apps[reg->count++];
        memset(entry, 0, sizeof(*entry));
        snprintf(entry->bundle_id, sizeof(entry->bundle_id), "%s", clean_id);
    }

    if (alias && alias[0] != '\0') {
        char clean_alias[128];
        if (trim_copy(alias, clean_alias, sizeof(clean_alias)) == 0 && clean_alias[0] != '\0') {
            if (is_primary_display_name || entry->display_name[0] == '\0') {
                snprintf(entry->display_name, sizeof(entry->display_name), "%s", clean_alias);
            }
            int dup = 0;
            for (size_t j = 0; j < entry->alias_count && j < MB_APP_MAX_ALIASES; j++) {
                if (ascii_strcasecmp_full(entry->aliases[j], clean_alias) == 0) {
                    dup = 1;
                    break;
                }
            }
            if (!dup && entry->alias_count < MB_APP_MAX_ALIASES) {
                snprintf(entry->aliases[entry->alias_count++], 128, "%s", clean_alias);
            }
        }
    }
    return 0;
}

static int parse_info_plist_xml(const char *s,
                                size_t len,
                                char *out_bundle_id,
                                size_t id_cap,
                                char *out_display_name,
                                size_t disp_cap,
                                char *out_bundle_name,
                                size_t name_cap) {
    out_bundle_id[0] = '\0';
    out_display_name[0] = '\0';
    out_bundle_name[0] = '\0';

    size_t idx = 0;
    int empty_dict = 0;
    if (find_plist_root_dict(s, len, &idx, &empty_dict) != 0) {
        return -1;
    }
    if (empty_dict) {
        return 0;
    }

    while (idx < len) {
        char tag[32];
        int is_close = 0;
        int self_close = 0;
        if (read_plist_tag_header(s, len, &idx, tag, sizeof(tag), &is_close, &self_close) != 0) {
            return -1;
        }
        if (is_close) {
            return (strcmp(tag, "dict") == 0) ? 0 : -1;
        }
        if (self_close || strcmp(tag, "key") != 0) {
            return -1;
        }

        char key_buf[128];
        if (read_plist_scalar_body(s, len, &idx, "key", key_buf, sizeof(key_buf)) != 0) {
            return -1;
        }

        if (strcmp(key_buf, "CFBundleIdentifier") == 0 ||
            strcmp(key_buf, "CFBundleDisplayName") == 0 ||
            strcmp(key_buf, "CFBundleName") == 0) {
            char vtag[32];
            int vclose = 0;
            int vself = 0;
            if (read_plist_tag_header(s, len, &idx, vtag, sizeof(vtag), &vclose, &vself) != 0) {
                return -1;
            }
            if (vclose) return -1;
            if (strcmp(vtag, "dict") == 0 || strcmp(vtag, "array") == 0) {
                if (!vself) {
                    while (idx < len) {
                        size_t peek = idx;
                        char ntag[32];
                        int nclose = 0;
                        int nself = 0;
                        if (read_plist_tag_header(s, len, &peek, ntag, sizeof(ntag), &nclose, &nself) != 0) {
                            return -1;
                        }
                        if (nclose && strcmp(ntag, vtag) == 0) {
                            idx = peek;
                            break;
                        }
                        if (strcmp(vtag, "dict") == 0) {
                            if (nclose || nself || strcmp(ntag, "key") != 0) return -1;
                            idx = peek;
                            if (read_plist_scalar_body(s, len, &idx, "key", NULL, 0) != 0) return -1;
                        }
                        if (skip_plist_value(s, len, &idx, 1) != 0) return -1;
                    }
                }
                continue;
            }
            char val_buf[256];
            val_buf[0] = '\0';
            if (!vself) {
                if (read_plist_scalar_body(s, len, &idx, vtag, val_buf, sizeof(val_buf)) != 0) {
                    return -1;
                }
            }
            if (strcmp(vtag, "string") == 0 && val_buf[0] != '\0') {
                size_t vlen = strlen(val_buf);
                if (strcmp(key_buf, "CFBundleIdentifier") == 0 && id_cap > 0) {
                    size_t cpy = (vlen < id_cap) ? vlen : (id_cap - 1);
                    memcpy(out_bundle_id, val_buf, cpy);
                    out_bundle_id[cpy] = '\0';
                } else if (strcmp(key_buf, "CFBundleDisplayName") == 0 && disp_cap > 0) {
                    size_t cpy = (vlen < disp_cap) ? vlen : (disp_cap - 1);
                    memcpy(out_display_name, val_buf, cpy);
                    out_display_name[cpy] = '\0';
                } else if (strcmp(key_buf, "CFBundleName") == 0 && name_cap > 0) {
                    size_t cpy = (vlen < name_cap) ? vlen : (name_cap - 1);
                    memcpy(out_bundle_name, val_buf, cpy);
                    out_bundle_name[cpy] = '\0';
                }
            }
        } else {
            if (skip_plist_value(s, len, &idx, 0) != 0) {
                return -1;
            }
        }
    }
    return -1;
}

static int compare_app_entries(const void *a, const void *b) {
    const mb_app_entry_t *ea = (const mb_app_entry_t *)a;
    const mb_app_entry_t *eb = (const mb_app_entry_t *)b;
    return ascii_strcasecmp_full(ea->bundle_id, eb->bundle_id);
}

int mb_scan_applications_dir(const char *apps_dir, mb_app_registry_t *reg) {
    if (!reg) return -1;
    mb_app_registry_init(reg);

    const char *dir = apps_dir;
    if (!dir || dir[0] == '\0') {
        dir = getenv(MB_ENV_APPS_DIR);
    }
    if (!dir || dir[0] == '\0') {
        dir = MB_DEFAULT_APPS_DIR;
    }

    DIR *dp = opendir(dir);
    if (!dp) {
        return -1;
    }

    struct dirent *ent = NULL;
    while ((ent = readdir(dp)) != NULL) {
        const char *name = ent->d_name;
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
            continue;
        }
        size_t nlen = strlen(name);
        if (nlen <= 4 || ascii_strncasecmp(name + nlen - 4, ".app", 4) != 0) {
            continue;
        }

        char app_path[1024];
        if (mb_build_path(app_path, sizeof(app_path), dir, name) != 0) {
            continue;
        }
        struct stat st;
        if (stat(app_path, &st) != 0 || !S_ISDIR(st.st_mode)) {
            continue;
        }

        char plist_path[1100];
        if (mb_build_path(plist_path, sizeof(plist_path), app_path, "Info.plist") != 0) {
            continue;
        }

        size_t plist_len = 0;
        char *plist_buf = read_file_limited(plist_path, 512U * 1024U, &plist_len);
        if (!plist_buf) {
            continue;
        }
        if (plist_len >= 6 && memcmp(plist_buf, "bplist", 6) == 0) {
            free(plist_buf);
            continue;
        }

        char bundle_id[128] = {0};
        char disp_name[128] = {0};
        char bundle_name[128] = {0};
        int prc = parse_info_plist_xml(
            plist_buf, plist_len,
            bundle_id, sizeof(bundle_id),
            disp_name, sizeof(disp_name),
            bundle_name, sizeof(bundle_name));
        free(plist_buf);

        if (prc != 0 || bundle_id[0] == '\0') {
            continue;
        }

        char app_dir_alias[128];
        size_t base_len = nlen - 4;
        if (base_len >= sizeof(app_dir_alias)) {
            base_len = sizeof(app_dir_alias) - 1;
        }
        memcpy(app_dir_alias, name, base_len);
        app_dir_alias[base_len] = '\0';

        (void)mb_app_registry_add(reg, bundle_id, app_dir_alias, 0);
        if (bundle_name[0] != '\0') {
            (void)mb_app_registry_add(reg, bundle_id, bundle_name, 1);
        }
        if (disp_name[0] != '\0') {
            (void)mb_app_registry_add(reg, bundle_id, disp_name, 1);
        }
    }
    closedir(dp);

    if (reg->count > 1) {
        qsort(reg->apps, reg->count, sizeof(reg->apps[0]), compare_app_entries);
    }
    return 0;
}

int mb_resolve_app_identifier(const mb_app_registry_t *reg,
                              const char *input_key,
                              char *out_bundle_id,
                              size_t out_cap) {
    if (!reg || !input_key || !out_bundle_id || out_cap == 0) {
        return -1;
    }
    out_bundle_id[0] = '\0';

    char trimmed[128];
    if (trim_copy(input_key, trimmed, sizeof(trimmed)) != 0 || trimmed[0] == '\0') {
        return -1;
    }

    for (size_t i = 0; i < reg->count && i < MB_APP_MAX_ENTRIES; i++) {
        if (ascii_strcasecmp_full(reg->apps[i].bundle_id, trimmed) == 0) {
            if (strlen(reg->apps[i].bundle_id) >= out_cap) return -1;
            snprintf(out_bundle_id, out_cap, "%s", reg->apps[i].bundle_id);
            return 0;
        }
    }

    for (size_t i = 0; i < reg->count && i < MB_APP_MAX_ENTRIES; i++) {
        if (reg->apps[i].display_name[0] != '\0' &&
            ascii_strcasecmp_full(reg->apps[i].display_name, trimmed) == 0) {
            if (strlen(reg->apps[i].bundle_id) >= out_cap) return -1;
            snprintf(out_bundle_id, out_cap, "%s", reg->apps[i].bundle_id);
            return 0;
        }
    }

    for (size_t i = 0; i < reg->count && i < MB_APP_MAX_ENTRIES; i++) {
        for (size_t j = 0; j < reg->apps[i].alias_count && j < MB_APP_MAX_ALIASES; j++) {
            if (ascii_strcasecmp_full(reg->apps[i].aliases[j], trimmed) == 0) {
                if (strlen(reg->apps[i].bundle_id) >= out_cap) return -1;
                snprintf(out_bundle_id, out_cap, "%s", reg->apps[i].bundle_id);
                return 0;
            }
        }
    }

    return -1;
}

int mb_format_app_registry_list(const mb_app_registry_t *reg,
                                char *out,
                                size_t out_cap) {
    if (!out || out_cap == 0) return -1;
    out[0] = '\0';
    if (!reg || reg->count == 0) {
        int n = snprintf(out, out_cap, "\xe6\x9c\xaa\xe6\x89\xab\xe6\x8f\x8f\xe5\x88\xb0\xe5\xba\x94\xe7\x94\xa8 (/Applications \xe4\xb8\xba\xe7\xa9\xba)");
        if (n < 0 || (size_t)n >= out_cap) return -1;
        return n;
    }

    size_t pos = 0;
    int hdr = snprintf(out, out_cap, "\xe5\xba\x94\xe7\x94\xa8\xe5\x88\x97\xe8\xa1\xa8 (\xe5\x85\xb1 %zu \xe4\xb8\xaa):", reg->count);
    if (hdr < 0 || (size_t)hdr >= out_cap) return -1;
    pos = (size_t)hdr;

    for (size_t i = 0; i < reg->count && i < MB_APP_MAX_ENTRIES; i++) {
        const mb_app_entry_t *e = &reg->apps[i];
        const char *label = e->display_name[0] != '\0'
            ? e->display_name
            : (e->alias_count > 0 ? e->aliases[0] : e->bundle_id);
        char line[300];
        int llen = snprintf(line, sizeof(line), "\n%s -> %s", label, e->bundle_id);
        if (llen <= 0) continue;
        if (pos + (size_t)llen + 32 >= out_cap) {
            int trunc_n = snprintf(out + pos, out_cap - pos, "\n...");
            if (trunc_n > 0 && pos + (size_t)trunc_n < out_cap) {
                pos += (size_t)trunc_n;
            }
            break;
        }
        memcpy(out + pos, line, (size_t)llen);
        pos += (size_t)llen;
        out[pos] = '\0';
    }
    return (int)pos;
}

/* ==================== Dual-layer Banner Store & Plist ==================== */

void mb_banner_defaults_init(mb_banner_defaults_t *defaults) {
    if (!defaults) return;
    memset(defaults, 0, sizeof(*defaults));
    defaults->top_offset_ratio = MB_BANNER_DEFAULT_TOP_OFFSET_RATIO;
    defaults->show_title = MB_BANNER_DEFAULT_SHOW_TITLE;
    defaults->font_size = MB_BANNER_DEFAULT_FONT_SIZE;
    defaults->font_name[0] = '\0';
}

void mb_banner_app_override_init(mb_banner_app_override_t *ov, const char *app_name) {
    if (!ov) return;
    memset(ov, 0, sizeof(*ov));
    if (app_name && app_name[0] != '\0') {
        snprintf(ov->app_name, sizeof(ov->app_name), "%s", app_name);
    }
    ov->top_offset_ratio = MB_BANNER_DEFAULT_TOP_OFFSET_RATIO;
    ov->show_title = MB_BANNER_DEFAULT_SHOW_TITLE;
    ov->font_size = MB_BANNER_DEFAULT_FONT_SIZE;
    ov->font_name[0] = '\0';
    ov->field_mask = 0;
}

void mb_banner_store_init(mb_banner_store_t *store) {
    if (!store) return;
    memset(store, 0, sizeof(*store));
    mb_banner_defaults_init(&store->banner);

    mb_banner_app_override_init(&store->apps[0], MB_DEFAULT_SMS_APP_ID);
    store->apps[0].field_mask = MB_BANNER_FIELD_SHOW_TITLE;
    store->apps[0].show_title = 1;

    mb_banner_app_override_init(&store->apps[1], MB_DEFAULT_PHOTOS_APP_ID);
    store->apps[1].field_mask = MB_BANNER_FIELD_FONT_SIZE;
    store->apps[1].font_size = MB_BANNER_PHOTOS_DEFAULT_FONT_SIZE;

    store->count = 2;
}

int mb_banner_store_find_index(const mb_banner_store_t *store, const char *app_name) {
    if (!store || !app_name || app_name[0] == '\0') return -1;
    for (size_t i = 0; i < store->count && i < MB_BANNER_MAX_APPS; i++) {
        if (ascii_strcasecmp_full(store->apps[i].app_name, app_name) == 0) {
            return (int)i;
        }
    }
    return -1;
}

mb_banner_app_override_t *mb_banner_store_upsert(mb_banner_store_t *store, const char *app_name) {
    if (!store || !app_name || app_name[0] == '\0') return NULL;
    int idx = mb_banner_store_find_index(store, app_name);
    if (idx >= 0) {
        return &store->apps[idx];
    }
    if (store->count >= MB_BANNER_MAX_APPS) {
        return NULL;
    }
    mb_banner_app_override_t *slot = &store->apps[store->count++];
    mb_banner_app_override_init(slot, app_name);
    return slot;
}

int mb_banner_store_remove(mb_banner_store_t *store, const char *app_name) {
    int idx = mb_banner_store_find_index(store, app_name);
    if (idx < 0) return -1;
    for (size_t i = (size_t)idx; i + 1 < store->count; i++) {
        store->apps[i] = store->apps[i + 1];
    }
    store->count--;
    memset(&store->apps[store->count], 0, sizeof(store->apps[store->count]));
    return 0;
}

static int parse_banner_fields_dict(const char *s,
                                    size_t len,
                                    size_t *idx,
                                    mb_banner_defaults_t *defaults_out,
                                    mb_banner_app_override_t *override_out) {
    while (*idx < len) {
        char tag[32];
        int is_close = 0;
        int self_close = 0;
        if (read_plist_tag_header(s, len, idx, tag, sizeof(tag), &is_close, &self_close) != 0) {
            return -1;
        }
        if (is_close) {
            return (strcmp(tag, "dict") == 0) ? 0 : -1;
        }
        if (self_close || strcmp(tag, "key") != 0) {
            return -1;
        }

        char key_buf[128];
        if (read_plist_scalar_body(s, len, idx, "key", key_buf, sizeof(key_buf)) != 0) {
            return -1;
        }

        char vtag[32];
        int vclose = 0;
        int vself = 0;
        if (read_plist_tag_header(s, len, idx, vtag, sizeof(vtag), &vclose, &vself) != 0) {
            return -1;
        }
        if (vclose) return -1;

        if (strcmp(vtag, "dict") == 0 || strcmp(vtag, "array") == 0) {
            if (!vself) {
                while (*idx < len) {
                    size_t peek = *idx;
                    char ntag[32];
                    int nclose = 0;
                    int nself = 0;
                    if (read_plist_tag_header(s, len, &peek, ntag, sizeof(ntag), &nclose, &nself) != 0) {
                        return -1;
                    }
                    if (nclose && strcmp(ntag, vtag) == 0) {
                        *idx = peek;
                        break;
                    }
                    if (strcmp(vtag, "dict") == 0) {
                        if (nclose || nself || strcmp(ntag, "key") != 0) return -1;
                        *idx = peek;
                        if (read_plist_scalar_body(s, len, idx, "key", NULL, 0) != 0) return -1;
                    }
                    if (skip_plist_value(s, len, idx, 1) != 0) {
                        return -1;
                    }
                }
            }
            continue;
        }

        char val_buf[512];
        val_buf[0] = '\0';
        if (!vself) {
            if (read_plist_scalar_body(s, len, idx, vtag, val_buf, sizeof(val_buf)) != 0) {
                return -1;
            }
        }

        if (strcmp(key_buf, "top_offset_ratio") == 0) {
            double v = 0.0;
            if ((strcmp(vtag, "real") == 0 || strcmp(vtag, "integer") == 0 ||
                 strcmp(vtag, "string") == 0) &&
                parse_unit_ratio_str(val_buf, &v) == 0) {
                if (defaults_out) defaults_out->top_offset_ratio = v;
                if (override_out) {
                    override_out->top_offset_ratio = v;
                    override_out->field_mask |= MB_BANNER_FIELD_TOP_OFFSET_RATIO;
                }
            }
        } else if (strcmp(key_buf, "show_title") == 0 || strcmp(key_buf, "title") == 0) {
            int b = 0;
            int valid = 0;
            if (strcmp(vtag, "true") == 0) {
                b = 1;
                valid = 1;
            } else if (strcmp(vtag, "false") == 0) {
                b = 0;
                valid = 1;
            } else if (strcmp(vtag, "integer") == 0 || strcmp(vtag, "real") == 0 ||
                       strcmp(vtag, "string") == 0) {
                if (parse_bool_str(val_buf, &b) == 0) {
                    valid = 1;
                }
            }
            if (valid) {
                if (defaults_out) defaults_out->show_title = b;
                if (override_out) {
                    override_out->show_title = b;
                    override_out->field_mask |= MB_BANNER_FIELD_SHOW_TITLE;
                }
            }
        } else if (strcmp(key_buf, "font_size") == 0) {
            double v = 0.0;
            if ((strcmp(vtag, "real") == 0 || strcmp(vtag, "integer") == 0 ||
                 strcmp(vtag, "string") == 0) &&
                parse_nonneg_real_str(val_buf, &v) == 0) {
                if (defaults_out) defaults_out->font_size = v;
                if (override_out) {
                    override_out->font_size = v;
                    override_out->field_mask |= MB_BANNER_FIELD_FONT_SIZE;
                }
            }
        } else if (strcmp(key_buf, "font_name") == 0) {
            size_t vlen = strlen(val_buf);
            if (strcmp(vtag, "string") == 0 && vlen < 64) {
                if (defaults_out) {
                    memcpy(defaults_out->font_name, val_buf, vlen + 1);
                }
                if (override_out) {
                    memcpy(override_out->font_name, val_buf, vlen + 1);
                    override_out->field_mask |= MB_BANNER_FIELD_FONT_NAME;
                }
            }
        }
    }
    return -1;
}

static int parse_apps_collection_dict(const char *s,
                                      size_t len,
                                      size_t *idx,
                                      mb_banner_store_t *store) {
    while (*idx < len) {
        char tag[32];
        int is_close = 0;
        int self_close = 0;
        if (read_plist_tag_header(s, len, idx, tag, sizeof(tag), &is_close, &self_close) != 0) {
            return -1;
        }
        if (is_close) {
            return (strcmp(tag, "dict") == 0) ? 0 : -1;
        }
        if (self_close || strcmp(tag, "key") != 0) {
            return -1;
        }

        char app_key[128];
        if (read_plist_scalar_body(s, len, idx, "key", app_key, sizeof(app_key)) != 0) {
            return -1;
        }

        char vtag[32];
        int vclose = 0;
        int vself = 0;
        if (read_plist_tag_header(s, len, idx, vtag, sizeof(vtag), &vclose, &vself) != 0) {
            return -1;
        }
        if (vclose) return -1;

        if (strcmp(vtag, "dict") == 0) {
            mb_banner_app_override_t *ov = mb_banner_store_upsert(store, app_key);
            if (vself) {
                continue;
            }
            mb_banner_app_override_t scratch;
            if (!ov) {
                mb_banner_app_override_init(&scratch, app_key);
                ov = &scratch;
            }
            if (parse_banner_fields_dict(s, len, idx, NULL, ov) != 0) {
                return -1;
            }
        } else if (!vself) {
            if (strcmp(vtag, "array") == 0) {
                while (*idx < len) {
                    size_t peek = *idx;
                    char ntag[32];
                    int nclose = 0;
                    int nself = 0;
                    if (read_plist_tag_header(s, len, &peek, ntag, sizeof(ntag), &nclose, &nself) != 0) {
                        return -1;
                    }
                    if (nclose && strcmp(ntag, "array") == 0) {
                        *idx = peek;
                        break;
                    }
                    if (skip_plist_value(s, len, idx, 1) != 0) return -1;
                }
            } else if (read_plist_scalar_body(s, len, idx, vtag, NULL, 0) != 0) {
                return -1;
            }
        }
    }
    return -1;
}

int mb_read_banner_plist(const char *plist_path, mb_banner_store_t *out_store) {
    if (out_store) {
        mb_banner_store_init(out_store);
    }
    if (!plist_path || plist_path[0] == '\0' || !out_store) {
        return -1;
    }

    size_t total = 0;
    char *buf = read_file_limited(plist_path, 256U * 1024U, &total);
    if (!buf) {
        return -1;
    }
    if (total >= 6 && memcmp(buf, "bplist", 6) == 0) {
        free(buf);
        return -1;
    }

    size_t idx = 0;
    int empty_root = 0;
    if (find_plist_root_dict(buf, total, &idx, &empty_root) != 0) {
        free(buf);
        return -1;
    }
    if (empty_root) {
        mb_banner_defaults_init(&out_store->banner);
        out_store->count = 0;
        free(buf);
        return 0;
    }

    mb_banner_store_t parsed;
    memset(&parsed, 0, sizeof(parsed));
    mb_banner_defaults_init(&parsed.banner);

    int saw_banner = 0;
    int saw_apps = 0;
    int saw_any_key = 0;

    while (idx < total) {
        char tag[32];
        int is_close = 0;
        int self_close = 0;
        if (read_plist_tag_header(buf, total, &idx, tag, sizeof(tag), &is_close, &self_close) != 0) {
            free(buf);
            return -1;
        }
        if (is_close) {
            if (strcmp(tag, "dict") != 0) {
                free(buf);
                return -1;
            }
            if (saw_any_key && !saw_banner && !saw_apps) {
                free(buf);
                return -1;
            }
            *out_store = parsed;
            free(buf);
            return 0;
        }
        if (self_close || strcmp(tag, "key") != 0) {
            free(buf);
            return -1;
        }

        char root_key[128];
        if (read_plist_scalar_body(buf, total, &idx, "key", root_key, sizeof(root_key)) != 0) {
            free(buf);
            return -1;
        }
        saw_any_key = 1;

        if (strcmp(root_key, "banner") == 0) {
            char vtag[32];
            int vclose = 0;
            int vself = 0;
            if (read_plist_tag_header(buf, total, &idx, vtag, sizeof(vtag), &vclose, &vself) != 0) {
                free(buf);
                return -1;
            }
            if (vclose || strcmp(vtag, "dict") != 0) {
                free(buf);
                return -1;
            }
            saw_banner = 1;
            if (!vself && parse_banner_fields_dict(buf, total, &idx, &parsed.banner, NULL) != 0) {
                free(buf);
                return -1;
            }
        } else if (strcmp(root_key, "apps") == 0) {
            char vtag[32];
            int vclose = 0;
            int vself = 0;
            if (read_plist_tag_header(buf, total, &idx, vtag, sizeof(vtag), &vclose, &vself) != 0) {
                free(buf);
                return -1;
            }
            if (vclose || strcmp(vtag, "dict") != 0) {
                free(buf);
                return -1;
            }
            saw_apps = 1;
            if (!vself && parse_apps_collection_dict(buf, total, &idx, &parsed) != 0) {
                free(buf);
                return -1;
            }
        } else {
            if (skip_plist_value(buf, total, &idx, 0) != 0) {
                free(buf);
                return -1;
            }
        }
    }

    free(buf);
    return -1;
}

static int append_fmt(char *buf, size_t cap, size_t *pos, const char *fmt, ...) {
    if (!buf || !pos || *pos >= cap || !fmt) return -1;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf + *pos, cap - *pos, fmt, ap);
    va_end(ap);
    if (n < 0 || *pos + (size_t)n >= cap) {
        return -1;
    }
    *pos += (size_t)n;
    return 0;
}

int mb_write_banner_plist(const char *plist_path, const mb_banner_store_t *store) {
    if (!plist_path || plist_path[0] == '\0' || !store) {
        return -1;
    }
    if (store->banner.top_offset_ratio < 0.0 || store->banner.top_offset_ratio > 1.0 ||
        store->banner.font_size < 0.0) {
        return -1;
    }

    char xml[32768];
    size_t pos = 0;
    char ratio_buf[48], font_sz_buf[48];
    format_banner_real(store->banner.top_offset_ratio, ratio_buf, sizeof(ratio_buf));
    format_banner_real(store->banner.font_size, font_sz_buf, sizeof(font_sz_buf));

    char esc_def_font[256];
    size_t pf = 0;
    if (append_xml_escaped(esc_def_font, sizeof(esc_def_font), &pf, store->banner.font_name) != 0) {
        return -1;
    }

    if (append_fmt(xml, sizeof(xml), &pos,
                   "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                   "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" "
                   "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
                   "<plist version=\"1.0\">\n"
                   "<dict>\n"
                   "\t<key>banner</key>\n"
                   "\t<dict>\n"
                   "\t\t<key>top_offset_ratio</key>\n"
                   "\t\t<real>%s</real>\n"
                   "\t\t<key>show_title</key>\n"
                   "\t\t<%s/>\n"
                   "\t\t<key>font_size</key>\n"
                   "\t\t<real>%s</real>\n",
                   ratio_buf,
                   store->banner.show_title ? "true" : "false",
                   font_sz_buf) != 0) {
        return -1;
    }
    if (esc_def_font[0] != '\0') {
        if (append_fmt(xml, sizeof(xml), &pos,
                       "\t\t<key>font_name</key>\n"
                       "\t\t<string>%s</string>\n",
                       esc_def_font) != 0) {
            return -1;
        }
    }
    if (append_fmt(xml, sizeof(xml), &pos,
                   "\t</dict>\n"
                   "\t<key>apps</key>\n"
                   "\t<dict>\n") != 0) {
        return -1;
    }

    for (size_t i = 0; i < store->count && i < MB_BANNER_MAX_APPS; i++) {
        const mb_banner_app_override_t *ov = &store->apps[i];
        if (ov->app_name[0] == '\0') continue;

        char esc_app[512];
        size_t pa = 0;
        if (append_xml_escaped(esc_app, sizeof(esc_app), &pa, ov->app_name) != 0) return -1;

        if (append_fmt(xml, sizeof(xml), &pos,
                       "\t\t<key>%s</key>\n"
                       "\t\t<dict>\n",
                       esc_app) != 0) {
            return -1;
        }

        if ((ov->field_mask & MB_BANNER_FIELD_TOP_OFFSET_RATIO) != 0) {
            if (ov->top_offset_ratio < 0.0 || ov->top_offset_ratio > 1.0) return -1;
            format_banner_real(ov->top_offset_ratio, ratio_buf, sizeof(ratio_buf));
            if (append_fmt(xml, sizeof(xml), &pos,
                           "\t\t\t<key>top_offset_ratio</key>\n"
                           "\t\t\t<real>%s</real>\n",
                           ratio_buf) != 0) {
                return -1;
            }
        }
        if ((ov->field_mask & MB_BANNER_FIELD_SHOW_TITLE) != 0) {
            if (append_fmt(xml, sizeof(xml), &pos,
                           "\t\t\t<key>show_title</key>\n"
                           "\t\t\t<%s/>\n",
                           ov->show_title ? "true" : "false") != 0) {
                return -1;
            }
        }
        if ((ov->field_mask & MB_BANNER_FIELD_FONT_SIZE) != 0) {
            if (ov->font_size < 0.0) return -1;
            format_banner_real(ov->font_size, font_sz_buf, sizeof(font_sz_buf));
            if (append_fmt(xml, sizeof(xml), &pos,
                           "\t\t\t<key>font_size</key>\n"
                           "\t\t\t<real>%s</real>\n",
                           font_sz_buf) != 0) {
                return -1;
            }
        }
        if ((ov->field_mask & MB_BANNER_FIELD_FONT_NAME) != 0) {
            char esc_font[256];
            size_t pfn = 0;
            if (append_xml_escaped(esc_font, sizeof(esc_font), &pfn, ov->font_name) != 0) return -1;
            if (append_fmt(xml, sizeof(xml), &pos,
                           "\t\t\t<key>font_name</key>\n"
                           "\t\t\t<string>%s</string>\n",
                           esc_font) != 0) {
                return -1;
            }
        }

        if (append_fmt(xml, sizeof(xml), &pos, "\t\t</dict>\n") != 0) {
            return -1;
        }
    }

    if (append_fmt(xml, sizeof(xml), &pos,
                   "\t</dict>\n"
                   "</dict>\n"
                   "</plist>\n") != 0) {
        return -1;
    }
    return write_file_atomic(plist_path, xml, pos);
}

int mb_write_banner_example_json(const char *path) {
    if (!path || path[0] == '\0') {
        return -1;
    }
    static const char kExampleJson[] =
        "{\n"
        "  \"banner\": {\n"
        "    \"top_offset_ratio\": 0.9,\n"
        "    \"show_title\": false,\n"
        "    \"font_size\": 15.0\n"
        "  },\n"
        "  \"apps\": {\n"
        "    \"com.apple.MobileSMS\": {\n"
        "      \"show_title\": true\n"
        "    },\n"
        "    \"com.apple.mobileslideshow\": {\n"
        "      \"font_size\": 5\n"
        "    }\n"
        "  }\n"
        "}\n";
    return write_file_atomic(path, kExampleJson, sizeof(kExampleJson) - 1);
}

int mb_format_banner_store_json(const mb_banner_store_t *store,
                                char *out,
                                size_t out_cap) {
    if (!store || !out || out_cap == 0) return -1;

    size_t pos = 0;
    char ratio_buf[48], font_sz_buf[48];
    format_banner_real(store->banner.top_offset_ratio, ratio_buf, sizeof(ratio_buf));
    format_banner_real(store->banner.font_size, font_sz_buf, sizeof(font_sz_buf));

    if (append_fmt(out, out_cap, &pos,
                   "{\n"
                   "  \"banner\": {\n"
                   "    \"top_offset_ratio\": %s,\n"
                   "    \"show_title\": %s,\n"
                   "    \"font_size\": %s",
                   ratio_buf,
                   store->banner.show_title ? "true" : "false",
                   font_sz_buf) != 0) {
        return -1;
    }
    if (store->banner.font_name[0] != '\0') {
        char esc_font[192];
        if (mb_json_escape(store->banner.font_name, esc_font, sizeof(esc_font)) != 0) return -1;
        if (append_fmt(out, out_cap, &pos, ",\n    \"font_name\": \"%s\"", esc_font) != 0) {
            return -1;
        }
    }
    if (append_fmt(out, out_cap, &pos, "\n  },\n  \"apps\": {") != 0) {
        return -1;
    }

    int first_app = 1;
    for (size_t i = 0; i < store->count && i < MB_BANNER_MAX_APPS; i++) {
        const mb_banner_app_override_t *ov = &store->apps[i];
        if (ov->app_name[0] == '\0') continue;

        char esc_app[256];
        if (mb_json_escape(ov->app_name, esc_app, sizeof(esc_app)) != 0) return -1;
        if (append_fmt(out, out_cap, &pos, "%s\n    \"%s\": {",
                       first_app ? "" : ",", esc_app) != 0) {
            return -1;
        }
        first_app = 0;

        int first_field = 1;
        if ((ov->field_mask & MB_BANNER_FIELD_TOP_OFFSET_RATIO) != 0) {
            format_banner_real(ov->top_offset_ratio, ratio_buf, sizeof(ratio_buf));
            if (append_fmt(out, out_cap, &pos, "%s\n      \"top_offset_ratio\": %s",
                           first_field ? "" : ",", ratio_buf) != 0) {
                return -1;
            }
            first_field = 0;
        }
        if ((ov->field_mask & MB_BANNER_FIELD_SHOW_TITLE) != 0) {
            if (append_fmt(out, out_cap, &pos, "%s\n      \"show_title\": %s",
                           first_field ? "" : ",", ov->show_title ? "true" : "false") != 0) {
                return -1;
            }
            first_field = 0;
        }
        if ((ov->field_mask & MB_BANNER_FIELD_FONT_SIZE) != 0) {
            format_banner_real(ov->font_size, font_sz_buf, sizeof(font_sz_buf));
            if (append_fmt(out, out_cap, &pos, "%s\n      \"font_size\": %s",
                           first_field ? "" : ",", font_sz_buf) != 0) {
                return -1;
            }
            first_field = 0;
        }
        if ((ov->field_mask & MB_BANNER_FIELD_FONT_NAME) != 0) {
            char esc_font[192];
            if (mb_json_escape(ov->font_name, esc_font, sizeof(esc_font)) != 0) return -1;
            if (append_fmt(out, out_cap, &pos, "%s\n      \"font_name\": \"%s\"",
                           first_field ? "" : ",", esc_font) != 0) {
                return -1;
            }
            first_field = 0;
        }
        if (!first_field) {
            if (append_fmt(out, out_cap, &pos, "\n    }") != 0) return -1;
        } else {
            if (append_fmt(out, out_cap, &pos, "}") != 0) return -1;
        }
    }

    if (!first_app) {
        if (append_fmt(out, out_cap, &pos, "\n  }\n}") != 0) return -1;
    } else {
        if (append_fmt(out, out_cap, &pos, "}\n}") != 0) return -1;
    }
    return (int)pos;
}

static void set_apply_err(char *err_buf, size_t err_cap, const char *fmt, ...) {
    if (!err_buf || err_cap == 0 || !fmt) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err_buf, err_cap, fmt, ap);
    va_end(ap);
}

static int parse_json_number_token(const char *s, size_t len, size_t *idx, double *out_val) {
    if (!s || !idx || !out_val) return -1;
    size_t start = *idx;
    while (*idx < len) {
        char ch = s[*idx];
        if (ch == ',' || ch == '}' || ch == ']' ||
            ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') {
            break;
        }
        (*idx)++;
    }
    size_t nlen = *idx - start;
    if (nlen == 0 || nlen >= 64) return -1;
    char first = s[start];
    if (!(first == '-' || isdigit((unsigned char)first))) return -1;

    char buf[64];
    memcpy(buf, s + start, nlen);
    buf[nlen] = '\0';
    char *end = NULL;
    double v = strtod(buf, &end);
    if (!end || *end != '\0') return -1;
    if (!(v == v) || (v - v) != 0.0) return -1;
    *out_val = v;
    return 0;
}

static int parse_json_bool_value(const char *s, size_t len, size_t *idx, int *out_bool) {
    if (!s || !idx || !out_bool) return -1;
    if (*idx + 4 <= len && memcmp(s + *idx, "true", 4) == 0) {
        size_t after = *idx + 4;
        if (after == len || s[after] == ',' || s[after] == '}' || isspace((unsigned char)s[after])) {
            *idx = after;
            *out_bool = 1;
            return 0;
        }
    }
    if (*idx + 5 <= len && memcmp(s + *idx, "false", 5) == 0) {
        size_t after = *idx + 5;
        if (after == len || s[after] == ',' || s[after] == '}' || isspace((unsigned char)s[after])) {
            *idx = after;
            *out_bool = 0;
            return 0;
        }
    }
    double v = 0.0;
    if (parse_json_number_token(s, len, idx, &v) == 0) {
        if (v == 0.0) {
            *out_bool = 0;
            return 0;
        }
        if (v == 1.0) {
            *out_bool = 1;
            return 0;
        }
    }
    return -1;
}

static int consume_json_null(const char *s, size_t len, size_t *idx) {
    if (*idx + 4 <= len && memcmp(s + *idx, "null", 4) == 0) {
        size_t after = *idx + 4;
        if (after == len || s[after] == ',' || s[after] == '}' || isspace((unsigned char)s[after])) {
            *idx = after;
            return 1;
        }
    }
    return 0;
}

static int is_valid_bundle_id_or_wildcard(const char *s) {
    if (!s || s[0] == '\0') return 0;
    if (strcmp(s, "*") == 0) return 1;
    size_t len = strlen(s);
    if (s[0] == '.' || s[len - 1] == '.') return 0;
    int has_dot = 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '.') {
            has_dot = 1;
        } else if (!(isalnum(c) || c == '-' || c == '_')) {
            return 0;
        }
    }
    return has_dot;
}

static int apply_banner_fields_json_obj(const char *s,
                                        size_t len,
                                        size_t *idx,
                                        mb_banner_defaults_t *defaults_out,
                                        mb_banner_app_override_t *override_out,
                                        int *out_fields_seen,
                                        char *err_buf,
                                        size_t err_cap) {
    skip_ws(s, len, idx);
    if (*idx >= len || s[*idx] != '{') {
        set_apply_err(err_buf, err_cap, "expected JSON object {...}");
        return -1;
    }
    (*idx)++;
    skip_ws(s, len, idx);
    if (*idx < len && s[*idx] == '}') {
        (*idx)++;
        return 0;
    }

    char cur_key[128];
    while (*idx < len) {
        skip_ws(s, len, idx);
        if (*idx >= len || s[*idx] != '"') {
            set_apply_err(err_buf, err_cap, "expected JSON string key");
            return -1;
        }
        if (parse_json_string(s, len, idx, cur_key, sizeof(cur_key)) != 0) {
            set_apply_err(err_buf, err_cap, "invalid JSON key string");
            return -1;
        }
        skip_ws(s, len, idx);
        if (*idx >= len || s[*idx] != ':') {
            set_apply_err(err_buf, err_cap, "expected ':' after key '%s'", cur_key);
            return -1;
        }
        (*idx)++;
        skip_ws(s, len, idx);
        if (*idx >= len) {
            set_apply_err(err_buf, err_cap, "missing value for key '%s'", cur_key);
            return -1;
        }

        if (strcmp(cur_key, "top_offset_ratio") == 0) {
            if (override_out && consume_json_null(s, len, idx)) {
                override_out->field_mask &= ~MB_BANNER_FIELD_TOP_OFFSET_RATIO;
                (*out_fields_seen)++;
            } else {
                double v = 0.0;
                if (parse_json_number_token(s, len, idx, &v) != 0) {
                    set_apply_err(err_buf, err_cap, "top_offset_ratio must be a number");
                    return -1;
                }
                if (v < 0.0 || v > 1.0) {
                    set_apply_err(err_buf, err_cap, "top_offset_ratio must be between 0.0 and 1.0");
                    return -1;
                }
                if (defaults_out) defaults_out->top_offset_ratio = v;
                if (override_out) {
                    override_out->top_offset_ratio = v;
                    override_out->field_mask |= MB_BANNER_FIELD_TOP_OFFSET_RATIO;
                }
                (*out_fields_seen)++;
            }
        } else if (strcmp(cur_key, "show_title") == 0 || strcmp(cur_key, "title") == 0) {
            if (override_out && consume_json_null(s, len, idx)) {
                override_out->field_mask &= ~MB_BANNER_FIELD_SHOW_TITLE;
                (*out_fields_seen)++;
            } else {
                int b = 0;
                if (parse_json_bool_value(s, len, idx, &b) != 0) {
                    set_apply_err(err_buf, err_cap, "show_title must be true/false or 0/1");
                    return -1;
                }
                if (defaults_out) defaults_out->show_title = b;
                if (override_out) {
                    override_out->show_title = b;
                    override_out->field_mask |= MB_BANNER_FIELD_SHOW_TITLE;
                }
                (*out_fields_seen)++;
            }
        } else if (strcmp(cur_key, "font_size") == 0) {
            if (override_out && consume_json_null(s, len, idx)) {
                override_out->field_mask &= ~MB_BANNER_FIELD_FONT_SIZE;
                (*out_fields_seen)++;
            } else {
                double v = 0.0;
                if (parse_json_number_token(s, len, idx, &v) != 0) {
                    set_apply_err(err_buf, err_cap, "font_size must be a number");
                    return -1;
                }
                if (v < 0.0) {
                    set_apply_err(err_buf, err_cap, "font_size must be >= 0");
                    return -1;
                }
                if (defaults_out) defaults_out->font_size = v;
                if (override_out) {
                    override_out->font_size = v;
                    override_out->field_mask |= MB_BANNER_FIELD_FONT_SIZE;
                }
                (*out_fields_seen)++;
            }
        } else if (strcmp(cur_key, "font_name") == 0) {
            if (override_out && consume_json_null(s, len, idx)) {
                override_out->field_mask &= ~MB_BANNER_FIELD_FONT_NAME;
                override_out->font_name[0] = '\0';
                (*out_fields_seen)++;
            } else {
                if (s[*idx] != '"') {
                    set_apply_err(err_buf, err_cap, "font_name must be a string");
                    return -1;
                }
                char val[64];
                if (parse_json_string(s, len, idx, val, sizeof(val)) != 0) {
                    set_apply_err(err_buf, err_cap, "invalid or overly long font_name string");
                    return -1;
                }
                if (defaults_out) snprintf(defaults_out->font_name, sizeof(defaults_out->font_name), "%s", val);
                if (override_out) {
                    snprintf(override_out->font_name, sizeof(override_out->font_name), "%s", val);
                    override_out->field_mask |= MB_BANNER_FIELD_FONT_NAME;
                }
                (*out_fields_seen)++;
            }
        } else {
            set_apply_err(err_buf, err_cap, "unknown field '%s'", cur_key);
            return -1;
        }

        skip_ws(s, len, idx);
        if (*idx >= len) {
            set_apply_err(err_buf, err_cap, "unexpected end of JSON");
            return -1;
        }
        if (s[*idx] == ',') {
            (*idx)++;
            continue;
        }
        if (s[*idx] == '}') {
            (*idx)++;
            return 0;
        }
        set_apply_err(err_buf, err_cap, "expected ',' or '}' in JSON");
        return -1;
    }
    set_apply_err(err_buf, err_cap, "unexpected end of JSON object");
    return -1;
}

static int apply_apps_collection_json_obj(const char *s,
                                          size_t len,
                                          size_t *idx,
                                          mb_banner_store_t *store,
                                          const mb_app_registry_t *registry,
                                          int *out_updates_seen,
                                          char *err_buf,
                                          size_t err_cap) {
    skip_ws(s, len, idx);
    if (*idx >= len || s[*idx] != '{') {
        set_apply_err(err_buf, err_cap, "'apps' must be a JSON object");
        return -1;
    }
    (*idx)++;
    skip_ws(s, len, idx);
    if (*idx < len && s[*idx] == '}') {
        (*idx)++;
        return 0;
    }

    char raw_app_key[128];
    while (*idx < len) {
        skip_ws(s, len, idx);
        if (*idx >= len || s[*idx] != '"') {
            set_apply_err(err_buf, err_cap, "expected app key string inside 'apps'");
            return -1;
        }
        if (parse_json_string(s, len, idx, raw_app_key, sizeof(raw_app_key)) != 0) {
            set_apply_err(err_buf, err_cap, "invalid app key string inside 'apps'");
            return -1;
        }
        skip_ws(s, len, idx);
        if (*idx >= len || s[*idx] != ':') {
            set_apply_err(err_buf, err_cap, "expected ':' after app key '%s'", raw_app_key);
            return -1;
        }
        (*idx)++;
        skip_ws(s, len, idx);
        if (*idx >= len) {
            set_apply_err(err_buf, err_cap, "missing value for app '%s'", raw_app_key);
            return -1;
        }

        char resolved_id[128] = {0};
        if (registry && mb_resolve_app_identifier(registry, raw_app_key, resolved_id, sizeof(resolved_id)) == 0) {
            /* resolved from /Applications registry */
        } else {
            char trimmed_key[128];
            if (trim_copy(raw_app_key, trimmed_key, sizeof(trimmed_key)) != 0 ||
                !is_valid_bundle_id_or_wildcard(trimmed_key)) {
                set_apply_err(err_buf, err_cap, "unknown app '%s'", raw_app_key);
                return -1;
            }
            snprintf(resolved_id, sizeof(resolved_id), "%s", trimmed_key);
        }

        if (consume_json_null(s, len, idx)) {
            (void)mb_banner_store_remove(store, resolved_id);
            (*out_updates_seen)++;
        } else {
            mb_banner_app_override_t *ov = mb_banner_store_upsert(store, resolved_id);
            if (!ov) {
                set_apply_err(err_buf, err_cap, "max app slots (%d) reached", MB_BANNER_MAX_APPS);
                return -1;
            }
            int app_fields = 0;
            if (apply_banner_fields_json_obj(s, len, idx, NULL, ov, &app_fields, err_buf, err_cap) != 0) {
                return -1;
            }
            (*out_updates_seen)++;
        }

        skip_ws(s, len, idx);
        if (*idx >= len) {
            set_apply_err(err_buf, err_cap, "unexpected end of 'apps' JSON");
            return -1;
        }
        if (s[*idx] == ',') {
            (*idx)++;
            continue;
        }
        if (s[*idx] == '}') {
            (*idx)++;
            return 0;
        }
        set_apply_err(err_buf, err_cap, "expected ',' or '}' in 'apps' JSON");
        return -1;
    }
    set_apply_err(err_buf, err_cap, "unexpected end of 'apps' JSON");
    return -1;
}

int mb_apply_banner_store_json(mb_banner_store_t *store,
                               const mb_app_registry_t *registry,
                               const char *json_or_fenced,
                               size_t len,
                               char *err_buf,
                               size_t err_cap) {
    if (!store || !json_or_fenced) {
        set_apply_err(err_buf, err_cap, "null argument");
        return -1;
    }

    const char *s = json_or_fenced;
    while (len > 0 && isspace((unsigned char)*s)) {
        s++;
        len--;
    }
    while (len > 0 && isspace((unsigned char)s[len - 1])) {
        len--;
    }

    if (len >= 3 && memcmp(s, "```", 3) == 0) {
        s += 3;
        len -= 3;
        while (len > 0 && (isalnum((unsigned char)*s) || *s == '-' || *s == '_')) {
            s++;
            len--;
        }
        while (len > 0 && isspace((unsigned char)*s)) {
            s++;
            len--;
        }
        if (len < 3 || memcmp(s + len - 3, "```", 3) != 0) {
            set_apply_err(err_buf, err_cap, "missing closing ``` code fence");
            return -1;
        }
        len -= 3;
        while (len > 0 && isspace((unsigned char)*s)) {
            s++;
            len--;
        }
        while (len > 0 && isspace((unsigned char)s[len - 1])) {
            len--;
        }
    }

    if (len < 2 || s[0] != '{') {
        set_apply_err(err_buf, err_cap, "expected JSON object {...}");
        return -1;
    }

    mb_banner_store_t next = *store;
    size_t idx = 1;
    skip_ws(s, len, &idx);
    if (idx < len && s[idx] == '}') {
        set_apply_err(err_buf, err_cap, "empty JSON object");
        return -1;
    }

    int updates_seen = 0;
    char cur_key[128];
    while (idx < len) {
        skip_ws(s, len, &idx);
        if (idx >= len || s[idx] != '"') {
            set_apply_err(err_buf, err_cap, "expected JSON string key");
            return -1;
        }
        if (parse_json_string(s, len, &idx, cur_key, sizeof(cur_key)) != 0) {
            set_apply_err(err_buf, err_cap, "invalid JSON key string");
            return -1;
        }
        skip_ws(s, len, &idx);
        if (idx >= len || s[idx] != ':') {
            set_apply_err(err_buf, err_cap, "expected ':' after key '%s'", cur_key);
            return -1;
        }
        idx++;
        skip_ws(s, len, &idx);
        if (idx >= len) {
            set_apply_err(err_buf, err_cap, "missing value for key '%s'", cur_key);
            return -1;
        }

        if (strcmp(cur_key, "banner") == 0) {
            if (apply_banner_fields_json_obj(s, len, &idx, &next.banner, NULL, &updates_seen, err_buf, err_cap) != 0) {
                return -1;
            }
        } else if (strcmp(cur_key, "apps") == 0) {
            if (apply_apps_collection_json_obj(s, len, &idx, &next, registry, &updates_seen, err_buf, err_cap) != 0) {
                return -1;
            }
        } else {
            set_apply_err(err_buf, err_cap, "unknown top-level field '%s' (expected 'banner' or 'apps')", cur_key);
            return -1;
        }

        skip_ws(s, len, &idx);
        if (idx >= len) {
            set_apply_err(err_buf, err_cap, "unexpected end of JSON");
            return -1;
        }
        if (s[idx] == ',') {
            idx++;
            continue;
        }
        if (s[idx] == '}') {
            idx++;
            break;
        }
        set_apply_err(err_buf, err_cap, "expected ',' or '}' in JSON");
        return -1;
    }

    skip_ws(s, len, &idx);
    if (idx != len) {
        set_apply_err(err_buf, err_cap, "trailing characters after JSON");
        return -1;
    }
    if (updates_seen == 0) {
        set_apply_err(err_buf, err_cap, "no configuration fields provided");
        return -1;
    }

    *store = next;
    return 0;
}

/* ==================== HTTP Parsing & Routing ==================== */

static mb_http_method_t parse_method(const char *m, size_t mlen) {
    if (mlen == 3 && ascii_strncasecmp(m, "GET", 3) == 0) return MB_HTTP_METHOD_GET;
    if (mlen == 4 && ascii_strncasecmp(m, "POST", 4) == 0) return MB_HTTP_METHOD_POST;
    if (mlen == 4 && ascii_strncasecmp(m, "HEAD", 4) == 0) return MB_HTTP_METHOD_HEAD;
    if (mlen == 7 && ascii_strncasecmp(m, "OPTIONS", 7) == 0) return MB_HTTP_METHOD_OPTIONS;
    return MB_HTTP_METHOD_UNKNOWN;
}

int mb_http_parse_request_head(const char *buf,
                               size_t len,
                               mb_http_request_head_t *out_head) {
    if (!buf || !out_head) return -1;
    memset(out_head, 0, sizeof(*out_head));

    size_t hdr_end = 0;
    int found = 0;
    size_t scan_limit = len < MB_HTTP_MAX_HEADER_BYTES ? len : MB_HTTP_MAX_HEADER_BYTES;
    for (size_t i = 0; i + 3 < scan_limit; i++) {
        if (buf[i] == '\r' && buf[i + 1] == '\n' && buf[i + 2] == '\r' && buf[i + 3] == '\n') {
            hdr_end = i;
            found = 1;
            break;
        }
    }
    if (!found) {
        if (len >= MB_HTTP_MAX_HEADER_BYTES) {
            return -1;
        }
        return 0;
    }

    out_head->header_len = hdr_end;
    out_head->body_offset = hdr_end + 4;

    const char *line_end = NULL;
    for (size_t i = 0; i + 1 < hdr_end; i++) {
        if (buf[i] == '\r' && buf[i + 1] == '\n') {
            line_end = buf + i;
            break;
        }
    }
    if (!line_end) {
        line_end = buf + hdr_end;
    }
    size_t first_len = (size_t)(line_end - buf);
    const char *sp1 = memchr(buf, ' ', first_len);
    if (!sp1 || sp1 == buf) return -1;
    out_head->method = parse_method(buf, (size_t)(sp1 - buf));

    const char *url_start = sp1 + 1;
    while (url_start < line_end && *url_start == ' ') url_start++;
    if (url_start >= line_end) return -1;
    const char *sp2 = memchr(url_start, ' ', (size_t)(line_end - url_start));
    const char *url_end = sp2 ? sp2 : line_end;
    size_t url_len = (size_t)(url_end - url_start);
    if (url_len == 0) return -1;

    const char *qmark = memchr(url_start, '?', url_len);
    if (qmark) {
        size_t plen = (size_t)(qmark - url_start);
        size_t qlen = (size_t)(url_end - (qmark + 1));
        if (plen >= sizeof(out_head->path)) plen = sizeof(out_head->path) - 1;
        if (qlen >= sizeof(out_head->query)) qlen = sizeof(out_head->query) - 1;
        memcpy(out_head->path, url_start, plen);
        out_head->path[plen] = '\0';
        memcpy(out_head->query, qmark + 1, qlen);
        out_head->query[qlen] = '\0';
    } else {
        size_t plen = url_len;
        if (plen >= sizeof(out_head->path)) plen = sizeof(out_head->path) - 1;
        memcpy(out_head->path, url_start, plen);
        out_head->path[plen] = '\0';
    }

    size_t pos = (size_t)(line_end - buf);
    if (pos + 2 <= hdr_end) pos += 2;
    while (pos < hdr_end) {
        size_t next_pos = hdr_end;
        for (size_t i = pos; i + 1 < hdr_end; i++) {
            if (buf[i] == '\r' && buf[i + 1] == '\n') {
                next_pos = i;
                break;
            }
        }
        size_t hlen = next_pos - pos;
        const char *colon = memchr(buf + pos, ':', hlen);
        if (colon) {
            size_t klen = (size_t)(colon - (buf + pos));
            const char *vstart = colon + 1;
            const char *vend = buf + next_pos;
            while (vstart < vend && (*vstart == ' ' || *vstart == '\t')) vstart++;
            while (vend > vstart && (*(vend - 1) == ' ' || *(vend - 1) == '\t')) vend--;
            if (klen == 14 && ascii_strncasecmp(buf + pos, "Content-Length", 14) == 0) {
                char cl_buf[32];
                size_t vlen = (size_t)(vend - vstart);
                if (vlen == 0 || vlen >= sizeof(cl_buf)) return -1;
                memcpy(cl_buf, vstart, vlen);
                cl_buf[vlen] = '\0';
                char *end = NULL;
                long long cl = strtoll(cl_buf, &end, 10);
                if (!end || *end != '\0' || cl < 0) return -1;
                if ((unsigned long long)cl > MB_HTTP_MAX_BODY_BYTES) {
                    out_head->payload_too_large = 1;
                }
                out_head->content_length = cl;
            }
        }
        pos = (next_pos + 2 <= hdr_end) ? (next_pos + 2) : hdr_end;
    }

    return 1;
}

mb_route_t mb_http_match_route(mb_http_method_t method,
                               const char *path,
                               int *out_method_not_allowed) {
    if (out_method_not_allowed) *out_method_not_allowed = 0;
    if (!path) return MB_ROUTE_NOT_FOUND;

    if (strcmp(path, "/health") == 0) {
        if (method == MB_HTTP_METHOD_GET || method == MB_HTTP_METHOD_HEAD) {
            return MB_ROUTE_HEALTH;
        }
        if (out_method_not_allowed) *out_method_not_allowed = 1;
        return MB_ROUTE_NOT_FOUND;
    }
    if (strcmp(path, "/trigger") == 0) {
        if (method == MB_HTTP_METHOD_POST) {
            return MB_ROUTE_TRIGGER;
        }
        if (out_method_not_allowed) *out_method_not_allowed = 1;
        return MB_ROUTE_NOT_FOUND;
    }
    if (strcmp(path, "/uplink") == 0) {
        if (method == MB_HTTP_METHOD_POST) {
            return MB_ROUTE_UPLINK;
        }
        if (out_method_not_allowed) *out_method_not_allowed = 1;
        return MB_ROUTE_NOT_FOUND;
    }
    return MB_ROUTE_NOT_FOUND;
}

const char *mb_http_reason_phrase(int status_code) {
    switch (status_code) {
        case 200: return "OK";
        case 204: return "No Content";
        case 400: return "Bad Request";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 413: return "Payload Too Large";
        case 500: return "Internal Server Error";
        default: return (status_code >= 400) ? "Error" : "OK";
    }
}

int mb_http_format_response(const mb_http_response_t *resp,
                            char *out_buf,
                            size_t out_cap) {
    if (!resp || !out_buf || out_cap == 0) return -1;
    const char *ctype = resp->content_type[0] != '\0'
        ? resp->content_type
        : "application/json; charset=utf-8";
    int hlen = snprintf(
        out_buf, out_cap,
        "HTTP/1.1 %d %s\r\n"
        "Content-Type: %s\r\n"
        "Cache-Control: no-store\r\n"
        "Content-Length: %zu\r\n"
        "Connection: close\r\n"
        "\r\n",
        resp->status_code,
        mb_http_reason_phrase(resp->status_code),
        ctype,
        resp->body_len);
    if (hlen < 0 || (size_t)hlen >= out_cap) return -1;
    if (resp->body_len > 0) {
        if ((size_t)hlen + resp->body_len > out_cap) return -1;
        memcpy(out_buf + hlen, resp->body, resp->body_len);
    }
    return hlen + (int)resp->body_len;
}

/* ==================== Daemon Context & Worker ==================== */

static void emit_log(mb_daemon_ctx_t *ctx, const char *fmt, ...) {
    if (!ctx || !fmt) return;
    mb_log_fn cb = NULL;
    void *ud = NULL;
    pthread_mutex_lock(&ctx->mu);
    cb = ctx->log_cb;
    ud = ctx->log_userdata;
    pthread_mutex_unlock(&ctx->mu);

    if (!cb) return;
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    cb(buf, ud);
}

static void default_posix_deliver(mb_daemon_ctx_t *ctx, const mb_delivery_job_t *job) {
    char payload[8192];
    int plen = mb_build_inject_payload(job->sender, job->text, payload, sizeof(payload));
    if (plen > 0) {
        (void)mb_send_tcp_line("127.0.0.1", ctx->config.inject_port, payload, (size_t)plen, 300);
    }
}

static int queue_push_locked(mb_daemon_ctx_t *ctx, const mb_delivery_job_t *job) {
    if (ctx->q_count >= MB_QUEUE_CAP) {
        return -1;
    }
    ctx->queue[ctx->q_tail] = *job;
    ctx->q_tail = (ctx->q_tail + 1) % MB_QUEUE_CAP;
    ctx->q_count++;
    return 0;
}

static void *worker_main(void *arg) {
    mb_daemon_ctx_t *ctx = (mb_daemon_ctx_t *)arg;

    for (;;) {
        pthread_mutex_lock(&ctx->mu);
        while (ctx->q_count == 0 && !ctx->stopping) {
            pthread_cond_wait(&ctx->cv, &ctx->mu);
        }
        if (ctx->stopping) {
            pthread_mutex_unlock(&ctx->mu);
            break;
        }

        mb_delivery_job_t job = ctx->queue[ctx->q_head];
        ctx->q_head = (ctx->q_head + 1) % MB_QUEUE_CAP;
        ctx->q_count--;

        if (job.generation != 0 && job.generation != ctx->seq_generation) {
            pthread_mutex_unlock(&ctx->mu);
            continue;
        }

        if (job.delay_before_ms > 0) {
            struct timeval tv;
            gettimeofday(&tv, NULL);
            long long total_usec = (long long)tv.tv_usec + (long long)job.delay_before_ms * 1000LL;
            struct timespec abs_ts;
            abs_ts.tv_sec = tv.tv_sec + (time_t)(total_usec / 1000000LL);
            abs_ts.tv_nsec = (long)((total_usec % 1000000LL) * 1000LL);

            while (!ctx->stopping &&
                   !(job.generation != 0 && job.generation != ctx->seq_generation)) {
                int wrc = pthread_cond_timedwait(&ctx->cv, &ctx->mu, &abs_ts);
                if (wrc == ETIMEDOUT) {
                    break;
                }
            }
            if (ctx->stopping) {
                pthread_mutex_unlock(&ctx->mu);
                break;
            }
            if (job.generation != 0 && job.generation != ctx->seq_generation) {
                pthread_mutex_unlock(&ctx->mu);
                continue;
            }
        }

        mb_deliver_fn deliver_cb = ctx->deliver_cb;
        void *deliver_ud = ctx->deliver_userdata;
        mb_daemon_config_t cfg_copy = ctx->config;
        pthread_mutex_unlock(&ctx->mu);

        if (deliver_cb) {
            deliver_cb(&job, &cfg_copy, deliver_ud);
        } else {
            default_posix_deliver(ctx, &job);
        }
    }

    return NULL;
}

int mb_daemon_ctx_init(mb_daemon_ctx_t *ctx, const mb_daemon_config_t *cfg) {
    if (!ctx) return -1;
    memset(ctx, 0, sizeof(*ctx));

    if (cfg) {
        ctx->config = *cfg;
    } else {
        mb_daemon_config_init(&ctx->config);
    }

    if (mb_build_path(ctx->pid_path, sizeof(ctx->pid_path), ctx->config.bridge_dir, MB_PID_FILENAME) != 0 ||
        mb_build_path(ctx->state_path, sizeof(ctx->state_path), ctx->config.bridge_dir, MB_STATE_FILENAME) != 0 ||
        mb_build_path(ctx->notify_plist_path, sizeof(ctx->notify_plist_path), ctx->config.bridge_dir, MB_NOTIFY_PLIST_FILENAME) != 0 ||
        mb_build_path(ctx->banner_plist_path, sizeof(ctx->banner_plist_path), ctx->config.bridge_dir, MB_BANNER_PLIST_FILENAME) != 0 ||
        mb_build_path(ctx->banner_example_json_path, sizeof(ctx->banner_example_json_path), ctx->config.bridge_dir, MB_BANNER_EXAMPLE_JSON_FILE) != 0 ||
        mb_build_path(ctx->log_path, sizeof(ctx->log_path), ctx->config.bridge_dir, MB_LOG_FILENAME) != 0) {
        return -1;
    }

    if (pthread_mutex_init(&ctx->mu, NULL) != 0) {
        return -1;
    }
    if (pthread_mutex_init(&ctx->banner_mu, NULL) != 0) {
        pthread_mutex_destroy(&ctx->mu);
        return -1;
    }
    if (pthread_cond_init(&ctx->cv, NULL) != 0) {
        pthread_mutex_destroy(&ctx->banner_mu);
        pthread_mutex_destroy(&ctx->mu);
        return -1;
    }

    (void)mb_scan_applications_dir(NULL, &ctx->app_registry);
    ctx->active = mb_read_state(ctx->state_path);
    ctx->seq_generation = 1;
    return 0;
}

void mb_daemon_ctx_set_callbacks(mb_daemon_ctx_t *ctx,
                                 mb_deliver_fn deliver_cb,
                                 void *deliver_userdata,
                                 mb_state_change_fn state_cb,
                                 void *state_userdata,
                                 mb_log_fn log_cb,
                                 void *log_userdata) {
    if (!ctx) return;
    pthread_mutex_lock(&ctx->mu);
    ctx->deliver_cb = deliver_cb;
    ctx->deliver_userdata = deliver_userdata;
    ctx->state_cb = state_cb;
    ctx->state_userdata = state_userdata;
    ctx->log_cb = log_cb;
    ctx->log_userdata = log_userdata;
    pthread_mutex_unlock(&ctx->mu);
}

int mb_daemon_ctx_start_worker(mb_daemon_ctx_t *ctx) {
    if (!ctx) return -1;
    pthread_mutex_lock(&ctx->mu);
    if (ctx->worker_started) {
        pthread_mutex_unlock(&ctx->mu);
        return 0;
    }
    ctx->stopping = 0;
    if (pthread_create(&ctx->worker_thread, NULL, worker_main, ctx) != 0) {
        pthread_mutex_unlock(&ctx->mu);
        return -1;
    }
    ctx->worker_started = 1;
    pthread_mutex_unlock(&ctx->mu);
    return 0;
}

void mb_daemon_ctx_shutdown(mb_daemon_ctx_t *ctx) {
    if (!ctx) return;
    pthread_mutex_lock(&ctx->mu);
    int started = ctx->worker_started;
    ctx->stopping = 1;
    pthread_cond_broadcast(&ctx->cv);
    pthread_mutex_unlock(&ctx->mu);

    if (started) {
        pthread_join(ctx->worker_thread, NULL);
        pthread_mutex_lock(&ctx->mu);
        ctx->worker_started = 0;
        pthread_mutex_unlock(&ctx->mu);
    }

    pthread_cond_destroy(&ctx->cv);
    pthread_mutex_destroy(&ctx->banner_mu);
    pthread_mutex_destroy(&ctx->mu);
}

int mb_daemon_is_active(mb_daemon_ctx_t *ctx) {
    if (!ctx) return 0;
    pthread_mutex_lock(&ctx->mu);
    int a = ctx->active;
    pthread_mutex_unlock(&ctx->mu);
    return a;
}

int mb_daemon_trigger_activation(mb_daemon_ctx_t *ctx, int from_darwin_notify) {
    if (!ctx) return -1;
    (void)mb_ensure_dir(ctx->config.bridge_dir);
    (void)mb_write_state(ctx->state_path, 1);

    mb_state_change_fn state_cb = NULL;
    void *state_ud = NULL;
    int was_active = 0;

    pthread_mutex_lock(&ctx->mu);
    was_active = ctx->active;
    ctx->active = 1;
    ctx->seq_generation++;
    ctx->seq_in_flight = 0;
    ctx->last_activation_ms = now_monotonic_ms();
    state_cb = ctx->state_cb;
    state_ud = ctx->state_userdata;
    pthread_mutex_unlock(&ctx->mu);

    if (state_cb) {
        state_cb(1, state_ud);
    }
    emit_log(ctx, "Bridge activated quietly (state=1, source=%s, was_active=%d)",
             from_darwin_notify ? "darwin" : "http", was_active);
    return was_active ? 0 : 1;
}

void mb_daemon_deactivate(mb_daemon_ctx_t *ctx) {
    if (!ctx) return;
    (void)mb_ensure_dir(ctx->config.bridge_dir);
    (void)mb_write_state(ctx->state_path, 0);

    mb_state_change_fn state_cb = NULL;
    void *state_ud = NULL;

    pthread_mutex_lock(&ctx->mu);
    ctx->active = 0;
    ctx->seq_generation++;
    ctx->seq_in_flight = 0;
    state_cb = ctx->state_cb;
    state_ud = ctx->state_userdata;
    pthread_cond_broadcast(&ctx->cv);
    pthread_mutex_unlock(&ctx->mu);

    if (state_cb) {
        state_cb(0, state_ud);
    }
    emit_log(ctx, "Bridge deactivated (state=0)");
}

int mb_daemon_handle_toggle_sync(mb_daemon_ctx_t *ctx, int target_state) {
    if (!ctx) return -1;
    int normalized = (target_state != 0) ? 1 : 0;

    pthread_mutex_lock(&ctx->mu);
    int cur = ctx->active;
    pthread_mutex_unlock(&ctx->mu);

    if (normalized == cur) {
        (void)mb_write_state(ctx->state_path, normalized);
        return 0;
    }
    if (normalized == 1) {
        return mb_daemon_trigger_activation(ctx, 1);
    }
    mb_daemon_deactivate(ctx);
    return 0;
}

static int text_looks_like_json_update(const char *text) {
    if (!text) return 0;
    const char *p = text;
    while (*p != '\0' && isspace((unsigned char)*p)) p++;
    if (*p == '{') return 1;
    if (p[0] == '`' && p[1] == '`' && p[2] == '`') return 1;
    return 0;
}

static int text_is_apps_query(const char *text) {
    if (!text) return 0;
    char cmd[32];
    if (trim_copy(text, cmd, sizeof(cmd)) != 0) return 0;
    return (ascii_strcasecmp_full(cmd, "apps") == 0 ||
            ascii_strcasecmp_full(cmd, "list") == 0);
}

int mb_daemon_enqueue_uplink_reply(mb_daemon_ctx_t *ctx,
                                   const char *recipient,
                                   const char *text,
                                   char *out_reply,
                                   size_t out_reply_cap) {
    if (!ctx || !text || text[0] == '\0') {
        return -1;
    }
    char normalized_sender[128] = {0};
    if (!mb_is_bridge_recipient(recipient, normalized_sender, sizeof(normalized_sender))) {
        emit_log(ctx, "Uplink ignored external recipient '%s' (text_len=%zu)",
                 recipient ? recipient : "", strlen(text));
        return 1;
    }

    char reply_buf[4096];
    reply_buf[0] = '\0';
    mb_banner_store_t store;

    if (text_looks_like_json_update(text)) {
        char err_buf[256] = {0};
        char cur_json[3072] = {0};
        pthread_mutex_lock(&ctx->banner_mu);
        (void)mb_read_banner_plist(ctx->banner_plist_path, &store);
        mb_banner_store_t prev_store = store;
        int apply_rc = mb_apply_banner_store_json(
            &store, &ctx->app_registry, text, strlen(text), err_buf, sizeof(err_buf));
        if (apply_rc == 0) {
            (void)mb_ensure_dir(ctx->config.bridge_dir);
            int write_rc = mb_write_banner_plist(ctx->banner_plist_path, &store);
            if (write_rc == 0) {
                /* "\xe6\x94\xb6\xe5\x88\xb0\xef\xbc\x81" is "收到！" */
                snprintf(reply_buf, sizeof(reply_buf), "\xe6\x94\xb6\xe5\x88\xb0\xef\xbc\x81");
                emit_log(ctx,
                         "Updated banner.plist: banner(ratio=%.2f, show_title=%s, font_size=%.1f), apps=%zu",
                         store.banner.top_offset_ratio,
                         store.banner.show_title ? "true" : "false",
                         store.banner.font_size,
                         store.count);
            } else {
                (void)mb_format_banner_store_json(&prev_store, cur_json, sizeof(cur_json));
                snprintf(reply_buf, sizeof(reply_buf),
                         "\xe4\xbf\x9d\xe5\xad\x98 banner.plist \xe5\xa4\xb1\xe8\xb4\xa5\n\xe5\xbd\x93\xe5\x89\x8d\xe9\x85\x8d\xe7\xbd\xae:\n%s",
                         cur_json);
                emit_log(ctx, "Failed to write banner.plist at %s", ctx->banner_plist_path);
            }
        } else {
            (void)mb_format_banner_store_json(&prev_store, cur_json, sizeof(cur_json));
            snprintf(reply_buf, sizeof(reply_buf),
                     "\xe9\x85\x8d\xe7\xbd\xae\xe6\x97\xa0\xe6\x95\x88: %s\n\xe5\xbd\x93\xe5\x89\x8d\xe9\x85\x8d\xe7\xbd\xae:\n%s",
                     err_buf[0] ? err_buf : "invalid_json", cur_json);
            emit_log(ctx, "Rejected invalid banner config JSON: %s",
                     err_buf[0] ? err_buf : "invalid_json");
        }
        pthread_mutex_unlock(&ctx->banner_mu);
    } else if (text_is_apps_query(text)) {
        pthread_mutex_lock(&ctx->banner_mu);
        if (mb_format_app_registry_list(&ctx->app_registry, reply_buf, sizeof(reply_buf)) <= 0) {
            snprintf(reply_buf, sizeof(reply_buf), "\xe6\x9c\xaa\xe6\x89\xab\xe6\x8f\x8f\xe5\x88\xb0\xe5\xba\x94\xe7\x94\xa8");
        }
        pthread_mutex_unlock(&ctx->banner_mu);
    } else {
        pthread_mutex_lock(&ctx->banner_mu);
        (void)mb_read_banner_plist(ctx->banner_plist_path, &store);
        pthread_mutex_unlock(&ctx->banner_mu);

        if (mb_format_banner_store_json(&store, reply_buf, sizeof(reply_buf)) <= 0) {
            snprintf(reply_buf, sizeof(reply_buf), "{}");
        }
    }

    if (out_reply && out_reply_cap > 0) {
        snprintf(out_reply, out_reply_cap, "%s", reply_buf);
    }

    mb_delivery_job_t job;
    memset(&job, 0, sizeof(job));
    job.type = MB_JOB_DOWNLINK;
    snprintf(job.sender, sizeof(job.sender), "%s", normalized_sender);
    snprintf(job.text, sizeof(job.text), "%s", reply_buf);
    job.seq_index = 0;
    job.generation = 0;
    job.delay_before_ms = 0;

    pthread_mutex_lock(&ctx->mu);
    int pushed = queue_push_locked(ctx, &job);
    if (pushed == 0) {
        pthread_cond_broadcast(&ctx->cv);
    }
    pthread_mutex_unlock(&ctx->mu);

    if (pushed != 0) {
        emit_log(ctx, "Uplink reply dropped: queue full (sender=%s)", normalized_sender);
        return -1;
    }
    emit_log(ctx, "Uplink from %s: '%s' -> queued downlink reply",
             normalized_sender, text);
    return 0;
}

static void set_json_response(mb_http_response_t *resp, int status, const char *json_body) {
    memset(resp, 0, sizeof(*resp));
    resp->status_code = status;
    snprintf(resp->content_type, sizeof(resp->content_type), "application/json; charset=utf-8");
    size_t blen = strlen(json_body);
    if (blen >= sizeof(resp->body)) {
        blen = sizeof(resp->body) - 1;
    }
    memcpy(resp->body, json_body, blen);
    resp->body[blen] = '\0';
    resp->body_len = blen;
}

void mb_daemon_handle_http_request(mb_daemon_ctx_t *ctx,
                                   const mb_http_request_head_t *head,
                                   const char *body,
                                   size_t body_len,
                                   mb_http_response_t *out_resp) {
    if (!ctx || !head || !out_resp) return;

    if (head->payload_too_large) {
        set_json_response(out_resp, 413, "{\"ok\":false,\"error\":\"payload_too_large\"}");
        return;
    }

    int method_not_allowed = 0;
    mb_route_t route = mb_http_match_route(head->method, head->path, &method_not_allowed);

    if (route == MB_ROUTE_NOT_FOUND) {
        if (method_not_allowed) {
            set_json_response(out_resp, 405, "{\"ok\":false,\"error\":\"method_not_allowed\"}");
        } else {
            set_json_response(out_resp, 404, "{\"ok\":false,\"error\":\"not_found\"}");
        }
        return;
    }

    if (route == MB_ROUTE_HEALTH) {
        int active = mb_daemon_is_active(ctx);
        char json[128];
        snprintf(json, sizeof(json), "{\"ok\":true,\"active\":%s}", active ? "true" : "false");
        set_json_response(out_resp, 200, json);
        return;
    }

    if (route == MB_ROUTE_TRIGGER) {
        int tr = mb_daemon_trigger_activation(ctx, 0);
        if (tr < 0) {
            set_json_response(out_resp, 500, "{\"ok\":false,\"error\":\"activation_failed\"}");
            return;
        }
        set_json_response(
            out_resp,
            200,
            "{\"ok\":true,\"active\":true,\"triggered\":true}");
        return;
    }

    if (route == MB_ROUTE_UPLINK) {
        if (!body || body_len == 0) {
            emit_log(ctx, "Uplink rejected: empty_body");
            set_json_response(out_resp, 400, "{\"ok\":false,\"error\":\"empty_body\"}");
            return;
        }
        char recipient[128] = {0};
        char text[4096] = {0};
        int trc = mb_json_extract_string(body, body_len, "text", text, sizeof(text));
        if (trc != 0 || text[0] == '\0') {
            trc = mb_json_extract_string(body, body_len, "message", text, sizeof(text));
        }
        if (trc != 0 || text[0] == '\0') {
            emit_log(ctx, "Uplink rejected: invalid_json_or_missing_text (body_len=%zu)", body_len);
            set_json_response(out_resp, 400, "{\"ok\":false,\"error\":\"invalid_json_or_missing_text\"}");
            return;
        }
        if (mb_json_extract_string(body, body_len, "recipient", recipient, sizeof(recipient)) != 0 ||
            recipient[0] == '\0') {
            if (mb_json_extract_string(body, body_len, "chat_guid", recipient, sizeof(recipient)) != 0 ||
                recipient[0] == '\0') {
                if (mb_json_extract_string(body, body_len, "chat", recipient, sizeof(recipient)) != 0 ||
                    recipient[0] == '\0') {
                    (void)mb_json_extract_string(body, body_len, "to", recipient, sizeof(recipient));
                }
            }
        }

        char reply[4096] = {0};
        int qrc = mb_daemon_enqueue_uplink_reply(ctx, recipient, text, reply, sizeof(reply));
        if (qrc > 0) {
            set_json_response(out_resp, 200, "{\"ok\":true,\"forwarded\":false,\"reason\":\"ignored_recipient\"}");
            return;
        }
        if (qrc < 0) {
            set_json_response(out_resp, 500, "{\"ok\":false,\"error\":\"queue_full\"}");
            return;
        }

        char reply_sender[128] = {0};
        (void)mb_is_bridge_recipient(recipient, reply_sender, sizeof(reply_sender));
        char esc_sender[256];
        if (mb_json_escape(reply_sender, esc_sender, sizeof(esc_sender)) != 0) {
            snprintf(esc_sender, sizeof(esc_sender), "%s", MB_DEFAULT_BRIDGE_HANDLE);
        }
        char esc_reply[6144];
        if (mb_json_escape(reply, esc_reply, sizeof(esc_reply)) != 0) {
            snprintf(esc_reply, sizeof(esc_reply), "ok");
        }
        char json[8192];
        snprintf(json, sizeof(json),
                 "{\"ok\":true,\"queued\":true,\"sender\":\"%s\",\"text\":\"%s\"}",
                 esc_sender, esc_reply);
        set_json_response(out_resp, 200, json);
        return;
    }
}
