#include "layout/layout.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <utility>

namespace {

constexpr int kPageMargin = 8;
constexpr int kMarkerGap = 8;
constexpr uint32_t kRuleColor = 0x808080;
const char* const kBullet = "\xE2\x80\xA2";

constexpr int kWidgetPadX = 6;
constexpr int kWidgetPadY = 4;
constexpr int kButtonPadX = 12;
constexpr int kToggleSize = 13;
constexpr int kSelectArrowArea = 20;
constexpr uint32_t kWidgetBorder = 0x767676;
constexpr uint32_t kWidgetFocus = 0x4A90D9;
constexpr uint32_t kWidgetBg = 0xFFFFFF;
constexpr uint32_t kButtonBg = 0xEFEFEF;
constexpr uint32_t kWidgetText = 0x000000;
constexpr uint32_t kPlaceholder = 0x757575;
constexpr uint32_t kCheckColor = 0x1A73E8;

bool is_space(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

std::string to_lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

std::string collapse_spaces(const std::string& text) {
    std::string out;
    bool space = false;
    for (char c : text) {
        if (is_space(c)) {
            space = !out.empty();
        } else {
            if (space) out += ' ';
            out += c;
            space = false;
        }
    }
    return out;
}

size_t next_char(const std::string& s, size_t i) {
    i++;
    while (i < s.size() && ((unsigned char)s[i] & 0xC0) == 0x80) i++;
    return i;
}

size_t prev_char(const std::string& s, size_t i) {
    if (i == 0) return 0;
    i--;
    while (i > 0 && ((unsigned char)s[i] & 0xC0) == 0x80) i--;
    return i;
}

std::vector<std::string> split_lines(const std::string& text) {
    std::vector<std::string> lines(1);
    for (char c : text) {
        if (c == '\r') continue;
        if (c == '\n') {
            lines.emplace_back();
        } else {
            lines.back() += c;
        }
    }
    return lines;
}

FontKey widget_font() {
    FontKey font;
    font.px = 14;
    return font;
}

struct Inline {
    FontKey font;
    uint32_t color = 0x000000;
    bool underline = false;
    bool pre = false;
    std::string href;
};

struct ListState {
    bool ordered = false;
    int next = 1;
};

struct LineBox {
    WidgetBox box;
    int ascent = 0;
    std::vector<RectCmd> rects;
    std::vector<TextRun> texts;
};

class LayoutEngine {
public:
    LayoutEngine(int viewport_width, FontMetrics& metrics, const Node* focused)
        : metrics_(metrics),
          focused_(focused),
          left_(kPageMargin),
          right_(std::max(viewport_width - kPageMargin, kPageMargin + 100)),
          cursor_x_(kPageMargin),
          y_(kPageMargin) {}

    DisplayList run(const Node* document) {
        if (document) visit(document, Inline{});
        flush_line();
        dl_.height = y_ + pending_space_ + kPageMargin;
        return std::move(dl_);
    }

private:
    FontMetrics& metrics_;
    const Node* focused_;
    DisplayList dl_;
    std::vector<TextRun> line_;
    std::vector<LineBox> boxes_;
    std::vector<ListState> lists_;
    int left_, right_;
    int cursor_x_;
    int y_;
    int pending_space_ = 0;
    bool space_pending_ = false;

    void visit(const Node* node, const Inline& parent) {
        if (node->type == NodeType::Text) {
            if (parent.pre) {
                layout_preformatted(node->text, parent);
            } else {
                layout_words(node->text, parent);
            }
            return;
        }
        if (node->type == NodeType::Document) {
            for (const auto& child : node->children) visit(child.get(), parent);
            return;
        }

        const std::string& tag = node->tag;
        if (tag == "br") {
            break_line(parent);
            return;
        }
        if (tag == "input" || tag == "button" || tag == "textarea" || tag == "select") {
            layout_control(node);
            return;
        }

        Style s = style_for(tag);
        if (s.hidden) return;

        const std::string& href = node->attr("href");
        if (tag == "a" && href.empty()) {
            s.color = 0;
            s.underline = false;
        }
        bool is_list = tag == "ul" || tag == "ol";
        if (is_list && !lists_.empty()) s.margin_top = s.margin_bottom = 0;

        Inline in = parent;
        if (s.bold) in.font.bold = true;
        if (s.italic) in.font.italic = true;
        if (s.mono) in.font.mono = true;
        if (s.font_scale != 1.0f) {
            in.font.px = std::max(1, (int)std::lround(in.font.px * s.font_scale));
        }
        if (s.color != 0) in.color = s.color;
        if (s.underline) in.underline = true;
        if (s.preformatted) in.pre = true;
        if (tag == "a" && !href.empty()) in.href = href;

        if (s.rule) {
            draw_rule(s);
            return;
        }

        if (is_list) lists_.push_back(ListState{tag == "ol", 1});
        if (s.block) begin_block(s, in);
        for (const auto& child : node->children) visit(child.get(), in);
        if (s.block) end_block(s);
        if (is_list) lists_.pop_back();
    }

    void begin_block(const Style& s, const Inline& in) {
        flush_line();
        pending_space_ = std::max(pending_space_, s.margin_top);
        left_ += s.indent;
        cursor_x_ = left_;
        if (s.list_item) add_marker(in);
    }

    void end_block(const Style& s) {
        flush_line();
        left_ -= s.indent;
        cursor_x_ = left_;
        pending_space_ = std::max(pending_space_, s.margin_bottom);
    }

    void add_marker(const Inline& in) {
        std::string marker = kBullet;
        if (!lists_.empty() && lists_.back().ordered) {
            marker = std::to_string(lists_.back().next++) + ".";
        }
        Inline plain = in;
        plain.underline = false;
        plain.href.clear();
        int w = metrics_.measure(marker, plain.font);
        push_run(marker, left_ - w - kMarkerGap, w, plain);
    }

    void layout_words(const std::string& text, const Inline& in) {
        size_t i = 0;
        while (i < text.size()) {
            if (is_space(text[i])) {
                space_pending_ = true;
                i++;
                continue;
            }
            size_t start = i;
            while (i < text.size() && !is_space(text[i])) i++;
            add_word(text.substr(start, i - start), in);
        }
    }

    void add_word(const std::string& word, const Inline& in) {
        bool line_has_words = cursor_x_ > left_;
        int w = metrics_.measure(word, in.font);
        int space = (space_pending_ && line_has_words) ? metrics_.measure(" ", in.font) : 0;
        if (line_has_words && cursor_x_ + space + w > right_) {
            flush_line();
            space = 0;
        }

        if (!line_.empty() && cursor_x_ > left_) {
            TextRun& prev = line_.back();
            if (prev.x + prev.w == cursor_x_ && same_style(prev, in)) {
                prev.text += (space > 0 ? " " : "") + word;
                cursor_x_ += space + w;
                prev.w = cursor_x_ - prev.x;
                space_pending_ = false;
                return;
            }
        }

        push_run(word, cursor_x_ + space, w, in);
        cursor_x_ += space + w;
        space_pending_ = false;
    }

    static bool same_style(const TextRun& run, const Inline& in) {
        return run.font.px == in.font.px && run.font.bold == in.font.bold &&
               run.font.italic == in.font.italic && run.font.mono == in.font.mono &&
               run.color == in.color && run.underline == in.underline && run.href == in.href;
    }

    void layout_preformatted(const std::string& text, const Inline& in) {
        std::string segment;
        auto emit = [&]() {
            if (segment.empty()) return;
            int w = metrics_.measure(segment, in.font);
            push_run(segment, cursor_x_, w, in);
            cursor_x_ += w;
            segment.clear();
        };

        for (char c : text) {
            if (c == '\r') continue;
            if (c == '\n') {
                emit();
                break_line(in);
            } else if (c == '\t') {
                segment.append(8 - segment.size() % 8, ' ');
            } else {
                segment += c;
            }
        }
        emit();
    }

    void layout_control(const Node* node) {
        const std::string& tag = node->tag;
        if (tag == "textarea") {
            place_box(text_area(node));
            return;
        }
        if (tag == "select") {
            place_box(select_box(node));
            return;
        }
        if (tag == "button") {
            place_box(button(node, collapse_spaces(text_content(node))));
            return;
        }

        std::string type = to_lower(node->attr("type"));
        if (type == "hidden") return;
        if (type == "checkbox" || type == "radio") {
            place_box(toggle(node, type == "radio"));
            return;
        }
        if (type == "submit" || type == "reset" || type == "button" || type == "image" ||
            type == "file") {
            std::string label = node->attr("value");
            if (!node->attrs.count("value")) {
                if (type == "submit") label = "Submit";
                if (type == "reset") label = "Reset";
                if (type == "file") label = "Choose file";
                if (type == "image") label = node->attr("alt").empty() ? "Submit" : node->attr("alt");
            }
            place_box(button(node, label));
            return;
        }
        place_box(text_field(node, type == "password"));
    }

    int text_width(const std::string& text) {
        return text.empty() ? 0 : metrics_.measure(text, widget_font());
    }

    int widget_line_height() { return metrics_.line_height(widget_font()); }
    int widget_height() { return widget_line_height() + 2 * kWidgetPadY; }
    int widget_ascent() { return kWidgetPadY + metrics_.ascent(widget_font()); }
    int max_widget_width() { return std::max(60, right_ - left_); }

    std::string fit_start(const std::string& text, int max_w) {
        std::string s = text;
        while (!s.empty() && text_width(s) > max_w) s.erase(prev_char(s, s.size()));
        return s;
    }

    std::string fit_end(const std::string& text, int max_w) {
        std::string s = text;
        while (!s.empty() && text_width(s) > max_w) s.erase(0, next_char(s, 0));
        return s;
    }

    int field_width(const Node* node, const char* attr, int default_chars) {
        int chars = std::atoi(node->attr(attr).c_str());
        if (chars <= 0) chars = default_chars;
        int w = chars * text_width("0") + 2 * kWidgetPadX;
        return std::clamp(w, 40, max_widget_width());
    }

    static LineBox make_box(const Node* node, WidgetKind kind, int w, int h, int ascent) {
        LineBox b;
        b.box.kind = kind;
        b.box.node = node;
        b.box.w = w;
        b.box.h = h;
        b.ascent = ascent;
        return b;
    }

    static void add_rect(LineBox& b, int x, int y, int w, int h, uint32_t color) {
        RectCmd r;
        r.x = x;
        r.y = y;
        r.w = w;
        r.h = h;
        r.color = color;
        b.rects.push_back(r);
    }

    static void add_frame(LineBox& b, uint32_t fill, uint32_t border, int thickness) {
        add_rect(b, 0, 0, b.box.w, b.box.h, border);
        add_rect(b, thickness, thickness, b.box.w - 2 * thickness, b.box.h - 2 * thickness, fill);
    }

    void add_label(LineBox& b, const std::string& text, int x, int y, uint32_t color) {
        if (text.empty()) return;
        TextRun run;
        run.x = x;
        run.y = y;
        run.w = text_width(text);
        run.h = widget_line_height();
        run.text = text;
        run.font = widget_font();
        run.color = color;
        b.texts.push_back(std::move(run));
    }

    void add_caret(LineBox& b, int x, int y) {
        add_rect(b, x, y, 1, widget_line_height(), kWidgetText);
    }

    LineBox text_field(const Node* node, bool password) {
        bool focused = node == focused_;
        LineBox b = make_box(node, WidgetKind::TextField, field_width(node, "size", 20),
                             widget_height(), widget_ascent());
        add_frame(b, kWidgetBg, focused ? kWidgetFocus : kWidgetBorder, focused ? 2 : 1);

        std::string value = node->attr("value");
        if (password) {
            std::string dots;
            for (size_t i = 0; i < value.size(); i = next_char(value, i)) dots += kBullet;
            value = dots;
        }

        int inner = b.box.w - 2 * kWidgetPadX;
        if (value.empty() && !focused) {
            add_label(b, fit_start(node->attr("placeholder"), inner), kWidgetPadX, kWidgetPadY,
                      kPlaceholder);
            return b;
        }

        std::string shown = focused ? fit_end(value, inner - 2) : fit_start(value, inner);
        add_label(b, shown, kWidgetPadX, kWidgetPadY, kWidgetText);
        if (focused) add_caret(b, kWidgetPadX + text_width(shown), kWidgetPadY);
        return b;
    }

    LineBox text_area(const Node* node) {
        bool focused = node == focused_;
        int rows = std::atoi(node->attr("rows").c_str());
        if (rows <= 0) rows = 2;
        rows = std::min(rows, 30);
        int lh = widget_line_height();
        int h = rows * lh + 2 * kWidgetPadY;
        LineBox b = make_box(node, WidgetKind::TextArea, field_width(node, "cols", 20), h,
                             h - kWidgetPadY);
        add_frame(b, kWidgetBg, focused ? kWidgetFocus : kWidgetBorder, focused ? 2 : 1);

        int inner = b.box.w - 2 * kWidgetPadX;
        std::string value = control_value(node);
        if (value.empty() && !focused) {
            add_label(b, fit_start(node->attr("placeholder"), inner), kWidgetPadX, kWidgetPadY,
                      kPlaceholder);
            return b;
        }

        std::vector<std::string> lines = split_lines(value);
        size_t first = 0;
        if (focused && lines.size() > (size_t)rows) first = lines.size() - rows;
        for (size_t i = first; i < lines.size() && i < first + rows; i++) {
            bool last = i + 1 == lines.size();
            int y = kWidgetPadY + (int)(i - first) * lh;
            std::string shown =
                (focused && last) ? fit_end(lines[i], inner - 2) : fit_start(lines[i], inner);
            add_label(b, shown, kWidgetPadX, y, kWidgetText);
            if (focused && last) add_caret(b, kWidgetPadX + text_width(shown), y);
        }
        return b;
    }

    LineBox button(const Node* node, const std::string& label) {
        int w = std::min(text_width(label) + 2 * kButtonPadX, max_widget_width());
        LineBox b = make_box(node, WidgetKind::Button, w, widget_height(), widget_ascent());
        add_frame(b, kButtonBg, kWidgetBorder, 1);
        std::string shown = fit_start(label, w - 2 * kButtonPadX);
        add_label(b, shown, (w - text_width(shown)) / 2, kWidgetPadY, kWidgetText);
        return b;
    }

    LineBox toggle(const Node* node, bool radio) {
        LineBox b = make_box(node, radio ? WidgetKind::Radio : WidgetKind::Checkbox, kToggleSize,
                             kToggleSize, kToggleSize - 1);
        add_frame(b, kWidgetBg, kWidgetBorder, 1);
        if (node->attrs.count("checked")) {
            int inset = radio ? 4 : 3;
            add_rect(b, inset, inset, kToggleSize - 2 * inset, kToggleSize - 2 * inset,
                     kCheckColor);
        }
        return b;
    }

    LineBox select_box(const Node* node) {
        int widest = 0;
        for (const Node* option : select_options(node)) {
            widest = std::max(widest, text_width(collapse_spaces(text_content(option))));
        }
        const Node* chosen = selected_option(node);
        std::string label = chosen ? collapse_spaces(text_content(chosen)) : "";

        int w = std::clamp(widest + 2 * kWidgetPadX + kSelectArrowArea, 60, max_widget_width());
        LineBox b = make_box(node, WidgetKind::Select, w, widget_height(), widget_ascent());
        add_frame(b, kWidgetBg, kWidgetBorder, 1);
        add_label(b, fit_start(label, w - 2 * kWidgetPadX - kSelectArrowArea), kWidgetPadX,
                  kWidgetPadY, kWidgetText);

        int arrow_x = w - kSelectArrowArea + 6;
        int arrow_y = b.box.h / 2 - 2;
        for (int i = 0; i < 4; i++) {
            add_rect(b, arrow_x + i, arrow_y + i, 7 - 2 * i, 1, kWidgetText);
        }
        return b;
    }

    void place_box(LineBox b) {
        bool has_content = cursor_x_ > left_;
        int space = (space_pending_ && has_content) ? text_width(" ") : 0;
        if (has_content && cursor_x_ + space + b.box.w > right_) {
            flush_line();
            space = 0;
        }
        b.box.x = cursor_x_ + space;
        cursor_x_ = b.box.x + b.box.w;
        space_pending_ = false;
        boxes_.push_back(std::move(b));
    }

    void break_line(const Inline& in) {
        if (!line_.empty() || !boxes_.empty()) {
            flush_line();
            return;
        }
        y_ += pending_space_ + metrics_.line_height(in.font);
        pending_space_ = 0;
        cursor_x_ = left_;
        space_pending_ = false;
    }

    void draw_rule(const Style& s) {
        flush_line();
        y_ += std::max(pending_space_, s.margin_top);
        RectCmd rule;
        rule.x = left_;
        rule.y = y_;
        rule.w = right_ - left_;
        rule.h = 1;
        rule.color = kRuleColor;
        dl_.rects.push_back(rule);
        y_ += rule.h;
        pending_space_ = s.margin_bottom;
    }

    void push_run(const std::string& text, int x, int w, const Inline& in) {
        TextRun run;
        run.x = x;
        run.w = w;
        run.text = text;
        run.font = in.font;
        run.color = in.color;
        run.underline = in.underline;
        run.href = in.href;
        line_.push_back(std::move(run));
    }

    void flush_line() {
        cursor_x_ = left_;
        space_pending_ = false;
        if (line_.empty() && boxes_.empty()) return;

        y_ += pending_space_;
        pending_space_ = 0;

        int max_ascent = 0, max_descent = 0;
        for (const TextRun& run : line_) {
            int ascent = metrics_.ascent(run.font);
            max_ascent = std::max(max_ascent, ascent);
            max_descent = std::max(max_descent, metrics_.line_height(run.font) - ascent);
        }
        for (const LineBox& b : boxes_) {
            max_ascent = std::max(max_ascent, b.ascent);
            max_descent = std::max(max_descent, b.box.h - b.ascent);
        }

        int baseline = y_ + max_ascent;
        for (TextRun& run : line_) {
            run.y = baseline - metrics_.ascent(run.font);
            run.h = metrics_.line_height(run.font);
            dl_.texts.push_back(std::move(run));
        }
        for (LineBox& b : boxes_) {
            b.box.y = baseline - b.ascent;
            for (RectCmd r : b.rects) {
                r.x += b.box.x;
                r.y += b.box.y;
                dl_.rects.push_back(r);
            }
            for (TextRun& t : b.texts) {
                t.x += b.box.x;
                t.y += b.box.y;
                dl_.texts.push_back(std::move(t));
            }
            dl_.widgets.push_back(b.box);
        }
        line_.clear();
        boxes_.clear();
        y_ = baseline + max_descent;
    }
};

}  // namespace

DisplayList layout_document(const Node* document, int viewport_width, FontMetrics& metrics,
                            const Node* focused) {
    return LayoutEngine(viewport_width, metrics, focused).run(document);
}