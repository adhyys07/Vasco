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
constexpr int kScrollbarWidth = 6;
constexpr int kUnclipped = 1 << 28;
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
    float alpha = 1;
    int line_h = -1;
    int shift = 0;
    bool nowrap = false;
    bool break_words = false;
};

uint8_t to_alpha(float a) {
    return (uint8_t)std::lround(std::clamp(a, 0.0f, 1.0f) * 255.0f);
} 

struct ListState {
    int next = 1;
};

struct LineBox {
    WidgetBox box;
    int ascent = 0;
    bool widget = true;
    bool float_right = false;
    std::vector<RectCmd> rects;
    std::vector<TextRun> texts;
    std::vector<WidgetBox> widgets;
    std::vector<ScrollBox> scrollers;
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

RectCmd make_rect(int x, int y, int w, int h, uint32_t color, const Node* node = nullptr) {
    RectCmd r;
    r.x = x;
    r.y = y;
    r.w = w;
    r.h = h;
    r.color = color;
    r.node = node;
    return r;
}

RectCmd box_marker(int x, int y, int w, int h, const Node* node) {
    RectCmd r = make_rect(x, y, w, h, 0, node);
    r.alpha = 0;
    r.marker = true;
    return r;
}

struct Radii {
    int rx[4] = {0, 0, 0, 0};
    int ry[4] = {0, 0, 0, 0};
    bool any() const { return rx[0] > 0 || rx[1] > 0 || rx[2] > 0 || rx[3] > 0; }
};

Radii resolve_radii(const ComputedStyle& s, int w, int h) {
    Radii r;
    if (!s.rounded || w <= 0 || h <= 0) return r;
    double fx[4], fy[4];
    for (int i = 0; i < 4; i++) {
        fx[i] = std::max(0.0, (double)s.radius_x[i].px + s.radius_x[i].percent * w / 100.0);
        fy[i] = std::max(0.0, (double)s.radius_y[i].px + s.radius_y[i].percent * h / 100.0);
        if (fx[i] <= 0 || fy[i] <= 0) fx[i] = fy[i] = 0;
    }
    double k = 1;
    auto limit = [&k](double sum, int side) {
        if (sum > side && sum > 0) k = std::min(k, side / sum);
    };
    limit(fx[0] + fx[1], w);
    limit(fx[3] + fx[2], w);
    limit(fy[0] + fy[3], h);
    limit(fy[1] + fy[2], h);
    for (int i = 0; i < 4; i++) {
        r.rx[i] = (int)std::floor(fx[i] * k);
        r.ry[i] = (int)std::floor(fy[i] * k);
        if (r.rx[i] <= 0 || r.ry[i] <= 0) r.rx[i] = r.ry[i] = 0;
    }
    return r;
}

Radii inset_radii(const Radii& r, int top, int right, int bottom, int left) {
    Radii o;
    const int sx[4] = {left, right, right, left};
    const int sy[4] = {top, top, bottom, bottom};
    for (int i = 0; i < 4; i++) {
        o.rx[i] = std::max(0, r.rx[i] - sx[i]);
        o.ry[i] = std::max(0, r.ry[i] - sy[i]);
        if (o.rx[i] == 0 || o.ry[i] == 0) o.rx[i] = o.ry[i] = 0;
    }
    return o;
}

void round_rect(RectCmd& rc, const Radii& r) {
    for (int i = 0; i < 4; i++) {
        rc.rx[i] = r.rx[i];
        rc.ry[i] = r.ry[i];
    }
}

RectCmd shadow_rect(const BoxShadow& sh, int x, int y, int w, int h, const Radii& radii, const Node* node) {
    RectCmd r = make_rect(x, y, w, h, sh.rgb, node);
    r.alpha = (uint8_t)std::lround(std::clamp(sh.alpha, 0.0f, 1.0f) * 255.0f);
    r.shadow = sh.inset ? 2 : 1;
    r.shadow_dx = sh.dx;
    r.shadow_dy = sh.dy;
    r.blur = sh.blur;
    r.spread = sh.spread;
    round_rect(r, radii);
    return r;
}

void border_rects(const ComputedStyle& s, const BoxMetrics& m, int x, int y, int w, int h,
                  std::vector<RectCmd>& out, const Node* node = nullptr) {
    if (!s.visible) return;
    if (s.rounded) {
        Radii radii = resolve_radii(s, w, h);
        if (radii.any()) {
            RectCmd ring = make_rect(x, y, w, h, s.border_color[0], node);
            bool any = false;
            for (int i = 0; i < 4; i++) {
                ring.ring[i] = m.border[i];
                ring.ring_color[i] = s.border_visible[i] ? (s.border_color[i] & 0xFFFFFFu) : 0x01000000u;
                if (m.border[i] > 0 && s.border_visible[i]) any = true;
            }
            if (!any) return;
            round_rect(ring, radii);
            out.push_back(ring);
            return;
        }
    }
    if (m.border[0] > 0 && s.border_visible[0]) {
        out.push_back(make_rect(x, y, w, m.border[0], s.border_color[0], node));
    }
    if (m.border[2] > 0 && s.border_visible[2]) {
        out.push_back(make_rect(x, y + h - m.border[2], w, m.border[2], s.border_color[2], node));
    }
    if (m.border[3] > 0 && s.border_visible[3]) {
        out.push_back(make_rect(x, y, m.border[3], h, s.border_color[3], node));
    }
    if (m.border[1] > 0 && s.border_visible[1]) {
        out.push_back(make_rect(x + w - m.border[1], y, m.border[1], h, s.border_color[1], node));
    }
}

int attr_px(const Node* node, const char* name) {
    const std::string& raw = node->attr(name);
    if (raw.empty() || raw.find('%') != std::string::npos) return -1;
    char* end = nullptr;
    double v = std::strtod(raw.c_str(), &end);
    if (end == raw.c_str() || v <= 0) return -1;
    return (int)std::lround(std::min(v, 20000.0));
}

bool view_box(const Node* node, double& w, double& h) {
    std::string raw = node->attr("viewbox");
    for (char& c : raw) {
        if (c == ',') c = ' ';
    }
    double v[4];
    const char* p = raw.c_str();
    for (int i = 0; i < 4; i++) {
        char* end = nullptr;
        v[i] = std::strtod(p, &end);
        if (end == p) return false;
        p = end;
    }
    w = v[2];
    h = v[3];
    return w > 0 && h > 0;
}

void fit_image(ObjectFit fit, int iw, int ih, int x, int y, int w, int h, RectCmd& r) {
    double sx = (double)w / std::max(1, iw);
    double sy = (double)h / std::max(1, ih);
    double scale = 1;
    switch (fit) {
        case ObjectFit::Fill:
            r.tile_x = x;
            r.tile_y = y;
            r.tile_w = w;
            r.tile_h = h;
            return;
        case ObjectFit::Contain: scale = std::min(sx, sy); break;
        case ObjectFit::Cover: scale = std::max(sx, sy); break;
        case ObjectFit::None: scale = 1; break;
        case ObjectFit::ScaleDown: scale = std::min(1.0, std::min(sx, sy)); break;
    }
    r.tile_w = std::max(1, (int)std::lround(iw * scale));
    r.tile_h = std::max(1, (int)std::lround(ih * scale));
    r.tile_x = x + (w - r.tile_w) / 2;
    r.tile_y = y + (h - r.tile_h) / 2;
}

template <typename Cmd>
void transform_box(Cmd& c, double cx, double cy, double sx, double sy, double cosa, double sina, double tx,
                   double ty) {
    double mx = c.x + c.w / 2.0 - cx;
    double my = c.y + c.h / 2.0 - cy;
    mx *= sx;
    my *= sy;
    double rx = mx * cosa - my * sina;
    double ry = mx * sina + my * cosa;
    int w = (int)std::lround(c.w * std::fabs(sx));
    int h = (int)std::lround(c.h * std::fabs(sy));
    c.x = (int)std::lround(cx + rx + tx - w / 2.0);
    c.y = (int)std::lround(cy + ry + ty - h / 2.0);
    c.w = w;
    c.h = h;
}

void apply_effects(const ComputedStyle& s, int bx, int by, int bw, int bh, std::vector<RectCmd>& rects,
                   size_t r0, std::vector<TextRun>& texts, size_t t0, std::vector<WidgetBox>& widgets,
                   size_t w0) {
    bool fade = s.opacity < 1;
    bool moved = !s.transform.none || !s.individual.none;
    if (!fade && !moved) return;

    if (fade) {
        for (size_t i = r0; i < rects.size(); i++) {
            rects[i].alpha = (uint8_t)std::lround(rects[i].alpha * std::max(0.0f, s.opacity));
        }
        for (size_t i = t0; i < texts.size(); i++) {
            texts[i].alpha = (uint8_t)std::lround(texts[i].alpha * std::max(0.0f, s.opacity));
        }
    }
    if (!moved) return;

    const Transform& t = s.transform;
    const Transform& u = s.individual;
    double cx = bx + s.origin_x.resolve(bw);
    double cy = by + s.origin_y.resolve(bh);
    double sx = t.scale_x * u.scale_x;
    double sy = t.scale_y * u.scale_y;
    float angle = t.rotate_deg + u.rotate_deg;
    double rad = angle * 3.14159265358979323846 / 180.0;
    double cosa = std::cos(rad);
    double sina = std::sin(rad);
    double tx = t.translate_x.resolve(bw) + u.translate_x.resolve(bw) + t.translate_x_of_h * bh / 100.0;
    double ty = t.translate_y.resolve(bh) + u.translate_y.resolve(bh) + t.translate_y_of_w * bw / 100.0;

    for (size_t i = r0; i < rects.size(); i++) {
        RectCmd& r = rects[i];
        if (r.image >= 0) {
            RectCmd tile = r;
            tile.x = r.tile_x;
            tile.y = r.tile_y;
            tile.w = r.tile_w;
            tile.h = r.tile_h;
            transform_box(tile, cx, cy, sx, sy, cosa, sina, tx, ty);
            r.tile_x = tile.x;
            r.tile_y = tile.y;
            r.tile_w = tile.w;
            r.tile_h = tile.h;
        }
        transform_box(r, cx, cy, sx, sy, cosa, sina, tx, ty);
        r.angle += angle;
    }
    for (size_t i = t0; i < texts.size(); i++) {
        TextRun& run = texts[i];
        transform_box(run, cx, cy, sx, sy, cosa, sina, tx, ty);
        run.scale_x *= (float)std::fabs(sx);
        run.scale_y *= (float)std::fabs(sy);
        run.angle += angle;
    }
    for (size_t i = w0; i < widgets.size(); i++) {
        transform_box(widgets[i], cx, cy, sx, sy, cosa, sina, tx, ty);
    }
}

int fixed_content_height(const ComputedStyle& s, const BoxMetrics& m) {
    if (!s.height.is_fixed()) return -1;
    int h = s.height.resolve(0);
    if (s.border_box) h -= m.vertical_inner();
    return std::clamp(h, 0, kMaxMinHeight);
}

int max_content_height(const ComputedStyle& s, const BoxMetrics& m) {
    if (!s.max_height.is_fixed()) return -1;
    int h = s.max_height.resolve(0);
    if (s.border_box) h -= m.vertical_inner();
    return std::max(h, 0);
}

int visible_height(const ComputedStyle& s, const BoxMetrics& m, int min_h, int natural) {
    int h = min_h >= 0 ? std::max(natural, min_h) : natural;
    int cap = min_h;
    int max_h = max_content_height(s, m);
    if (max_h >= 0) cap = cap < 0 ? max_h : std::min(cap, max_h);
    return cap < 0 ? h : std::min(h, cap);
}

void nudge(RectCmd& r, int dy) {
    r.y += dy;
    r.tile_y += dy;
}

template <typename T>
void nudge(T& item, int dy) {
    item.y += dy;
}

template <typename T>
void clip_item(T& item, int x, int y, int w, int h) {
    int l = x - item.x;
    int t = y - item.y;
    int r = l + w;
    int b = t + h;
    if (item.clip_w >= 0) {
        l = std::max(l, item.clip_x);
        t = std::max(t, item.clip_y);
        r = std::min(r, item.clip_x + item.clip_w);
        b = std::min(b, item.clip_y + item.clip_h);
    }
    item.clip_x = l;
    item.clip_y = t;
    item.clip_w = std::max(0, r - l);
    item.clip_h = std::max(0, b - t);
}

template <typename T>
void clip_items(std::vector<T>& items, size_t from, size_t to, int dy, int x, int y, int w, int h) {
    for (size_t i = from; i < to && i < items.size(); i++) {
        nudge(items[i], dy);
        clip_item(items[i], x, y, w, h);
    }
}

void scrollbar(int x, int y, int w, int h, int extent, int offset, const Node* node, std::vector<RectCmd>& rects,
               std::vector<ScrollBox>& scrollers) {
    ScrollBox box;
    box.x = x;
    box.y = y;
    box.w = w;
    box.h = h;
    box.extent = extent;
    box.offset = offset;
    box.node = node;
    scrollers.push_back(box);
    if (h < 12 || w < kScrollbarWidth + 4) return;
    int thumb = (int)((long long)h * h / std::max(1, h + extent));
    thumb = std::clamp(thumb, std::min(h, 20), h);
    int top = y + (int)((long long)(h - thumb) * offset / std::max(1, extent));
    RectCmd r = make_rect(x + w - kScrollbarWidth - 2, top + 2, kScrollbarWidth, std::max(4, thumb - 4), 0x000000, node);
    r.alpha = 100;
    for (int i = 0; i < 4; i++) r.rx[i] = r.ry[i] = kScrollbarWidth / 2;
    rects.push_back(r);
}

struct BlockFrame {
    int saved_left = 0, saved_right = 0;
    int saved_pos_left = 0, saved_pos_right = 0, saved_pos_top = 0, saved_pos_frame = 0;
    float saved_alpha = 1;
    TextAlign saved_align = TextAlign::Left;
    bool saved_center = false;
    bool saved_ellipsis = false;
    bool boxed = false;
    bool draw_bg = false;
    int x = 0, w = 0, top = 0, content_top = 0;
    size_t rect_index = 0;
    size_t rect_mark = 0, text_mark = 0, widget_mark = 0, scroller_mark = 0;
    int outer_max_right = 0;
    BoxMetrics m;
    const ComputedStyle* style = nullptr;
    const Node* node = nullptr;
};

class LayoutEngine {
public:
    LayoutEngine(const StyleMap& styles, FontMetrics& metrics, const Node* focused, int left,
                 int right, int depth, const ImageMap* images)
        : styles_(styles),
          metrics_(metrics),
          focused_(focused),
          images_(images),
          depth_(depth),
          left_(left),
          right_(std::max(right, left + 1)),
          cursor_x_(left),
          pos_left_(left),
          pos_right_(std::max(right, left + 1)),
          view_left_(left),
          view_right_(std::max(right, left + 1)) {}

    void set_view_height(int h) { view_height_ = h; }
    void set_view_width(int w) { view_width_ = w; }
    void set_scroll_offsets(const ScrollOffsets* offsets) { scroll_offsets_ = offsets; }


    DisplayList run_document(const Node* document) {
        if (!document) return std::move(dl_);
        pick_canvas(document);
        visit(document, Inline{});
        flush_line();
        settle_anchors(0, view_height_ > 0 ? view_height_ : y_ + pending_space_);
        dl_.height = std::max(y_ + pending_space_, emit_positioned());
        emit_fixed();
        return std::move(dl_);
    }

private:
    const StyleMap& styles_;
    FontMetrics& metrics_;
    const Node* focused_;
    const ImageMap* images_;
    const Node* canvas_node_ = nullptr;
    int depth_;
    DisplayList dl_;
    std::vector<TextRun> line_;
    std::vector<TextRun> pending_markers_;
    std::vector<LineBox> boxes_;
    std::vector<ListState> lists_;
    int left_, right_;
    int cursor_x_;
    int pos_left_;
    int pos_right_;
    int pos_top_ = 0;
    int view_left_;
    int view_right_;
    float alpha_ = 1;
    int next_layer_ = 1;
    std::vector<std::pair<int, LineBox>> positioned_;
    struct Anchor {
        size_t index = 0;
        int frame = 0;
        int top = 0;
        Length bottom;
    };
    std::vector<Anchor> anchors_;
    int view_height_ = 0;
    int view_width_ = 0;
    const ScrollOffsets* scroll_offsets_ = nullptr;
    std::vector<std::pair<int, LineBox>> fixed_;
    int pos_frame_ = 0;
    int frame_counter_ = 0;
    int y_ = 0;
    int pending_space_ = 0;
    bool space_pending_ = false;
    TextAlign align_ = TextAlign::Left;
    bool center_blocks_ = false;
    int max_right_ = 0;
    int first_baseline_ = -1;
    bool needs_relayout_ = false;
    bool positioned_child_ = false;
    bool ellipsis_ = false;

    const ComputedStyle* style_of(const Node* node) const {
        auto it = styles_.find(node);
        return it == styles_.end() ? nullptr : &it->second;
    }

    static const Node* shadow_root_of(const Node* node) {
        if (node->children.empty()) return nullptr;
        const Node* first = node->children[0].get();
        return first->type == NodeType::Element && first->tag == "vasco-shadow-root" ? first : nullptr;
    }

    static const Node* slot_host(const Node* slot) {
        for (const Node* p = slot->parent; p; p = p->parent) {
            if (p->type == NodeType::Element && p->tag == "vasco-shadow-root") return p->parent;
        }
        return nullptr;
    }

    template <typename F>
    bool each_assigned(const Node* slot, F&& f) const {
        const Node* host = slot_host(slot);
        if (!host) return false;
        const std::string& name = slot->attr("name");
        bool any = false;
        for (const auto& c : host->children) {
            const Node* n = c.get();
            if (n->type == NodeType::Element && n->tag == "vasco-shadow-root") continue;
            bool named = n->type == NodeType::Element && !n->attr("slot").empty();
            bool match = name.empty() ? !named : named && n->attr("slot") == name;
            if (!match) continue;
            if (!any && n->type == NodeType::Text) {
                bool blank = true;
                for (char ch : n->text) blank = blank && is_space(ch);
                if (blank) continue;
            }
            any = true;
            f(n);
        }
        return any;
    }

    template <typename F>
    void each_child(const Node* node, F&& f) const {
        const ComputedStyle* s = style_of(node);
        if (s && s->before_node) f(s->before_node.get());
        const Node* shadow = node->type == NodeType::Element ? shadow_root_of(node) : nullptr;
        if (shadow) {
            f(shadow);
        } else if (node->type != NodeType::Element || node->tag != "slot" || !each_assigned(node, f)) {
            for (const auto& c : node->children) f(c.get());
        }
        if (s && s->after_node) f(s->after_node.get());
    }

    int scroll_offset(const Node* node) const {
        if (!scroll_offsets_) return 0;
        auto it = scroll_offsets_->find(node);
        return it == scroll_offsets_->end() ? 0 : it->second;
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
            if (s.visible) layout_control(node, s, parent);
            return;
        }
        if (tag == "img" || tag == "svg" || tag == "video" || tag == "audio" || tag == "canvas" || tag == "iframe") {
            if (tag != "svg" && !positioned_child_ && depth_ < kMaxNesting &&
                (s.position == Position::Absolute || s.position == Position::Fixed)) {
                layout_positioned_replaced(node, s, parent);
                return;
            }
            layout_replaced(node, s, parent);
            return;
        }
        if ((s.position == Position::Absolute || s.position == Position::Fixed) && depth_ < kMaxNesting) {
            layout_positioned(node, s, parent);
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
            visit_children(node, s, in);
            end_block(frame);
        } else {
            BoxMetrics m = box_metrics(s, right_ - left_);
            advance(m.margin[3] + m.border[3] + m.padding[3]);
            each_child(node, [&](const Node* c) { visit(c, in); });
            advance(m.padding[1] + m.border[1] + m.margin[1]);
        }

        if (is_list) lists_.pop_back();
    }

    static int text_shift(const ComputedStyle& s, int parent_px) {
        if (s.vertical_align == 1) return -(parent_px / 5 + 1);
        if (s.vertical_align == 2) return parent_px / 3 + 1;
        if (s.vertical_align == 8) return s.vertical_shift.resolve(parent_px);
        return 0;
    }

    Inline inline_for(const Node* node, const ComputedStyle& s, const Inline& parent) {
        Inline in = parent;
        in.font.px = s.font_px;
        in.font.bold = s.bold;
        in.font.italic = s.italic;
        in.font.mono = s.mono;
        in.font.family = s.font_family;
        in.font.weight = s.font_weight;
        in.font.spacing = s.letter_spacing;
        in.line_h = s.line_height_mode == 1   ? (int)std::lround(s.line_height_value)
                    : s.line_height_mode == 2 ? (int)std::lround(s.line_height_value * s.font_px)
                                              : -1;
        in.nowrap = s.nowrap;
        in.break_words = s.wrap_anywhere || s.break_all;
        in.color = s.color;
        in.underline = s.underline;
        in.pre = s.pre;
        in.visible = s.visible && !s.text_hidden;
        in.transform = s.text_transform;
        in.element = node;
        if (node->tag == "a" && node->attrs.count("href")) in.href = node->attr("href");

        bool inline_level = s.display == DisplayKind::Inline && !s.atomic;
        if (inline_level) in.alpha = parent.alpha * std::max(0.0f, s.opacity);
        in.shift = inline_level ? parent.shift + text_shift(s, parent.font.px) : 0;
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
        f.saved_pos_left = pos_left_;
        f.saved_pos_right = pos_right_;
        f.saved_pos_top = pos_top_;
        f.saved_pos_frame = pos_frame_;
        f.saved_alpha = alpha_;
        alpha_ *= std::max(0.0f, s.opacity);
        f.style = &s;
        f.node = node;
        f.rect_mark = dl_.rects.size();
        f.text_mark = dl_.texts.size();
        f.widget_mark = dl_.widgets.size();
        f.scroller_mark = dl_.scrollers.size();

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

        f.boxed = s.has_background || !s.background_image.url.empty() || s.gradient || s.shadows ||
                  m.border[0] > 0 || m.border[2] > 0 || m.padding[0] > 0 || m.padding[2] > 0 ||
                  s.overflow_hidden || s.overflow_scroll;
        f.draw_bg = s.has_background && s.visible && node != canvas_node_;
        if (sized) {
            int natural_x = left_ + std::max(0, m.margin[3]);
            max_right_ = std::max(max_right_, natural_x + box_w + std::max(0, m.margin[1]));
            if (x != left_ + m.margin[3]) needs_relayout_ = true;
        } else if (f.boxed || m.border[1] > 0 || m.border[3] > 0) {
            needs_relayout_ = true;
        }

        f.outer_max_right = max_right_;
        max_right_ = 0;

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
        f.saved_ellipsis = ellipsis_;
        ellipsis_ = s.text_ellipsis && (s.overflow_hidden || s.overflow_scroll);
        if (s.position != Position::Static) {
            pos_left_ = x + m.border[3];
            pos_right_ = x + box_w - m.border[1];
            pos_top_ = f.top + m.border[0];
            pos_frame_ = ++frame_counter_;
        }
        return f;
    }

    void end_block(const BlockFrame& f) {
        flush_line();
        if (f.style->display == DisplayKind::ListItem && !pending_markers_.empty()) flush_line(true);
        const ComputedStyle& s = *f.style;
        const BoxMetrics& m = f.m;
        int min_h = fixed_content_height(s, m);

        if (f.boxed) {
            y_ += pending_space_;
            pending_space_ = 0;
            int natural = y_ - f.content_top;
            if (min_h >= 0) y_ = std::max(y_, f.content_top + min_h);
            int extent = 0, offset = 0;
            if (s.overflow_hidden || s.overflow_scroll) {
                int visible = visible_height(s, m, min_h, natural);
                y_ = f.content_top + visible;
                extent = std::max(0, natural - visible);
                if (s.overflow_scroll && extent > 0) offset = std::clamp(scroll_offset(f.node), 0, extent);
                clip_block(f, visible, offset);
            }
            y_ += m.padding[2] + m.border[2];
            int h = y_ - f.top;
            paint_background(f.node, s, f.x, f.top, f.w, h, f.draw_bg, dl_.rects, f.rect_index);
            border_rects(s, m, f.x, f.top, f.w, h, dl_.rects, f.node);
            if (s.overflow_scroll && extent > 0) {
                scrollbar(f.x + m.border[3], f.top + m.border[0], f.w - m.border[3] - m.border[1],
                          h - m.border[0] - m.border[2], extent, offset, f.node, dl_.rects, dl_.scrollers);
            }
        } else if (min_h > 0 && y_ < f.content_top + min_h) {
            y_ = f.content_top + min_h;
            pending_space_ = 0;
        }
        if (s.position != Position::Static) settle_anchors(pos_frame_, f.boxed ? y_ - m.border[2] : y_);
        if (f.node && f.node->type == NodeType::Element) {
            dl_.rects.push_back(box_marker(f.x, f.top, f.w, std::max(0, y_ - f.top), f.node));
        }
        apply_effects(s, f.x, f.top, f.w, std::max(0, y_ - f.top), dl_.rects, f.rect_mark, dl_.texts,
                      f.text_mark, dl_.widgets, f.widget_mark);
        int dx = 0, dy = 0;
        relative_offset(s, f.saved_right - f.saved_left, dx, dy);
        shift_items(dx, dy, dl_.rects, f.rect_mark, dl_.texts, f.text_mark, dl_.widgets, f.widget_mark);

        int inner_right = max_right_;
        max_right_ = f.outer_max_right;
        if (inner_right > 0) {
            max_right_ = std::max(max_right_, inner_right + m.padding[1] + m.border[1] + std::max(0, m.margin[1]));
        }

        left_ = f.saved_left;
        right_ = f.saved_right;
        align_ = f.saved_align;
        center_blocks_ = f.saved_center;
        ellipsis_ = f.saved_ellipsis;
        pos_left_ = f.saved_pos_left;
        pos_right_ = f.saved_pos_right;
        pos_top_ = f.saved_pos_top;
        pos_frame_ = f.saved_pos_frame;
        alpha_ = f.saved_alpha;
        cursor_x_ = left_;
        pending_space_ = std::max(pending_space_, std::max(0, m.margin[2]));
    }

    void clip_block(const BlockFrame& f, int visible, int offset) {
        const ComputedStyle& s = *f.style;
        const BoxMetrics& m = f.m;
        int y = f.top + m.border[0];
        int h = visible + m.padding[0] + m.padding[2];
        int x = s.overflow_hidden ? f.x + m.border[3] : -kUnclipped;
        int w = s.overflow_hidden ? f.w - m.border[3] - m.border[1] : 2 * kUnclipped;
        clip_items(dl_.rects, f.rect_mark, dl_.rects.size(), -offset, x, y, w, h);
        clip_items(dl_.texts, f.text_mark, dl_.texts.size(), -offset, x, y, w, h);
        clip_items(dl_.widgets, f.widget_mark, dl_.widgets.size(), -offset, x, y, w, h);
        for (size_t i = f.scroller_mark; i < dl_.scrollers.size(); i++) dl_.scrollers[i].y -= offset;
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
        pending_markers_.push_back(std::move(line_.back()));
        line_.pop_back();
    }

    std::unique_ptr<LayoutEngine> nested(const Node* node, const ComputedStyle& s, const Inline& in,
                                         int width) {
        auto child = std::make_unique<LayoutEngine>(styles_, metrics_, focused_, 0, width, depth_ + 1, images_);
        child->lists_ = lists_;
        child->view_height_ = view_height_;
        child->view_width_ = view_width_;
        child->scroll_offsets_ = scroll_offsets_;
        child->align_ = s.text_align;
        child->center_blocks_ = s.center_blocks;
        child->ellipsis_ = s.text_ellipsis && (s.overflow_hidden || s.overflow_scroll);
        child->visit_children(node, s, in);
        child->flush_line();
        if (s.position != Position::Static) child->settle_anchors(0, child->content_height());
        child->emit_positioned();
        next_layer_ = std::max(next_layer_, child->next_layer_);
        return child;
    }

    int content_height() const { return y_ + pending_space_; }

    struct FlexItem {
        const Node* node = nullptr;
        const ComputedStyle* style = nullptr;
        BoxMetrics m;
        bool boxed = false;
        int extra = 0;
        int base = 0;
        int width = 0;
        int max_w = -1;
        int engine_width = -1;
        std::unique_ptr<LayoutEngine> engine;
        LineBox box;
        int col = 0;
        int span = 1;
        int row = 0;
    };

    static const ComputedStyle& plain_style() {
        static const ComputedStyle plain;
        return plain;
    }

    const ComputedStyle& flex_props(const FlexItem& item) const { return item.style ? *item.style : plain_style(); }

    const ComputedStyle& box_style(const FlexItem& item) const { return item.boxed ? *item.style : plain_style(); }

    void visit_children(const Node* node, const ComputedStyle& s, const Inline& in) {
        if ((s.flex_container || s.grid_container) && depth_ + 2 < kMaxNesting) {
            layout_items(node, s, in);
            return;
        }
        each_child(node, [&](const Node* c) { visit(c, in); });
    }

    std::vector<FlexItem> gather_items(const Node* node, std::vector<const Node*>& positioned) {
        std::vector<FlexItem> items;
        each_child(node, [&](const Node* c) {
            if (c->type == NodeType::Text) {
                bool blank = true;
                for (char ch : c->text) blank = blank && is_space(ch);
                if (!blank) {
                    FlexItem item;
                    item.node = c;
                    items.push_back(std::move(item));
                }
                return;
            }
            if (c->type != NodeType::Element || c->tag == "br") return;
            const ComputedStyle* cs = style_of(c);
            if (!cs || cs->display == DisplayKind::None) return;
            if (cs->position == Position::Absolute || cs->position == Position::Fixed) {
                positioned.push_back(c);
                return;
            }
            FlexItem item;
            item.node = c;
            item.style = cs;
            item.boxed = !is_control(c->tag) && c->tag != "img" && c->tag != "svg" && c->tag != "video" &&
                         c->tag != "audio" && c->tag != "canvas" && c->tag != "iframe";
            items.push_back(std::move(item));
        });
        std::stable_sort(items.begin(), items.end(), [](const FlexItem& a, const FlexItem& b) {
            return (a.style ? a.style->order : 0) < (b.style ? b.style->order : 0);
        });
        return items;
    }

    std::unique_ptr<LayoutEngine> item_engine(const FlexItem& item, const Inline& in, int width) {
        if (item.boxed) {
            Inline child_in = inline_for(item.node, *item.style, in);
            child_in.has_bg = false;
            return nested(item.node, *item.style, child_in, width);
        }
        auto child = std::make_unique<LayoutEngine>(styles_, metrics_, focused_, 0, std::max(width, 1), depth_ + 1,
                                                    images_);
        child->lists_ = lists_;
        child->view_height_ = view_height_;
        child->view_width_ = view_width_;
        child->scroll_offsets_ = scroll_offsets_;
        child->visit(item.node, in);
        child->flush_line();
        child->emit_positioned();
        next_layer_ = std::max(next_layer_, child->next_layer_);
        return child;
    }

    void measure_item(FlexItem& item, int cw) {
        const ComputedStyle& st = box_style(item);
        item.m = item.boxed ? box_metrics(st, cw) : BoxMetrics{};
        item.extra = item.boxed ? item.m.margin[3] + item.m.margin[1] + item.m.horizontal_inner() : 0;
        item.max_w = -1;
        if (item.boxed && !st.max_width.is_auto()) {
            item.max_w = std::max(0, st.max_width.resolve(cw) - (st.border_box ? item.m.horizontal_inner() : 0));
        }
    }

    int explicit_width(const FlexItem& item, int cw) const {
        const ComputedStyle& st = box_style(item);
        if (!item.boxed || st.width.is_auto()) return -1;
        return std::max(0, st.width.resolve(cw) - (st.border_box ? item.m.horizontal_inner() : 0));
    }

    int max_content(FlexItem& item, const Inline& in, int cw) {
        int avail = std::max(1, cw - item.extra);
        if (!item.engine || item.engine_width != avail) {
            item.engine = item_engine(item, in, avail);
            item.engine_width = avail;
        }
        return std::clamp(item.engine->max_right_, 0, avail);
    }

    int min_content(FlexItem& item, const Inline& in) {
        const ComputedStyle& st = box_style(item);
        if (st.overflow_hidden || st.overflow_scroll) return 0;
        std::unique_ptr<LayoutEngine> probe = item_engine(item, in, 1);
        return std::max(0, probe->max_right_);
    }

    void ensure_engine(FlexItem& item, const Inline& in, int width) {
        width = std::max(width, 1);
        bool reuse = item.engine && (item.engine_width == width ||
                                     (!item.engine->needs_relayout_ && item.engine->max_right_ <= width &&
                                      item.engine_width >= width));
        if (!reuse) {
            item.engine = item_engine(item, in, width);
            item.engine_width = width;
        }
        item.width = width;
    }

    int outer_height(const FlexItem& item) const {
        const ComputedStyle& st = box_style(item);
        int natural = item.engine->content_height();
        int min_h = fixed_content_height(st, item.m);
        int h = min_h >= 0 ? std::max(natural, min_h) : natural;
        if (st.overflow_hidden || st.overflow_scroll) h = visible_height(st, item.m, min_h, natural);
        return std::max(0, item.m.margin[0]) + h + item.m.vertical_inner() + std::max(0, item.m.margin[2]);
    }

    int stretch_target(const FlexItem& item, int outer) const {
        return outer - std::max(0, item.m.margin[0]) - std::max(0, item.m.margin[2]) - item.m.vertical_inner();
    }

    void wrap_item(FlexItem& item, int stretch_h) {
        item.box = wrap_child(item.node, box_style(item), item.m, *item.engine, item.width, stretch_h);
    }

    static FlexAlign item_align(const ComputedStyle& container, const ComputedStyle& st) {
        return st.align_self != FlexAlign::Auto ? st.align_self : container.align_items;
    }

    bool stretches(const FlexItem& item, FlexAlign a) const {
        return item.boxed && (a == FlexAlign::Normal || a == FlexAlign::Stretch) && box_style(item).height.is_auto();
    }

    static int align_offset(FlexAlign a, int room) {
        if (room <= 0) return 0;
        if (a == FlexAlign::Center) return room / 2;
        if (a == FlexAlign::End) return room;
        return 0;
    }

    static void justify(FlexAlign j, int free, int count, int& lead, int& between) {
        lead = 0;
        between = 0;
        if (free <= 0 || count <= 0) return;
        switch (j) {
            case FlexAlign::End: lead = free; break;
            case FlexAlign::Center: lead = free / 2; break;
            case FlexAlign::SpaceBetween: between = count > 1 ? free / (count - 1) : 0; break;
            case FlexAlign::SpaceAround:
                between = free / count;
                lead = between / 2;
                break;
            case FlexAlign::SpaceEvenly:
                between = free / (count + 1);
                lead = between;
                break;
            default: break;
        }
    }

    void layout_items(const Node* node, const ComputedStyle& s, const Inline& in) {
        flush_line();
        int cw = std::max(1, right_ - left_);
        std::vector<const Node*> positioned;
        std::vector<FlexItem> items = gather_items(node, positioned);
        BoxMetrics own = box_metrics(s, cw);
        int fixed_h = fixed_content_height(s, own);
        int gap_x = std::max(0, s.column_gap.resolve(cw));
        int gap_y = std::max(0, s.row_gap.resolve(cw));
        int height = 0, used = 0;
        if (s.grid_container) {
            grid_layout(items, s, in, cw, gap_x, gap_y, height, used);
        } else if (s.flex_column) {
            column_layout(items, s, in, cw, fixed_h, gap_y, height, used);
        } else {
            row_layout(items, s, in, cw, fixed_h, gap_x, gap_y, height, used);
        }
        int top = y_ + pending_space_;
        pending_space_ = 0;
        for (FlexItem& item : items) {
            if (!item.engine) continue;
            item.box.box.x += left_;
            item.box.box.y += top;
            if (first_baseline_ < 0) first_baseline_ = item.box.box.y + item.box.ascent;
            emit_box(item.box);
        }
        y_ = top + height;
        cursor_x_ = left_;
        space_pending_ = false;
        max_right_ = std::max(max_right_, left_ + used);
        if (!items.empty()) needs_relayout_ = true;
        for (const Node* p : positioned) visit(p, in);
    }

    void row_layout(std::vector<FlexItem>& items, const ComputedStyle& s, const Inline& in, int cw, int fixed_h,
                    int gap_x, int gap_y, int& height, int& used) {
        for (FlexItem& item : items) {
            measure_item(item, cw);
            const ComputedStyle& st = box_style(item);
            int want = explicit_width(item, cw);
            if (item.boxed && !st.flex_basis.is_auto()) {
                item.base = std::max(0, st.flex_basis.resolve(cw) - (st.border_box ? item.m.horizontal_inner() : 0));
            } else if (want >= 0) {
                item.base = want;
            } else {
                item.base = max_content(item, in, cw);
            }
            if (item.max_w >= 0) item.base = std::min(item.base, item.max_w);
        }
        std::vector<std::pair<size_t, size_t>> lines;
        size_t start = 0;
        int run = 0;
        for (size_t i = 0; i < items.size(); i++) {
            int outer = items[i].base + items[i].extra;
            if (s.flex_wrap && i > start && run + gap_x + outer > cw) {
                lines.push_back({start, i});
                start = i;
                run = 0;
            }
            run += (i > start ? gap_x : 0) + outer;
        }
        if (start < items.size()) lines.push_back({start, items.size()});
        height = 0;
        used = 0;
        for (size_t li = 0; li < lines.size(); li++) {
            size_t from = lines[li].first, to = lines[li].second;
            int count = (int)(to - from);
            int total = gap_x * (count - 1);
            float grow = 0, shrink = 0;
            for (size_t i = from; i < to; i++) {
                total += items[i].base + items[i].extra;
                grow += flex_props(items[i]).flex_grow;
                shrink += flex_props(items[i]).flex_shrink * items[i].base;
            }
            used = std::max(used, total);
            int free = cw - total;
            for (size_t i = from; i < to; i++) {
                FlexItem& item = items[i];
                const ComputedStyle& st = flex_props(item);
                int w = item.base;
                if (free > 0 && grow > 0) {
                    w += (int)(free * st.flex_grow / grow);
                } else if (free < 0 && shrink > 0 && st.flex_shrink > 0) {
                    w -= (int)(-free * st.flex_shrink * item.base / shrink);
                    w = std::max(w, std::min(item.base, min_content(item, in)));
                }
                if (item.max_w >= 0) w = std::min(w, item.max_w);
                ensure_engine(item, in, w);
            }
            int line_h = 0;
            for (size_t i = from; i < to; i++) line_h = std::max(line_h, outer_height(items[i]));
            if (lines.size() == 1 && fixed_h >= 0) line_h = std::max(line_h, fixed_h);
            int content_w = gap_x * (count - 1);
            int autos = 0;
            for (size_t i = from; i < to; i++) {
                FlexItem& item = items[i];
                FlexAlign a = item_align(s, flex_props(item));
                wrap_item(item, stretches(item, a) ? stretch_target(item, line_h) : -1);
                item.box.box.y = height + align_offset(a, line_h - item.box.box.h);
                content_w += item.box.box.w;
                if (item.boxed) autos += item.m.margin_auto[3] + item.m.margin_auto[1];
            }
            int free_after = cw - content_w;
            int lead = 0, between = 0, share = 0;
            if (autos > 0) {
                share = std::max(0, free_after) / autos;
            } else {
                justify(s.justify_content, free_after, count, lead, between);
            }
            int x = lead;
            for (size_t i = from; i < to; i++) {
                FlexItem& item = items[i];
                if (item.boxed && item.m.margin_auto[3]) x += share;
                item.box.box.x = x;
                x += item.box.box.w;
                if (item.boxed && item.m.margin_auto[1]) x += share;
                x += gap_x + between;
                if (s.flex_reverse) item.box.box.x = cw - item.box.box.x - item.box.box.w;
            }
            height += line_h + (li + 1 < lines.size() ? gap_y : 0);
        }
    }

    void column_layout(std::vector<FlexItem>& items, const ComputedStyle& s, const Inline& in, int cw, int fixed_h,
                       int gap_y, int& height, int& used) {
        int total = 0;
        float grow = 0;
        used = 0;
        for (FlexItem& item : items) {
            measure_item(item, cw);
            FlexAlign a = item_align(s, flex_props(item));
            int want = explicit_width(item, cw);
            int avail = std::max(1, cw - item.extra);
            int w = want >= 0 ? want
                    : (item.boxed && (a == FlexAlign::Normal || a == FlexAlign::Stretch)) ? avail
                                                                                         : max_content(item, in, cw);
            if (item.max_w >= 0) w = std::min(w, item.max_w);
            ensure_engine(item, in, w);
            used = std::max(used, item.width + item.extra);
            total += outer_height(item);
            grow += flex_props(item).flex_grow;
        }
        total += gap_y * std::max(0, (int)items.size() - 1);
        int free = fixed_h >= 0 ? fixed_h - total : 0;
        int lead = 0, between = 0;
        if (free > 0 && grow <= 0) justify(s.justify_content, free, (int)items.size(), lead, between);
        int y = lead;
        for (size_t k = 0; k < items.size(); k++) {
            FlexItem& item = items[s.flex_reverse ? items.size() - 1 - k : k];
            const ComputedStyle& st = flex_props(item);
            int outer = outer_height(item);
            int extra_h = free > 0 && grow > 0 ? (int)(free * st.flex_grow / grow) : 0;
            wrap_item(item, extra_h > 0 ? stretch_target(item, outer + extra_h) : -1);
            FlexAlign a = item_align(s, st);
            int room = cw - item.box.box.w;
            item.box.box.x = align_offset(a, room);
            if (item.boxed && item.m.margin_auto[3] && item.m.margin_auto[1]) {
                item.box.box.x = std::max(0, room / 2);
            } else if (item.boxed && item.m.margin_auto[3]) {
                item.box.box.x = std::max(0, room);
            }
            item.box.box.y = y;
            y += item.box.box.h + gap_y + between;
        }
        height = items.empty() ? 0 : y - gap_y - between;
    }

    std::vector<GridTrack> grid_tracks(const ComputedStyle& s, int cw, int gap_x, int count_items) const {
        std::vector<GridTrack> tracks;
        if (s.grid_columns) tracks = s.grid_columns->tracks;
        if (s.grid_columns && s.grid_columns->auto_repeat && !s.grid_columns->repeat.empty()) {
            const std::vector<GridTrack>& rep = s.grid_columns->repeat;
            int fixed = 0;
            for (const GridTrack& t : tracks) fixed += (t.min_auto ? 0 : t.min.resolve(cw)) + gap_x;
            int unit = 0;
            for (const GridTrack& t : rep) {
                int low = t.min_auto ? 0 : t.min.resolve(cw);
                int high = (t.fr > 0 || t.max_auto) ? 0 : t.max.resolve(cw);
                unit += std::max(low, high) + gap_x;
            }
            int count = unit > 0 ? std::max(1, (cw - fixed + gap_x) / unit) : 1;
            if (s.grid_columns->auto_fit && count_items > 0) {
                int per = (int)rep.size();
                count = std::min(count, std::max(1, (count_items + per - 1) / per));
            }
            count = std::min(count, 100);
            std::vector<GridTrack> expanded;
            for (int i = 0; i < count; i++) expanded.insert(expanded.end(), rep.begin(), rep.end());
            size_t at = std::min(s.grid_columns->repeat_at, tracks.size());
            tracks.insert(tracks.begin() + at, expanded.begin(), expanded.end());
        }
        if (tracks.empty()) {
            GridTrack t;
            t.min_auto = t.max_auto = true;
            tracks.push_back(t);
        }
        return tracks;
    }

    void grid_layout(std::vector<FlexItem>& items, const ComputedStyle& s, const Inline& in, int cw, int gap_x,
                     int gap_y, int& height, int& used) {
        std::vector<GridTrack> tracks = grid_tracks(s, cw, gap_x, (int)items.size());
        int cols = (int)tracks.size();
        std::vector<std::vector<bool>> taken;
        auto free_at = [&](int row, int col, int span) {
            if ((int)taken.size() <= row) return true;
            for (int c = col; c < col + span; c++) {
                if (taken[row][c]) return false;
            }
            return true;
        };
        auto take = [&](int row, int col, int span) {
            while ((int)taken.size() <= row) taken.push_back(std::vector<bool>(cols, false));
            for (int c = col; c < col + span; c++) taken[row][c] = true;
        };
        int row = 0, col = 0;
        for (FlexItem& item : items) {
            measure_item(item, cw);
            const ComputedStyle& st = flex_props(item);
            int span = std::clamp(st.grid_column_span, 1, cols);
            int start = 0;
            if (st.grid_column_start != 0) {
                start = st.grid_column_start > 0 ? st.grid_column_start : cols + 2 + st.grid_column_start;
                if (st.grid_column_end != 0) {
                    int end = st.grid_column_end > 0 ? st.grid_column_end : cols + 2 + st.grid_column_end;
                    span = std::clamp(end - start, 1, cols);
                }
            } else if (st.grid_column_end != 0) {
                int end = st.grid_column_end > 0 ? st.grid_column_end : cols + 2 + st.grid_column_end;
                start = std::max(1, end - span);
            }
            if (start > 0) {
                int c = std::clamp(start - 1, 0, cols - span);
                if (c < col) row++;
                while (!free_at(row, c, span)) row++;
                col = c;
            } else {
                for (;;) {
                    if (col + span > cols) {
                        row++;
                        col = 0;
                    }
                    if (free_at(row, col, span)) break;
                    col++;
                }
            }
            take(row, col, span);
            item.row = row;
            item.col = col;
            item.span = span;
            col += span;
        }

        std::vector<int> size(cols, 0);
        std::vector<bool> flexible(cols, false);
        float fr_total = 0;
        int fixed_total = gap_x * (cols - 1);
        for (int c = 0; c < cols; c++) {
            const GridTrack& t = tracks[c];
            int low = t.min_auto ? 0 : std::max(0, t.min.resolve(cw));
            if (t.fr > 0) {
                flexible[c] = true;
                fr_total += t.fr;
                size[c] = low;
                continue;
            }
            if (t.max_auto) {
                for (FlexItem& item : items) {
                    if (item.col != c || item.span != 1) continue;
                    int want = explicit_width(item, cw);
                    size[c] = std::max(size[c], (want >= 0 ? want : max_content(item, in, cw)) + item.extra);
                }
                size[c] = std::max(size[c], low);
            } else {
                size[c] = std::max(low, t.max.resolve(cw));
            }
            fixed_total += size[c];
        }
        int room = cw - fixed_total;
        if (fr_total > 0) {
            for (int c = 0; c < cols; c++) {
                if (flexible[c]) size[c] = std::max(size[c], (int)(std::max(0, room) * tracks[c].fr / fr_total));
            }
        } else if (room > 0) {
            int autos = 0;
            for (int c = 0; c < cols; c++) autos += tracks[c].max_auto ? 1 : 0;
            for (int c = 0; c < cols; c++) {
                if (tracks[c].max_auto && autos > 0) size[c] += room / autos;
            }
        } else if (room < 0) {
            int auto_sum = 0;
            for (int c = 0; c < cols; c++) auto_sum += tracks[c].max_auto ? size[c] : 0;
            if (auto_sum > 0) {
                int keep = std::max(0, auto_sum + room);
                for (int c = 0; c < cols; c++) {
                    if (tracks[c].max_auto) size[c] = (int)((long long)size[c] * keep / auto_sum);
                }
            }
        }

        std::vector<int> offset(cols + 1, 0);
        for (int c = 0; c < cols; c++) offset[c + 1] = offset[c] + size[c] + gap_x;
        used = std::max(0, offset[cols] - gap_x);
        int rows = 0;
        for (FlexItem& item : items) {
            int cell = offset[item.col + item.span] - offset[item.col] - gap_x;
            int want = explicit_width(item, cw);
            int w = want >= 0 ? want : std::max(1, cell - item.extra);
            if (item.max_w >= 0) w = std::min(w, item.max_w);
            ensure_engine(item, in, w);
            rows = std::max(rows, item.row + 1);
        }
        std::vector<int> row_h(rows, 0);
        for (FlexItem& item : items) row_h[item.row] = std::max(row_h[item.row], outer_height(item));
        std::vector<int> row_top(rows + 1, 0);
        for (int r = 0; r < rows; r++) row_top[r + 1] = row_top[r] + row_h[r] + gap_y;
        for (FlexItem& item : items) {
            FlexAlign a = item_align(s, flex_props(item));
            int h = row_h[item.row];
            wrap_item(item, stretches(item, a) ? stretch_target(item, h) : -1);
            int cell = offset[item.col + item.span] - offset[item.col] - gap_x;
            item.box.box.x = offset[item.col];
            if (item.boxed && item.m.margin_auto[3] && item.m.margin_auto[1]) {
                item.box.box.x += std::max(0, (cell - item.box.box.w) / 2);
            }
            item.box.box.y = row_top[item.row] + align_offset(a, h - item.box.box.h);
        }
        height = rows > 0 ? row_top[rows] - gap_y : 0;
    }
    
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

        LineBox b = wrap_child(node, s, m, *child, width);
        b.float_right = s.floating && s.float_right;
        int dx = 0, dy = 0;
        relative_offset(s, cw, dx, dy);
        shift_items(dx, dy, b.rects, 0, b.texts, 0, b.widgets, 0);

        b.box.x = cursor_x_ + lead;
        cursor_x_ = b.box.x + b.box.w;
        space_pending_ = false;
        boxes_.push_back(std::move(b));
    }

    LineBox wrap_child(const Node* node, const ComputedStyle& s, const BoxMetrics& m, LayoutEngine& child,
                       int width, int stretch_h = -1) {
        int natural = child.content_height();
        int min_h = fixed_content_height(s, m);
        int content_h = min_h >= 0 ? std::max(natural, min_h) : natural;
        bool clips = s.overflow_hidden || s.overflow_scroll;
        int extent = 0, offset = 0;
        if (clips) {
            content_h = visible_height(s, m, min_h, natural);
            extent = std::max(0, natural - content_h);
            if (s.overflow_scroll && extent > 0) offset = std::clamp(scroll_offset(node), 0, extent);
        }
        if (stretch_h > content_h) {
            content_h = stretch_h;
            extent = std::max(0, natural - content_h);
            offset = std::min(offset, extent);
        }
        for (auto& entry : child.fixed_) fixed_.push_back(std::move(entry));
        child.fixed_.clear();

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
        b.ascent = child.first_baseline_ >= 0 ? cy + child.first_baseline_ : b.box.h;

        paint_background(node, s, ox, mt, box_w, box_h, true, b.rects, b.rects.size());
        size_t r0 = b.rects.size();
        for (RectCmd r : child.dl_.rects) {
            r.x += cx;
            r.y += cy;
            r.tile_x += cx;
            r.tile_y += cy;
            b.rects.push_back(r);
        }

        size_t r1 = b.rects.size();
        border_rects(s, m, ox, mt, box_w, box_h, b.rects, node);
        for (TextRun& t : child.dl_.texts) {
            t.x += cx;
            t.y += cy;
            b.texts.push_back(std::move(t));
        }
        for (WidgetBox w : child.dl_.widgets) {
            w.x += cx;
            w.y += cy;
            b.widgets.push_back(w);
        }
        for (ScrollBox sb : child.dl_.scrollers) {
            sb.x += cx;
            sb.y += cy - offset;
            b.scrollers.push_back(sb);
        }
        if (clips) {
            int px = s.overflow_hidden ? ox + m.border[3] : -kUnclipped;
            int pw = s.overflow_hidden ? box_w - m.border[3] - m.border[1] : 2 * kUnclipped;
            int py = mt + m.border[0];
            int ph = content_h + m.padding[0] + m.padding[2];
            clip_items(b.rects, r0, r1, -offset, px, py, pw, ph);
            clip_items(b.texts, 0, b.texts.size(), -offset, px, py, pw, ph);
            clip_items(b.widgets, 0, b.widgets.size(), -offset, px, py, pw, ph);
            if (s.overflow_scroll && extent > 0) {
                scrollbar(ox + m.border[3], py, box_w - m.border[3] - m.border[1], ph, extent, offset, node,
                          b.rects, b.scrollers);
            }
        }
        b.rects.push_back(box_marker(ox, mt, box_w, box_h, node));
        apply_effects(s, ox, mt, box_w, box_h, b.rects, 0, b.texts, 0, b.widgets, 0);
        return b;
    }

    static void relative_offset(const ComputedStyle& s, int cw, int& dx, int& dy) {
        dx = dy = 0;
        if (s.position != Position::Relative) return;
        if (!s.left_len.is_auto()) {
            dx = s.left_len.resolve(cw);
        } else if (!s.right_len.is_auto()) {
            dx = -s.right_len.resolve(cw);
        }
        if (!s.top_len.is_auto()) {
            dy = s.top_len.resolve(0);
        } else if (!s.bottom_len.is_auto()) {
            dy = -s.bottom_len.resolve(0);
        }
    }

    static void shift_items(int dx, int dy, std::vector<RectCmd>& rects, size_t r0, std::vector<TextRun>& texts,
                            size_t t0, std::vector<WidgetBox>& widgets, size_t w0) {
        if (dx == 0 && dy == 0) return;
        for (size_t i = r0; i < rects.size(); i++) {
            rects[i].x += dx;
            rects[i].y += dy;
            rects[i].tile_x += dx;
            rects[i].tile_y += dy;
        }
        for (size_t i = t0; i < texts.size(); i++) {
            texts[i].x += dx;
            texts[i].y += dy;
        }
        for (size_t i = w0; i < widgets.size(); i++) {
            widgets[i].x += dx;
            widgets[i].y += dy;
        }
    }

    void layout_positioned(const Node* node, const ComputedStyle& s, const Inline& parent) {
        if (alpha_ <= 0) return;
        bool fixed = s.position == Position::Fixed;
        int cb_left = fixed ? 0 : pos_left_;
        int cb_right = fixed ? (view_width_ > 0 ? view_width_ : view_right_) : pos_right_;
        int cb_top = fixed ? 0 : pos_top_;
        int cw = std::max(1, cb_right - cb_left);
        BoxMetrics m = box_metrics(s, cw);
        int inner = m.horizontal_inner();
        int outer = m.margin[3] + m.margin[1] + inner;
        bool has_l = !s.left_len.is_auto();
        bool has_r = !s.right_len.is_auto();
        int l = s.left_len.resolve(cw);
        int r = s.right_len.resolve(cw);

        int want = -1;
        if (!s.width.is_auto()) {
            want = s.width.resolve(cw) - (s.border_box ? inner : 0);
        } else if (has_l && has_r) {
            want = cw - l - r - outer;
        }
        int width = want >= 0 ? want : cw - (has_l ? l : 0) - (has_r ? r : 0) - outer;
        if (!s.max_width.is_auto()) width = std::min(width, s.max_width.resolve(cw) - (s.border_box ? inner : 0));
        width = std::max(width, 1);

        Inline in = inline_for(node, s, parent);
        in.alpha = parent.alpha;
        in.has_bg = false;
        std::unique_ptr<LayoutEngine> child = nested(node, s, in, width);
        if (want < 0) {
            int used = std::clamp(child->max_right_, 0, width);
            if (used < width && child->needs_relayout_) child = nested(node, s, in, used);
            width = used;
        }

        LineBox b = wrap_child(node, s, m, *child, width);
        place_positioned(std::move(b), s, m, width + inner, fixed, cb_left, cb_right, cb_top, cw);
    }

    void layout_positioned_replaced(const Node* node, const ComputedStyle& s, const Inline& parent) {
        if (alpha_ <= 0) return;
        bool fixed = s.position == Position::Fixed;
        int cb_left = fixed ? 0 : pos_left_;
        int cb_right = fixed ? (view_width_ > 0 ? view_width_ : view_right_) : pos_right_;
        int cb_top = fixed ? 0 : pos_top_;
        int cw = std::max(1, cb_right - cb_left);
        auto child = std::make_unique<LayoutEngine>(styles_, metrics_, focused_, 0, cw, depth_ + 1, images_);
        child->lists_ = lists_;
        child->view_height_ = view_height_;
        child->view_width_ = view_width_;
        child->scroll_offsets_ = scroll_offsets_;
        child->positioned_child_ = true;
        child->visit(node, parent);
        child->flush_line();
        child->emit_positioned();
        next_layer_ = std::max(next_layer_, child->next_layer_);
        int width = std::clamp(child->max_right_, 1, cw);
        LineBox b = wrap_child(node, plain_style(), BoxMetrics{}, *child, width);
        place_positioned(std::move(b), s, BoxMetrics{}, width, fixed, cb_left, cb_right, cb_top, cw);
    }

    void place_positioned(LineBox b, const ComputedStyle& s, const BoxMetrics& m, int border_w, bool fixed,
                          int cb_left, int cb_right, int cb_top, int cw) {
        bool has_l = !s.left_len.is_auto();
        bool has_r = !s.right_len.is_auto();
        int l = s.left_len.resolve(cw);
        int r = s.right_len.resolve(cw);
        int static_x = s.display == DisplayKind::Inline ? cursor_x_ : left_;
        if (has_l && has_r && !s.width.is_auto() && m.margin_auto[3] && m.margin_auto[1]) {
            b.box.x = cb_left + l + std::max(0, (cw - l - r - border_w) / 2);
        } else if (has_l) {
            b.box.x = cb_left + l;
        } else if (has_r) {
            b.box.x = cb_right - r - b.box.w;
        } else {
            b.box.x = static_x;
        }
        b.box.y = s.top_len.is_auto() ? y_ + pending_space_ : cb_top + s.top_len.resolve(0);
        bool from_bottom = s.top_len.is_auto() && !s.bottom_len.is_auto();
        if (from_bottom && fixed && view_height_ > 0) {
            b.box.y = view_height_ - s.bottom_len.resolve(view_height_) - b.box.h;
        }

        if (alpha_ < 1) {
            for (RectCmd& rc : b.rects) rc.alpha = (uint8_t)std::lround(rc.alpha * alpha_);
            for (TextRun& t : b.texts) t.alpha = (uint8_t)std::lround(t.alpha * alpha_);
        }
        if (fixed) {
            mark_fixed(b);
            fixed_.emplace_back(s.z_index, std::move(b));
            return;
        }
        if (s.z_index < 0) {
            emit_box(b);
        } else {
            if (from_bottom && !fixed) anchors_.push_back(Anchor{positioned_.size(), pos_frame_, cb_top, s.bottom_len});
            positioned_.emplace_back(s.z_index, std::move(b));
        }
    }

    int emit_positioned() {
        std::stable_sort(positioned_.begin(), positioned_.end(),
                         [](const auto& a, const auto& b) { return a.first < b.first; });
        int bottom = 0;
        for (auto& entry : positioned_) {
            LineBox& b = entry.second;
            int inner = 0;
            for (const RectCmd& r : b.rects) inner = std::max(inner, r.layer);
            for (const TextRun& t : b.texts) inner = std::max(inner, t.layer);
            for (RectCmd& r : b.rects) r.layer += next_layer_;
            for (TextRun& t : b.texts) t.layer += next_layer_;
            next_layer_ += inner + 1;
            bottom = std::max(bottom, b.box.y + b.box.h);
            emit_box(b);
        }
        positioned_.clear();
        anchors_.clear();
        return bottom;
    }

    static void mark_fixed(LineBox& b) {
        b.box.fixed = true;
        for (RectCmd& r : b.rects) r.fixed = true;
        for (TextRun& t : b.texts) t.fixed = true;
        for (WidgetBox& w : b.widgets) w.fixed = true;
        for (ScrollBox& sb : b.scrollers) sb.fixed = true;
    }

    void emit_fixed() {
        std::stable_sort(fixed_.begin(), fixed_.end(),
                         [](const auto& a, const auto& b) { return a.first < b.first; });
        for (auto& entry : fixed_) {
            LineBox& b = entry.second;
            int inner = 0;
            for (const RectCmd& r : b.rects) inner = std::max(inner, r.layer);
            for (const TextRun& t : b.texts) inner = std::max(inner, t.layer);
            for (RectCmd& r : b.rects) r.layer += next_layer_;
            for (TextRun& t : b.texts) t.layer += next_layer_;
            next_layer_ += inner + 1;
            emit_box(b);
        }
        fixed_.clear();
    }

    void settle_anchors(int frame, int bottom_edge) {
        for (size_t i = 0; i < anchors_.size();) {
            const Anchor& a = anchors_[i];
            if (a.frame != frame || a.index >= positioned_.size()) {
                i++;
                continue;
            }
            LineBox& b = positioned_[a.index].second;
            b.box.y = bottom_edge - a.bottom.resolve(std::max(0, bottom_edge - a.top)) - b.box.h;
            anchors_.erase(anchors_.begin() + (long)i);
        }
    }

    void paint_background(const Node* node, const ComputedStyle& s, int x, int y, int w, int h, bool color,
                          std::vector<RectCmd>& out, size_t at) const {
        if (!s.visible || w <= 0 || h <= 0) return;
        std::vector<RectCmd> layers;
        Radii radii = resolve_radii(s, w, h);
        if (s.shadows) {
            for (auto it = s.shadows->rbegin(); it != s.shadows->rend(); ++it) {
                if (!it->inset) layers.push_back(shadow_rect(*it, x, y, w, h, radii, node));
            }
        }
        if (color && s.has_background) {
            RectCmd bg = make_rect(x, y, w, h, s.background, node);
            round_rect(bg, radii);
            layers.push_back(bg);
        }
        RectCmd shade;
        bool shaded = s.gradient && s.gradient->stops.size() >= 2;
        if (shaded) {
            shade = make_rect(x, y, w, h, 0, node);
            shade.gradient = s.gradient;
            round_rect(shade, radii);
            if (!s.gradient_on_top) layers.push_back(shade);
        }
        RectCmd picture;
        if (background_image_rect(node, s, x, y, w, h, picture)) {
            round_rect(picture, radii);
            layers.push_back(picture);
        }
        if (shaded && s.gradient_on_top) layers.push_back(shade);
        if (s.shadows) {
            int bt = std::max(0, s.border_width[0]);
            int br = std::max(0, s.border_width[1]);
            int bb = std::max(0, s.border_width[2]);
            int bl = std::max(0, s.border_width[3]);
            Radii inner = inset_radii(radii, bt, br, bb, bl);
            int iw = w - bl - br;
            int ih = h - bt - bb;
            if (iw > 0 && ih > 0) {
                for (auto it = s.shadows->rbegin(); it != s.shadows->rend(); ++it) {
                    if (it->inset) layers.push_back(shadow_rect(*it, x + bl, y + bt, iw, ih, inner, node));
                }
            }
        }
        out.insert(out.begin() + (long)std::min(at, out.size()), layers.begin(), layers.end());
    }

    bool background_image_rect(const Node* node, const ComputedStyle& s, int x, int y, int w, int h,
                               RectCmd& out) const {
        if (!s.visible || s.background_image.url.empty() || !images_ || w <= 0 || h <= 0) return false;
        auto it = images_->find(node);
        if (it == images_->end()) return false;
        const ImageRef& ref = it->second.background;
        if (!ref.ready || ref.width <= 0 || ref.height <= 0) return false;

        const BackgroundImage& bg = s.background_image;
        double iw = ref.width;
        double ih = ref.height;
        double tw = iw;
        double th = ih;
        switch (bg.size) {
            case BackgroundSize::Cover: {
                double k = std::max(w / iw, h / ih);
                tw = iw * k;
                th = ih * k;
                break;
            }
            case BackgroundSize::Contain: {
                double k = std::min(w / iw, h / ih);
                tw = iw * k;
                th = ih * k;
                break;
            }
            case BackgroundSize::Explicit: {
                bool auto_w = bg.size_w.is_auto();
                bool auto_h = bg.size_h.is_auto();
                if (!auto_w) tw = bg.size_w.resolve(w);
                if (!auto_h) th = bg.size_h.resolve(h);
                if (!auto_w && auto_h) th = tw * ih / iw;
                if (auto_w && !auto_h) tw = th * iw / ih;
                break;
            }
            case BackgroundSize::Auto:
                break;
        }
        int tile_w = std::max(1, (int)std::lround(tw));
        int tile_h = std::max(1, (int)std::lround(th));

        out = make_rect(x, y, w, h, 0, node);
        out.image = ref.id;
        out.tile_w = tile_w;
        out.tile_h = tile_h;
        out.tile_x = x + bg.position_x.resolve(w - tile_w);
        out.tile_y = y + bg.position_y.resolve(h - tile_h);
        out.repeat_x = bg.repeat_x;
        out.repeat_y = bg.repeat_y;
        return true;
    }

    void layout_replaced(const Node* node, const ComputedStyle& s, const Inline& in) {
        bool svg = node->tag == "svg";
        if (svg && (s.position == Position::Absolute || s.position == Position::Fixed)) return;

        ImageRef ref;
        int media = -1;
        int media_w = 0;
        int media_h = 0;
        if (images_) {
            auto it = images_->find(node);
            if (it != images_->end()) {
                ref = it->second.content;
                media = it->second.media;
                media_w = it->second.media_w;
                media_h = it->second.media_h;
            }
        }
        bool video = node->tag == "video";
        bool audio = node->tag == "audio";

        int cw = right_ - left_;
        BoxMetrics m = box_metrics(s, cw);
        int inner_w = m.horizontal_inner();
        int inner_h = m.vertical_inner();

        int aw = attr_px(node, "width");
        int ah = attr_px(node, "height");
        double vb_w = 0, vb_h = 0;
        bool has_view_box = svg && view_box(node, vb_w, vb_h);

        double ratio = 0;
        if (video && media_w > 0 && media_h > 0) {
            ratio = (double)media_w / media_h;
        } else if (ref.ready && ref.width > 0 && ref.height > 0) {
            ratio = (double)ref.width / ref.height;
        } else if (aw > 0 && ah > 0) {
            ratio = (double)aw / ah;
        } else if (has_view_box) {
            ratio = vb_w / vb_h;
        }
        if (video && ratio <= 0) ratio = 2.0;

        int w = -1;
        int h = -1;
        bool css_h = false;
        if (!s.width.is_auto()) w = std::max(0, s.width.resolve(cw) - (s.border_box ? inner_w : 0));
        if (!s.height.is_auto() && s.height.is_fixed()) {
            h = std::max(0, s.height.resolve(0) - (s.border_box ? inner_h : 0));
            css_h = true;
        }
        bool css_w = w >= 0;
        if (w < 0 && aw > 0 && !(css_h && ratio > 0)) w = aw;
        if (h < 0 && ah > 0 && !(css_w && ratio > 0)) h = ah;

        if (audio) {
            if (w < 0) w = 300;
            if (h < 0) h = 54;
        }
        if (w < 0 && h < 0) {
            if (video && media_w > 0 && media_h > 0) {
                w = media_w;
                h = media_h;
            } else if (ref.ready) {
                w = ref.width;
                h = ref.height;
            } else if (has_view_box) {
                w = (int)std::lround(vb_w);
                h = (int)std::lround(vb_h);
            } else if (svg || video || node->tag == "canvas") {
                w = 300;
                h = 150;
            }
        } else if (w < 0) {
            w = ratio > 0 ? (int)std::lround(h * ratio) : (ref.ready ? ref.width : h);
        } else if (h < 0) {
            h = ratio > 0 ? (int)std::lround(w / ratio) : (ref.ready ? ref.height : w);
        }

        if (w < 0 || h < 0) {
            if (ref.failed && s.visible) {
                std::string alt = collapse_spaces(node->attr("alt"));
                if (!alt.empty()) layout_words(alt, inline_for(node, s, in));
            }
            return;
        }

        if (!s.max_width.is_auto()) {
            int max_w = s.max_width.resolve(cw) - (s.border_box ? inner_w : 0);
            if (max_w >= 0 && w > max_w) {
                if (!css_h && ratio > 0) h = (int)std::lround(max_w / ratio);
                w = max_w;
            }
        }
        w = std::clamp(w, 0, 20000);
        h = std::clamp(h, 0, 20000);

        int box_w = w + inner_w;
        int box_h = h + inner_h;
        int mt = std::max(0, m.margin[0]);
        int mb = std::max(0, m.margin[2]);
        int ox = m.margin[3];
        int cx = ox + m.border[3] + m.padding[3];
        int cy = mt + m.border[0] + m.padding[0];

        LineBox b;
        b.widget = false;
        b.box.node = node;
        b.box.w = std::max(0, m.margin[3] + box_w + m.margin[1]);
        b.box.h = mt + box_h + mb;
        b.ascent = mt + box_h;

        if (s.visible) {
            paint_background(node, s, ox, mt, box_w, box_h, true, b.rects, b.rects.size());
            if ((video || audio) && w > 0 && h > 0) {
                RectCmd player = make_rect(cx, cy, w, h, 0, node);
                player.video = media;
                if (video && ref.ready) {
                    player.image = ref.id;
                    fit_image(ObjectFit::Contain, ref.width, ref.height, cx, cy, w, h, player);
                } else if (media < 0) {
                    player.alpha = 0;
                }
                b.rects.push_back(player);
            } else if (ref.ready && w > 0 && h > 0) {
                RectCmd img = make_rect(cx, cy, w, h, 0, node);
                img.image = ref.id;
                ObjectFit fit = s.object_fit;
                if (svg && fit == ObjectFit::Fill) fit = ObjectFit::Contain;
                fit_image(fit, ref.width, ref.height, cx, cy, w, h, img);
                if (s.rounded) {
                    round_rect(img, inset_radii(resolve_radii(s, box_w, box_h), m.border[0] + m.padding[0],
                                                m.border[1] + m.padding[1], m.border[2] + m.padding[2],
                                                m.border[3] + m.padding[3]));
                }
                b.rects.push_back(img);
            } else if (ref.failed && !svg && w > 1 && h > 1) {
                const uint32_t edge = 0xC0C0C0;
                b.rects.push_back(make_rect(cx, cy, w, 1, edge, node));
                b.rects.push_back(make_rect(cx, cy + h - 1, w, 1, edge, node));
                b.rects.push_back(make_rect(cx, cy, 1, h, edge, node));
                b.rects.push_back(make_rect(cx + w - 1, cy, 1, h, edge, node));
            } else if (w > 0 && h > 0) {
                RectCmd hit = make_rect(cx, cy, w, h, 0, node);
                hit.alpha = 0;
                b.rects.push_back(hit);
            }
            border_rects(s, m, ox, mt, box_w, box_h, b.rects, node);
            if (in.alpha < 1) {
                for (RectCmd& r : b.rects) r.alpha = (uint8_t)std::lround(r.alpha * in.alpha);
            }
        }
        b.rects.push_back(box_marker(ox, mt, box_w, box_h, node));
        apply_effects(s, ox, mt, box_w, box_h, b.rects, 0, b.texts, 0, b.widgets, 0);

        if (s.display == DisplayKind::Block || s.display == DisplayKind::ListItem) {
            flush_line();
            int offset = 0;
            if ((m.margin_auto[3] && m.margin_auto[1]) || center_blocks_) {
                offset = std::max(0, (cw - box_w) / 2) - ox;
            } else if (m.margin_auto[3]) {
                offset = std::max(0, cw - box_w - std::max(0, m.margin[1])) - ox;
            }
            if (offset != 0) needs_relayout_ = true;
            TextAlign saved = align_;
            align_ = TextAlign::Left;
            b.box.x = left_ + offset;
            cursor_x_ = b.box.x + b.box.w;
            boxes_.push_back(std::move(b));
            flush_line();
            align_ = saved;
            return;
        }

        b.float_right = s.floating && s.float_right;
        bool has_content = line_has_content();
        int space = (space_pending_ && has_content) ? metrics_.measure(" ", in.font) : 0;
        if (has_content && cursor_x_ + space + b.box.w > right_) {
            flush_line();
            space = 0;
        }
        b.box.x = cursor_x_ + space;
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
        int w = metrics_.measure(word, in.font);
        if (in.break_words && w > right_ - left_ && word.size() > 1) {
            break_word(word, in);
            return;
        }
        place_word(word, w, in);
    }

    void break_word(const std::string& word, const Inline& in) {
        size_t i = 0;
        while (i < word.size()) {
            int space = (space_pending_ && line_has_content()) ? metrics_.measure(" ", in.font) : 0;
            int room = right_ - cursor_x_ - space;
            size_t end = i;
            int w = 0;
            while (end < word.size()) {
                size_t next = end + 1;
                while (next < word.size() && ((unsigned char)word[next] & 0xC0) == 0x80) next++;
                int next_w = metrics_.measure(word.substr(i, next - i), in.font);
                if (next_w > room && end > i) break;
                w = next_w;
                end = next;
            }
            if (w > room && line_has_content()) {
                flush_line();
                continue;
            }
            place_word(word.substr(i, end - i), w, in);
            i = end;
            if (i < word.size()) flush_line();
        }
    }

    void place_word(const std::string& word, int w, const Inline& in) {
        bool line_has_words = line_has_content();
        int space = (space_pending_ && line_has_words) ? metrics_.measure(" ", in.font) : 0;
        if (line_has_words && !in.nowrap && cursor_x_ + space + w > right_) {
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
        return run.font == in.font && run.line_h == in.line_h && run.shift == in.shift &&
               run.color == in.color && run.underline == in.underline && run.href == in.href &&
               run.hidden == !in.visible && run.has_background == in.has_bg &&
               run.node == in.element && run.alpha == to_alpha(in.alpha) &&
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

    void layout_control(const Node* node, const ComputedStyle& s, const Inline& parent) {
        const std::string& tag = node->tag;
        std::string type = to_lower(node->attr("type"));
        if (tag == "input" && type == "hidden") return;
        if (s.opacity_zero) return;
        bool is_toggle = tag == "input" && (type == "checkbox" || type == "radio");
        bool styled = s.appearance_none || (s.author_box && !is_toggle);
        if (tag == "button" && (styled || has_graphic(node))) {
            layout_rich_button(node, s, parent, styled);
            return;
        }
        if (styled) {
            place_control(s, styled_control(node, s, type));
            return;
        }

        int css_w = -1;
        if (!s.width.is_auto()) {
            css_w = std::clamp(s.width.resolve(right_ - left_), 40, max_widget_width());
        }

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

        if (is_toggle) {
            place_box(toggle(node, type == "radio"));
            return;
        }
        if (type == "submit" || type == "reset" || type == "button" || type == "image" ||
            type == "file") {
            place_box(button(node, button_label(node, type)));
            return;
        }
        place_box(text_field(node, type == "password", css_w));
    }

    static std::string button_label(const Node* node, const std::string& type) {
        if (node->attrs.count("value")) return node->attr("value");
        if (type == "submit") return "Submit";
        if (type == "reset") return "Reset";
        if (type == "file") return "Choose file";
        if (type == "image") return node->attr("alt").empty() ? "Submit" : node->attr("alt");
        return "";
    }

    static bool has_graphic(const Node* node) {
        for (const auto& child : node->children) {
            const Node* c = child.get();
            if (c->type != NodeType::Element) continue;
            if (c->tag == "img" || c->tag == "svg" || c->tag == "video" || c->tag == "canvas" || has_graphic(c)) return true;
        }
        return false;
    }

    static FontKey control_font(const ComputedStyle& s) {
        FontKey font;
        font.px = std::clamp(s.font_px, 8, 72);
        font.bold = s.bold;
        font.italic = s.italic;
        font.mono = s.mono;
        font.family = s.font_family;
        font.weight = s.font_weight;
        return font;
    }

    std::string fit_text(const std::string& text, int max_w, const FontKey& font, bool keep_end) {
        std::string s = text;
        while (!s.empty() && metrics_.measure(s, font) > max_w) {
            if (keep_end) {
                s.erase(0, next_char(s, 0));
            } else {
                s.erase(prev_char(s, s.size()));
            }
        }
        return s;
    }

    void add_text(LineBox& b, const std::string& text, int x, int y, const FontKey& font, uint32_t color) {
        if (text.empty()) return;
        TextRun run;
        run.x = x;
        run.y = y;
        run.w = metrics_.measure(text, font);
        run.h = metrics_.line_height(font);
        run.text = text;
        run.font = font;
        run.color = color;
        b.texts.push_back(std::move(run));
    }

    LineBox styled_control(const Node* node, const ComputedStyle& s, const std::string& type) {
        const std::string& tag = node->tag;
        int cw = right_ - left_;
        BoxMetrics m = box_metrics(s, cw);
        FontKey font = control_font(s);
        int lh = metrics_.line_height(font);
        bool focused = node == focused_;

        WidgetKind kind = WidgetKind::TextField;
        std::string text;
        int rows = 1;
        if (tag == "textarea") {
            kind = WidgetKind::TextArea;
            text = control_value(node);
            rows = std::atoi(node->attr("rows").c_str());
            if (rows <= 0) rows = 2;
            rows = std::min(rows, 30);
        } else if (tag == "select") {
            kind = WidgetKind::Select;
            const Node* chosen = selected_option(node);
            text = chosen ? collapse_spaces(text_content(chosen)) : "";
        } else if (tag == "button") {
            kind = WidgetKind::Button;
            text = collapse_spaces(text_content(node));
        } else if (type == "checkbox" || type == "radio") {
            kind = type == "radio" ? WidgetKind::Radio : WidgetKind::Checkbox;
        } else if (type == "submit" || type == "reset" || type == "button" || type == "image" || type == "file") {
            kind = WidgetKind::Button;
            text = button_label(node, type);
        } else {
            text = node->attr("value");
            if (type == "password") {
                std::string dots;
                for (size_t i = 0; i < text.size(); i = next_char(text, i)) dots += kBullet;
                text = dots;
            }
        }
        bool typing = kind == WidgetKind::TextField || kind == WidgetKind::TextArea;
        bool is_toggle = kind == WidgetKind::Checkbox || kind == WidgetKind::Radio;
        bool placeholder = false;
        if (typing && text.empty() && !focused) {
            text = node->attr("placeholder");
            placeholder = true;
        }
        if (s.text_hidden) text.clear();
        bool arrow = kind == WidgetKind::Select && !s.appearance_none;

        int inner = m.horizontal_inner();
        int content_w = 0;
        if (!s.width.is_auto()) {
            content_w = s.width.resolve(cw) - (s.border_box ? inner : 0);
        } else if (is_toggle) {
            content_w = kToggleSize;
        } else if (kind == WidgetKind::Button) {
            content_w = text.empty() ? 0 : metrics_.measure(text, font);
        } else if (kind == WidgetKind::Select) {
            for (const Node* option : select_options(node)) {
                content_w = std::max(content_w, metrics_.measure(collapse_spaces(text_content(option)), font));
            }
            if (arrow) content_w += kSelectArrowArea;
        } else {
            int chars = std::atoi(node->attr(kind == WidgetKind::TextArea ? "cols" : "size").c_str());
            if (chars <= 0) chars = 20;
            content_w = chars * metrics_.measure("0", font);
        }
        if (!s.max_width.is_auto()) {
            content_w = std::min(content_w, s.max_width.resolve(cw) - (s.border_box ? inner : 0));
        }
        content_w = std::clamp(content_w, 0, std::max(0, cw - inner));

        int vinner = m.vertical_inner();
        int content_h = 0;
        if (s.height.is_fixed()) {
            content_h = s.height.resolve(0) - (s.border_box ? vinner : 0);
        } else if (is_toggle) {
            content_h = kToggleSize;
        } else {
            content_h = (kind == WidgetKind::TextArea ? rows : 1) * lh;
        }
        content_h = std::clamp(content_h, 0, kMaxMinHeight);

        int box_w = content_w + inner;
        int box_h = content_h + vinner;
        int mt = std::max(0, m.margin[0]);
        int mb = std::max(0, m.margin[2]);
        int ox = m.margin[3];
        int cx = ox + m.border[3] + m.padding[3];
        int cy = mt + m.border[0] + m.padding[0];

        LineBox b;
        b.widget = false;
        b.box.node = node;
        b.box.kind = kind;
        b.box.w = std::max(0, m.margin[3] + box_w + m.margin[1]);
        b.box.h = mt + box_h + mb;

        paint_background(node, s, ox, mt, box_w, box_h, true, b.rects, b.rects.size());
        border_rects(s, m, ox, mt, box_w, box_h, b.rects, node);
        
        uint32_t color = placeholder ? kPlaceholder : s.color;
        int baseline = cy + content_h;
        if (kind == WidgetKind::TextArea) {
            std::vector<std::string> lines = split_lines(text);
            size_t first = 0;
            if (focused && lines.size() > (size_t)rows) first = lines.size() - rows;
            for (size_t i = first; i < lines.size() && i < first + rows; i++) {
                bool last = i + 1 == lines.size();
                int y = cy + (int)(i - first) * lh;
                std::string shown = fit_text(lines[i], content_w - 2, font, focused && last);
                add_text(b, shown, cx, y, font, color);
                if (focused && last) {
                    int caret_x = cx + (shown.empty() ? 0 : metrics_.measure(shown, font));
                    b.rects.push_back(make_rect(caret_x, y, 1, lh, s.color));
                }
            }
            baseline = cy + metrics_.ascent(font);
        } else if (!is_toggle) {
            int ty = cy + (content_h - lh) / 2;
            int room = content_w - (arrow ? kSelectArrowArea : 0) - (focused ? 2 : 0);
            std::string shown = fit_text(text, room, font, focused && !placeholder);
            int tw = shown.empty() ? 0 : metrics_.measure(shown, font);
            int tx = kind == WidgetKind::Button ? cx + (content_w - tw) / 2 : cx;
            add_text(b, shown, tx, ty, font, color);
            if (focused && typing) b.rects.push_back(make_rect(placeholder ? cx : cx + tw, ty, 1, lh, s.color));
            if (arrow) {
                int arrow_x = cx + content_w - kSelectArrowArea + 6;
                int arrow_y = cy + content_h / 2 - 2;
                for (int i = 0; i < 4; i++) b.rects.push_back(make_rect(arrow_x + i, arrow_y + i, 7 - 2 * i, 1, s.color));
            }
            if (!text.empty() || typing) baseline = ty + metrics_.ascent(font);
        }

        WidgetBox hit;
        hit.kind = kind;
        hit.node = node;
        hit.x = ox;
        hit.y = mt;
        hit.w = box_w;
        hit.h = box_h;
        b.widgets.push_back(hit);
        b.ascent = baseline;
        b.rects.push_back(box_marker(ox, mt, box_w, box_h, node));
        apply_effects(s, ox, mt, box_w, box_h, b.rects, 0, b.texts, 0, b.widgets, 0);
        return b;
    }

    void layout_rich_button(const Node* node, const ComputedStyle& s, const Inline& parent, bool styled) {
        ComputedStyle look = s;
        if (!styled) {
            look.padding[0].px = look.padding[2].px = kWidgetPadY;
            look.padding[1].px = look.padding[3].px = kButtonPadX;
        }
        BoxMetrics m = box_metrics(look, right_ - left_);
        layout_atomic(node, look, inline_for(node, look, parent));
        LineBox& b = boxes_.back();
        int mt = std::max(0, m.margin[0]);
        int mb = std::max(0, m.margin[2]);
        WidgetBox hit;
        hit.kind = WidgetKind::Button;
        hit.node = node;
        hit.x = m.margin[3];
        hit.y = mt;
        hit.w = std::max(0, b.box.w - m.margin[3] - m.margin[1]);
        hit.h = std::max(0, b.box.h - mt - mb);
        if (!styled) {
            b.rects.insert(b.rects.begin(), make_rect(hit.x + 1, hit.y + 1, hit.w - 2, hit.h - 2, kButtonBg));
            b.rects.insert(b.rects.begin(), make_rect(hit.x, hit.y, hit.w, hit.h, kWidgetBorder));
        }
        b.widgets.push_back(hit);
    }

    void place_control(const ComputedStyle& s, LineBox b) {
        if (s.position == Position::Absolute || s.position == Position::Fixed) {
            b.box.x = cursor_x_;
            if (s.has_right) {
                b.box.x = pos_right_ - s.right_px - b.box.w;
            } else if (s.has_left) {
                b.box.x = pos_left_ + s.left_px;
            }
            b.box.y = s.has_top ? pos_top_ + s.top_px : y_ + pending_space_;
            emit_box(b);
            return;
        }
        if (s.display == DisplayKind::Block || s.display == DisplayKind::ListItem) {
            flush_line();
            int cw = right_ - left_;
            BoxMetrics m = box_metrics(s, cw);
            int border_w = b.box.w - m.margin[3] - m.margin[1];
            int offset = 0;
            if (m.margin_auto[3] && m.margin_auto[1]) {
                offset = std::max(0, (cw - border_w) / 2);
            } else if (m.margin_auto[3]) {
                offset = std::max(0, cw - border_w - std::max(0, m.margin[1]));
            }
            if (offset != 0) needs_relayout_ = true;
            TextAlign saved = align_;
            align_ = TextAlign::Left;
            b.box.x = left_ + offset;
            cursor_x_ = b.box.x + b.box.w;
            boxes_.push_back(std::move(b));
            flush_line();
            align_ = saved;
            return;
        }
        place_box(std::move(b));
    }

    void emit_box(LineBox& b) {
        if (b.box.node && b.box.node->type == NodeType::Element) {
            bool has = false;
            for (const RectCmd& r : b.rects) has = has || (r.marker && r.node == b.box.node);
            if (!has) {
                RectCmd mark = box_marker(b.box.x, b.box.y, b.box.w, b.box.h, b.box.node);
                mark.fixed = b.box.fixed;
                dl_.rects.push_back(mark);
            }
        }
        for (RectCmd r : b.rects) {
            r.x += b.box.x;
            r.y += b.box.y;
            r.tile_x += b.box.x;
            r.tile_y += b.box.y;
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
        for (ScrollBox sb : b.scrollers) {
            sb.x += b.box.x;
            sb.y += b.box.y;
            dl_.scrollers.push_back(sb);
        }
        if (b.widget) dl_.widgets.push_back(b.box);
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
        if (!line_.empty() || !boxes_.empty() || !pending_markers_.empty()) {
            flush_line(true);
            return;
        }
        y_ += pending_space_ + (in.line_h >= 0 ? in.line_h : metrics_.line_height(in.font));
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
        run.alpha = to_alpha(in.alpha);
        run.line_h = in.line_h;
        run.shift = in.shift;
        line_.push_back(std::move(run));
    }

    int float_gap_before(int x) const {
        int gap = 0;
        for (const LineBox& f : boxes_) {
            if (f.float_right && f.box.x < x) gap += f.box.w;
        }
        return gap;
    }

    int place_right_floats() {
        int floats_w = 0;
        for (const LineBox& b : boxes_) {
            if (b.float_right) floats_w += b.box.w;
        }
        if (floats_w == 0) return 0;
        for (TextRun& run : line_) run.x -= float_gap_before(run.x);
        std::vector<int> moves(boxes_.size(), 0);
        for (size_t i = 0; i < boxes_.size(); i++) {
            if (!boxes_[i].float_right) moves[i] = float_gap_before(boxes_[i].box.x);
        }
        for (size_t i = 0; i < boxes_.size(); i++) boxes_[i].box.x -= moves[i];
        int edge = right_;
        for (LineBox& b : boxes_) {
            if (!b.float_right) continue;
            edge -= b.box.w;
            b.box.x = std::max(left_, edge);
        }
        needs_relayout_ = true;
        return floats_w;
    }

    void align_box(LineBox& b) const {
        const Node* node = b.box.node;
        const ComputedStyle* s = node ? style_of(node) : nullptr;
        if (!s || s->vertical_align == 0 || s->table_cell || s->flex_item) return;
        const ComputedStyle* p = node->parent ? style_of(node->parent) : nullptr;
        int px = p ? p->font_px : kBaseFontPx;
        int h = b.box.h;
        switch (s->vertical_align) {
            case 1: b.ascent -= px / 5 + 1; break;
            case 2: b.ascent += px / 3 + 1; break;
            case 3: b.ascent = h / 2 + px * 26 / 100; break;
            case 4: case 5: b.ascent = px * 9 / 10; break;
            case 6: case 7: b.ascent = h - px / 4; break;
            case 8: b.ascent += s->vertical_shift.resolve(px); break;
            default: break;
        }
    }

    void clip_overflow() {
        int limit = right_;
        bool over = false;
        for (const TextRun& run : line_) {
            if (run.x >= left_ && run.x + run.w > limit) over = true;
        }
        if (!over) return;
        static const std::string dots = "\xE2\x80\xA6";
        std::vector<TextRun> kept;
        bool cut = false;
        for (TextRun& run : line_) {
            if (run.x < left_ || (!cut && run.x + run.w <= limit)) {
                kept.push_back(std::move(run));
                continue;
            }
            if (cut || run.x >= limit) continue;
            int room = limit - run.x - metrics_.measure(dots, run.font);
            std::vector<size_t> ends;
            for (size_t i = 1; i <= run.text.size(); i++) {
                if (i == run.text.size() || ((unsigned char)run.text[i] & 0xC0) != 0x80) ends.push_back(i);
            }
            size_t lo = 0, hi = ends.size();
            while (lo < hi) {
                size_t mid = (lo + hi + 1) / 2;
                if (metrics_.measure(run.text.substr(0, ends[mid - 1]), run.font) <= room) {
                    lo = mid;
                } else {
                    hi = mid - 1;
                }
            }
            std::string text = lo > 0 ? run.text.substr(0, ends[lo - 1]) : std::string();
            while (!text.empty() && text.back() == ' ') text.pop_back();
            run.text = text + dots;
            run.w = metrics_.measure(run.text, run.font);
            kept.push_back(std::move(run));
            cut = true;
        }
        line_ = std::move(kept);
    }

    void flush_line(bool force_markers = false) {
        if (!pending_markers_.empty() && (force_markers || !line_.empty() || !boxes_.empty())) {
            for (TextRun& marker : pending_markers_) line_.push_back(std::move(marker));
            pending_markers_.clear();
        }
        if (ellipsis_) clip_overflow();
        int floats_w = place_right_floats();
        int line_right = left_;
        for (const TextRun& run : line_) {
            if (run.x >= left_) line_right = std::max(line_right, run.x + run.w);
        }
        for (const LineBox& b : boxes_) {
            if (!b.float_right) line_right = std::max(line_right, b.box.x + b.box.w);
        }

        cursor_x_ = left_;
        space_pending_ = false;
        if (line_.empty() && boxes_.empty()) return;

        max_right_ = std::max(max_right_, line_right + floats_w);
        int limit = right_ - floats_w;
        int shift = 0;
        if (align_ == TextAlign::Center) shift = (limit - line_right) / 2;
        if (align_ == TextAlign::Right) shift = limit - line_right;
        if (shift < 0) shift = 0;
        if (shift > 0) needs_relayout_ = true;

        y_ += pending_space_;
        pending_space_ = 0;

        int max_ascent = 0, max_descent = 0;
        for (const TextRun& run : line_) {
            int ascent = metrics_.ascent(run.font);
            int lh = metrics_.line_height(run.font);
            int top = run.line_h >= 0 ? ascent + (run.line_h - lh) / 2 : ascent;
            int bottom = (run.line_h >= 0 ? run.line_h : lh) - top;
            max_ascent = std::max(max_ascent, top + run.shift);
            max_descent = std::max(max_descent, bottom - run.shift);
        }
        for (LineBox& b : boxes_) align_box(b);
        for (const LineBox& b : boxes_) {
            max_ascent = std::max(max_ascent, b.ascent);
            max_descent = std::max(max_descent, b.box.h - b.ascent);
        }

        int baseline = y_ + max_ascent;
        if (first_baseline_ < 0) first_baseline_ = baseline;

        for (TextRun& run : line_) {
            if (run.x >= left_) run.x += shift;
            run.y = baseline - run.shift - metrics_.ascent(run.font);
            run.h = metrics_.line_height(run.font);
            if (run.hidden) continue;
            if (run.has_background) {
                RectCmd bg = make_rect(run.x, run.y, run.w, run.h, run.background, run.node);
                bg.alpha = run.alpha;
                dl_.rects.push_back(bg);
            }
            dl_.texts.push_back(std::move(run));
        }
        for (LineBox& b : boxes_) {
            if (!b.float_right) b.box.x += shift;
            b.box.y = baseline - b.ascent;
            emit_box(b);
        }
        line_.clear();
        boxes_.clear();
        y_ = baseline + max_descent;
    }
};

}  // namespace

DisplayList layout_document(const Node* document, const StyleMap& styles, int viewport_width,
                            FontMetrics& metrics, const Node* focused, const ImageMap* images,
                            int viewport_height, const ScrollOffsets* scroll_offsets) {
    LayoutEngine engine(styles, metrics, focused, 0, std::max(viewport_width, 100), 0, images);
    engine.set_view_height(viewport_height);
    engine.set_view_width(std::max(viewport_width, 100));
    engine.set_scroll_offsets(scroll_offsets);
    return engine.run_document(document);
}
