#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../src/imessage/richtext_core.h"

static void test_detect_kind(void) {
    assert(imb_richtext_detect_kind(NULL) == IMB_RICHTEXT_PLAIN);
    assert(imb_richtext_detect_kind("") == IMB_RICHTEXT_PLAIN);
    assert(imb_richtext_detect_kind("hello world") == IMB_RICHTEXT_PLAIN);
    assert(imb_richtext_detect_kind("a < b && c > d") == IMB_RICHTEXT_PLAIN);

    /* Plain JSON must stay PLAIN so user can read & copy raw JSON cleanly */
    const char *plain_json =
        "{\n  \"app_name\": \"com.apple.MobileSMS\",\n  \"top_offset\": 900.0\n}";
    assert(imb_richtext_detect_kind(plain_json) == IMB_RICHTEXT_PLAIN);

    /* Markdown detection */
    assert(imb_richtext_detect_kind("# 标题") == IMB_RICHTEXT_MARKDOWN);
    assert(imb_richtext_detect_kind("## Subtitle") == IMB_RICHTEXT_MARKDOWN);
    assert(imb_richtext_detect_kind("### H3") == IMB_RICHTEXT_MARKDOWN);
    assert(imb_richtext_detect_kind("> quoted line") == IMB_RICHTEXT_MARKDOWN);
    assert(imb_richtext_detect_kind("- list item") == IMB_RICHTEXT_MARKDOWN);
    assert(imb_richtext_detect_kind("* list item") == IMB_RICHTEXT_MARKDOWN);
    assert(imb_richtext_detect_kind("```json\n{\"a\":1}\n```") == IMB_RICHTEXT_MARKDOWN);
    assert(imb_richtext_detect_kind("hello **world**") == IMB_RICHTEXT_MARKDOWN);
    assert(imb_richtext_detect_kind("hello *world*") == IMB_RICHTEXT_MARKDOWN);
    assert(imb_richtext_detect_kind("run `airimessage7d`") == IMB_RICHTEXT_MARKDOWN);
    assert(imb_richtext_detect_kind("see [Apple](https://apple.com)") == IMB_RICHTEXT_MARKDOWN);

    /* Lightweight HTML detection */
    assert(imb_richtext_detect_kind("<b>Bold</b> text") == IMB_RICHTEXT_HTML);
    assert(imb_richtext_detect_kind("<i>Italic</i>") == IMB_RICHTEXT_HTML);
    assert(imb_richtext_detect_kind("<span style=\"color:red\">Hi</span>") == IMB_RICHTEXT_HTML);
    assert(imb_richtext_detect_kind("<a href=\"https://example.com\">Go</a>") == IMB_RICHTEXT_HTML);
    assert(imb_richtext_detect_kind("<pre><code>x = 1</code></pre>") == IMB_RICHTEXT_HTML);
    assert(imb_richtext_detect_kind("<ul><li>one</li></ul>") == IMB_RICHTEXT_HTML);
    assert(imb_richtext_detect_kind("line1<br/>line2") == IMB_RICHTEXT_HTML);
    assert(imb_richtext_detect_kind("<p><strong>hi</strong> <em>there</em></p>") == IMB_RICHTEXT_HTML);
}

static void test_html_sanitizer(void) {
    char out[1024];
    const char *dirty =
        "<p><b>Hello</b> <script>alert('xss')</script>"
        "<iframe src=\"https://evil.test\"></iframe>"
        "<span style=\"color: #ff0\" onclick=\"steal()\">Warn</span> "
        "<a href=\"javascript:alert(1)\">Bad</a> "
        "<a href=\"https://example.com\" onmouseover=\"x()\">Good</a><br/></p>";
    int len = imb_richtext_sanitize_html(dirty, out, sizeof(out));
    assert(len > 0);
    assert(strstr(out, "<script") == NULL);
    assert(strstr(out, "alert") == NULL);
    assert(strstr(out, "<iframe") == NULL);
    assert(strstr(out, "onclick") == NULL);
    assert(strstr(out, "onmouseover") == NULL);
    assert(strstr(out, "javascript:") == NULL);
    assert(strstr(out, "<b>Hello</b>") != NULL);
    assert(strstr(out, "<span style=\"color: #ff0\">Warn</span>") != NULL);
    assert(strstr(out, "<a href=\"https://example.com\">Good</a>") != NULL);
    assert(strstr(out, "<br/>") != NULL);
}

static void test_markdown_parser(void) {
    const char *md =
        "# Title One\n"
        "## Title Two\n"
        "### Title Three\n"
        "Hello **粗体** and *斜体* with `inline` and [链接](https://example.com/a)\n"
        "> Quoted text\n"
        "- First item\n"
        "```json\n"
        "{\"top_offset\": 900}\n"
        "```\n";

    imb_md_doc_t doc;
    assert(imb_md_parse(md, &doc) == true);
    assert(doc.block_count == 7);

    assert(doc.blocks[0].type == IMB_MD_BLOCK_HEADING && doc.blocks[0].level == 1);
    assert(strcmp(doc.blocks[0].text, "Title One") == 0);

    assert(doc.blocks[1].type == IMB_MD_BLOCK_HEADING && doc.blocks[1].level == 2);
    assert(strcmp(doc.blocks[1].text, "Title Two") == 0);

    assert(doc.blocks[2].type == IMB_MD_BLOCK_HEADING && doc.blocks[2].level == 3);
    assert(strcmp(doc.blocks[2].text, "Title Three") == 0);

    /* Paragraph with inline spans */
    const imb_md_block_t *p = &doc.blocks[3];
    assert(p->type == IMB_MD_BLOCK_PARAGRAPH);
    assert(strcmp(p->text, "Hello 粗体 and 斜体 with inline and 链接") == 0);
    assert(p->span_count == 4);
    assert((p->spans[0].style & IMB_MD_STYLE_BOLD) != 0);
    assert(strncmp(p->text + p->spans[0].offset, "粗体", p->spans[0].length) == 0);
    assert((p->spans[1].style & IMB_MD_STYLE_ITALIC) != 0);
    assert(strncmp(p->text + p->spans[1].offset, "斜体", p->spans[1].length) == 0);
    assert((p->spans[2].style & IMB_MD_STYLE_CODE) != 0);
    assert(strncmp(p->text + p->spans[2].offset, "inline", p->spans[2].length) == 0);
    assert((p->spans[3].style & IMB_MD_STYLE_LINK) != 0);
    assert(strncmp(p->text + p->spans[3].offset, "链接", p->spans[3].length) == 0);
    assert(p->spans[3].url != NULL && strcmp(p->spans[3].url, "https://example.com/a") == 0);

    assert(doc.blocks[4].type == IMB_MD_BLOCK_QUOTE);
    assert(strcmp(doc.blocks[4].text, "Quoted text") == 0);

    assert(doc.blocks[5].type == IMB_MD_BLOCK_LIST_ITEM);
    assert(strcmp(doc.blocks[5].text, "First item") == 0);

    assert(doc.blocks[6].type == IMB_MD_BLOCK_CODE);
    assert(strcmp(doc.blocks[6].text, "{\"top_offset\": 900}") == 0);
    assert(doc.blocks[6].span_count == 1);
    assert((doc.blocks[6].spans[0].style & IMB_MD_STYLE_CODE) != 0);

    imb_md_doc_free(&doc);
}

int main(void) {
    test_detect_kind();
    test_html_sanitizer();
    test_markdown_parser();
    printf("[PASS] test_richtext_core: all assertions passed.\n");
    return 0;
}
