#include "ui/chrome.h"

#include <SDL.h>

namespace {

constexpr uint32_t kToolbarBg = 0xF0F0F0;
constexpr uint32_t kSeparator = 0xC8C8C8;
constexpr uint32_t kFieldBg = 0xFFFFFF;
constexpr uint32_t kFieldBorder = 0xB4B4B4;
constexpr uint32_t kFieldFocusBorder = 0x4A90D9;
constexpr uint32_t kButtonHoverBg = 0xE0E0E0;
constexpr uint32_t kTextColor = 0x1A1A1A;
constexpr uint32_t kDisabledColor = 0xA8A8A8;
constexpr uint32_t kPlaceholderColor = 0x8A8A8A;
constexpr uint32_t kSelectionBg = 0xB3D7FF;

constexpr int kFieldPadding = 6;
constexpr int kButtonSize = 28;
constexpr int kReloadWidth = 56;
constexpr int kGap = 6;
constexpr int kGoWidth = 40;

FontKey ui_font() {
    FontKey font;
    font.px = 15;
    return font;
}

bool is_continuation(unsigned char c) {
    return (c & 0xC0) == 0x80;
}

size_t prev_char(const std::string& s, size_t i) {
    if (i == 0) return 0;
    i--;
    while (i > 0 && is_continuation((unsigned char)s[i])) i--;
    return i;
}

size_t next_char(const std::string& s, size_t i) {
    if (i >= s.size()) return s.size();
    unsigned char c = (unsigned char)s[i];
    size_t len = 1;
    if (c >= 0xF0) {
        len = 4;
    } else if (c >= 0xE0) {
        len = 3;
    } else if (c >= 0xC0) {
        len = 2;
    }
    return (i + len > s.size()) ? s.size() : i + len;
}

bool contains(const Rect& r, int x, int y) {
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

void push_rect(DisplayList& dl, const Rect& r, uint32_t color) {
    RectCmd cmd;
    cmd.x = r.x;
    cmd.y = r.y;
    cmd.w = r.w;
    cmd.h = r.h;
    cmd.color = color;
    dl.rects.push_back(cmd);
}

void push_border(DisplayList& dl, const Rect& r, uint32_t color) {
    push_rect(dl, Rect{r.x, r.y, r.w, 1}, color);
    push_rect(dl, Rect{r.x, r.y + r.h - 1, r.w, 1}, color);
    push_rect(dl, Rect{r.x, r.y, 1, r.h}, color);
    push_rect(dl, Rect{r.x + r.w - 1, r.y, 1, r.h}, color);
}

void push_text(DisplayList& dl, const std::string& text, int x, int y, const FontKey& font,
               uint32_t color, FontMetrics& metrics) {
    if (text.empty()) return;
    TextRun run;
    run.text = text;
    run.x = x;
    run.y = y;
    run.w = metrics.measure(text, font);
    run.h = metrics.line_height(font);
    run.font = font;
    run.color = color;
    dl.texts.push_back(run);
}

int text_top(const Rect& box, const FontKey& font, FontMetrics& metrics) {
    int glyph_h = metrics.line_height(font) * 10 / 12;
    return box.y + (box.h - glyph_h) / 2;
}

void push_centered(DisplayList& dl, const std::string& text, const Rect& box, const FontKey& font,
                   uint32_t color, FontMetrics& metrics) {
    int w = metrics.measure(text, font);
    push_text(dl, text, box.x + (box.w - w) / 2, text_top(box, font, metrics), font, color,
              metrics);
}

std::string visible_slice(const std::string& text, size_t caret, int max_width,
                          const FontKey& font, FontMetrics& metrics, size_t& start_out) {
    size_t start = 0;
    while (start < caret && metrics.measure(text.substr(start, caret - start), font) > max_width) {
        start = next_char(text, start);
    }

    size_t end = text.size();
    while (end > caret && metrics.measure(text.substr(start, end - start), font) > max_width) {
        end = prev_char(text, end);
    }

    start_out = start;
    return text.substr(start, end - start);
}

}  // namespace

void Chrome::set_url(const std::string& url) {
    url_ = url;
    if (!focused_) {
        text_ = url;
        caret_ = text_.size();
    }
}

void Chrome::focus() {
    focused_ = true;
    all_selected_ = !text_.empty();
    caret_ = text_.size();
    SDL_StartTextInput();
}

void Chrome::blur() {
    focused_ = false;
    all_selected_ = false;
    text_ = url_;
    caret_ = text_.size();
    SDL_StopTextInput();
}

void Chrome::place(int width) {
    int y = (kToolbarHeight - kButtonSize) / 2;
    back_ = Rect{8, y, kButtonSize, kButtonSize};
    reload_ = Rect{back_.x + back_.w + 4, y, kReloadWidth, kButtonSize};
    go_ = Rect{width - 8 - kGoWidth, y, kGoWidth, kButtonSize};
    int field_x = reload_.x + reload_.w + kGap;
    int field_w = go_.x - kGap - field_x;
    if (field_w < 60) field_w = 60;
    field_ = Rect{field_x, y, field_w, kButtonSize};
}

Chrome::Part Chrome::hit(int x, int y) const {
    if (contains(back_, x, y)) return Part::Back;
    if (contains(reload_, x, y)) return Part::Reload;
    if (contains(field_, x, y)) return Part::Field;
    if (contains(go_, x, y)) return Part::Go;
    return Part::None;
}

size_t Chrome::caret_at(int x, FontMetrics& metrics) const {
    FontKey font = ui_font();
    int target = x - (field_.x + kFieldPadding);
    size_t i = scroll_start_;
    while (i < text_.size()) {
        size_t next = next_char(text_, i);
        int left = metrics.measure(text_.substr(scroll_start_, i - scroll_start_), font);
        int right = metrics.measure(text_.substr(scroll_start_, next - scroll_start_), font);
        if (target < (left + right) / 2) return i;
        i = next;
    }
    return text_.size();
}

ChromeAction Chrome::click(int x, int y, FontMetrics& metrics) {
    switch (hit(x, y)) {
        case Part::Back:
            if (focused_) blur();
            return can_go_back_ ? ChromeAction::Back : ChromeAction::None;
        case Part::Reload:
            if (focused_) blur();
            return ChromeAction::Reload;
        case Part::Go:
            focused_ = false;
            all_selected_ = false;
            SDL_StopTextInput();
            return ChromeAction::Navigate;
        case Part::Field:
            if (!focused_) {
                focus();
            } else {
                all_selected_ = false;
                caret_ = caret_at(x, metrics);
            }
            return ChromeAction::None;
        case Part::None:
            if (focused_) blur();
            return ChromeAction::None;
    }
    return ChromeAction::None;
}

bool Chrome::hover(int x, int y) {
    Part part = (y < kToolbarHeight) ? hit(x, y) : Part::None;
    if (part == hovered_) return false;
    hovered_ = part;
    return true;
}

void Chrome::clear_selection_text() {
    text_.clear();
    caret_ = 0;
    all_selected_ = false;
}

void Chrome::insert(const std::string& utf8) {
    if (all_selected_) clear_selection_text();
    text_.insert(caret_, utf8);
    caret_ += utf8.size();
}

ChromeAction Chrome::key_down(int key, bool ctrl) {
    if (!focused_) return ChromeAction::None;

    switch (key) {
        case SDLK_RETURN:
        case SDLK_KP_ENTER:
            focused_ = false;
            all_selected_ = false;
            SDL_StopTextInput();
            return ChromeAction::Navigate;
        case SDLK_ESCAPE:
            blur();
            break;
        case SDLK_LEFT:
            caret_ = all_selected_ ? 0 : prev_char(text_, caret_);
            all_selected_ = false;
            break;
        case SDLK_RIGHT:
            caret_ = all_selected_ ? text_.size() : next_char(text_, caret_);
            all_selected_ = false;
            break;
        case SDLK_HOME:
            caret_ = 0;
            all_selected_ = false;
            break;
        case SDLK_END:
            caret_ = text_.size();
            all_selected_ = false;
            break;
        case SDLK_BACKSPACE:
            if (all_selected_) {
                clear_selection_text();
            } else if (caret_ > 0) {
                size_t prev = prev_char(text_, caret_);
                text_.erase(prev, caret_ - prev);
                caret_ = prev;
            }
            break;
        case SDLK_DELETE:
            if (all_selected_) {
                clear_selection_text();
            } else if (caret_ < text_.size()) {
                text_.erase(caret_, next_char(text_, caret_) - caret_);
            }
            break;
        case SDLK_a:
            if (ctrl) {
                all_selected_ = !text_.empty();
                caret_ = text_.size();
            }
            break;
        case SDLK_c:
            if (ctrl) SDL_SetClipboardText(text_.c_str());
            break;
        case SDLK_x:
            if (ctrl && all_selected_) {
                SDL_SetClipboardText(text_.c_str());
                clear_selection_text();
            }
            break;
        case SDLK_v:
            if (ctrl) {
                if (char* clip = SDL_GetClipboardText()) {
                    std::string pasted;
                    for (const char* p = clip; *p; p++) {
                        if (*p != '\n' && *p != '\r') pasted += *p;
                    }
                    SDL_free(clip);
                    insert(pasted);
                }
            }
            break;
        default:
            break;
    }
    return ChromeAction::None;
}

void Chrome::text_input(const std::string& utf8) {
    if (focused_) insert(utf8);
}

DisplayList Chrome::build(int width, FontMetrics& metrics) {
    place(width);
    FontKey font = ui_font();

    DisplayList dl;
    dl.height = kToolbarHeight;
    push_rect(dl, Rect{0, 0, width, kToolbarHeight}, kToolbarBg);
    push_rect(dl, Rect{0, kToolbarHeight - 1, width, 1}, kSeparator);

    auto button = [&](const Rect& r, const char* label, Part part, bool enabled) {
        if (enabled && hovered_ == part) push_rect(dl, r, kButtonHoverBg);
        push_centered(dl, label, r, font, enabled ? kTextColor : kDisabledColor, metrics);
    };
    button(back_, "\xE2\x86\x90", Part::Back, can_go_back_);
    button(reload_, "Reload", Part::Reload, true);
    button(go_, "Go", Part::Go, true);

    push_rect(dl, field_, kFieldBg);
    push_border(dl, field_, focused_ ? kFieldFocusBorder : kFieldBorder);

    int inner_x = field_.x + kFieldPadding;
    int inner_w = field_.w - 2 * kFieldPadding;
    int y = text_top(field_, font, metrics);

    if (text_.empty() && !focused_) {
        push_text(dl, "Enter a web address", inner_x, y, font, kPlaceholderColor, metrics);
        return dl;
    }

    size_t start = 0;
    std::string visible =
        visible_slice(text_, focused_ ? caret_ : 0, inner_w, font, metrics, start);
    scroll_start_ = start;

    if (focused_ && all_selected_) {
        push_rect(dl, Rect{inner_x, field_.y + 4, metrics.measure(visible, font), field_.h - 8},
                  kSelectionBg);
    }
    push_text(dl, visible, inner_x, y, font, kTextColor, metrics);
    if (focused_ && !all_selected_) {
        int caret_x = inner_x + metrics.measure(text_.substr(start, caret_ - start), font);
        push_rect(dl, Rect{caret_x, field_.y + 5, 1, field_.h - 10}, kTextColor);
    }
    return dl;
}
