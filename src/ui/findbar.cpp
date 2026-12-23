#include "ui/findbar.h"

#include <SDL.h>

#include <algorithm>

#include "ui/chrome.h"

namespace {

constexpr int kBarWidth = 380;
constexpr int kBarHeight = 38;
constexpr int kMargin = 12;
constexpr int kButton = 28;

uint32_t kBarBg = 0xFFFFFF;
uint32_t kBarBorder = 0xB4B4B4;
uint32_t kShadow = 0xD0D0D0;
uint32_t kFieldBorder = 0xC8C8C8;
uint32_t kFieldFocus = 0x4A90D9;
uint32_t kNoMatchBg = 0xFDE8E8;
uint32_t kText = 0x1A1A1A;
uint32_t kMuted = 0x6A6A6A;
uint32_t kNoMatchText = 0xD93025;
uint32_t kSelection = 0xB3D7FF;
uint32_t kButtonBg = 0xF0F0F0;

bool inside(const Rect& r, int x, int y) {
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

void fill(DisplayList& dl, const Rect& r, uint32_t color) {
    RectCmd cmd;
    cmd.x = r.x;
    cmd.y = r.y;
    cmd.w = r.w;
    cmd.h = r.h;
    cmd.color = color;
    dl.rects.push_back(cmd);
}

void outline(DisplayList& dl, const Rect& r, uint32_t color) {
    fill(dl, Rect{r.x, r.y, r.w, 1}, color);
    fill(dl, Rect{r.x, r.y + r.h - 1, r.w, 1}, color);
    fill(dl, Rect{r.x, r.y, 1, r.h}, color);
    fill(dl, Rect{r.x + r.w - 1, r.y, 1, r.h}, color);
}

int label(DisplayList& dl, const std::string& text, int x, const Rect& box, const FontKey& font,
          uint32_t color, FontMetrics& metrics) {
    if (text.empty()) return 0;
    TextRun run;
    run.text = text;
    run.font = font;
    run.color = color;
    run.w = metrics.measure(text, font);
    run.h = metrics.line_height(font);
    run.x = x;
    run.y = box.y + (box.h - run.h) / 2;
    dl.texts.push_back(run);
    return run.w;
}

void centered(DisplayList& dl, const std::string& text, const Rect& box, const FontKey& font,
              uint32_t color, FontMetrics& metrics) {
    int w = metrics.measure(text, font);
    label(dl, text, box.x + (box.w - w) / 2, box, font, color, metrics);
}

void drop_last_char(std::string& s) {
    while (!s.empty() && ((unsigned char)s.back() & 0xC0) == 0x80) s.pop_back();
    if (!s.empty()) s.pop_back();
}

void drop_first_char(std::string& s) {
    size_t n = 1;
    while (n < s.size() && ((unsigned char)s[n] & 0xC0) == 0x80) n++;
    s.erase(0, n);
}

}  // namespace

// The find bar in light or dark colors.
void set_findbar_dark(bool dark) {
    kBarBg = dark ? 0x292A2D : 0xFFFFFF;
    kBarBorder = dark ? 0x5F6368 : 0xB4B4B4;
    kShadow = dark ? 0x101114 : 0xD0D0D0;
    kFieldBorder = dark ? 0x5F6368 : 0xC8C8C8;
    kFieldFocus = dark ? 0x8AB4F8 : 0x4A90D9;
    kNoMatchBg = dark ? 0x5C2B29 : 0xFDE8E8;
    kText = dark ? 0xE8EAED : 0x1A1A1A;
    kMuted = dark ? 0x9AA0A6 : 0x6A6A6A;
    kNoMatchText = dark ? 0xF28B82 : 0xD93025;
    kSelection = dark ? 0x3C5A85 : 0xB3D7FF;
    kButtonBg = dark ? 0x35363A : 0xF0F0F0;
}

void FindBar::open() {
    open_ = true;
    focused_ = true;
    all_selected_ = !text_.empty();
    SDL_StartTextInput();
}

void FindBar::close() {
    blur();
    open_ = false;
}

void FindBar::blur() {
    if (!focused_) return;
    focused_ = false;
    all_selected_ = false;
    SDL_StopTextInput();
}

bool FindBar::contains(int x, int y) const {
    return open_ && inside(box_, x, y);
}

bool FindBar::over_field(int x, int y) const {
    return open_ && inside(field_, x, y);
}

void FindBar::place(int width) {
    int w = std::min(kBarWidth, std::max(160, width - 16));
    box_ = Rect{std::max(8, width - w - kMargin), kToolbarHeight + 6, w, kBarHeight};
    int y = box_.y + 5;
    int h = kBarHeight - 10;
    close_ = Rect{box_.x + box_.w - 6 - kButton, y, kButton, h};
    next_ = Rect{close_.x - 4 - kButton, y, kButton, h};
    prev_ = Rect{next_.x - 2 - kButton, y, kButton, h};
    field_ = Rect{box_.x + 6, y, std::max(40, prev_.x - 6 - (box_.x + 6)), h};
}

FindAction FindBar::click(int x, int y) {
    if (!open_) return FindAction::None;
    if (inside(close_, x, y)) {
        close();
        return FindAction::Close;
    }
    if (inside(prev_, x, y)) return FindAction::Previous;
    if (inside(next_, x, y)) return FindAction::Next;
    if (inside(field_, x, y)) {
        if (!focused_) {
            focused_ = true;
            SDL_StartTextInput();
        }
        all_selected_ = false;
    }
    return FindAction::None;
}

FindAction FindBar::key_down(int key, bool ctrl, bool shift) {
    if (!focused()) return FindAction::None;
    switch (key) {
        case SDLK_ESCAPE:
            close();
            return FindAction::Close;
        case SDLK_RETURN:
        case SDLK_KP_ENTER:
            return shift ? FindAction::Previous : FindAction::Next;
        case SDLK_BACKSPACE:
            if (all_selected_) {
                text_.clear();
                all_selected_ = false;
            } else {
                drop_last_char(text_);
            }
            return FindAction::Changed;
        case SDLK_a:
            if (ctrl) all_selected_ = !text_.empty();
            return FindAction::None;
        case SDLK_c:
            if (ctrl) SDL_SetClipboardText(text_.c_str());
            return FindAction::None;
        case SDLK_v:
            if (ctrl) {
                if (char* clip = SDL_GetClipboardText()) {
                    std::string pasted;
                    for (const char* p = clip; *p; p++) {
                        if (*p != '\n' && *p != '\r') pasted += *p;
                    }
                    SDL_free(clip);
                    return text_input(pasted);
                }
            }
            return FindAction::None;
        default:
            return FindAction::None;
    }
}

FindAction FindBar::text_input(const std::string& utf8) {
    if (!focused() || utf8.empty()) return FindAction::None;
    if (all_selected_) {
        text_.clear();
        all_selected_ = false;
    }
    text_ += utf8;
    return FindAction::Changed;
}

DisplayList FindBar::build(int width, int current, int total, FontMetrics& metrics) {
    place(width);
    DisplayList dl;
    FontKey font;
    font.px = 14;
    bool no_match = !text_.empty() && total == 0;

    fill(dl, Rect{box_.x + 2, box_.y + 3, box_.w, box_.h}, kShadow);
    fill(dl, box_, kBarBg);
    outline(dl, box_, kBarBorder);
    fill(dl, field_, no_match ? kNoMatchBg : kBarBg);
    outline(dl, field_, focused_ ? kFieldFocus : kFieldBorder);

    std::string count;
    if (!text_.empty()) {
        count = total == 0 ? "No results" : std::to_string(std::max(0, current) + 1) + "/" + std::to_string(total);
    }
    int count_w = count.empty() ? 0 : metrics.measure(count, font);
    if (count_w > 0) {
        label(dl, count, field_.x + field_.w - 8 - count_w, field_, font, no_match ? kNoMatchText : kMuted, metrics);
    }

    int inner_x = field_.x + 6;
    int room = field_.w - 12 - (count_w > 0 ? count_w + 8 : 0);
    if (text_.empty()) {
        label(dl, "Find in page", inner_x, field_, font, kMuted, metrics);
        if (focused_) fill(dl, Rect{inner_x, field_.y + 5, 1, field_.h - 10}, kText);
    } else {
        std::string shown = text_;
        while (!shown.empty() && metrics.measure(shown, font) > room) drop_first_char(shown);
        int w = shown.empty() ? 0 : metrics.measure(shown, font);
        if (focused_ && all_selected_ && w > 0) fill(dl, Rect{inner_x, field_.y + 4, w, field_.h - 8}, kSelection);
        label(dl, shown, inner_x, field_, font, kText, metrics);
        if (focused_ && !all_selected_) fill(dl, Rect{inner_x + w, field_.y + 5, 1, field_.h - 10}, kText);
    }

    uint32_t arrows = total > 0 ? kText : kMuted;
    fill(dl, prev_, kButtonBg);
    centered(dl, "\xE2\x86\x91", prev_, font, arrows, metrics);
    fill(dl, next_, kButtonBg);
    centered(dl, "\xE2\x86\x93", next_, font, arrows, metrics);
    centered(dl, "\xC3\x97", close_, font, kText, metrics);
    return dl;
}