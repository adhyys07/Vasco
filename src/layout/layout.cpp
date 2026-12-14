#include "layout/layout.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <utility>

namespace {

constexpr int kMarkerGap = 8;
constexpr int kCellGap = 8;
constexpr int kMaxNesting = 24;
constexpr int kMaxMinHeight = 2000;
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

std::string transform_text(const std::string& word, TextTransform t) {
    std::string out = word;
    switch (t) {
        case TextTransform::Upper:
            for (char& c : out) c = (char)std::toupper((unsigned char)c);
            break;
        case TextTransform::Lower:
            for (char& c : out) c = (char)std::tolower((unsigned char)c);
            break;
        case TextTransform::Capitalize:
            if (!out.empty()) out[0] = (char)std::toupper((unsigned char)out[0]);
            break;
        case TextTransform::None:
            break;
    }
    return out;
}

FontKey widget_font() {
    FontKey font;
    font.px = 14;
    return font;
}

bool is_control(const std::string& tag) {
    return tag == "input" || tag == "button" || tag == "textarea" || tag == "select";
}

struct Inline {
    FontKey font;
    uint32_t color = 0x000000;
    bool underline = false;
    bool pre = false;
    bool visible = true;
    TextTransform transform = TextTransform::None;
    std::string href;
    bool has_bg = false;
    uint32_t bg = 0xFFFFFF;
    const Node* element = nullptr;
};

struct ListState {
    int next = 1;
};

struct LineBox {
    WidgetBox box;
    int ascent = 0;
    bool widget = true;
    std::vector<RectCmd> rects;
    std::vector<TextRun> texts;
    std::vector<WidgetBox> widgets;
};

struct BoxMetrics {
    int margin[4] = {0, 0, 0, 0};
    bool margin_auto[4] = {false, false, false, false};
    int border[4] = {0, 0, 0, 0};
    int padding[4] = {0, 0, 0, 0};

    int horizontal_inner() const { return border[1] + border[3] + padding[1] + padding[3]; }
    int vertical_inner() const { return border[0] + border[2] + padding[0] + padding[2]; }
};

BoxMetrics box_metrics(const ComputedStyle& s, int containing_width) {
    BoxMetrics m;
    for (int i = 0; i < 4; i++) {
        m.margin_auto[i] = s.margin[i].is_auto();
        m.margin[i] = m.margin_auto[i] ? 0 : s.margin[i].resolve(containing_width);
        m.border[i] = std::max(0, s.border_width[i]);
        m.padding[i] = std::max(0, s.padding[i].resolve(containing_width));
    }
    return m;
}

RectCmd make_rect(int x, int y, int w, int h, uint32_t color) {
    RectCmd r;
    r.x = x;
    r.y = y;
    r.w = w;
    r.h = h;
    r.color = color;
    return r;
}

void border_rects(const ComputedStyle& s, const BoxMetrics& m, int x, int y, int w, int h,
                  std::vector<RectCmd>& out) {
    if (!s.visible) return;
    if (m.border[0] > 0 && s.border_visible[0]) out.push_back(make_rect(x, y, w, m.border[0], s.border_color[0]));
    if (m.border[2] > 0 && s.border_visible[2]) {
        out.push_back(make_rect(x, y + h - m.border[2], w, m.border[2], s.border_color[2]));
    }
    if (m.border[3] > 0 && s.border_visible[3]) out.push_back(make_rect(x, y, m.border[3], h, s.border_color[3]));
    if (m.border[1] > 0 && s.border_visible[1]) {
        out.push_back(make_rect(x + w - m.border[1], y, m.border[1], h, s.border_color[1]));
    }
}

int fixed_content_height(const ComputedStyle& s, const BoxMetrics& m) {
    if (!s.height.is_fixed()) return -1;
    int h = s.height.resolve(0);
    if (s.border_box) h -= m.vertical_inner();
    return std::clamp(h, 0, kMaxMinHeight);
}

struct BlockFrame {
    int saved_left = 0, saved_right = 0;
    TextAlign saved_align = TextAlign::Left;
    bool saved_center = false;
    bool boxed = false;
    bool draw_bg = false;
    int x = 0, w = 0, top = 0, content_top = 0;
    size_t rect_index = 0;
    BoxMetrics m;
    const ComputedStyle* style = nullptr;
};

class LayoutEngine {
public:
    LayoutEngine(const StyleMap& styles, FontMetrics& metrics, const Node* focused, int left,
                 int right, int depth)
        : styles_(styles),
          metrics_(metrics),
          focused_(focused),
          depth_(depth),
          left_(left),
          right_(std::max(right, left + 1)),
          cursor_x_(left) {}

    DisplayList run_document(const Node* document) {
        if (!document) return std::move(dl_);
        pick_canvas(document);
        visit(document, Inline{});
        flush_line();
        dl_.height = y_ + pending_space_;
        return std::move(dl_);
    }

private:
    const StyleMap& styles_;
    FontMetrics& metrics_;
    const Node* focused_;
    const Node* canvas_node_ = nullptr;
    int depth_;
    DisplayList dl_;
    std::vector<TextRun> line_;
    std::vector<LineBox> boxes_;
    std::vector<ListState> lists_;
    int left_, right_;
    int cursor_x_;
    int y_ = 0;
    int pending_space_ = 0;
    bool space_pending_ = false;
    TextAlign align_ = TextAlign::Left;
    bool center_blocks_ = false;
    int max_right_ = 0;
    int first_baseline_ = -1;
    bool needs_relayout_ = false;

    const ComputedStyle* style_of(const Node* node) const {
        auto it = styles_.find(node);
        return it == styles_.end() ? nullptr : &it->second;
    }

    static const Node* child_element(const Node* parent, const char* tag) {
        if (!parent) return nullptr;
        for (const auto& child : parent->children) {
            if (child->type == NodeType::Element && child->tag == tag) return child.get();
        }
        return nullptr;
    }

    void pick_canvas(const Node* document) {
        const Node* html = child_element(document, "html");
        const Node* body = child_element(html, "body");
        for (const Node* node : {html, body}) {
            const ComputedStyle* s = node ? style_of(node) : nullptr;
            if (s && s->has_background && s->display != DisplayKind::None) {
                dl_.background = s->background;
                canvas_node_ = node;
                return;
            }
        }
    }

    bool line_has_content() const { return cursor_x_ > left_; }

    void visit(const Node* node, const Inline& parent) {
        if (node->type == NodeType::Text) {
            if (parent.font.px <= 0) return;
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

        const ComputedStyle* found = style_of(node);
        if (!found || found->display == DisplayKind::None) return;
        const ComputedStyle& s = *found;
        const std::string& tag = node->tag;

        if (tag == "br") {
            break_line(parent);
            return;
        }
        if (is_control(tag)) {
            if (s.visible) layout_control(node, s);
            return;
        }

        Inline in = inline_for(node, s, parent);
        bool is_list = tag == "ul" || tag == "ol" || tag == "menu" || tag == "dir";
        if (is_list) {
            ListState state;
            if (tag == "ol" && node->attrs.count("start")) state.next = std::atoi(node->attr("start").c_str());
            lists_.push_back(state);
        }

        if (s.atomic && depth_ < kMaxNesting) {
            layout_atomic(node, s, in);
        } else if (s.display == DisplayKind::Block || s.display == DisplayKind::ListItem) {
            BlockFrame frame = begin_block(node, s);
            if (s.display == DisplayKind::ListItem) add_marker(s, in);
            for (const auto& child : node->children) visit(child.get(), in);
            end_block(frame);
        } else {
            BoxMetrics m = box_metrics(s, right_ - left_);
            advance(m.margin[3] + m.border[3] + m.padding[3]);
            for (const auto& child : node->children) visit(child.get(), in);
            advance(m.padding[1] + m.border[1] + m.margin[1]);
        }

        if (is_list) lists_.pop_back();
    }

    Inline inline_for(const Node* node, const ComputedStyle& s, const Inline& parent) {
        Inline in = parent;
        in.font.px = s.font_px;
        in.font.bold = s.bold;
        in.font.italic = s.italic;
        in.font.mono = s.mono;
        in.color = s.color;
        in.underline = s.underline;
        in.pre = s.pre;
        in.visible = s.visible;
        in.transform = s.text_transform;
        in.element = node;
        if (node->tag == "a" && node->attrs.count("href")) in.href = node->attr("href");

        bool inline_level = s.display == DisplayKind::Inline && !s.atomic;
        if (!inline_level) {
            in.has_bg = false;
        } else if (s.has_background) {
            in.has_bg = true;
            in.bg = s.background;
        }
        return in;
    }

    void advance(int px) {
        if (px > 0) cursor_x_ += px;
    }

    BlockFrame begin_block(const Node* node, const ComputedStyle& s) {
        flush_line();
        BlockFrame f;
        f.saved_left = left_;
        f.saved_right = right_;
        f.saved_align = align_;
        f.saved_center = center_blocks_;
        f.style = &s;

        int cw = right_ - left_;
        f.m = box_metrics(s, cw);
        const BoxMetrics& m = f.m;
        int inner = m.horizontal_inner();

        bool sized = false;
        int box_w = cw - m.margin[3] - m.margin[1];
        if (!s.width.is_auto()) {
            box_w = s.width.resolve(cw) + (s.border_box ? 0 : inner);
            sized = true;
        }
        if (!s.max_width.is_auto()) {
            int max_w = s.max_width.resolve(cw) + (s.border_box ? 0 : inner);
            if (box_w > max_w) {
                box_w = max_w;
                sized = true;
            }
        }
        if (sized) box_w = std::min(box_w, cw);
        box_w = std::max(box_w, inner + 1);

        int x = left_ + m.margin[3];
        if (sized && box_w < cw) {
            if (m.margin_auto[3] && m.margin_auto[1]) {
                x = left_ + (cw - box_w) / 2;
            } else if (m.margin_auto[3]) {
                x = right_ - m.margin[1] - box_w;
            } else if (center_blocks_) {
                x = left_ + (cw - box_w) / 2;
            }
        }

        f.boxed = s.has_background || m.border[0] > 0 || m.border[2] > 0 || m.padding[0] > 0 ||
                  m.padding[2] > 0;
        f.draw_bg = s.has_background && s.visible && node != canvas_node_;
        if (sized) {
            int natural_x = left_ + std::max(0, m.margin[3]);
            max_right_ = std::max(max_right_, natural_x + box_w + std::max(0, m.margin[1]));
            if (x != left_ + m.margin[3]) needs_relayout_ = true;
        } else if (f.boxed || m.border[1] > 0 || m.border[3] > 0) {
            needs_relayout_ = true;
        }

        pending_space_ = std::max(pending_space_, std::max(0, m.margin[0]));
        if (f.boxed) {
            y_ += pending_space_;
            pending_space_ = 0;
            f.top = y_;
            y_ += m.border[0] + m.padding[0];
            f.content_top = y_;
            f.rect_index = dl_.rects.size();
        } else {
            f.top = y_ + pending_space_;
            f.content_top = f.top;
        }

        f.x = x;
        f.w = box_w;
        left_ = x + m.border[3] + m.padding[3];
        right_ = std::max(left_ + 1, x + box_w - m.border[1] - m.padding[1]);
        cursor_x_ = left_;
        align_ = s.text_align;
        center_blocks_ = s.center_blocks;
        return f;
    }

    void end_block(const BlockFrame& f) {
        flush_line();
        const ComputedStyle& s = *f.style;
        const BoxMetrics& m = f.m;
        int min_h = fixed_content_height(s, m);

        if (f.boxed) {
            y_ += pending_space_;
            pending_space_ = 0;
            if (min_h >= 0) y_ = std::max(y_, f.content_top + min_h);
            y_ += m.padding[2] + m.border[2];
            int h = y_ - f.top;
            if (f.draw_bg) {
                dl_.rects.insert(dl_.rects.begin() + (long)f.rect_index,
                                 make_rect(f.x, f.top, f.w, h, s.background));
            }
            border_rects(s, m, f.x, f.top, f.w, h, dl_.rects);
        } else if (min_h > 0 && y_ < f.content_top + min_h) {
            y_ = f.content_top + min_h;
            pending_space_ = 0;
        }

        left_ = f.saved_left;
        right_ = f.saved_right;
        align_ = f.saved_align;
        center_blocks_ = f.saved_center;
        cursor_x_ = left_;
        pending_space_ = std::max(pending_space_, std::max(0, m.margin[2]));
    }

    void add_marker(const ComputedStyle& s, const Inline& in) {
        int number = lists_.empty() ? 1 : lists_.back().next++;
        if (s.list_style == ListStyle::None || !in.visible) return;
        std::string marker = s.list_style == ListStyle::Decimal ? std::to_string(number) + "." : kBullet;

        Inline plain = in;
        plain.underline = false;
        plain.href.clear();
        plain.has_bg = false;
        int w = metrics_.measure(marker, plain.font);
        push_run(marker, left_ - w - kMarkerGap, w, plain);
    }

    std::unique_ptr<LayoutEngine> nested(const Node* node, const ComputedStyle& s, const Inline& in,
                                         int width) {
        auto child = std::make_unique<LayoutEngine>(styles_, metrics_, focused_, 0, width, depth_ + 1);
        child->lists_ = lists_;
        child->align_ = s.text_align;
        child->center_blocks_ = s.center_blocks;
        for (const auto& c : node->children) child->visit(c.get(), in);
        child->flush_line();
        return child;
    }

    int content_height() const { return y_ + pending_space_; }

    void layout_atomic(const Node* node, const ComputedStyle& s, const Inline& in) {
        int cw = right_ - left_;
        BoxMetrics m = box_metrics(s, cw);
        int outer_extra = m.margin[3] + m.margin[1] + m.horizontal_inner();
        bool cell = s.table_cell || s.flex_item;

        auto lead_for = [&]() {
            if (!line_has_content()) return 0;
            int space = space_pending_ ? metrics_.measure(" ", in.font) : 0;
            return cell ? std::max(kCellGap, space) : space;
        };

        int want = -1;
        if (!s.width.is_auto()) want = s.width.resolve(cw) - (s.border_box ? m.horizontal_inner() : 0);
        int max_w = -1;
        if (!s.max_width.is_auto()) {
            max_w = s.max_width.resolve(cw) - (s.border_box ? m.horizontal_inner() : 0);
        }
        if (want >= 0 && max_w >= 0) want = std::min(want, max_w);

        int lead = lead_for();
        int avail = right_ - cursor_x_ - lead - outer_extra;
        if (line_has_content()) {
            int need = want >= 0 ? want : std::min(120, cw / 3);
            if (need > avail) {
                flush_line();
                lead = 0;
                avail = right_ - cursor_x_ - outer_extra;
            }
        }
        avail = std::max(avail, 1);

        int width = want >= 0 ? std::min(std::max(want, 0), avail) : avail;
        if (max_w >= 0) width = std::min(width, std::max(max_w, 0));
        width = std::max(width, 1);

        Inline child_in = in;
        child_in.has_bg = false;
        std::unique_ptr<LayoutEngine> child = nested(node, s, child_in, width);
        if (want < 0) {
            int used = std::clamp(child->max_right_, 0, width);
            if (used < width && child->needs_relayout_) child = nested(node, s, child_in, used);
            width = used;
        }

        int content_h = child->content_height();
        int min_h = fixed_content_height(s, m);
        if (min_h >= 0) content_h = std::max(content_h, min_h);

        int mt = std::max(0, m.margin[0]);
        int mb = std::max(0, m.margin[2]);
        int box_w = width + m.horizontal_inner();
        int box_h = content_h + m.vertical_inner();
        int ox = m.margin[3];
        int cx = ox + m.border[3] + m.padding[3];
        int cy = mt + m.border[0] + m.padding[0];

        LineBox b;
        b.widget = false;
        b.box.node = node;
        b.box.w = std::max(0, m.margin[3] + box_w + m.margin[1]);
        b.box.h = mt + box_h + mb;
        b.ascent = child->first_baseline_ >= 0 ? cy + child->first_baseline_ : b.box.h;

        if (s.has_background && s.visible) b.rects.push_back(make_rect(ox, mt, box_w, box_h, s.background));
        for (RectCmd r : child->dl_.rects) {
            r.x += cx;
            r.y += cy;
            b.rects.push_back(r);
        }
        border_rects(s, m, ox, mt, box_w, box_h, b.rects);
        for (TextRun& t : child->dl_.texts) {
            t.x += cx;
            t.y += cy;
            b.texts.push_back(std::move(t));
        }
        for (WidgetBox w : child->dl_.widgets) {
            w.x += cx;
            w.y += cy;
            b.widgets.push_back(w);
        }

        b.box.x = cursor_x_ + lead;
        cursor_x_ = b.box.x + b.box.w;
        space_pending_ = false;
        boxes_.push_back(std::move(b));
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
            add_word(transform_text(text.substr(start, i - start), in.transform), in);
        }
    }

    void add_word(const std::string& word, const Inline& in) {
        bool line_has_words = line_has_content();
        int w = metrics_.measure(word, in.font);
        int space = (space_pending_ && line_has_words) ? metrics_.measure(" ", in.font) : 0;
        if (line_has_words && cursor_x_ + space + w > right_) {
            flush_line();
            space = 0;
        }

        if (!line_.empty() && line_has_content()) {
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
               run.color == in.color && run.underline == in.underline && run.href == in.href &&
               run.hidden == !in.visible && run.has_background == in.has_bg &&
               run.node == in.element &&
               (!in.has_bg || run.background == in.bg);
    }

    void layout_preformatted(const std::string& text, const Inline& in) {
        std::string segment;
        auto emit = [&]() {
            if (segment.empty()) return;
            std::string shown = transform_text(segment, in.transform);
            int w = metrics_.measure(shown, in.font);
            push_run(shown, cursor_x_, w, in);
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

    void layout_control(const Node* node, const ComputedStyle& s) {
        int css_w = -1;
        if (!s.width.is_auto()) {
            css_w = std::clamp(s.width.resolve(right_ - left_), 40, max_widget_width());
        }

        const std::string& tag = node->tag;
        if (tag == "textarea") {
            place_box(text_area(node, css_w));
            return;
        }
        if (tag == "select") {
            place_box(select_box(node, css_w));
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
        place_box(text_field(node, type == "password", css_w));
    }

    int text_width(const std::string& text) {
        return text.empty() ? 0 : metrics_.measure(text, widget_font());
    }

    int widget_line_height() { return metrics_.line_height(widget_font()); }
    int widget_height() { return widget_line_height() + 2 * kWidgetPadY; }
    int widget_ascent() { return kWidgetPadY + metrics_.ascent(widget_font()); }
    int max_widget_width() { return std::max(40, right_ - left_); }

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

    int field_width(const Node* node, const char* attr, int default_chars, int css_w) {
        if (css_w > 0) return css_w;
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
        b.rects.push_back(make_rect(x, y, w, h, color));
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

    LineBox text_field(const Node* node, bool password, int css_w) {
        bool focused = node == focused_;
        LineBox b = make_box(node, WidgetKind::TextField, field_width(node, "size", 20, css_w),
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

    LineBox text_area(const Node* node, int css_w) {
        bool focused = node == focused_;
        int rows = std::atoi(node->attr("rows").c_str());
        if (rows <= 0) rows = 2;
        rows = std::min(rows, 30);
        int lh = widget_line_height();
        int h = rows * lh + 2 * kWidgetPadY;
        LineBox b = make_box(node, WidgetKind::TextArea, field_width(node, "cols", 20, css_w), h,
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

    LineBox select_box(const Node* node, int css_w) {
        int widest = 0;
        for (const Node* option : select_options(node)) {
            widest = std::max(widest, text_width(collapse_spaces(text_content(option))));
        }
        const Node* chosen = selected_option(node);
        std::string label = chosen ? collapse_spaces(text_content(chosen)) : "";

        int w = css_w > 0 ? css_w
                          : std::clamp(widest + 2 * kWidgetPadX + kSelectArrowArea, 60,
                                       max_widget_width());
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
        bool has_content = line_has_content();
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

    void push_run(const std::string& text, int x, int w, const Inline& in) {
        TextRun run;
        run.x = x;
        run.w = w;
        run.text = text;
        run.font = in.font;
        run.color = in.color;
        run.underline = in.underline;
        run.hidden = !in.visible;
        run.has_background = in.has_bg;
        run.background = in.bg;
        run.href = in.href;
        run.node = in.element;
        line_.push_back(std::move(run));
    }

    void flush_line() {
        int line_right = left_;
        for (const TextRun& run : line_) {
            if (run.x >= left_) line_right = std::max(line_right, run.x + run.w);
        }
        for (const LineBox& b : boxes_) line_right = std::max(line_right, b.box.x + b.box.w);

        cursor_x_ = left_;
        space_pending_ = false;
        if (line_.empty() && boxes_.empty()) return;

        max_right_ = std::max(max_right_, line_right);
        int shift = 0;
        if (align_ == TextAlign::Center) shift = (right_ - line_right) / 2;
        if (align_ == TextAlign::Right) shift = right_ - line_right;
        if (shift < 0) shift = 0;
        if (shift > 0) needs_relayout_ = true;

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
        if (first_baseline_ < 0) first_baseline_ = baseline;

        for (TextRun& run : line_) {
            run.x += shift;
            run.y = baseline - metrics_.ascent(run.font);
            run.h = metrics_.line_height(run.font);
            if (run.hidden) continue;
            if (run.has_background) {
                dl_.rects.push_back(make_rect(run.x, run.y, run.w, run.h, run.background));
            }
            dl_.texts.push_back(std::move(run));
        }
        for (LineBox& b : boxes_) {
            b.box.x += shift;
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
            for (WidgetBox w : b.widgets) {
                w.x += b.box.x;
                w.y += b.box.y;
                dl_.widgets.push_back(w);
            }
            if (b.widget) dl_.widgets.push_back(b.box);
        }
        line_.clear();
        boxes_.clear();
        y_ = baseline + max_descent;
    }
};

}  // namespace

DisplayList layout_document(const Node* document, const StyleMap& styles, int viewport_width,
                            FontMetrics& metrics, const Node* focused) {
    LayoutEngine engine(styles, metrics, focused, 0, std::max(viewport_width, 100), 0);
    return engine.run_document(document);
}
