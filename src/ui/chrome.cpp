#include "ui/chrome.h"

#include <SDL.h>

#include <algorithm>

namespace {

uint32_t kToolbarBg = 0xF0F0F0;
uint32_t kSeparator = 0xC8C8C8;
uint32_t kFieldBg = 0xFFFFFF;
uint32_t kFieldBorder = 0xB4B4B4;
uint32_t kFieldFocusBorder = 0x4A90D9;
uint32_t kButtonHoverBg = 0xE0E0E0;
uint32_t kButtonPressedBg = 0xD4D4D4;
uint32_t kTextColor = 0x1A1A1A;
uint32_t kDisabledColor = 0xA8A8A8;
uint32_t kPlaceholderColor = 0x8A8A8A;
uint32_t kSelectionBg = 0xB3D7FF;
uint32_t kShortcutColor = 0x6A6A6A;
uint32_t kMenuBg = 0xFFFFFF;
uint32_t kMenuShadow = 0xCFCFCF;
uint32_t kMenuHoverBg = 0xEDEDED;
uint32_t kMenuRule = 0xE0E0E0;
uint32_t kZoomButtonBg = 0xF0F0F0;
uint32_t kBadgeBg = 0xE8F0FE;
uint32_t kBadgeHoverBg = 0xD2E3FC;
uint32_t kBadgeText = 0x1A4F9C;
uint32_t kBookmarkOn = 0xD93025;
uint32_t kBookmarkOff = 0xB0B0B0;
uint32_t kTabStripBg = 0xDEE1E6;
uint32_t kTabHoverBg = 0xEBEDF0;
uint32_t kTabTextColor = 0x45474A;
uint32_t kSuggestUrl = 0x1A73E8;
constexpr uint32_t kIncognitoStripBg = 0x35363A;
constexpr uint32_t kIncognitoTabHover = 0x4A4B50;
constexpr uint32_t kIncognitoTabText = 0xE8EAED;
constexpr uint32_t kIncognitoBadgeBg = 0x5F6368;

constexpr int kFieldPadding = 6;
constexpr int kButtonSize = 28;
constexpr int kReloadWidth = 56;
constexpr int kGap = 6;
constexpr int kGoWidth = 40;
constexpr int kStarWidth = 26;
constexpr int kBadgeWidth = 50;
constexpr int kMenuWidth = 300;
constexpr int kMenuRowHeight = 32;
constexpr int kMenuRuleHeight = 9;
constexpr int kTabTop = 6;
constexpr int kMinTabWidth = 48;
constexpr int kMaxTabWidth = 220;
constexpr int kNewTabWidth = 28;
constexpr int kCloseSize = 18;
constexpr int kSuggestRow = 30;
constexpr int kIncognitoWidth = 92;

const char* const kBackGlyph = "\xE2\x86\x90";
const char* const kForwardGlyph = "\xE2\x86\x92";
const char* const kHomeGlyph = "\xE2\x8C\x82";
const char* const kMenuGlyph = "\xE2\x89\xA1";
const char* const kHeartGlyph = "\xE2\x99\xA5";
const char* const kMinusGlyph = "\xE2\x88\x92";
const char* const kFullScreenGlyph = "\xE2\x96\xA1";
const char* const kCloseGlyph = "\xC3\x97";
const char* const kEllipsis = "\xE2\x80\xA6";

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

std::string fit_text(const std::string& text, int max_w, const FontKey& font, FontMetrics& metrics) {
    if (max_w <= 0) return "";
    std::string s = text.size() > 120 ? text.substr(0, prev_char(text, 120)) : text;
    if (s.size() == text.size() && metrics.measure(s, font) <= max_w) return s;
    while (!s.empty() && metrics.measure(s + kEllipsis, font) > max_w) s.erase(prev_char(s, s.size()));
    return s.empty() ? "" : s + kEllipsis;
}

void push_round(DisplayList& dl, const Rect& r, uint32_t color, int top, int bottom) {
    RectCmd cmd;
    cmd.x = r.x;
    cmd.y = r.y;
    cmd.w = r.w;
    cmd.h = r.h;
    cmd.color = color;
    cmd.rx[0] = cmd.ry[0] = cmd.rx[1] = cmd.ry[1] = top;
    cmd.rx[2] = cmd.ry[2] = cmd.rx[3] = cmd.ry[3] = bottom;
    dl.rects.push_back(cmd);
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

// The toolbar, tabs and menu in light or dark colors.
void set_chrome_dark(bool dark) {
    kToolbarBg = dark ? 0x35363A : 0xF0F0F0;
    kSeparator = dark ? 0x4A4B50 : 0xC8C8C8;
    kFieldBg = dark ? 0x202124 : 0xFFFFFF;
    kFieldBorder = dark ? 0x5F6368 : 0xB4B4B4;
    kFieldFocusBorder = dark ? 0x8AB4F8 : 0x4A90D9;
    kButtonHoverBg = dark ? 0x4A4B50 : 0xE0E0E0;
    kButtonPressedBg = dark ? 0x5F6368 : 0xD4D4D4;
    kTextColor = dark ? 0xE8EAED : 0x1A1A1A;
    kDisabledColor = dark ? 0x7A7C80 : 0xA8A8A8;
    kPlaceholderColor = dark ? 0x9AA0A6 : 0x8A8A8A;
    kSelectionBg = dark ? 0x3C5A85 : 0xB3D7FF;
    kShortcutColor = dark ? 0x9AA0A6 : 0x6A6A6A;
    kMenuBg = dark ? 0x292A2D : 0xFFFFFF;
    kMenuShadow = dark ? 0x101114 : 0xCFCFCF;
    kMenuHoverBg = dark ? 0x3C3D41 : 0xEDEDED;
    kMenuRule = dark ? 0x4A4B50 : 0xE0E0E0;
    kZoomButtonBg = dark ? 0x35363A : 0xF0F0F0;
    kBadgeBg = dark ? 0x394457 : 0xE8F0FE;
    kBadgeHoverBg = dark ? 0x445168 : 0xD2E3FC;
    kBadgeText = dark ? 0x8AB4F8 : 0x1A4F9C;
    kBookmarkOn = dark ? 0xF28B82 : 0xD93025;
    kBookmarkOff = dark ? 0x7A7C80 : 0xB0B0B0;
    kTabStripBg = dark ? 0x202124 : 0xDEE1E6;
    kTabHoverBg = dark ? 0x2D2E31 : 0xEBEDF0;
    kTabTextColor = dark ? 0xBDC1C6 : 0x45474A;
    kSuggestUrl = dark ? 0x8AB4F8 : 0x1A73E8;
}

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
    close_menu();
    SDL_StartTextInput();
}

void Chrome::blur() {
    focused_ = false;
    all_selected_ = false;
    text_ = url_;
    caret_ = text_.size();
    suggestions_.clear();
    suggestion_ = -1;
    SDL_StopTextInput();
}

void Chrome::place(int width) {
    width_ = width;
    place_tabs(width);
    int y = kTabStripHeight + (kNavBarHeight - kButtonSize) / 2;
    int x = 8;
    back_ = Rect{x, y, kButtonSize, kButtonSize};
    x += kButtonSize + 2;
    forward_ = Rect{x, y, kButtonSize, kButtonSize};
    x += kButtonSize + 2;
    reload_ = Rect{x, y, kReloadWidth, kButtonSize};
    x += kReloadWidth + 2;
    if (show_home_) {
        home_ = Rect{x, y, kButtonSize, kButtonSize};
        x += kButtonSize + 2;
    } else {
        home_ = Rect{};
    }

    menu_ = Rect{width - 8 - kButtonSize, y, kButtonSize, kButtonSize};
    go_ = Rect{menu_.x - 4 - kGoWidth, y, kGoWidth, kButtonSize};
    int field_x = x + kGap;
    int field_w = std::max(120, go_.x - kGap - field_x);
    field_ = Rect{field_x, y, field_w, kButtonSize};

    star_ = Rect{field_.x + field_.w - 2 - kStarWidth, y + 2, kStarWidth, kButtonSize - 4};
    if (zoom_ != default_zoom_) {
        zoom_badge_ = Rect{star_.x - 4 - kBadgeWidth, y + 4, kBadgeWidth, kButtonSize - 8};
    } else {
        zoom_badge_ = Rect{};
    }
}

void Chrome::place_tabs(int width) {
    tab_boxes_.clear();
    tab_close_.clear();
    int n = (int)tabs_.size();
    int avail = width - 16 - kNewTabWidth - 8 - (incognito_ ? kIncognitoWidth + 8 : 0);
    int w = n > 0 ? std::clamp(avail / n, kMinTabWidth, kMaxTabWidth) : kMaxTabWidth;
    int x = 8;
    for (int i = 0; i < n; i++) {
        Rect box{x, kTabTop, w - 2, kTabStripHeight - kTabTop};
        tab_boxes_.push_back(box);
        bool room = w >= 90 || i == active_tab_;
        tab_close_.push_back(room ? Rect{box.x + box.w - kCloseSize - 6, box.y + (box.h - kCloseSize) / 2,
                                         kCloseSize, kCloseSize}
                                  : Rect{});
        x += w;
    }
    new_tab_ = Rect{x + 2, kTabTop + 2, kNewTabWidth, kTabStripHeight - kTabTop - 6};
    incognito_badge_ = incognito_ ? Rect{width - 8 - kIncognitoWidth, kTabTop + 2, kIncognitoWidth,
                                         kTabStripHeight - kTabTop - 6}
                                  : Rect{};
}

int Chrome::tab_index_at(int x, int y) const {
    for (size_t i = 0; i < tab_boxes_.size(); i++) {
        if (contains(tab_boxes_[i], x, y)) return (int)i;
    }
    return -1;
}

void Chrome::draw_tabs(DisplayList& dl, const FontKey& font, FontMetrics& metrics) {
    FontKey small = font;
    small.px = 13;
    uint32_t hover_bg = incognito_ ? kIncognitoTabHover : kTabHoverBg;
    uint32_t idle_text = incognito_ ? kIncognitoTabText : kTabTextColor;
    for (size_t i = 0; i < tab_boxes_.size() && i < tabs_.size(); i++) {
        const Rect& box = tab_boxes_[i];
        bool active = (int)i == active_tab_;
        if (active) {
            push_round(dl, Rect{box.x, box.y, box.w, box.h}, kToolbarBg, 8, 0);
        } else if ((int)i == hovered_tab_) {
            push_round(dl, Rect{box.x, box.y + 2, box.w, box.h - 6}, hover_bg, 8, 8);
        }
        const Rect& close = tab_close_[i];
        int text_x = box.x + 12;
        int text_right = (close.w > 0 ? close.x : box.x + box.w) - 4;
        std::string title = fit_text(tabs_[i], text_right - text_x, small, metrics);
        push_text(dl, title, text_x, text_top(box, small, metrics), small, active ? kTextColor : idle_text,
                  metrics);
        if (close.w > 0) {
            bool dark = incognito_ && !active;
            if ((int)i == hovered_tab_ && hovered_ == Part::TabClose) {
                push_round(dl, close, dark ? kIncognitoBadgeBg : kButtonHoverBg, 9, 9);
            }
            push_centered(dl, kCloseGlyph, close, small, dark ? kIncognitoTabText : kTextColor, metrics);
        }
    }
    if (hovered_ == Part::NewTab) push_round(dl, new_tab_, hover_bg, 6, 6);
    push_centered(dl, "+", new_tab_, font, incognito_ ? kIncognitoTabText : kTextColor, metrics);
    if (incognito_badge_.w > 0) {
        push_round(dl, incognito_badge_, kIncognitoBadgeBg, 6, 6);
        push_centered(dl, "Incognito", incognito_badge_, small, kIncognitoTabText, metrics);
    }
}

void Chrome::place_menu() {
    rows_.clear();
    auto add = [&](ChromeAction action, const char* label, const char* keys) {
        MenuRow row;
        row.action = action;
        row.label = label;
        row.shortcut = keys;
        rows_.push_back(row);
    };
    auto rule = [&]() {
        MenuRow row;
        row.separator = true;
        rows_.push_back(row);
    };

    MenuRow zoom;
    zoom.zoom_row = true;
    zoom.label = "Zoom";
    rows_.push_back(zoom);
    rule();
    add(ChromeAction::NewTab, "New tab", "Ctrl+T");
    add(ChromeAction::NewIncognito, "New incognito window", "Ctrl+Shift+N");
    rule();
    add(ChromeAction::Find, "Find on page", "Ctrl+F");
    add(ChromeAction::Bookmark, bookmarked_ ? "Remove bookmark" : "Bookmark this page", "Ctrl+D");
    add(ChromeAction::Bookmarks, "Bookmarks", "Ctrl+Shift+O");
    add(ChromeAction::History, "History", "Ctrl+H");
    rule();
    add(ChromeAction::ViewSource, "View page source", "Ctrl+U");
    add(ChromeAction::FullScreen, "Full screen", "F11");
    rule();
    add(ChromeAction::Settings, "Settings", "");
    add(ChromeAction::About, "About Vasco", "");
    add(ChromeAction::Exit, "Exit", "");

    int x = std::max(4, width_ - 8 - kMenuWidth);
    int top = kToolbarHeight - 2;
    int y = top + 6;
    for (MenuRow& row : rows_) {
        int h = row.separator ? kMenuRuleHeight : kMenuRowHeight;
        row.box = Rect{x, y, kMenuWidth, h};
        y += h;
    }
    menu_box_ = Rect{x, top, kMenuWidth, y + 6 - top};

    const Rect& z = rows_[0].box;
    zoom_full_ = Rect{z.x + z.w - 12 - 36, z.y + 3, 36, z.h - 6};
    zoom_in_ = Rect{zoom_full_.x - 12 - 32, z.y + 3, 32, z.h - 6};
    zoom_out_ = Rect{zoom_in_.x - 64 - 32, z.y + 3, 32, z.h - 6};
}

Chrome::Part Chrome::hit(int x, int y) const {
    if (contains(new_tab_, x, y)) return Part::NewTab;
    int tab = tab_index_at(x, y);
    if (tab >= 0) return contains(tab_close_[tab], x, y) ? Part::TabClose : Part::Tab;
    if (contains(back_, x, y)) return Part::Back;
    if (contains(forward_, x, y)) return Part::Forward;
    if (contains(reload_, x, y)) return Part::Reload;
    if (show_home_ && contains(home_, x, y)) return Part::Home;
    if (contains(zoom_badge_, x, y)) return Part::Zoom;
    if (contains(star_, x, y)) return Part::Star;
    if (contains(field_, x, y)) return Part::Field;
    if (contains(go_, x, y)) return Part::Go;
    if (contains(menu_, x, y)) return Part::Menu;
    return Part::None;
}

bool Chrome::in_menu(int x, int y) const {
    return menu_open_ && contains(menu_box_, x, y);
}

int Chrome::menu_row_at(int x, int y) const {
    if (!in_menu(x, y)) return -1;
    for (size_t i = 0; i < rows_.size(); i++) {
        if (!rows_[i].separator && contains(rows_[i].box, x, y)) return (int)i;
    }
    return -1;
}

int Chrome::cursor_at(int x, int y) const {
    if (in_suggestions(x, y)) return suggestion_at(x, y) >= 0 ? 2 : 0;
    if (in_menu(x, y)) return menu_row_at(x, y) >= 0 ? 2 : 0;
    Part part = hit(x, y);
    if (part == Part::Field) return 1;
    if (part == Part::None) return 0;
    if (part == Part::Back && !can_go_back_) return 0;
    if (part == Part::Forward && !can_go_forward_) return 0;
    return 2;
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

ChromeAction Chrome::menu_click(int x, int y) {
    if (!in_menu(x, y)) {
        close_menu();
        return ChromeAction::None;
    }
    int index = menu_row_at(x, y);
    if (index < 0) return ChromeAction::None;
    const MenuRow& row = rows_[index];
    if (row.zoom_row) {
        if (contains(zoom_out_, x, y)) return ChromeAction::ZoomOut;
        if (contains(zoom_in_, x, y)) return ChromeAction::ZoomIn;
        if (contains(zoom_full_, x, y)) {
            close_menu();
            return ChromeAction::FullScreen;
        }
        return ChromeAction::None;
    }
    ChromeAction action = row.action;
    close_menu();
    return action;
}

ChromeAction Chrome::click(int x, int y, FontMetrics& metrics) {
    if (menu_open_) return menu_click(x, y);
    if (in_suggestions(x, y)) {
        int index = suggestion_at(x, y);
        if (index < 0) return ChromeAction::None;
        text_ = suggestions_[index].url;
        focused_ = false;
        all_selected_ = false;
        suggestions_.clear();
        suggestion_ = -1;
        SDL_StopTextInput();
        return ChromeAction::Navigate;
    }

    Part part = hit(x, y);
    if (focused_ && part != Part::Field && part != Part::Go) blur();
    switch (part) {
        case Part::Back:
            return can_go_back_ ? ChromeAction::Back : ChromeAction::None;
        case Part::Forward:
            return can_go_forward_ ? ChromeAction::Forward : ChromeAction::None;
        case Part::Reload:
            return ChromeAction::Reload;
        case Part::Home:
            return ChromeAction::Home;
        case Part::Zoom:
            return ChromeAction::ZoomReset;
        case Part::Star:
            return ChromeAction::Bookmark;
        case Part::Menu:
            open_menu();
            return ChromeAction::None;
        case Part::Go:
            focused_ = false;
            all_selected_ = false;
            suggestions_.clear();
            suggestion_ = -1;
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
        case Part::Tab:
            clicked_tab_ = tab_index_at(x, y);
            return ChromeAction::SelectTab;
        case Part::TabClose:
            clicked_tab_ = tab_index_at(x, y);
            return ChromeAction::CloseTab;
        case Part::NewTab:
            return ChromeAction::NewTab;
        case Part::None:
            return ChromeAction::None;
    }
    return ChromeAction::None;
}

bool Chrome::hover(int x, int y) {
    bool changed = false;
    int suggestion = in_suggestions(x, y) ? suggestion_at(x, y) : -1;
    if (suggestion != suggestion_hover_) {
        suggestion_hover_ = suggestion;
        changed = true;
    }
    int row = in_menu(x, y) ? menu_row_at(x, y) : -1;
    if (row != menu_hover_) {
        menu_hover_ = row;
        changed = true;
    }
    int tab = (y >= 0 && y < kTabStripHeight) ? tab_index_at(x, y) : -1;
    if (tab != hovered_tab_) {
        hovered_tab_ = tab;
        changed = true;
    }
    Part part = (y >= 0 && y < kToolbarHeight) ? hit(x, y) : Part::None;
    if (part != hovered_) {
        hovered_ = part;
        changed = true;
    }
    return changed;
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
    edited_ = true;
    suggestion_ = -1;
}

ChromeAction Chrome::key_down(int key, bool ctrl) {
    if (!focused_) return ChromeAction::None;
    std::string before = text_;

    switch (key) {
        case SDLK_RETURN:
        case SDLK_KP_ENTER:
            focused_ = false;
            all_selected_ = false;
            suggestions_.clear();
            suggestion_ = -1;
            SDL_StopTextInput();
            return ChromeAction::Navigate;
        case SDLK_ESCAPE:
            if (!suggestions_.empty()) {
                if (suggestion_ >= 0) {
                    text_ = typed_;
                    caret_ = text_.size();
                }
                suggestions_.clear();
                suggestion_ = -1;
                return ChromeAction::None;
            }
            blur();
            break;
        case SDLK_DOWN:
        case SDLK_UP: {
            if (suggestions_.empty()) return ChromeAction::None;
            if (suggestion_ < 0) typed_ = text_;
            int count = (int)suggestions_.size();
            int next = suggestion_ + (key == SDLK_DOWN ? 1 : -1);
            if (next < -1) next = count - 1;
            if (next >= count) next = -1;
            suggestion_ = next;
            text_ = next < 0 ? typed_ : suggestions_[next].url;
            caret_ = text_.size();
            all_selected_ = false;
            return ChromeAction::None;
        }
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
    if (text_ != before) {
        edited_ = true;
        suggestion_ = -1;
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
    push_rect(dl, Rect{0, 0, width, kTabStripHeight}, incognito_ ? kIncognitoStripBg : kTabStripBg);
    push_rect(dl, Rect{0, kTabStripHeight, width, kNavBarHeight}, kToolbarBg);
    push_rect(dl, Rect{0, kToolbarHeight - 1, width, 1}, kSeparator);
    draw_tabs(dl, font, metrics);

    auto button = [&](const Rect& r, const char* label, Part part, bool enabled) {
        if (enabled && hovered_ == part) push_rect(dl, r, kButtonHoverBg);
        push_centered(dl, label, r, font, enabled ? kTextColor : kDisabledColor, metrics);
    };
    button(back_, kBackGlyph, Part::Back, can_go_back_);
    button(forward_, kForwardGlyph, Part::Forward, can_go_forward_);
    button(reload_, loading_ ? "Stop" : "Reload", Part::Reload, true);
    if (show_home_) button(home_, kHomeGlyph, Part::Home, true);
    button(go_, "Go", Part::Go, true);
    if (menu_open_) push_rect(dl, menu_, kButtonPressedBg);
    button(menu_, kMenuGlyph, Part::Menu, true);

    push_rect(dl, field_, kFieldBg);
    push_border(dl, field_, focused_ ? kFieldFocusBorder : kFieldBorder);

    if (zoom_badge_.w > 0) {
        push_rect(dl, zoom_badge_, hovered_ == Part::Zoom ? kBadgeHoverBg : kBadgeBg);
        FontKey small = font;
        small.px = 13;
        push_centered(dl, std::to_string(zoom_) + "%", zoom_badge_, small, kBadgeText, metrics);
    }
    if (hovered_ == Part::Star) push_rect(dl, star_, kButtonHoverBg);
    push_centered(dl, kHeartGlyph, star_, font, bookmarked_ ? kBookmarkOn : kBookmarkOff, metrics);

    int inner_x = field_.x + kFieldPadding;
    int text_right = (zoom_badge_.w > 0 ? zoom_badge_.x : star_.x) - 4;
    int inner_w = std::max(10, text_right - inner_x);
    int y = text_top(field_, font, metrics);

    if (text_.empty() && !focused_) {
        push_text(dl, "Search or enter web address", inner_x, y, font, kPlaceholderColor, metrics);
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

DisplayList Chrome::build_menu(FontMetrics& metrics) {
    DisplayList dl;
    if (!menu_open_) return dl;
    place_menu();

    FontKey font = ui_font();
    font.px = 14;
    FontKey small = font;
    small.px = 13;

    push_rect(dl, Rect{menu_box_.x + 2, menu_box_.y + 3, menu_box_.w, menu_box_.h}, kMenuShadow);
    push_rect(dl, menu_box_, kMenuBg);
    push_border(dl, menu_box_, kFieldBorder);

    for (size_t i = 0; i < rows_.size(); i++) {
        const MenuRow& row = rows_[i];
        const Rect& box = row.box;
        if (row.separator) {
            push_rect(dl, Rect{box.x + 8, box.y + box.h / 2, box.w - 16, 1}, kMenuRule);
            continue;
        }
        if (row.zoom_row) {
            push_text(dl, row.label, box.x + 16, text_top(box, font, metrics), font, kTextColor, metrics);
            push_rect(dl, zoom_out_, kZoomButtonBg);
            push_centered(dl, kMinusGlyph, zoom_out_, font, kTextColor, metrics);
            push_rect(dl, zoom_in_, kZoomButtonBg);
            push_centered(dl, "+", zoom_in_, font, kTextColor, metrics);
            Rect percent{zoom_out_.x + zoom_out_.w, box.y, zoom_in_.x - (zoom_out_.x + zoom_out_.w), box.h};
            push_centered(dl, std::to_string(zoom_) + "%", percent, font, kTextColor, metrics);
            push_rect(dl, zoom_full_, kZoomButtonBg);
            push_centered(dl, kFullScreenGlyph, zoom_full_, font, kTextColor, metrics);
            continue;
        }
        if ((int)i == menu_hover_) push_rect(dl, box, kMenuHoverBg);
        push_text(dl, row.label, box.x + 16, text_top(box, font, metrics), font, kTextColor, metrics);
        if (!row.shortcut.empty()) {
            int w = metrics.measure(row.shortcut, small);
            push_text(dl, row.shortcut, box.x + box.w - 16 - w, text_top(box, small, metrics), small,
                      kShortcutColor, metrics);
        }
    }
    return dl;
}


void Chrome::set_suggestions(std::vector<Suggestion> list) {
    suggestions_ = std::move(list);
    suggestion_ = -1;
    suggestion_hover_ = -1;
    place_suggestions();
}

void Chrome::place_suggestions() {
    suggest_rows_.clear();
    if (suggestions_.empty()) {
        suggest_box_ = Rect{};
        return;
    }
    int count = (int)suggestions_.size();
    suggest_box_ = Rect{field_.x, field_.y + field_.h + 2, field_.w, count * kSuggestRow + 8};
    for (int i = 0; i < count; i++) {
        suggest_rows_.push_back(
            Rect{suggest_box_.x + 1, suggest_box_.y + 4 + i * kSuggestRow, suggest_box_.w - 2, kSuggestRow});
    }
}

bool Chrome::in_suggestions(int x, int y) const {
    return focused_ && !suggestions_.empty() && contains(suggest_box_, x, y);
}

int Chrome::suggestion_at(int x, int y) const {
    for (size_t i = 0; i < suggest_rows_.size(); i++) {
        if (contains(suggest_rows_[i], x, y)) return (int)i;
    }
    return -1;
}

DisplayList Chrome::build_suggestions(FontMetrics& metrics) {
    DisplayList dl;
    if (!focused_ || suggestions_.empty()) return dl;
    place_suggestions();
    FontKey font = ui_font();
    font.px = 14;
    FontKey small = font;
    small.px = 12;
    push_rect(dl, Rect{suggest_box_.x + 2, suggest_box_.y + 3, suggest_box_.w, suggest_box_.h}, kMenuShadow);
    push_rect(dl, suggest_box_, kMenuBg);
    push_border(dl, suggest_box_, kFieldBorder);
    for (size_t i = 0; i < suggestions_.size(); i++) {
        const Rect& row = suggest_rows_[i];
        const Suggestion& s = suggestions_[i];
        if ((int)i == suggestion_ || (int)i == suggestion_hover_) push_rect(dl, row, kMenuHoverBg);
        int x = row.x + 12;
        int room = row.w - 24;
        if (s.title.empty() || s.title == s.url) {
            push_text(dl, fit_text(s.url, room, font, metrics), x, text_top(row, font, metrics), font, kSuggestUrl,
                      metrics);
            continue;
        }
        std::string title = fit_text(s.title, room * 3 / 5, font, metrics);
        push_text(dl, title, x, text_top(row, font, metrics), font, kTextColor, metrics);
        int used = metrics.measure(title, font) + 16;
        std::string url = fit_text(s.url, room - used, small, metrics);
        push_text(dl, url, x + used, text_top(row, small, metrics), small, kSuggestUrl, metrics);
    }
    return dl;
}