#pragma once
#include <cstdint>
#include <string>
#include <tuple>
#include <vector>

#include "css/cascade.h"
#include "dom/dom.h"

struct FontKey {
    int px = 16;
    bool bold = false;
    bool italic = false;
    bool mono = false;

    bool operator<(const FontKey& o) const {
        return std::tie(px, bold, italic, mono) < std::tie(o.px, o.bold, o.italic, o.mono);
    }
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
};

struct RectCmd {
    int x = 0, y = 0, w = 0, h = 0;
    uint32_t color = 0x000000;
};

struct Rect {
    int x = 0, y = 0, w = 0, h = 0;
};

enum class WidgetKind { TextField, TextArea, Button, Checkbox, Radio, Select };

struct WidgetBox {
    int x = 0, y = 0, w = 0, h = 0;
    WidgetKind kind = WidgetKind::TextField;
    const Node* node = nullptr;
};

struct DisplayList {
    std::vector<RectCmd> rects;
    std::vector<TextRun> texts;
    std::vector<WidgetBox> widgets;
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

DisplayList layout_document(const Node* document, const StyleMap& styles, int viewport_width,
                            FontMetrics& metrics, const Node* focused = nullptr);
