#ifndef AIRIMESSAGE7_RICHTEXT_CORE_H
#define AIRIMESSAGE7_RICHTEXT_CORE_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    IMB_RICHTEXT_PLAIN = 0,
    IMB_RICHTEXT_MARKDOWN = 1,
    IMB_RICHTEXT_HTML = 2
} imb_richtext_kind_t;

typedef enum {
    IMB_MD_BLOCK_PARAGRAPH = 0,
    IMB_MD_BLOCK_HEADING = 1,
    IMB_MD_BLOCK_CODE = 2,
    IMB_MD_BLOCK_QUOTE = 3,
    IMB_MD_BLOCK_LIST_ITEM = 4
} imb_md_block_type_t;

typedef enum {
    IMB_MD_STYLE_NONE = 0,
    IMB_MD_STYLE_BOLD = (1 << 0),
    IMB_MD_STYLE_ITALIC = (1 << 1),
    IMB_MD_STYLE_CODE = (1 << 2),
    IMB_MD_STYLE_LINK = (1 << 3)
} imb_md_style_flags_t;

typedef struct {
    size_t offset;
    size_t length;
    unsigned int style;
    char *url;
} imb_md_span_t;

typedef struct {
    imb_md_block_type_t type;
    int level;
    char *text;
    size_t text_len;
    imb_md_span_t *spans;
    size_t span_count;
    size_t span_cap;
} imb_md_block_t;

typedef struct {
    imb_md_block_t *blocks;
    size_t block_count;
    size_t block_cap;
} imb_md_doc_t;

imb_richtext_kind_t imb_richtext_detect_kind(const char *text);

/* Strip unsafe tags (<script>, <iframe>, <object>, <embed>, <form>, etc.) and on* / javascript: */
int imb_richtext_sanitize_html(const char *html, char *out, size_t out_cap);

/* Parse Markdown into blocks and inline spans; caller frees via imb_md_doc_free() */
bool imb_md_parse(const char *markdown, imb_md_doc_t *out_doc);
void imb_md_doc_free(imb_md_doc_t *doc);

#ifdef __cplusplus
}
#endif

#endif /* AIRIMESSAGE7_RICHTEXT_CORE_H */
