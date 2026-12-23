#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

#include "css/cascade.h"
#include "dom/dom.h"

struct FontKey {
    int px = 16;
    bool bold = false;
    bool italic = false;
    bool mono = false;
    int family = 0;
    int weight = 400;
    float spacing = 0;

    bool operator<(const FontKey& o) const {
        return std::tie(px, bold, italic, mono, family, weight, spacing) <
               std::tie(o.px, o.bold, o.italic, o.mono, o.family, o.weight, o.spacing);
    }
    bool operator==(const FontKey& o) const { return !(*this < o) && !(o < *this); }
};

struct TextRun {
    int x = 0, y = 0, w = 0, h = 0;
    std::string text;
    FontKey font;
    uint32_t color = 0x000000;
    bool underline = false;
    bool hidden = false;
    bool has_background = false;
    uint32_t background = 0xFFFFFF;
    std::string href;
    const Node* node = nullptr;
    uint8_t alpha = 255;
    float angle = 0;
    float scale_x = 1;
    float scale_y = 1;
    int layer = 0;
    int clip_x = 0, clip_y = 0, clip_w = -1, clip_h = 0;
    bool fixed = false;
    int line_h = -1;
    int shift = 0;
};

struct RectCmd {
    int x = 0, y = 0, w = 0, h = 0;
    uint32_t color = 0x000000;
    uint8_t alpha = 255;
    float angle = 0;
    const Node* node = nullptr;
    int image = -1;
    int video = -1;
    int tile_x = 0, tile_y = 0, tile_w = 0, tile_h = 0;
    bool repeat_x = false;
    bool repeat_y = false;
    int layer = 0;
    int rx[4] = {0, 0, 0, 0};
    int ry[4] = {0, 0, 0, 0};
    int ring[4] = {0, 0, 0, 0};
    uint32_t ring_color[4] = {0, 0, 0, 0};
    std::shared_ptr<const Gradient> gradient;
    int shadow = 0;
    int shadow_dx = 0, shadow_dy = 0, blur = 0, spread = 0;
    int clip_x = 0, clip_y = 0, clip_w = -1, clip_h = 0;
    bool fixed = false;
    bool marker = false;
    bool rounded() const { return rx[0] > 0 || rx[1] > 0 || rx[2] > 0 || rx[3] > 0; }
};

struct Rect {
    int x = 0, y = 0, w = 0, h = 0;
};

enum class WidgetKind { TextField, TextArea, Button, Checkbox, Radio, Select };

struct WidgetBox {
    int x = 0, y = 0, w = 0, h = 0;
    WidgetKind kind = WidgetKind::TextField;
    const Node* node = nullptr;
    int clip_x = 0, clip_y = 0, clip_w = -1, clip_h = 0;
    bool fixed = false;
};

struct ScrollBox {
    int x = 0, y = 0, w = 0, h = 0;
    int extent = 0;
    int offset = 0;
    const Node* node = nullptr;
    bool fixed = false;
};


struct DisplayList {
    std::vector<RectCmd> rects;
    std::vector<TextRun> texts;
    std::vector<WidgetBox> widgets;
    std::vector<ScrollBox> scrollers;
    int height = 0;
    uint32_t background = 0xFFFFFF;
};

class FontMetrics {
public:
    virtual ~FontMetrics() = default;
    virtual int measure(const std::string& utf8, const FontKey& font) = 0;
    virtual int line_height(const FontKey& font) = 0;
    virtual int ascent(const FontKey& font) = 0;
};

constexpr int kBaseFontPx = 16;

struct ImageRef {
    int id = -1;
    bool ready = false;
    bool failed = false;
    int width = 0;
    int height = 0;
};

struct NodeImages {
    ImageRef content;
    ImageRef background;
    int media = -1;
    int media_w = 0;
    int media_h = 0;
};

using ImageMap = std::unordered_map<const Node*, NodeImages>;

using ScrollOffsets = std::unordered_map<const Node*, int>;

DisplayList layout_document(const Node* document, const StyleMap& styles, int viewport_width,
                            FontMetrics& metrics, const Node* focused = nullptr,
                            const ImageMap* images = nullptr, int viewport_height = 0,
                            const ScrollOffsets* scroll_offsets = nullptr);