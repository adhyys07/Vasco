#include "ui/canvas.h"

#include <SDL.h>
#include <zlib.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>
#include <unordered_set>

#include "css/css.h"
#include "css/fonts.h"

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr int kMaxSide = 8192;
constexpr int kSub = 4;  // sub-scanlines per pixel row, for anti-aliasing

// globalCompositeOperation values, in the order the "canvas" native numbers them.
enum Composite { SourceOver, DestinationOut, Copy, Lighter, DestinationOver, SourceAtop, DestinationIn, SourceIn, Xor };

inline float chan(uint32_t c, int shift) { return ((c >> shift) & 255) / 255.0f; }

inline uint32_t pack(float a, float r, float g, float b) {
    auto byte = [](float v) { return (uint32_t)std::lround(std::max(0.0f, std::min(1.0f, v)) * 255.0f); };
    return (byte(a) << 24) | (byte(r) << 16) | (byte(g) << 8) | byte(b);
}

uint32_t lerp_color(uint32_t a, uint32_t b, double t) {
    float u = (float)std::max(0.0, std::min(1.0, t));
    float out[4];
    for (int i = 0; i < 4; i++) {
        int shift = 24 - i * 8;
        out[i] = chan(a, shift) * (1 - u) + chan(b, shift) * u;
    }
    return pack(out[0], out[1], out[2], out[3]);
}

void orient(std::vector<CanvasPoint>& poly) {
    double area = 0;
    for (size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++) {
        area += (poly[j].x - poly[i].x) * (poly[j].y + poly[i].y);
    }
    if (area < 0) std::reverse(poly.begin(), poly.end());
}

std::vector<CanvasPoint> circle(CanvasPoint c, double r) {
    int n = std::max(8, std::min(128, (int)std::ceil(r * 1.5)));
    std::vector<CanvasPoint> out;
    for (int i = 0; i < n; i++) {
        double a = 2 * kPi * i / n;
        out.push_back({c.x + r * std::cos(a), c.y + r * std::sin(a)});
    }
    return out;
}

std::unordered_map<const Node*, std::unique_ptr<CanvasSurface>>& registry() {
    static std::unordered_map<const Node*, std::unique_ptr<CanvasSurface>> map;
    return map;
}

std::unordered_set<const Node*>& dirty_set() {
    static std::unordered_set<const Node*> set;
    return set;
}

canvas::TextBackend& backend() {
    static canvas::TextBackend b;
    return b;
}

canvas::ImageSource& image_source() {
    static canvas::ImageSource s;
    return s;
}

}  // namespace

CanvasSurface::CanvasSurface(int width, int height) : width_(0), height_(0) { resize(width, height); }

void CanvasSurface::resize(int width, int height) {
    width_ = std::max(0, std::min(kMaxSide, width));
    height_ = std::max(0, std::min(kMaxSide, height));
    if ((long long)width_ * height_ > 16LL * 1024 * 1024) height_ = std::max(1, 16 * 1024 * 1024 / std::max(1, width_));
    pixels_.assign((size_t)width_ * height_, 0);
    reset();
}

void CanvasSurface::reset() {
    state_ = CanvasState{};
    state_.font.px = 10;
    stack_.clear();
    path_.clear();
    version_++;
}

void CanvasSurface::save() {
    if (stack_.size() < 512) stack_.push_back(state_);
}

void CanvasSurface::restore() {
    if (stack_.empty()) return;
    state_ = stack_.back();
    stack_.pop_back();
}

void CanvasSurface::transform(double a, double b, double c, double d, double e, double f) {
    double* m = state_.m;
    double n[6] = {m[0] * a + m[2] * b, m[1] * a + m[3] * b, m[0] * c + m[2] * d,
                   m[1] * c + m[3] * d, m[0] * e + m[2] * f + m[4], m[1] * e + m[3] * f + m[5]};
    std::memcpy(m, n, sizeof(n));
}

void CanvasSurface::set_transform(double a, double b, double c, double d, double e, double f) {
    double n[6] = {a, b, c, d, e, f};
    for (double v : n) {
        if (!std::isfinite(v)) return;
    }
    std::memcpy(state_.m, n, sizeof(n));
}

CanvasPoint CanvasSurface::map(double x, double y) const {
    const double* m = state_.m;
    return {m[0] * x + m[2] * y + m[4], m[1] * x + m[3] * y + m[5]};
}

double CanvasSurface::scale() const {
    const double* m = state_.m;
    return std::sqrt(std::fabs(m[0] * m[3] - m[1] * m[2]));
}

void CanvasSurface::begin_path() { path_.clear(); }

void CanvasSurface::add_device_point(CanvasPoint p) {
    if (!std::isfinite(p.x) || !std::isfinite(p.y)) return;
    if (path_.empty()) path_.push_back({});
    auto& pts = path_.back().points;
    if (pts.size() > 2000000) return;
    pts.push_back(p);
}

void CanvasSurface::move_to(double x, double y) {
    CanvasPoint p = map(x, y);
    if (!std::isfinite(p.x) || !std::isfinite(p.y)) return;
    SubPath s;
    s.points.push_back(p);
    path_.push_back(std::move(s));
}

void CanvasSurface::ensure_subpath(double x, double y) {
    if (path_.empty() || path_.back().points.empty()) move_to(x, y);
}

CanvasPoint CanvasSurface::last_point() const {
    if (path_.empty() || path_.back().points.empty()) return {0, 0};
    return path_.back().points.back();
}

void CanvasSurface::line_to(double x, double y) {
    if (path_.empty() || path_.back().points.empty()) {
        move_to(x, y);
        return;
    }
    if (path_.back().closed) {
        CanvasPoint start = path_.back().points.front();
        SubPath s;
        s.points.push_back(start);
        path_.push_back(std::move(s));
    }
    add_device_point(map(x, y));
}

void CanvasSurface::quadratic_to(double cx, double cy, double x, double y) {
    ensure_subpath(cx, cy);
    CanvasPoint p0 = last_point(), p1 = map(cx, cy), p2 = map(x, y);
    double len = std::hypot(p1.x - p0.x, p1.y - p0.y) + std::hypot(p2.x - p1.x, p2.y - p1.y);
    int n = std::max(2, std::min(200, (int)std::ceil(len / 3)));
    for (int i = 1; i <= n; i++) {
        double t = (double)i / n, u = 1 - t;
        add_device_point({u * u * p0.x + 2 * u * t * p1.x + t * t * p2.x, u * u * p0.y + 2 * u * t * p1.y + t * t * p2.y});
    }
}

void CanvasSurface::bezier_to(double c1x, double c1y, double c2x, double c2y, double x, double y) {
    ensure_subpath(c1x, c1y);
    CanvasPoint p0 = last_point(), p1 = map(c1x, c1y), p2 = map(c2x, c2y), p3 = map(x, y);
    double len = std::hypot(p1.x - p0.x, p1.y - p0.y) + std::hypot(p2.x - p1.x, p2.y - p1.y) +
                 std::hypot(p3.x - p2.x, p3.y - p2.y);
    int n = std::max(2, std::min(300, (int)std::ceil(len / 3)));
    for (int i = 1; i <= n; i++) {
        double t = (double)i / n, u = 1 - t;
        double a = u * u * u, b = 3 * u * u * t, c = 3 * u * t * t, d = t * t * t;
        add_device_point({a * p0.x + b * p1.x + c * p2.x + d * p3.x, a * p0.y + b * p1.y + c * p2.y + d * p3.y});
    }
}

void CanvasSurface::ellipse(double x, double y, double rx, double ry, double rotation, double start, double end,
                            bool ccw) {
    if (rx < 0 || ry < 0 || !std::isfinite(x + y + rx + ry + rotation + start + end)) return;
    double sweep = end - start;
    if (!ccw) {
        if (sweep >= 2 * kPi) {
            sweep = 2 * kPi;
        } else {
            sweep = std::fmod(sweep, 2 * kPi);
            if (sweep < 0) sweep += 2 * kPi;
        }
    } else {
        if (sweep <= -2 * kPi) {
            sweep = -2 * kPi;
        } else {
            sweep = std::fmod(sweep, 2 * kPi);
            if (sweep > 0) sweep -= 2 * kPi;
        }
    }
    double r = std::max(rx, ry) * scale();
    double step = r > 0.5 ? 2 * std::acos(std::max(-1.0, 1 - 0.2 / r)) : kPi / 4;
    int n = std::max(1, std::min(2000, (int)std::ceil(std::fabs(sweep) / std::max(step, 1e-3))));
    double cr = std::cos(rotation), sr = std::sin(rotation);
    for (int i = 0; i <= n; i++) {
        double a = start + sweep * i / n;
        double ex = rx * std::cos(a), ey = ry * std::sin(a);
        double px = x + ex * cr - ey * sr, py = y + ex * sr + ey * cr;
        if (i == 0) {
            if (path_.empty() || path_.back().points.empty()) move_to(px, py);
            else line_to(px, py);
        } else {
            add_device_point(map(px, py));
        }
    }
}

void CanvasSurface::arc(double x, double y, double r, double start, double end, bool ccw) {
    ellipse(x, y, r, r, 0, start, end, ccw);
}

void CanvasSurface::arc_to(double x1, double y1, double x2, double y2, double r) {
    if (r < 0) return;
    ensure_subpath(x1, y1);
    const double* m = state_.m;
    double det = m[0] * m[3] - m[1] * m[2];
    if (std::fabs(det) < 1e-12) return;
    CanvasPoint d = last_point();
    double dx = d.x - m[4], dy = d.y - m[5];
    double x0 = (m[3] * dx - m[2] * dy) / det, y0 = (-m[1] * dx + m[0] * dy) / det;
    double v1x = x0 - x1, v1y = y0 - y1, v2x = x2 - x1, v2y = y2 - y1;
    double l1 = std::hypot(v1x, v1y), l2 = std::hypot(v2x, v2y);
    double cross = v1x * v2y - v1y * v2x;
    if (l1 < 1e-9 || l2 < 1e-9 || r == 0 || std::fabs(cross) < 1e-9) {
        line_to(x1, y1);
        return;
    }
    double cosang = (v1x * v2x + v1y * v2y) / (l1 * l2);
    double half = std::acos(std::max(-1.0, std::min(1.0, cosang))) / 2;
    double dist = r / std::tan(half);
    double t1x = x1 + v1x / l1 * dist, t1y = y1 + v1y / l1 * dist;
    double t2x = x1 + v2x / l2 * dist, t2y = y1 + v2y / l2 * dist;
    double bx = v1x / l1 + v2x / l2, by = v1y / l1 + v2y / l2;
    double bl = std::hypot(bx, by);
    double cd = r / std::sin(half);
    double cx = x1 + bx / bl * cd, cy = y1 + by / bl * cd;
    double a0 = std::atan2(t1y - cy, t1x - cx), a1 = std::atan2(t2y - cy, t2x - cx);
    line_to(t1x, t1y);
    ellipse(cx, cy, r, r, 0, a0, a1, cross > 0);
}

void CanvasSurface::rect(double x, double y, double w, double h) {
    move_to(x, y);
    line_to(x + w, y);
    line_to(x + w, y + h);
    line_to(x, y + h);
    close_path();
    move_to(x, y);
}

void CanvasSurface::round_rect(double x, double y, double w, double h, double r) {
    r = std::max(0.0, std::min(r, std::min(std::fabs(w), std::fabs(h)) / 2));
    if (r == 0) {
        rect(x, y, w, h);
        return;
    }
    move_to(x + r, y);
    line_to(x + w - r, y);
    ellipse(x + w - r, y + r, r, r, 0, -kPi / 2, 0, false);
    line_to(x + w, y + h - r);
    ellipse(x + w - r, y + h - r, r, r, 0, 0, kPi / 2, false);
    line_to(x + r, y + h);
    ellipse(x + r, y + h - r, r, r, 0, kPi / 2, kPi, false);
    line_to(x, y + r);
    ellipse(x + r, y + r, r, r, 0, kPi, kPi * 1.5, false);
    close_path();
    move_to(x, y);
}

void CanvasSurface::close_path() {
    if (path_.empty() || path_.back().points.empty()) return;
    path_.back().closed = true;
}

// Scan conversion: kSub sub-scanlines per row, exact horizontal coverage, nonzero or even-odd.
void CanvasSurface::coverage(const std::vector<std::vector<CanvasPoint>>& polygons, bool even_odd,
                             std::vector<float>& out, int& min_y, int& max_y) const {
    struct Edge {
        double x0, y0, x1, y1;
        int dir;
    };
    std::vector<Edge> edges;
    double top = 1e18, bottom = -1e18;
    for (const auto& poly : polygons) {
        if (poly.size() < 2) continue;
        for (size_t i = 0; i < poly.size(); i++) {
            CanvasPoint a = poly[i], b = poly[(i + 1) % poly.size()];
            if (a.y == b.y) continue;
            int dir = 1;
            if (a.y > b.y) {
                std::swap(a, b);
                dir = -1;
            }
            edges.push_back({a.x, a.y, b.x, b.y, dir});
            top = std::min(top, a.y);
            bottom = std::max(bottom, b.y);
        }
    }
    min_y = std::max(0, (int)std::floor(top));
    max_y = std::min(height_, (int)std::ceil(bottom));
    if (edges.empty() || min_y >= max_y || width_ <= 0) {
        max_y = min_y;
        return;
    }
    out.assign((size_t)width_ * (max_y - min_y), 0.0f);
    std::sort(edges.begin(), edges.end(), [](const Edge& a, const Edge& b) { return a.y0 < b.y0; });
    std::vector<const Edge*> active;
    std::vector<std::pair<double, int>> xs;
    size_t next = 0;
    const float weight = 1.0f / kSub;
    for (int y = min_y; y < max_y; y++) {
        float* row = &out[(size_t)(y - min_y) * width_];
        for (int s = 0; s < kSub; s++) {
            double sy = y + (s + 0.5) / kSub;
            while (next < edges.size() && edges[next].y0 <= sy) active.push_back(&edges[next++]);
            xs.clear();
            for (size_t i = 0; i < active.size();) {
                const Edge* e = active[i];
                if (e->y1 <= sy) {
                    active[i] = active.back();
                    active.pop_back();
                    continue;
                }
                if (e->y0 <= sy) xs.emplace_back(e->x0 + (sy - e->y0) * (e->x1 - e->x0) / (e->y1 - e->y0), e->dir);
                i++;
            }
            if (xs.size() < 2) continue;
            std::sort(xs.begin(), xs.end());
            int wind = 0;
            for (size_t i = 0; i + 1 < xs.size(); i++) {
                wind += xs[i].second;
                bool inside = even_odd ? (wind & 1) != 0 : wind != 0;
                if (!inside) continue;
                double xa = std::max(0.0, xs[i].first), xb = std::min((double)width_, xs[i + 1].first);
                if (xb <= xa) continue;
                int ia = (int)xa, ib = (int)xb;
                if (ia == ib) {
                    row[ia] += (float)(xb - xa) * weight;
                    continue;
                }
                row[ia] += (float)(ia + 1 - xa) * weight;
                for (int k = ia + 1; k < ib; k++) row[k] += weight;
                if (ib < width_) row[ib] += (float)(xb - ib) * weight;
            }
        }
    }
}

uint32_t CanvasSurface::paint_color(const CanvasPaint& paint, int x, int y) const {
    if (!paint.gradient) return paint.color;
    const CanvasGradient& g = *paint.gradient;
    if (g.stops.empty()) return 0;
    const double* m = state_.m;
    double det = m[0] * m[3] - m[1] * m[2];
    double px = x + 0.5, py = y + 0.5;
    if (std::fabs(det) > 1e-12) {
        double dx = px - m[4], dy = py - m[5];
        px = (m[3] * dx - m[2] * dy) / det;
        py = (-m[1] * dx + m[0] * dy) / det;
    }
    double t = 0;
    if (!g.radial) {
        double vx = g.x1 - g.x0, vy = g.y1 - g.y0;
        double len2 = vx * vx + vy * vy;
        t = len2 > 0 ? ((px - g.x0) * vx + (py - g.y0) * vy) / len2 : 0;
    } else {
        // Two-circle gradient: the largest t with |p - c(t)| = r(t).
        double cdx = g.x1 - g.x0, cdy = g.y1 - g.y0, dr = g.r1 - g.r0;
        double pdx = px - g.x0, pdy = py - g.y0;
        double a = cdx * cdx + cdy * cdy - dr * dr;
        double b = pdx * cdx + pdy * cdy + g.r0 * dr;
        double c = pdx * pdx + pdy * pdy - g.r0 * g.r0;
        if (std::fabs(a) < 1e-9) {
            t = b != 0 ? c / (2 * b) : 0;
        } else {
            double disc = b * b - a * c;
            if (disc < 0) return 0;
            double root = std::sqrt(disc);
            t = (b + root) / a;
            if (g.r0 + t * dr < 0) t = (b - root) / a;
        }
    }
    if (t <= g.stops.front().first) return g.stops.front().second;
    if (t >= g.stops.back().first) return g.stops.back().second;
    for (size_t i = 1; i < g.stops.size(); i++) {
        if (t <= g.stops[i].first) {
            double span = g.stops[i].first - g.stops[i - 1].first;
            return lerp_color(g.stops[i - 1].second, g.stops[i].second,
                              span > 0 ? (t - g.stops[i - 1].first) / span : 1);
        }
    }
    return g.stops.back().second;
}

void CanvasSurface::blend(int x, int y, uint32_t color, float coverage) {
    if (state_.clip) coverage *= (*state_.clip)[(size_t)y * width_ + x] / 255.0f;
    float sa = chan(color, 24) * coverage * (float)state_.alpha;
    if (sa <= 0 && state_.composite != Copy && state_.composite != SourceIn && state_.composite != DestinationIn) return;
    uint32_t& px = pixels_[(size_t)y * width_ + x];
    float da = chan(px, 24);
    float s[3] = {chan(color, 16), chan(color, 8), chan(color, 0)};
    float d[3] = {chan(px, 16), chan(px, 8), chan(px, 0)};
    float oa = 0, o[3] = {0, 0, 0};
    switch (state_.composite) {
        case DestinationOut:
            oa = da * (1 - sa);
            for (int i = 0; i < 3; i++) o[i] = d[i];
            break;
        case Copy: {
            float full = chan(color, 24) * (float)state_.alpha;
            oa = full * coverage + da * (1 - coverage);
            for (int i = 0; i < 3; i++) {
                o[i] = oa > 0 ? (s[i] * full * coverage + d[i] * da * (1 - coverage)) / oa : 0;
            }
            break;
        }
        case Lighter:
            oa = std::min(1.0f, sa + da);
            for (int i = 0; i < 3; i++) o[i] = oa > 0 ? std::min(1.0f, s[i] * sa + d[i] * da) / oa : 0;
            break;
        case DestinationOver:
            oa = da + sa * (1 - da);
            for (int i = 0; i < 3; i++) o[i] = oa > 0 ? (d[i] * da + s[i] * sa * (1 - da)) / oa : 0;
            break;
        case SourceAtop:
            oa = da;
            for (int i = 0; i < 3; i++) o[i] = s[i] * sa + d[i] * (1 - sa);
            break;
        case DestinationIn:
            oa = da * (sa + (1 - coverage));
            for (int i = 0; i < 3; i++) o[i] = d[i];
            break;
        case SourceIn:
            oa = sa * da + da * (1 - coverage);
            for (int i = 0; i < 3; i++) o[i] = s[i] * coverage + d[i] * (1 - coverage);
            break;
        case Xor:
            oa = sa * (1 - da) + da * (1 - sa);
            for (int i = 0; i < 3; i++) o[i] = oa > 0 ? (s[i] * sa * (1 - da) + d[i] * da * (1 - sa)) / oa : 0;
            break;
        default:
            oa = sa + da * (1 - sa);
            for (int i = 0; i < 3; i++) o[i] = oa > 0 ? (s[i] * sa + d[i] * da * (1 - sa)) / oa : 0;
            break;
    }
    px = pack(oa, o[0], o[1], o[2]);
}

void CanvasSurface::paint(const std::vector<float>& cover, int min_y, int max_y, const CanvasPaint& p) {
    bool shadow = (state_.shadow_color >> 24) != 0 && (state_.shadow_blur > 0 || state_.shadow_x != 0 || state_.shadow_y != 0);
    if (shadow) {
        // A soft shadow: the coverage offset and box-blurred, painted in the shadow color first.
        int ox = (int)std::lround(state_.shadow_x), oy = (int)std::lround(state_.shadow_y);
        int r = std::min(40, (int)std::lround(state_.shadow_blur / 2));
        int rows = max_y - min_y;
        std::vector<float> s(cover);
        if (r > 0) {
            std::vector<float> tmp(s.size());
            for (int y = 0; y < rows; y++) {
                for (int x = 0; x < width_; x++) {
                    float sum = 0;
                    for (int k = -r; k <= r; k++) {
                        int xx = std::max(0, std::min(width_ - 1, x + k));
                        sum += s[(size_t)y * width_ + xx];
                    }
                    tmp[(size_t)y * width_ + x] = sum / (2 * r + 1);
                }
            }
            for (int y = 0; y < rows; y++) {
                for (int x = 0; x < width_; x++) {
                    float sum = 0;
                    for (int k = -r; k <= r; k++) {
                        int yy = std::max(0, std::min(rows - 1, y + k));
                        sum += tmp[(size_t)yy * width_ + x];
                    }
                    s[(size_t)y * width_ + x] = sum / (2 * r + 1);
                }
            }
        }
        int saved = state_.composite;
        for (int y = min_y; y < max_y; y++) {
            int ty = y + oy;
            if (ty < 0 || ty >= height_) continue;
            for (int x = 0; x < width_; x++) {
                float c = std::min(1.0f, s[(size_t)(y - min_y) * width_ + x]);
                int tx = x + ox;
                if (c > 0.002f && tx >= 0 && tx < width_) blend(tx, ty, state_.shadow_color, c);
            }
        }
        state_.composite = saved;
    }
    for (int y = min_y; y < max_y; y++) {
        const float* row = &cover[(size_t)(y - min_y) * width_];
        for (int x = 0; x < width_; x++) {
            float c = row[x];
            if (c <= 0.002f) {
                if (state_.composite == Copy || state_.composite == SourceIn || state_.composite == DestinationIn) {
                    blend(x, y, paint_color(p, x, y), 0);
                }
                continue;
            }
            blend(x, y, paint_color(p, x, y), std::min(1.0f, c));
        }
    }
    version_++;
}

void CanvasSurface::fill(bool even_odd) {
    std::vector<std::vector<CanvasPoint>> polys;
    for (const SubPath& s : path_) {
        if (s.points.size() >= 3) polys.push_back(s.points);
    }
    std::vector<float> cover;
    int y0 = 0, y1 = 0;
    coverage(polys, even_odd, cover, y0, y1);
    if (y1 > y0) paint(cover, y0, y1, state_.fill);
}

void CanvasSurface::stroke_polygons(std::vector<std::vector<CanvasPoint>>& out) const {
    double hw = std::max(0.0, state_.line_width * scale() / 2);
    if (hw <= 0) return;
    auto add = [&](std::vector<CanvasPoint> poly) {
        if (poly.size() < 3) return;
        orient(poly);
        out.push_back(std::move(poly));
    };
    std::vector<std::vector<CanvasPoint>> lines;
    for (const SubPath& s : path_) {
        std::vector<CanvasPoint> pts;
        for (const CanvasPoint& p : s.points) {
            if (pts.empty() || std::hypot(p.x - pts.back().x, p.y - pts.back().y) > 1e-6) pts.push_back(p);
        }
        if (s.closed && pts.size() > 1 && std::hypot(pts.front().x - pts.back().x, pts.front().y - pts.back().y) > 1e-6) {
            pts.push_back(pts.front());
        }
        if (pts.size() == 1) {
            if (state_.line_cap == 1) add(circle(pts[0], hw));
            continue;
        }
        bool dashed = false;
        double total = 0;
        for (double d : state_.dash) total += d;
        if (!state_.dash.empty() && total > 0) {
            dashed = true;
            double sc = scale();
            size_t di = 0;
            double left = state_.dash[0] * sc;
            double off = std::fmod(state_.dash_offset * sc, total * sc);
            if (off < 0) off += total * sc;
            while (off > 0) {
                if (off >= left) {
                    off -= left;
                    di = (di + 1) % state_.dash.size();
                    left = state_.dash[di] * sc;
                } else {
                    left -= off;
                    off = 0;
                }
            }
            std::vector<CanvasPoint> piece;
            bool on = di % 2 == 0;
            if (on) piece.push_back(pts[0]);
            for (size_t i = 1; i < pts.size(); i++) {
                CanvasPoint a = pts[i - 1], b = pts[i];
                double seg = std::hypot(b.x - a.x, b.y - a.y), pos = 0;
                while (seg - pos > left) {
                    pos += left;
                    CanvasPoint q{a.x + (b.x - a.x) * pos / seg, a.y + (b.y - a.y) * pos / seg};
                    if (on) {
                        piece.push_back(q);
                        lines.push_back(piece);
                        piece.clear();
                    } else {
                        piece.push_back(q);
                    }
                    on = !on;
                    di = (di + 1) % state_.dash.size();
                    left = std::max(1e-3, state_.dash[di] * sc);
                }
                left -= seg - pos;
                if (on) piece.push_back(b);
            }
            if (on && piece.size() > 1) lines.push_back(piece);
        }
        if (!dashed) lines.push_back(pts);
    }
    for (const auto& pts : lines) {
        bool closed = pts.size() > 2 && std::hypot(pts.front().x - pts.back().x, pts.front().y - pts.back().y) < 1e-6;
        size_t n = pts.size();
        for (size_t i = 0; i + 1 < n; i++) {
            CanvasPoint a = pts[i], b = pts[i + 1];
            double dx = b.x - a.x, dy = b.y - a.y, len = std::hypot(dx, dy);
            if (len < 1e-9) continue;
            double nx = -dy / len * hw, ny = dx / len * hw;
            double ex = 0, ey = 0, sx = 0, sy = 0;
            if (state_.line_cap == 2 && !closed) {
                if (i == 0) {
                    sx = -dx / len * hw;
                    sy = -dy / len * hw;
                }
                if (i + 2 == n) {
                    ex = dx / len * hw;
                    ey = dy / len * hw;
                }
            }
            add({{a.x + nx + sx, a.y + ny + sy}, {b.x + nx + ex, b.y + ny + ey}, {b.x - nx + ex, b.y - ny + ey},
                 {a.x - nx + sx, a.y - ny + sy}});
        }
        if (state_.line_cap == 1 && !closed) {
            add(circle(pts.front(), hw));
            add(circle(pts.back(), hw));
        }
        size_t count = closed ? n - 1 : n;
        for (size_t i = 0; i < count; i++) {
            if (!closed && (i == 0 || i + 1 == n)) continue;
            CanvasPoint v = pts[i];
            CanvasPoint p = pts[i == 0 ? n - 2 : i - 1];
            CanvasPoint q = pts[i + 1];
            double d1x = v.x - p.x, d1y = v.y - p.y, d2x = q.x - v.x, d2y = q.y - v.y;
            double l1 = std::hypot(d1x, d1y), l2 = std::hypot(d2x, d2y);
            if (l1 < 1e-9 || l2 < 1e-9) continue;
            if (state_.line_join == 1) {
                add(circle(v, hw));
                continue;
            }
            double n1x = -d1y / l1 * hw, n1y = d1x / l1 * hw, n2x = -d2y / l2 * hw, n2y = d2x / l2 * hw;
            double cross = d1x * d2y - d1y * d2x;
            double side = cross > 0 ? -1 : 1;
            CanvasPoint o1{v.x + n1x * side, v.y + n1y * side}, o2{v.x + n2x * side, v.y + n2y * side};
            add({v, o1, o2});
            if (state_.line_join == 0) {
                double cosang = (d1x * d2x + d1y * d2y) / (l1 * l2);
                double theta = std::acos(std::max(-1.0, std::min(1.0, cosang)));
                double miter = 1 / std::max(1e-6, std::cos(theta / 2));
                if (miter <= state_.miter_limit) {
                    double mx = (o1.x + o2.x) / 2 - v.x, my = (o1.y + o2.y) / 2 - v.y;
                    double ml = std::hypot(mx, my);
                    if (ml > 1e-9) {
                        double want = hw * miter;
                        CanvasPoint tip{v.x + mx / ml * want, v.y + my / ml * want};
                        add({v, o1, tip, o2});
                    }
                }
            }
        }
    }
}

void CanvasSurface::stroke() {
    std::vector<std::vector<CanvasPoint>> polys;
    stroke_polygons(polys);
    std::vector<float> cover;
    int y0 = 0, y1 = 0;
    coverage(polys, false, cover, y0, y1);
    if (y1 > y0) paint(cover, y0, y1, state_.stroke);
}

void CanvasSurface::clip(bool even_odd) {
    std::vector<std::vector<CanvasPoint>> polys;
    for (const SubPath& s : path_) {
        if (s.points.size() >= 3) polys.push_back(s.points);
    }
    std::vector<float> cover;
    int y0 = 0, y1 = 0;
    coverage(polys, even_odd, cover, y0, y1);
    auto mask = std::make_shared<std::vector<uint8_t>>((size_t)width_ * height_, 0);
    for (int y = y0; y < y1; y++) {
        for (int x = 0; x < width_; x++) {
            float c = std::min(1.0f, cover[(size_t)(y - y0) * width_ + x]);
            uint8_t old = state_.clip ? (*state_.clip)[(size_t)y * width_ + x] : 255;
            (*mask)[(size_t)y * width_ + x] = (uint8_t)std::lround(c * old);
        }
    }
    state_.clip = mask;
}

bool CanvasSurface::is_point_in_path(double x, double y, bool even_odd) const {
    int wind = 0;
    for (const SubPath& s : path_) {
        const auto& p = s.points;
        if (p.size() < 3) continue;
        for (size_t i = 0, j = p.size() - 1; i < p.size(); j = i++) {
            if ((p[i].y > y) != (p[j].y > y)) {
                double cx = p[j].x + (y - p[j].y) * (p[i].x - p[j].x) / (p[i].y - p[j].y);
                if (x < cx) wind += p[i].y > p[j].y ? 1 : -1;
            }
        }
    }
    return even_odd ? (wind & 1) != 0 : wind != 0;
}

void CanvasSurface::fill_rect(double x, double y, double w, double h) {
    auto saved = std::move(path_);
    path_.clear();
    rect(x, y, w, h);
    fill(false);
    path_ = std::move(saved);
}

void CanvasSurface::stroke_rect(double x, double y, double w, double h) {
    auto saved = std::move(path_);
    path_.clear();
    rect(x, y, w, h);
    stroke();
    path_ = std::move(saved);
}

void CanvasSurface::clear_rect(double x, double y, double w, double h) {
    auto saved = std::move(path_);
    path_.clear();
    rect(x, y, w, h);
    std::vector<std::vector<CanvasPoint>> polys;
    for (const SubPath& s : path_) {
        if (s.points.size() >= 3) polys.push_back(s.points);
    }
    path_ = std::move(saved);
    std::vector<float> cover;
    int y0 = 0, y1 = 0;
    coverage(polys, false, cover, y0, y1);
    for (int yy = y0; yy < y1; yy++) {
        for (int xx = 0; xx < width_; xx++) {
            float c = std::min(1.0f, cover[(size_t)(yy - y0) * width_ + xx]);
            if (state_.clip) c *= (*state_.clip)[(size_t)yy * width_ + xx] / 255.0f;
            if (c <= 0) continue;
            uint32_t& px = pixels_[(size_t)yy * width_ + xx];
            if (c >= 0.999f) {
                px = 0;
            } else {
                uint32_t a = (uint32_t)std::lround((px >> 24) * (1 - c));
                px = (a << 24) | (px & 0xFFFFFF);
            }
        }
    }
    version_++;
}

void CanvasSurface::draw_image(const uint32_t* src, int src_w, int src_h, double sx, double sy, double sw, double sh,
                               double dx, double dy, double dw, double dh) {
    if (!src || src_w <= 0 || src_h <= 0 || sw == 0 || sh == 0 || dw == 0 || dh == 0) return;
    if (sw < 0) {
        sx += sw;
        sw = -sw;
    }
    if (sh < 0) {
        sy += sh;
        sh = -sh;
    }
    if (dw < 0) {
        dx += dw;
        dw = -dw;
    }
    if (dh < 0) {
        dy += dh;
        dh = -dh;
    }
    const double* m = state_.m;
    double det = m[0] * m[3] - m[1] * m[2];
    if (std::fabs(det) < 1e-12) return;
    CanvasPoint corners[4] = {map(dx, dy), map(dx + dw, dy), map(dx, dy + dh), map(dx + dw, dy + dh)};
    double minx = 1e18, maxx = -1e18, miny = 1e18, maxy = -1e18;
    for (const CanvasPoint& c : corners) {
        minx = std::min(minx, c.x);
        maxx = std::max(maxx, c.x);
        miny = std::min(miny, c.y);
        maxy = std::max(maxy, c.y);
    }
    int x0 = std::max(0, (int)std::floor(minx)), x1 = std::min(width_, (int)std::ceil(maxx));
    int y0 = std::max(0, (int)std::floor(miny)), y1 = std::min(height_, (int)std::ceil(maxy));
    bool smooth = state_.smoothing && (dw * scale() > sw * 1.01 || dh * scale() > sh * 1.01 || m[1] != 0 || m[2] != 0);
    auto at = [&](int x, int y) {
        x = std::max(0, std::min(src_w - 1, x));
        y = std::max(0, std::min(src_h - 1, y));
        return src[(size_t)y * src_w + x];
    };
    for (int y = y0; y < y1; y++) {
        for (int x = x0; x < x1; x++) {
            double px = x + 0.5 - m[4], py = y + 0.5 - m[5];
            double ux = (m[3] * px - m[2] * py) / det, uy = (-m[1] * px + m[0] * py) / det;
            if (ux < dx || uy < dy || ux >= dx + dw || uy >= dy + dh) continue;
            double tx = sx + (ux - dx) / dw * sw, ty = sy + (uy - dy) / dh * sh;
            if (tx < 0 || ty < 0 || tx >= src_w || ty >= src_h) continue;
            uint32_t c;
            if (smooth) {
                double fx = tx - 0.5, fy = ty - 0.5;
                int ix = (int)std::floor(fx), iy = (int)std::floor(fy);
                double ax = fx - ix, ay = fy - iy;
                uint32_t top = lerp_color(at(ix, iy), at(ix + 1, iy), ax);
                uint32_t bottom = lerp_color(at(ix, iy + 1), at(ix + 1, iy + 1), ax);
                c = lerp_color(top, bottom, ay);
            } else {
                c = at((int)tx, (int)ty);
            }
            blend(x, y, c, 1.0f);
        }
    }
    version_++;
}

void CanvasSurface::draw_text_mask(const SDL_Surface* glyphs, double x, double y, bool stroke) {
    if (!glyphs || glyphs->w <= 0 || glyphs->h <= 0) return;
    const CanvasPaint& p = stroke ? state_.stroke : state_.fill;
    const double* m = state_.m;
    double det = m[0] * m[3] - m[1] * m[2];
    if (std::fabs(det) < 1e-12) return;
    double dw = glyphs->w, dh = glyphs->h;
    CanvasPoint corners[4] = {map(x, y), map(x + dw, y), map(x, y + dh), map(x + dw, y + dh)};
    double minx = 1e18, maxx = -1e18, miny = 1e18, maxy = -1e18;
    for (const CanvasPoint& c : corners) {
        minx = std::min(minx, c.x);
        maxx = std::max(maxx, c.x);
        miny = std::min(miny, c.y);
        maxy = std::max(maxy, c.y);
    }
    int x0 = std::max(0, (int)std::floor(minx)), x1 = std::min(width_, (int)std::ceil(maxx));
    int y0 = std::max(0, (int)std::floor(miny)), y1 = std::min(height_, (int)std::ceil(maxy));
    const uint8_t* base = static_cast<const uint8_t*>(glyphs->pixels);
    bool identity_scale = std::fabs(m[0] - 1) < 1e-9 && std::fabs(m[3] - 1) < 1e-9 && m[1] == 0 && m[2] == 0;
    for (int yy = y0; yy < y1; yy++) {
        for (int xx = x0; xx < x1; xx++) {
            double px = xx + 0.5 - m[4], py = yy + 0.5 - m[5];
            double ux = (m[3] * px - m[2] * py) / det - x, uy = (-m[1] * px + m[0] * py) / det - y;
            float a;
            if (identity_scale) {
                int gx = (int)std::floor(ux), gy = (int)std::floor(uy);
                if (gx < 0 || gy < 0 || gx >= glyphs->w || gy >= glyphs->h) continue;
                a = (reinterpret_cast<const uint32_t*>(base + (size_t)gy * glyphs->pitch)[gx] >> 24) / 255.0f;
            } else {
                double fx = ux - 0.5, fy = uy - 0.5;
                int ix = (int)std::floor(fx), iy = (int)std::floor(fy);
                double ax = fx - ix, ay = fy - iy;
                auto alpha_at = [&](int gx, int gy) -> double {
                    if (gx < 0 || gy < 0 || gx >= glyphs->w || gy >= glyphs->h) return 0;
                    return (reinterpret_cast<const uint32_t*>(base + (size_t)gy * glyphs->pitch)[gx] >> 24) / 255.0;
                };
                double top = alpha_at(ix, iy) * (1 - ax) + alpha_at(ix + 1, iy) * ax;
                double bottom = alpha_at(ix, iy + 1) * (1 - ax) + alpha_at(ix + 1, iy + 1) * ax;
                a = (float)(top * (1 - ay) + bottom * ay);
            }
            if (a > 0.003f) blend(xx, yy, paint_color(p, xx, yy), a);
        }
    }
    version_++;
}

std::string CanvasSurface::get_image_data(int x, int y, int w, int h) const {
    if (w <= 0 || h <= 0 || (long long)w * h > 64LL * 1024 * 1024) return std::string();
    std::string out((size_t)w * h * 4, '\0');
    for (int j = 0; j < h; j++) {
        int sy = y + j;
        if (sy < 0 || sy >= height_) continue;
        for (int i = 0; i < w; i++) {
            int sx = x + i;
            if (sx < 0 || sx >= width_) continue;
            uint32_t c = pixels_[(size_t)sy * width_ + sx];
            char* o = &out[((size_t)j * w + i) * 4];
            o[0] = (char)((c >> 16) & 255);
            o[1] = (char)((c >> 8) & 255);
            o[2] = (char)(c & 255);
            o[3] = (char)(c >> 24);
        }
    }
    return out;
}

void CanvasSurface::put_image_data(const std::string& rgba, int w, int h, int dx, int dy, int dirty_x, int dirty_y,
                                   int dirty_w, int dirty_h) {
    if (w <= 0 || h <= 0 || rgba.size() < (size_t)w * h * 4) return;
    if (dirty_w < 0) {
        dirty_x += dirty_w;
        dirty_w = -dirty_w;
    }
    if (dirty_h < 0) {
        dirty_y += dirty_h;
        dirty_h = -dirty_h;
    }
    int x0 = std::max(0, dirty_x), y0 = std::max(0, dirty_y);
    int x1 = std::min(w, dirty_x + dirty_w), y1 = std::min(h, dirty_y + dirty_h);
    for (int j = y0; j < y1; j++) {
        int ty = dy + j;
        if (ty < 0 || ty >= height_) continue;
        for (int i = x0; i < x1; i++) {
            int tx = dx + i;
            if (tx < 0 || tx >= width_) continue;
            const unsigned char* s = reinterpret_cast<const unsigned char*>(&rgba[((size_t)j * w + i) * 4]);
            pixels_[(size_t)ty * width_ + tx] = ((uint32_t)s[3] << 24) | ((uint32_t)s[0] << 16) | ((uint32_t)s[1] << 8) | s[2];
        }
    }
    version_++;
}

namespace canvas {

CanvasSurface* get(const Node* node, bool create) {
    auto& map = registry();
    auto it = map.find(node);
    if (it != map.end()) return it->second.get();
    if (!create || !node) return nullptr;
    auto px = [&](const char* name, int fallback) {
        const std::string& v = node->attr(name);
        if (v.empty()) return fallback;
        int n = std::atoi(v.c_str());
        return n >= 0 ? n : fallback;
    };
    auto surface = std::make_unique<CanvasSurface>(px("width", 300), px("height", 150));
    CanvasSurface* raw = surface.get();
    map.emplace(node, std::move(surface));
    return raw;
}

void forget(const Node* node) {
    registry().erase(node);
    dirty_set().erase(node);
}

void clear() {
    registry().clear();
    dirty_set().clear();
}

void mark_dirty(const Node* node) { dirty_set().insert(node); }

std::vector<const Node*> take_dirty() {
    std::vector<const Node*> out(dirty_set().begin(), dirty_set().end());
    dirty_set().clear();
    return out;
}

void set_text_backend(TextBackend b) { backend() = std::move(b); }
const TextBackend& text_backend() { return backend(); }

void set_image_source(ImageSource source) { image_source() = std::move(source); }

static std::function<void(const Node*)>& image_loader() {
    static std::function<void(const Node*)> loader;
    return loader;
}
void set_image_loader(std::function<void(const Node*)> loader) { image_loader() = std::move(loader); }
void request_image(const Node* node) {
    if (image_loader()) image_loader()(node);
}
SDL_Surface* image_for(const Node* node) { return image_source() ? image_source()(node) : nullptr; }

bool parse_font(const std::string& css, FontKey& out) {
    std::vector<std::string> words;
    std::string cur;
    char quote = 0;
    for (char c : css) {
        if (quote) {
            cur += c;
            if (c == quote) quote = 0;
        } else if (c == '"' || c == '\'') {
            quote = c;
            cur += c;
        } else if (c == ' ' || c == '\t') {
            if (!cur.empty()) words.push_back(cur);
            cur.clear();
        } else {
            cur += c;
        }
    }
    if (!cur.empty()) words.push_back(cur);
    FontKey key;
    key.px = 0;
    size_t i = 0;
    for (; i < words.size(); i++) {
        std::string w = words[i];
        for (char& c : w) c = (char)std::tolower((unsigned char)c);
        if (w == "italic" || w == "oblique") {
            key.italic = true;
        } else if (w == "bold" || w == "bolder") {
            key.weight = 700;
        } else if (w == "lighter") {
            key.weight = 300;
        } else if (w == "normal" || w == "small-caps") {
        } else if (w.size() == 3 && std::isdigit((unsigned char)w[0]) && w[1] == '0' && w[2] == '0') {
            key.weight = std::atoi(w.c_str());
        } else {
            std::string size = w.substr(0, w.find('/'));
            char* end = nullptr;
            double v = std::strtod(size.c_str(), &end);
            if (end == size.c_str() || v <= 0) return false;
            std::string unit(end);
            if (unit == "px") key.px = (int)std::lround(v);
            else if (unit == "pt") key.px = (int)std::lround(v * 4 / 3);
            else if (unit == "em" || unit == "rem") key.px = (int)std::lround(v * 16);
            else if (unit == "%") key.px = (int)std::lround(v * 16 / 100);
            else return false;
            i++;
            break;
        }
    }
    if (key.px <= 0 || i >= words.size()) return false;
    std::string family;
    for (; i < words.size(); i++) family += (family.empty() ? "" : " ") + words[i];
    std::string low = family;
    for (char& c : low) c = (char)std::tolower((unsigned char)c);
    key.px = std::min(key.px, 1000);
    key.bold = key.weight >= 600;
    key.mono = low.find("mono") != std::string::npos || low.find("courier") != std::string::npos ||
               low.find("consolas") != std::string::npos;
    key.family = webfonts::resolve_family(family);
    out = key;
    return true;
}

bool parse_color(const std::string& css, uint32_t& argb) {
    uint32_t rgb = 0;
    float alpha = 1;
    if (!css_color(css, rgb, alpha)) return false;
    argb = ((uint32_t)std::lround(std::max(0.0f, std::min(1.0f, alpha)) * 255) << 24) | (rgb & 0xFFFFFF);
    return true;
}

std::string encode_png(const CanvasSurface& surface) {
    int w = std::max(1, surface.width()), h = std::max(1, surface.height());
    std::string raw;
    raw.reserve((size_t)(w * 4 + 1) * h);
    for (int y = 0; y < h; y++) {
        raw += '\0';
        for (int x = 0; x < w; x++) {
            uint32_t c = (x < surface.width() && y < surface.height()) ? surface.pixels()[(size_t)y * surface.width() + x] : 0;
            raw += (char)((c >> 16) & 255);
            raw += (char)((c >> 8) & 255);
            raw += (char)(c & 255);
            raw += (char)(c >> 24);
        }
    }
    uLongf size = compressBound(raw.size());
    std::string packed(size, '\0');
    if (compress2(reinterpret_cast<Bytef*>(&packed[0]), &size, reinterpret_cast<const Bytef*>(raw.data()), raw.size(), 6) != Z_OK) {
        return std::string();
    }
    packed.resize(size);
    std::string out("\x89PNG\r\n\x1a\n", 8);
    auto be32 = [](std::string& s, uint32_t v) {
        for (int i = 3; i >= 0; i--) s += (char)((v >> (i * 8)) & 255);
    };
    auto chunk = [&](const char* type, const std::string& data) {
        be32(out, (uint32_t)data.size());
        std::string body = std::string(type, 4) + data;
        out += body;
        be32(out, (uint32_t)crc32(0, reinterpret_cast<const Bytef*>(body.data()), (uInt)body.size()));
    };
    std::string ihdr;
    be32(ihdr, (uint32_t)w);
    be32(ihdr, (uint32_t)h);
    ihdr += std::string("\x08\x06\x00\x00\x00", 5);
    chunk("IHDR", ihdr);
    chunk("IDAT", packed);
    chunk("IEND", std::string());
    return out;
}

}  // namespace canvas
