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

struct CssVariables {
    std::shared_ptr<const CssVariables> parent;
    std::unordered_map<std::string, std::string> own;

    const std::string* find(const std::string& name) const {
        for (const CssVariables* v = this; v; v = v->parent.get()) {
            auto it = v->own.find(name);
            if (it != v->own.end()) return &it->second;
        }
        return nullptr;
    }
};

enum class Cursor {
    Auto, Default, None, Pointer, Text, VerticalText, Wait, Progress, Help, ContextMenu,
    Crosshair, Cell, Move, AllScroll, NotAllowed, Grab, Grabbing, Copy, Alias,
    ResizeEW, ResizeNS, ResizeNESW, ResizeNWSE, ZoomIn, ZoomOut
};

struct Transform
{
    bool none = true;
    Length translate_x;
    Length translate_y;
    float scale_x = 1;
    float scale_y = 1;
    float rotate_deg = 0;
    // After a rotation, a percentage translation can move along the other axis: these are the
    // parts of translate_x that are a percentage of the box's height, and of translate_y of its width.
    float translate_x_of_h = 0;
    float translate_y_of_w = 0;
};

enum class BackgroundSize { Auto, Cover, Contain, Explicit };

struct BackgroundImage {
    std::string url;  
    bool repeat_x = true;
    bool repeat_y = true;
    BackgroundSize size = BackgroundSize::Auto;
    Length size_w = auto_length();
    Length size_h = auto_length();
    Length position_x;  
    Length position_y;
};

enum class ObjectFit { Fill, Contain, Cover, None, ScaleDown };

struct GradientStop
{
    uint32_t rgb = 0;
    float alpha = 1;
    bool has_pos = false;
    Length pos;
};

struct Gradient
{
    bool radial = false;
    bool repeating = false;
    float angle = 180;
    int to_x = 0, to_y = 0;
    bool circle = false;
    int size = 3;
    Length size_x, size_y;
    Length at_x, at_y;
    std::vector<GradientStop> stops;
    std::string key;
};

struct BoxShadow
{
   int dx = 0, dy = 0, blur = 0, spread = 0;
   uint32_t rgb = 0;
   float alpha = 1;
   bool inset = false;
};


enum class FlexAlign { Auto, Normal, Start, End, Center, Stretch, Baseline, SpaceBetween, SpaceAround, SpaceEvenly };

struct GridTrack {
    Length min;
    Length max;
    float fr = 0;
    bool min_auto = false;
    bool max_auto = false;
};

struct GridTemplate {
    std::vector<GridTrack> tracks;
    std::vector<GridTrack> repeat;
    size_t repeat_at = 0;
    bool auto_repeat = false;
    bool auto_fit = false;
};

struct MotionSpec {
    std::string animation_name, animation_duration, animation_timing, animation_delay,
        animation_iterations, animation_direction, animation_fill, animation_play_state;
    std::string transition_property, transition_duration, transition_timing, transition_delay;
};

struct ComputedStyle {
    DisplayKind display = DisplayKind::Inline;
    bool visible = true;
    bool table_cell = false;
    bool flex_container = false;
    bool flex_column = false;
    bool flex_row = false;
    bool flex_item = false;
    bool grid_container = false;
    bool flex_wrap = false;
    bool flex_reverse = false;
    FlexAlign justify_content = FlexAlign::Normal;
    FlexAlign align_items = FlexAlign::Normal;
    FlexAlign align_self = FlexAlign::Auto;
    float flex_grow = 0;
    float flex_shrink = 1;
    Length flex_basis = auto_length();
    int order = 0;
    Length row_gap;
    Length column_gap;
    std::shared_ptr<const GridTemplate> grid_columns;
    int grid_column_start = 0;
    int grid_column_end = 0;
    int grid_column_span = 1;
    bool atomic = false;
    bool floating = false;
    bool float_right = false;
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
    bool overflow_scroll = false;
    Length max_height = auto_length();
    bool max_height_zero = false;
    bool opacity_zero = false;
    bool indent_hidden = false;
    bool text_hidden = false;
    bool author_box = false;
    bool appearance_none = false;
    bool has_left = false;
    bool has_top = false;
    bool has_right = false;
    int right_px = 0;
    Length left_len = auto_length();
    Length top_len = auto_length();
    Length right_len = auto_length();
    Length bottom_len = auto_length();
    int z_index = 0;

    float opacity = 1;
    Transform transform;
    Cursor cursor = Cursor::Auto;
    std::string cursor_url;
    int cursor_hot_x = 0;
    int cursor_hot_y = 0;
    BackgroundImage background_image;
    std::shared_ptr<const Gradient> gradient;
    bool gradient_on_top = false;
    Length radius_x[4];
    Length radius_y[4];
    bool rounded = false;
    std::shared_ptr<const std::vector<BoxShadow>> shadows;
    ObjectFit object_fit = ObjectFit::Fill;
    std::shared_ptr<const MotionSpec> motion;
    int font_family = 0;
    int font_weight = 400;
    int line_height_mode = 0;
    float line_height_value = 0;
    float letter_spacing = 0;
    bool nowrap = false;
    bool wrap_anywhere = false;
    bool break_all = false;
    bool text_ellipsis = false;
    int vertical_align = 0;
    Length vertical_shift;
    Transform individual;
    Length origin_x{false, 0, 50};
    Length origin_y{false, 0, 50};

    std::shared_ptr<const CssVariables> variables;
    std::shared_ptr<const std::string> content;
    std::shared_ptr<const Node> before_node;
    std::shared_ptr<const Node> after_node;
};

using StyleMap = std::unordered_map<const Node*, ComputedStyle>;

StyleMap compute_styles(const Node* document, const std::vector<Stylesheet>& author_sheets,
                        int viewport_width, int viewport_height);

class StyleResolver {
public:
    StyleResolver();
    ~StyleResolver();
    void build(const std::vector<Stylesheet>& author_sheets, int viewport_width, int viewport_height);
    void reset();
    bool ready() const { return impl_ != nullptr; }
    StyleMap compute(const Node* document);
    void restyle(const std::vector<const Node*>& roots, StyleMap& styles);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

void apply_declarations(const std::vector<Declaration>& declarations, const ComputedStyle& parent,
                        int viewport_width, int viewport_height, int root_font_px, ComputedStyle& s);

bool element_matches(const Node* element, const std::vector<Selector>& selectors);
void select_elements(const Node* root, const std::vector<Selector>& selectors, bool first_only,
                     std::vector<const Node*>& out);

void set_dynamic_state(const Node* hover, const Node* active, const Node* focus);
bool uses_dynamic_pseudos(const std::vector<Stylesheet>& sheets);

class DynamicSelectors {
public:
    static constexpr int kHover = 1;
    static constexpr int kActive = 2;
    static constexpr int kFocus = 4;

    void build(const std::vector<Stylesheet>& sheets);
    bool empty() const { return parts_.empty(); }
    void affected(const std::vector<const Node*>& elements, int kinds, std::vector<const Node*>& roots) const;

private:
    struct Part {
        CompoundSelector compound;
        int kinds = 0;
        bool bare = false;
        char combinator = 0;
        CompoundSelector next;
    };

    std::vector<Part> parts_;
};
