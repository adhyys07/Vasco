#include "layout/layout.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace {

constexpr int kPageMargin = 8;
constexpr int kMarkerGap = 8;
constexpr uint32_t kRuleColor = 0x808080;
const char* const kBullet = "\xE2\x80\xA2";

bool is_space(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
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

class LayoutEngine {
public:
    LayoutEngine(int viewport_width, FontMetrics& metrics)
        : metrics_(metrics),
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
    DisplayList dl_;
    std::vector<TextRun> line_;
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

    void break_line(const Inline& in) {
        if (!line_.empty()) {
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
        if (line_.empty()) return;

        y_ += pending_space_;
        pending_space_ = 0;

        int max_ascent = 0, max_descent = 0;
        for (const TextRun& run : line_) {
            int ascent = metrics_.ascent(run.font);
            max_ascent = std::max(max_ascent, ascent);
            max_descent = std::max(max_descent, metrics_.line_height(run.font) - ascent);
        }

        int baseline = y_ + max_ascent;
        for (TextRun& run : line_) {
            run.y = baseline - metrics_.ascent(run.font);
            run.h = metrics_.line_height(run.font);
            dl_.texts.push_back(std::move(run));
        }
        line_.clear();
        y_ = baseline + max_descent;
    }
};

}

DisplayList layout_document(const Node* document, int viewport_width, FontMetrics& metrics) {
    return LayoutEngine(viewport_width, metrics).run(document);
}