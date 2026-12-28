#include "richtext_core.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

static int rt_strncasecmp(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        unsigned char ca = (unsigned char)tolower((unsigned char)a[i]);
        unsigned char cb = (unsigned char)tolower((unsigned char)b[i]);
        if (ca != cb) return (int)ca - (int)cb;
        if (ca == '\0') return 0;
    }
    return 0;
}

static char *rt_strdup_range(const char *s, size_t len) {
    char *p = (char *)malloc(len + 1);
    if (!p) return NULL;
    if (len > 0) memcpy(p, s, len);
    p[len] = '\0';
    return p;
}

static bool is_safe_tag_name(const char *name, size_t len) {
    static const char *const kTags[] = {
        "b", "i", "u", "s", "p", "a", "strong", "em", "span", "br",
        "pre", "code", "ul", "ol", "li", "blockquote",
        "h1", "h2", "h3", "h4", "h5", "h6", "div"
    };
    for (size_t i = 0; i < sizeof(kTags) / sizeof(kTags[0]); i++) {
        size_t tlen = strlen(kTags[i]);
        if (len == tlen && rt_strncasecmp(name, kTags[i], tlen) == 0) {
            return true;
        }
    }
    return false;
}

static bool is_dangerous_strip_block_tag(const char *name, size_t len) {
    static const char *const kDanger[] = {
        "script", "iframe", "object", "embed", "applet", "style", "noscript"
    };
    for (size_t i = 0; i < sizeof(kDanger) / sizeof(kDanger[0]); i++) {
        size_t tlen = strlen(kDanger[i]);
        if (len == tlen && rt_strncasecmp(name, kDanger[i], tlen) == 0) {
            return true;
        }
    }
    return false;
}

static bool contains_html_tag(const char *text) {
    if (!text) return false;
    for (const char *p = text; *p; p++) {
        if (*p != '<') continue;
        const char *q = p + 1;
        if (*q == '/') q++;
        if (!isalpha((unsigned char)*q)) continue;
        const char *name_start = q;
        while (*q && (isalnum((unsigned char)*q))) q++;
        size_t name_len = (size_t)(q - name_start);
        if (name_len == 0) continue;
        if (*q != '>' && *q != '/' && !isspace((unsigned char)*q)) continue;
        const char *close = strchr(q, '>');
        if (!close) continue;
        if (is_safe_tag_name(name_start, name_len) ||
            is_dangerous_strip_block_tag(name_start, name_len)) {
            return true;
        }
    }
    return false;
}

static bool line_starts_with_md_block(const char *line, size_t len) {
    if (len >= 3 && strncmp(line, "```", 3) == 0) return true;
    if (len >= 2 && line[0] == '>' && line[1] == ' ') return true;
    if (len >= 2 && (line[0] == '-' || line[0] == '*') && line[1] == ' ') return true;
    if (len >= 2 && line[0] == '#') {
        size_t hashes = 0;
        while (hashes < len && hashes < 4 && line[hashes] == '#') hashes++;
        if (hashes >= 1 && hashes <= 3 && hashes < len && line[hashes] == ' ') return true;
    }
    return false;
}

static bool has_paired_inline_md(const char *text) {
    if (!text) return false;
    for (const char *p = text; *p; p++) {
        if (p[0] == '*' && p[1] == '*') {
            if (p[2] != '\0' && !isspace((unsigned char)p[2])) {
                const char *end = strstr(p + 2, "**");
                if (end && end > p + 2 && !isspace((unsigned char)end[-1])) {
                    return true;
                }
            }
        } else if (p[0] == '*' && (p == text || p[-1] != '*') && p[1] != '*') {
            if (p[1] != '\0' && !isspace((unsigned char)p[1])) {
                const char *q = p + 1;
                while (*q && *q != '\n') {
                    if (*q == '*' && q[1] != '*' && q > p + 1 && !isspace((unsigned char)q[-1])) {
                        return true;
                    }
                    q++;
                }
            }
        } else if (p[0] == '`') {
            const char *end = strchr(p + 1, '`');
            if (end && end > p + 1) {
                return true;
            }
        } else if (p[0] == '[') {
            const char *rb = strchr(p + 1, ']');
            if (rb && rb > p + 1 && rb[1] == '(') {
                const char *rp = strchr(rb + 2, ')');
                if (rp && rp > rb + 2) {
                    return true;
                }
            }
        }
    }
    return false;
}

imb_richtext_kind_t imb_richtext_detect_kind(const char *text) {
    if (!text || text[0] == '\0') {
        return IMB_RICHTEXT_PLAIN;
    }
    if (contains_html_tag(text)) {
        return IMB_RICHTEXT_HTML;
    }
    const char *cur = text;
    while (*cur) {
        const char *nl = strchr(cur, '\n');
        size_t len = nl ? (size_t)(nl - cur) : strlen(cur);
        if (len > 0 && cur[len - 1] == '\r') len--;
        if (line_starts_with_md_block(cur, len)) {
            return IMB_RICHTEXT_MARKDOWN;
        }
        if (!nl) break;
        cur = nl + 1;
    }
    if (has_paired_inline_md(text)) {
        return IMB_RICHTEXT_MARKDOWN;
    }
    return IMB_RICHTEXT_PLAIN;
}

static bool append_str_buf(char *out, size_t out_cap, size_t *pos, const char *s, size_t len) {
    if (*pos + len >= out_cap) {
        return false;
    }
    if (len > 0) {
        memcpy(out + *pos, s, len);
        *pos += len;
    }
    out[*pos] = '\0';
    return true;
}

static void sanitize_tag_attributes(const char *attr_start, size_t attr_len, char *out, size_t out_cap, size_t *pos) {
    const char *p = attr_start;
    const char *end = attr_start + attr_len;
    while (p < end) {
        while (p < end && isspace((unsigned char)*p)) p++;
        if (p >= end) break;
        if (*p == '/') {
            append_str_buf(out, out_cap, pos, "/", 1);
            p++;
            continue;
        }
        const char *name_s = p;
        while (p < end && (isalnum((unsigned char)*p) || *p == '-' || *p == '_' || *p == ':')) p++;
        size_t name_l = (size_t)(p - name_s);
        while (p < end && isspace((unsigned char)*p)) p++;
        const char *val_s = NULL;
        size_t val_l = 0;
        char quote = '\0';
        if (p < end && *p == '=') {
            p++;
            while (p < end && isspace((unsigned char)*p)) p++;
            if (p < end && (*p == '"' || *p == '\'')) {
                quote = *p++;
                val_s = p;
                while (p < end && *p != quote) p++;
                val_l = (size_t)(p - val_s);
                if (p < end && *p == quote) p++;
            } else {
                val_s = p;
                while (p < end && !isspace((unsigned char)*p)) p++;
                val_l = (size_t)(p - val_s);
            }
        }
        if (name_l >= 2 && rt_strncasecmp(name_s, "on", 2) == 0) {
            continue; /* strip onclick=, onerror=, onload=, etc. */
        }
        bool is_href = (name_l == 4 && rt_strncasecmp(name_s, "href", 4) == 0);
        bool is_style = (name_l == 5 && rt_strncasecmp(name_s, "style", 5) == 0);
        bool is_color = (name_l == 5 && rt_strncasecmp(name_s, "color", 5) == 0);
        if (!is_href && !is_style && !is_color) {
            continue;
        }
        if (is_href && val_s) {
            const char *v = val_s;
            size_t vl = val_l;
            while (vl > 0 && isspace((unsigned char)*v)) { v++; vl--; }
            if (vl >= 11 && rt_strncasecmp(v, "javascript:", 11) == 0) {
                continue;
            }
            if (vl >= 5 && rt_strncasecmp(v, "data:", 5) == 0) {
                continue;
            }
        }
        append_str_buf(out, out_cap, pos, " ", 1);
        append_str_buf(out, out_cap, pos, name_s, name_l);
        if (val_s) {
            append_str_buf(out, out_cap, pos, "=\"", 2);
            append_str_buf(out, out_cap, pos, val_s, val_l);
            append_str_buf(out, out_cap, pos, "\"", 1);
        }
    }
}

int imb_richtext_sanitize_html(const char *html, char *out, size_t out_cap) {
    if (!html || !out || out_cap == 0) {
        return -1;
    }
    out[0] = '\0';
    size_t pos = 0;
    const char *p = html;
    while (*p) {
        if (*p != '<') {
            if (!append_str_buf(out, out_cap, &pos, p, 1)) return -1;
            p++;
            continue;
        }
        const char *q = p + 1;
        bool is_close = false;
        if (*q == '/') {
            is_close = true;
            q++;
        }
        if (!isalpha((unsigned char)*q)) {
            if (!append_str_buf(out, out_cap, &pos, "&lt;", 4)) return -1;
            p++;
            continue;
        }
        const char *name_s = q;
        while (*q && isalnum((unsigned char)*q)) q++;
        size_t name_l = (size_t)(q - name_s);
        const char *close_gt = strchr(q, '>');
        if (!close_gt) {
            if (!append_str_buf(out, out_cap, &pos, "&lt;", 4)) return -1;
            p++;
            continue;
        }

        if (!is_close && is_dangerous_strip_block_tag(name_s, name_l)) {
            bool self_closed = (close_gt > q && close_gt[-1] == '/');
            p = close_gt + 1;
            if (!self_closed) {
                while (*p) {
                    if (p[0] == '<' && p[1] == '/' &&
                        rt_strncasecmp(p + 2, name_s, name_l) == 0 &&
                        (p[2 + name_l] == '>' || isspace((unsigned char)p[2 + name_l]))) {
                        const char *end_tag = strchr(p + 2 + name_l, '>');
                        if (end_tag) {
                            p = end_tag + 1;
                            break;
                        }
                    }
                    p++;
                }
            }
            continue;
        }

        if (!is_safe_tag_name(name_s, name_l)) {
            p = close_gt + 1;
            continue;
        }

        if (!append_str_buf(out, out_cap, &pos, is_close ? "</" : "<", is_close ? 2 : 1)) return -1;
        if (!append_str_buf(out, out_cap, &pos, name_s, name_l)) return -1;
        if (!is_close && close_gt > q) {
            sanitize_tag_attributes(q, (size_t)(close_gt - q), out, out_cap, &pos);
        }
        if (!append_str_buf(out, out_cap, &pos, ">", 1)) return -1;
        p = close_gt + 1;
    }
    return (int)pos;
}

typedef struct {
    char *buf;
    size_t len;
    size_t cap;
} md_strbuf_t;

static bool md_strbuf_append(md_strbuf_t *sb, const char *s, size_t len) {
    if (sb->len + len + 1 > sb->cap) {
        size_t new_cap = (sb->cap == 0) ? 128 : sb->cap * 2;
        while (new_cap < sb->len + len + 1) new_cap *= 2;
        char *nb = (char *)realloc(sb->buf, new_cap);
        if (!nb) return false;
        sb->buf = nb;
        sb->cap = new_cap;
    }
    if (len > 0) memcpy(sb->buf + sb->len, s, len);
    sb->len += len;
    sb->buf[sb->len] = '\0';
    return true;
}

static bool md_block_add_span(imb_md_block_t *blk, size_t offset, size_t length, unsigned int style, const char *url, size_t url_len) {
    if (length == 0 || style == IMB_MD_STYLE_NONE) return true;
    if (blk->span_count >= blk->span_cap) {
        size_t nc = (blk->span_cap == 0) ? 8 : blk->span_cap * 2;
        imb_md_span_t *ns = (imb_md_span_t *)realloc(blk->spans, nc * sizeof(imb_md_span_t));
        if (!ns) return false;
        blk->spans = ns;
        blk->span_cap = nc;
    }
    imb_md_span_t *sp = &blk->spans[blk->span_count++];
    sp->offset = offset;
    sp->length = length;
    sp->style = style;
    sp->url = (url && url_len > 0) ? rt_strdup_range(url, url_len) : NULL;
    return true;
}

static void md_parse_inline(const char *src, size_t src_len, imb_md_block_t *blk) {
    md_strbuf_t sb = { NULL, 0, 0 };
    md_strbuf_append(&sb, "", 0);

    size_t i = 0;
    while (i < src_len) {
        /* 1. Inline code `...` */
        if (src[i] == '`') {
            const char *close = (const char *)memchr(src + i + 1, '`', src_len - (i + 1));
            if (close && close > src + i + 1) {
                size_t code_len = (size_t)(close - (src + i + 1));
                size_t off = sb.len;
                md_strbuf_append(&sb, src + i + 1, code_len);
                md_block_add_span(blk, off, code_len, IMB_MD_STYLE_CODE, NULL, 0);
                i = (size_t)(close - src) + 1;
                continue;
            }
        }
        /* 2. Bold **...** */
        if (i + 3 < src_len && src[i] == '*' && src[i + 1] == '*' && !isspace((unsigned char)src[i + 2])) {
            const char *end = NULL;
            for (size_t j = i + 2; j + 1 < src_len; j++) {
                if (src[j] == '*' && src[j + 1] == '*' && !isspace((unsigned char)src[j - 1])) {
                    end = src + j;
                    break;
                }
            }
            if (end) {
                size_t inner_len = (size_t)(end - (src + i + 2));
                size_t off = sb.len;
                md_strbuf_append(&sb, src + i + 2, inner_len);
                md_block_add_span(blk, off, inner_len, IMB_MD_STYLE_BOLD, NULL, 0);
                i = (size_t)(end - src) + 2;
                continue;
            }
        }
        /* 3. Italic *...* */
        if (i + 2 < src_len && src[i] == '*' && src[i + 1] != '*' && !isspace((unsigned char)src[i + 1])) {
            const char *end = NULL;
            for (size_t j = i + 1; j < src_len; j++) {
                if (src[j] == '*' && (j + 1 >= src_len || src[j + 1] != '*') && !isspace((unsigned char)src[j - 1])) {
                    end = src + j;
                    break;
                }
            }
            if (end) {
                size_t inner_len = (size_t)(end - (src + i + 1));
                size_t off = sb.len;
                md_strbuf_append(&sb, src + i + 1, inner_len);
                md_block_add_span(blk, off, inner_len, IMB_MD_STYLE_ITALIC, NULL, 0);
                i = (size_t)(end - src) + 1;
                continue;
            }
        }
        /* 4. Link [label](url) */
        if (src[i] == '[') {
            const char *rb = (const char *)memchr(src + i + 1, ']', src_len - (i + 1));
            if (rb && rb > src + i + 1 && (size_t)(rb - src) + 2 < src_len && rb[1] == '(') {
                const char *rp = (const char *)memchr(rb + 2, ')', src_len - (size_t)(rb + 2 - src));
                if (rp && rp > rb + 2) {
                    size_t lbl_len = (size_t)(rb - (src + i + 1));
                    size_t url_len = (size_t)(rp - (rb + 2));
                    size_t off = sb.len;
                    md_strbuf_append(&sb, src + i + 1, lbl_len);
                    md_block_add_span(blk, off, lbl_len, IMB_MD_STYLE_LINK, rb + 2, url_len);
                    i = (size_t)(rp - src) + 1;
                    continue;
                }
            }
        }
        md_strbuf_append(&sb, src + i, 1);
        i++;
    }

    blk->text = sb.buf;
    blk->text_len = sb.len;
}

static imb_md_block_t *md_doc_push_block(imb_md_doc_t *doc, imb_md_block_type_t type, int level) {
    if (doc->block_count >= doc->block_cap) {
        size_t nc = (doc->block_cap == 0) ? 8 : doc->block_cap * 2;
        imb_md_block_t *nb = (imb_md_block_t *)realloc(doc->blocks, nc * sizeof(imb_md_block_t));
        if (!nb) return NULL;
        doc->blocks = nb;
        doc->block_cap = nc;
    }
    imb_md_block_t *blk = &doc->blocks[doc->block_count++];
    memset(blk, 0, sizeof(*blk));
    blk->type = type;
    blk->level = level;
    return blk;
}

bool imb_md_parse(const char *markdown, imb_md_doc_t *out_doc) {
    if (!markdown || !out_doc) return false;
    memset(out_doc, 0, sizeof(*out_doc));

    const char *cur = markdown;
    while (*cur) {
        const char *nl = strchr(cur, '\n');
        size_t len = nl ? (size_t)(nl - cur) : strlen(cur);
        size_t raw_len = len;
        if (len > 0 && cur[len - 1] == '\r') len--;

        /* Fenced code block ``` */
        if (len >= 3 && strncmp(cur, "```", 3) == 0) {
            const char *body_start = nl ? nl + 1 : cur + raw_len;
            md_strbuf_t code_sb = { NULL, 0, 0 };
            md_strbuf_append(&code_sb, "", 0);
            const char *p = body_start;
            while (*p) {
                const char *cnl = strchr(p, '\n');
                size_t clen = cnl ? (size_t)(cnl - p) : strlen(p);
                size_t trimmed_len = clen;
                if (trimmed_len > 0 && p[trimmed_len - 1] == '\r') trimmed_len--;
                if (trimmed_len >= 3 && strncmp(p, "```", 3) == 0) {
                    p = cnl ? cnl + 1 : p + clen;
                    break;
                }
                if (code_sb.len > 0) md_strbuf_append(&code_sb, "\n", 1);
                md_strbuf_append(&code_sb, p, trimmed_len);
                if (!cnl) {
                    p += clen;
                    break;
                }
                p = cnl + 1;
            }
            imb_md_block_t *blk = md_doc_push_block(out_doc, IMB_MD_BLOCK_CODE, 0);
            if (blk) {
                blk->text = code_sb.buf;
                blk->text_len = code_sb.len;
                md_block_add_span(blk, 0, blk->text_len, IMB_MD_STYLE_CODE, NULL, 0);
            } else {
                free(code_sb.buf);
            }
            cur = p;
            continue;
        }

        if (len == 0) {
            if (!nl) break;
            cur = nl + 1;
            continue;
        }

        if (len >= 2 && cur[0] == '#') {
            int hashes = 0;
            while ((size_t)hashes < len && hashes < 4 && cur[hashes] == '#') hashes++;
            if (hashes >= 1 && hashes <= 3 && (size_t)hashes < len && cur[hashes] == ' ') {
                imb_md_block_t *blk = md_doc_push_block(out_doc, IMB_MD_BLOCK_HEADING, hashes);
                if (blk) {
                    md_parse_inline(cur + hashes + 1, len - (size_t)hashes - 1, blk);
                }
                if (!nl) break;
                cur = nl + 1;
                continue;
            }
        }

        if (len >= 2 && cur[0] == '>' && cur[1] == ' ') {
            imb_md_block_t *blk = md_doc_push_block(out_doc, IMB_MD_BLOCK_QUOTE, 0);
            if (blk) {
                md_parse_inline(cur + 2, len - 2, blk);
            }
            if (!nl) break;
            cur = nl + 1;
            continue;
        }

        if (len >= 2 && (cur[0] == '-' || cur[0] == '*') && cur[1] == ' ') {
            imb_md_block_t *blk = md_doc_push_block(out_doc, IMB_MD_BLOCK_LIST_ITEM, 0);
            if (blk) {
                md_parse_inline(cur + 2, len - 2, blk);
            }
            if (!nl) break;
            cur = nl + 1;
            continue;
        }

        imb_md_block_t *blk = md_doc_push_block(out_doc, IMB_MD_BLOCK_PARAGRAPH, 0);
        if (blk) {
            md_parse_inline(cur, len, blk);
        }
        if (!nl) break;
        cur = nl + 1;
    }

    return true;
}

void imb_md_doc_free(imb_md_doc_t *doc) {
    if (!doc) return;
    for (size_t i = 0; i < doc->block_count; i++) {
        imb_md_block_t *blk = &doc->blocks[i];
        free(blk->text);
        for (size_t j = 0; j < blk->span_count; j++) {
            free(blk->spans[j].url);
        }
        free(blk->spans);
    }
    free(doc->blocks);
    memset(doc, 0, sizeof(*doc));
}
