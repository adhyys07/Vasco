#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "layout/layout.h"

struct SDL_Surface;

// <canvas> with a 2D context: a software rasterizer that draws into a 32-bit ARGB pixel buffer.
// The page's script drives it through the "canvas" native (src/js/js.cpp); the browser shows the
// pixels like an image.

struct CanvasGradient {
    bool radial = false;
    double x0 = 0, y0 = 0, r0 = 0, x1 = 0, y1 = 0, r1 = 0;
    std::vector<std::pair<double, uint32_t>> stops;  // offset, ARGB
};

struct CanvasPaint {
    uint32_t color = 0xFF000000;  // ARGB
    std::shared_ptr<const CanvasGradient> gradient;
};

struct CanvasState {
    double m[6] = {1, 0, 0, 1, 0, 0};  // a b c d e f, as in setTransform
    CanvasPaint fill;
    CanvasPaint stroke;
    double line_width = 1;
    int line_cap = 0;   // butt, round, square
    int line_join = 0;  // miter, round, bevel
    double miter_limit = 10;
    std::vector<double> dash;
    double dash_offset = 0;
    double alpha = 1;
    int composite = 0;  // see kComposite in canvas.cpp
    FontKey font;
    int text_align = 0;     // start, end, left, right, center
    int text_baseline = 0;  // alphabetic, top, hanging, middle, ideographic, bottom
    std::shared_ptr<std::vector<uint8_t>> clip;  // coverage per pixel, or null for no clip
    uint32_t shadow_color = 0;
    double shadow_blur = 0, shadow_x = 0, shadow_y = 0;
    bool smoothing = true;
};

struct CanvasPoint {
    double x, y;
};

class CanvasSurface {
public:
    CanvasSurface(int width, int height);

    int width() const { return width_; }
    int height() const { return height_; }
    const std::vector<uint32_t>& pixels() const { return pixels_; }
    std::vector<uint32_t>& pixels() { return pixels_; }
    void resize(int width, int height);  // also resets the state, as setting canvas.width does
    uint64_t version() const { return version_; }
    void touch() { version_++; }

    CanvasState& state() { return state_; }
    void save();
    void restore();
    void reset();

    void transform(double a, double b, double c, double d, double e, double f);
    void set_transform(double a, double b, double c, double d, double e, double f);

    void begin_path();
    void move_to(double x, double y);
    void line_to(double x, double y);
    void quadratic_to(double cx, double cy, double x, double y);
    void bezier_to(double c1x, double c1y, double c2x, double c2y, double x, double y);
    void arc(double x, double y, double r, double start, double end, bool ccw);
    void arc_to(double x1, double y1, double x2, double y2, double r);
    void ellipse(double x, double y, double rx, double ry, double rotation, double start, double end, bool ccw);
    void rect(double x, double y, double w, double h);
    void round_rect(double x, double y, double w, double h, double r);
    void close_path();

    void fill(bool even_odd);
    void stroke();
    void clip(bool even_odd);
    bool is_point_in_path(double x, double y, bool even_odd) const;

    void fill_rect(double x, double y, double w, double h);
    void stroke_rect(double x, double y, double w, double h);
    void clear_rect(double x, double y, double w, double h);

    // Draws an ARGB image (src_w x src_h pixels) from the rectangle s* into the rectangle d*.
    void draw_image(const uint32_t* src, int src_w, int src_h, double sx, double sy, double sw, double sh,
                    double dx, double dy, double dw, double dh);
    // Draws text already rendered to an ARGB surface (white glyphs, coverage in alpha), at x, y.
    void draw_text_mask(const SDL_Surface* glyphs, double x, double y, bool stroke);

    // RGBA bytes, as ImageData holds them.
    std::string get_image_data(int x, int y, int w, int h) const;
    void put_image_data(const std::string& rgba, int w, int h, int dx, int dy, int dirty_x, int dirty_y,
                        int dirty_w, int dirty_h);

private:
    struct SubPath {
        std::vector<CanvasPoint> points;
        bool closed = false;
    };

    int width_, height_;
    std::vector<uint32_t> pixels_;
    CanvasState state_;
    std::vector<CanvasState> stack_;
    std::vector<SubPath> path_;
    uint64_t version_ = 1;

    CanvasPoint map(double x, double y) const;
    CanvasPoint last_point() const;
    void ensure_subpath(double x, double y);
    double scale() const;
    void add_device_point(CanvasPoint p);

    void coverage(const std::vector<std::vector<CanvasPoint>>& polygons, bool even_odd, std::vector<float>& out,
                  int& min_y, int& max_y) const;
    void paint(const std::vector<float>& cover, int min_y, int max_y, const CanvasPaint& paint);
    void stroke_polygons(std::vector<std::vector<CanvasPoint>>& out) const;
    uint32_t paint_color(const CanvasPaint& paint, int x, int y) const;
    void blend(int x, int y, uint32_t color, float coverage);
};

// The canvases of the current page, keyed by their <canvas> element.
namespace canvas {
CanvasSurface* get(const Node* node, bool create);
void forget(const Node* node);
void clear();
// Canvases drawn on since the last call.
std::vector<const Node*> take_dirty();
void mark_dirty(const Node* node);

// Text: set by the browser, which owns the fonts.
struct TextBackend {
    std::function<SDL_Surface*(const std::string&, const FontKey&)> render;  // white text, alpha coverage
    std::function<int(const std::string&, const FontKey&)> measure;
    std::function<int(const FontKey&)> ascent;
    std::function<int(const FontKey&)> descent;
};
void set_text_backend(TextBackend backend);
const TextBackend& text_backend();

// Images for drawImage(img): the browser looks up the decoded pixels of an <img> element.
using ImageSource = std::function<SDL_Surface*(const Node*)>;
void set_image_source(ImageSource source);
SDL_Surface* image_for(const Node* node);
// new Image() that is not in the document: the browser downloads it and fires load / error.
void set_image_loader(std::function<void(const Node*)> loader);
void request_image(const Node* node);

// "bold 16px Arial" -> FontKey. Returns false if the text is not a valid CSS font.
bool parse_font(const std::string& css, FontKey& out);
// A CSS color -> ARGB. Returns false if it is not a color.
bool parse_color(const std::string& css, uint32_t& argb);
std::string encode_png(const CanvasSurface& surface);
}  // namespace canvas
