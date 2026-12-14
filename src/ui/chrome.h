#pragma once
#include <cstdint>
#include <string>

#include "layout/layout.h"

constexpr int kToolbarHeight = 40;

enum class ChromeAction { None, Navigate, Back, Reload };

class Chrome {
public:
    void set_url(const std::string& url);
    void set_can_go_back(bool can_go_back) { can_go_back_ = can_go_back; }

    bool focused() const { return focused_; }
    const std::string& text() const { return text_; }
    void focus();
    void blur();

    ChromeAction click(int x, int y, FontMetrics& metrics);
    bool hover(int x, int y);
    int cursor_at(int x, int y) const {
        Part part = hit(x, y);
        if (part == Part::Field) return 1;
        if (part == Part::None || (part == Part::Back && !can_go_back_)) return 0;
        return 2;
    }
    ChromeAction key_down(int key, bool ctrl);
    void text_input(const std::string& utf8);

    DisplayList build(int width, FontMetrics& metrics);

private:
    enum class Part { None, Back, Reload, Field, Go };

    void place(int width);
    Part hit(int x, int y) const;
    size_t caret_at(int x, FontMetrics& metrics) const;
    void insert(const std::string& utf8);
    void clear_selection_text();

    std::string url_;
    std::string text_;
    size_t caret_ = 0;
    size_t scroll_start_ = 0;
    bool focused_ = false;
    bool all_selected_ = false;
    bool can_go_back_ = false;
    Part hovered_ = Part::None;
    Rect back_, reload_, field_, go_;
};
