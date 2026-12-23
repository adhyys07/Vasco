#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>


#include "layout/layout.h"

constexpr int kTabStripHeight = 34;
constexpr int kNavBarHeight = 40;
constexpr int kToolbarHeight = kTabStripHeight + kNavBarHeight;

// Switches the toolbar, tabs and menu between light and dark colors.
void set_chrome_dark(bool dark);


enum class ChromeAction {
    None,
    Navigate,
    Back,
    Forward,
    Reload,
    Home,
    ZoomIn,
    ZoomOut,
    ZoomReset,
    Bookmark,
    Find,
    Bookmarks,
    History,
    ViewSource,
    FullScreen,
    Settings,
    About,
    NewTab,
    NewIncognito,
    SelectTab,
    CloseTab,
    Exit
};

struct Suggestion
{
    std::string title;
    std::string url;
};


class Chrome {
public:
    void set_url(const std::string& url);
    void set_can_go_back(bool can_go_back) { can_go_back_ = can_go_back; }
    void set_can_go_forward(bool can_go_forward) { can_go_forward_ = can_go_forward; }
    void set_zoom(int zoom, int default_zoom) {
        zoom_ = zoom;
        default_zoom_ = default_zoom;
    }
    void set_bookmarked(bool bookmarked) { bookmarked_ = bookmarked; }
    void set_show_home(bool show) { show_home_ = show; }
    void set_incognito(bool on) { incognito_ = on; }
    void set_loading(bool loading) { loading_ = loading; }
    bool loading() const { return loading_; }

    bool focused() const { return focused_; }
    const std::string& text() const { return text_; }
    void focus();
    void blur();

    bool menu_open() const { return menu_open_; }
    void open_menu() {
        menu_open_ = true;
        menu_hover_ = -1;
    }
    void close_menu() {
        menu_open_ = false;
        menu_hover_ = -1;
    }
    bool in_menu(int x, int y) const;

    void set_tabs(std::vector<std::string> titles, int active) {
        tabs_ = std::move(titles);
        active_tab_ = active;
    }
    int clicked_tab() const { return clicked_tab_; }
    int tab_at(int x, int y) const { return tab_index_at(x, y); }

    void set_suggestions(std::vector<Suggestion> list);
    bool take_edited() {
        bool edited = edited_;
        edited_ = false;
        return edited;
    }
    bool in_suggestions(int x, int y) const;

    ChromeAction click(int x, int y, FontMetrics& metrics);
    bool hover(int x, int y);
    int cursor_at(int x, int y) const;
    ChromeAction key_down(int key, bool ctrl);
    void text_input(const std::string& utf8);

    DisplayList build(int width, FontMetrics& metrics);
    DisplayList build_menu(FontMetrics& metrics);
    DisplayList build_suggestions(FontMetrics& metrics);


private:
    enum class Part { None, Back, Forward, Reload, Home, Field, Zoom, Star, Go, Menu, Tab, TabClose, NewTab };

    struct MenuRow {
        ChromeAction action = ChromeAction::None;
        std::string label;
        std::string shortcut;
        bool separator = false;
        bool zoom_row = false;
        Rect box;
    };

    void place(int width);
    void place_tabs(int width);
    int tab_index_at(int x, int y) const;
    void draw_tabs(DisplayList& dl, const FontKey& font, FontMetrics& metrics);

    void place_menu();
    Part hit(int x, int y) const;
    int menu_row_at(int x, int y) const;
    ChromeAction menu_click(int x, int y);
    size_t caret_at(int x, FontMetrics& metrics) const;
    void insert(const std::string& utf8);
    void clear_selection_text();
    void place_suggestions();
    int suggestion_at(int x, int y) const;


    std::string url_;
    std::string text_;
    size_t caret_ = 0;
    size_t scroll_start_ = 0;
    bool focused_ = false;
    bool all_selected_ = false;
    bool can_go_back_ = false;
    bool can_go_forward_ = false;
    bool bookmarked_ = false;
    bool show_home_ = true;
    bool loading_ = false;
    int zoom_ = 100;
    int default_zoom_ = 100;
    bool menu_open_ = false;
    int menu_hover_ = -1;
    int width_ = 0;
    Part hovered_ = Part::None;
    Rect back_, forward_, reload_, home_, field_, zoom_badge_, star_, go_, menu_;
    Rect menu_box_, zoom_out_, zoom_in_, zoom_full_;
    std::vector<MenuRow> rows_;
    std::vector<std::string> tabs_;
    std::vector<Rect> tab_boxes_;
    std::vector<Rect> tab_close_;
    Rect new_tab_;
    int active_tab_ = 0;
    int hovered_tab_ = -1;
    int clicked_tab_ = -1;
    std::vector<Suggestion> suggestions_;
    std::vector<Rect> suggest_rows_;
    Rect suggest_box_;
    std::string typed_;
    int suggestion_ = -1;
    int suggestion_hover_ = -1;
    bool edited_ = false;
    bool incognito_ = false;
    Rect incognito_badge_;
};