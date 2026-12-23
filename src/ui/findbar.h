#pragma once
#include <string>

#include "layout/layout.h"

enum class FindAction { None, Changed, Next, Previous, Close };

// Switches the find bar between light and dark colors.
void set_findbar_dark(bool dark);

class FindBar {
public:
    bool is_open() const { return open_; }
    bool focused() const { return open_ && focused_; }
    const std::string& text() const { return text_; }

    void open();
    void close();
    void blur();

    bool contains(int x, int y) const;
    bool over_field(int x, int y) const;
    FindAction click(int x, int y);
    FindAction key_down(int key, bool ctrl, bool shift);
    FindAction text_input(const std::string& utf8);

    DisplayList build(int width, int current, int total, FontMetrics& metrics);

private:
    void place(int width);

    bool open_ = false;
    bool focused_ = false;
    bool all_selected_ = false;
    std::string text_;
    Rect box_, field_, prev_, next_, close_;
};