#pragma once
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "css/css.h"
#include "dom/dom.h"

enum class DisplayKind { None, Block, Inline, ListItem };
enum class TextAlign { Left, Center, Right };
enum class ListStyle { Disc, Decimal, None };
enum class TextTransform { None, Upper, Lower, Capitalize };
enum class Position { Static, Relative, Absolute, Fixed, Sticky };

struct Length {
    bool automatic = false;
    float px = 0;
    float percent = 0;

    bool is_auto() const { return automatic; }
    bool is_fixed() const { return !automatic && percent == 0; }

    int resolve(int base) const {
        if (automatic) return 0;
        float v = px + percent * (float)base / 100.0f;
        return (int)(v < 0 ? v - 0.5f : v + 0.5f);
    }
};

inline Length auto_length() {
    Length l;
    l.automatic = true;
    return l;
}

using CssVariables = std::map<std::string, std::string>;

struct ComputedStyle {
    DisplayKind display = DisplayKind::Inline;
    bool visible = true;
    bool table_cell = false;
    bool flex_container = false;
    bool flex_column = false;
    bool flex_row = false;
    bool flex_item = false;
    bool atomic = false;
    bool floating = false;
    bool masked = false;

    uint32_t color = 0x000000;
    bool has_background = false;
    uint32_t background = 0xFFFFFF;

    int font_px = 16;
    bool bold = false;
    bool italic = false;
    bool mono = false;
    bool underline = false;
    bool pre = false;
    TextAlign text_align = TextAlign::Left;
    bool center_blocks = false;
    TextTransform text_transform = TextTransform::None;
    ListStyle list_style = ListStyle::Disc;

    Length margin[4];
    Length padding[4];
    int border_width[4] = {0, 0, 0, 0};
    int border_width_raw[4] = {3, 3, 3, 3};
    bool border_none[4] = {true, true, true, true};
    bool border_visible[4] = {true, true, true, true};
    bool border_color_set[4] = {false, false, false, false};
    uint32_t border_color[4] = {0, 0, 0, 0};

    Length width = auto_length();
    Length max_width = auto_length();
    Length height = auto_length();
    bool border_box = false;

    Position position = Position::Static;
    int left_px = 0;
    int top_px = 0;
    bool clip_hidden = false;
    bool overflow_hidden = false;
    bool max_height_zero = false;
    bool opacity_zero = false;
    bool indent_hidden = false;

    std::shared_ptr<const CssVariables> variables;
};

using StyleMap = std::unordered_map<const Node*, ComputedStyle>;

StyleMap compute_styles(const Node* document, const std::vector<Stylesheet>& author_sheets,
                        int viewport_width, int viewport_height);


bool element_matches(const Node* element, const std::vector<Selector>& selectors);
void select_elements(const Node* root, const std::vector<Selector>& selectors, bool first_only,
                     std::vector<const Node*>& out);