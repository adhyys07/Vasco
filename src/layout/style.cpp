#include "layout/style.h"

#include <initializer_list>

namespace {

bool is_one_of(const std::string& tag, std::initializer_list<const char*> tags) {
    for (const char* t : tags) {
        if (tag == t) return true;
    }
    return false;
}

}  // namespace

Style style_for(const std::string& tag) {
    Style s;

    if (is_one_of(tag, {"head", "title", "script", "style", "meta", "link", "base", "template", "datalist"})) {
        s.hidden = true;
        return s;
    }

    s.block = is_one_of(tag, {"html", "body", "div", "p", "ul", "ol", "li", "dl", "dt", "dd",
                              "pre", "blockquote", "hr", "h1", "h2", "h3", "h4", "h5", "h6",
                              "address", "center", "header", "footer", "main", "nav", "section",
                              "article", "aside", "figure", "figcaption", "form", "table", "tr",
                              "fieldset", "details", "summary"});

    if (tag == "h1") {
        s.font_scale = 2.0f;
        s.bold = true;
        s.margin_top = s.margin_bottom = 21;
    } else if (tag == "h2") {
        s.font_scale = 1.5f;
        s.bold = true;
        s.margin_top = s.margin_bottom = 20;
    } else if (tag == "h3") {
        s.font_scale = 1.17f;
        s.bold = true;
        s.margin_top = s.margin_bottom = 18;
    } else if (tag == "h4") {
        s.bold = true;
        s.margin_top = s.margin_bottom = 21;
    } else if (tag == "h5") {
        s.font_scale = 0.83f;
        s.bold = true;
        s.margin_top = s.margin_bottom = 22;
    } else if (tag == "h6") {
        s.font_scale = 0.67f;
        s.bold = true;
        s.margin_top = s.margin_bottom = 25;
    } else if (tag == "p" || tag == "dl") {
        s.margin_top = s.margin_bottom = 16;
    } else if (tag == "ul" || tag == "ol") {
        s.indent = 40;
        s.margin_top = s.margin_bottom = 16;
    } else if (tag == "li") {
        s.list_item = true;
    } else if (tag == "dd") {
        s.indent = 40;
    } else if (tag == "blockquote") {
        s.indent = 40;
        s.margin_top = s.margin_bottom = 16;
    } else if (tag == "pre") {
        s.mono = true;
        s.preformatted = true;
        s.margin_top = s.margin_bottom = 16;
    } else if (tag == "hr") {
        s.rule = true;
        s.margin_top = s.margin_bottom = 8;
    } else if (is_one_of(tag, {"b", "strong", "th"})) {
        s.bold = true;
    } else if (is_one_of(tag, {"i", "em", "cite", "var", "dfn", "address"})) {
        s.italic = true;
    } else if (is_one_of(tag, {"code", "tt", "kbd", "samp"})) {
        s.mono = true;
    } else if (tag == "u" || tag == "ins") {
        s.underline = true;
    } else if (tag == "small") {
        s.font_scale = 0.83f;
    } else if (tag == "big") {
        s.font_scale = 1.17f;
    } else if (tag == "a") {  // layout drops this for <a> without href
        s.color = 0x0000EE;
        s.underline = true;
    }

    return s;
}

bool is_void_element(const std::string& tag) {
    return is_one_of(tag, {"area", "base", "br", "col", "embed", "hr", "img", "input", "link",
                           "meta", "param", "source", "track", "wbr", "nextid", "isindex"});
}