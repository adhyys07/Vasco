#include "ui/render.h"

#include <SDL.h>
#include <SDL_ttf.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_MULTIPLE_MASTERS_H

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

#include "css/fonts.h"
#include "ui/images.h"
#include "media/media.h"

namespace {

// Variable web fonts open at their default instance; this moves the wght axis to the CSS weight.
// SDL_ttf keeps the FreeType face as the first member of TTF_Font; the family-name pointer check
// makes sure that is still true before the face is used.
void set_font_weight(TTF_Font* font, int weight, int px) {
    FT_Face face = *reinterpret_cast<FT_Face*>(font);
    if (!face || TTF_FontFaceFamilyName(font) != face->family_name || !FT_HAS_MULTIPLE_MASTERS(face)) return;
    FT_MM_Var* mm = nullptr;
    if (FT_Get_MM_Var(face, &mm) != 0 || !mm) return;
    std::vector<FT_Fixed> coords(mm->num_axis);
    bool changed = false;
    if (FT_Get_Var_Design_Coordinates(face, mm->num_axis, coords.data()) == 0) {
        for (FT_UInt i = 0; i < mm->num_axis; i++) {
            if (mm->axis[i].tag != FT_MAKE_TAG('w', 'g', 'h', 't')) continue;
            coords[i] = std::clamp((FT_Fixed)weight * 65536, mm->axis[i].minimum, mm->axis[i].maximum);
            changed = true;
        }
    }
    if (changed) changed = FT_Set_Var_Design_Coordinates(face, mm->num_axis, coords.data()) == 0;
    FT_Done_MM_Var(face->glyph->library, mm);
    if (changed) TTF_SetFontSize(font, px);
}

struct FontFiles {
    std::string regular, bold, italic, mono;
};

bool file_exists(const char* path) {
    SDL_RWops* f = SDL_RWFromFile(path, "rb");
    if (!f) return false;
    SDL_RWclose(f);
    return true;
}

struct Candidate {
    const char* regular;
    const char* bold;
    const char* italic;
    const char* mono;
};

bool find_fonts(FontFiles& out, std::string& err) {
    static const Candidate candidates[] = {
        {"C:/Windows/Fonts/arial.ttf", "C:/Windows/Fonts/arialbd.ttf",
         "C:/Windows/Fonts/ariali.ttf", "C:/Windows/Fonts/consola.ttf"},
        {"C:/Windows/Fonts/segoeui.ttf", "C:/Windows/Fonts/segoeuib.ttf",
         "C:/Windows/Fonts/segoeui.ttf", "C:/Windows/Fonts/consola.ttf"},
        {"/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
         "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
         "/usr/share/fonts/truetype/dejavu/DejaVuSans-Oblique.ttf",
         "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf"},
        {"/usr/share/fonts/TTF/DejaVuSans.ttf", "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf",
         "/usr/share/fonts/TTF/DejaVuSans-Oblique.ttf", "/usr/share/fonts/TTF/DejaVuSansMono.ttf"},
        {"/usr/share/fonts/liberation/LiberationSans-Regular.ttf",
         "/usr/share/fonts/liberation/LiberationSans-Bold.ttf",
         "/usr/share/fonts/liberation/LiberationSans-Italic.ttf",
         "/usr/share/fonts/liberation/LiberationMono-Regular.ttf"},
        {"/System/Library/Fonts/Supplemental/Arial.ttf",
         "/System/Library/Fonts/Supplemental/Arial Bold.ttf",
         "/System/Library/Fonts/Supplemental/Arial Italic.ttf",
         "/System/Library/Fonts/Menlo.ttc"},
    };

    for (const Candidate& c : candidates) {
        if (!file_exists(c.regular)) continue;
        out.regular = c.regular;
        out.bold = file_exists(c.bold) ? c.bold : c.regular;
        out.italic = file_exists(c.italic) ? c.italic : c.regular;
        out.mono = file_exists(c.mono) ? c.mono : c.regular;
        return true;
    }

    err = "no usable font found. Tried:";
    for (const Candidate& c : candidates) err += std::string("\n  ") + c.regular;
    return false;
}

std::vector<std::string> find_fallback_fonts() {
    static const char* const candidates[] = {
        "C:/Windows/Fonts/Nirmala.ttc",
        "C:/Windows/Fonts/NirmalaUI.ttf",
        "C:/Windows/Fonts/seguisym.ttf",
        "C:/Windows/Fonts/seguiemj.ttf",
        "C:/Windows/Fonts/tahoma.ttf",
        "C:/Windows/Fonts/LeelawUI.ttf",
        "C:/Windows/Fonts/msyh.ttc",
        "C:/Windows/Fonts/YuGothR.ttc",
        "C:/Windows/Fonts/malgun.ttf",
        "C:/Windows/Fonts/ebrima.ttf",
        "C:/Windows/Fonts/gadugi.ttf",
        "C:/Windows/Fonts/mvboli.ttf",
        "/usr/share/fonts/noto/NotoSansDevanagari-Regular.ttf",
        "/usr/share/fonts/truetype/noto/NotoSansDevanagari-Regular.ttf",
        "/usr/share/fonts/truetype/noto/NotoSansBengali-Regular.ttf",
        "/usr/share/fonts/truetype/noto/NotoSansTamil-Regular.ttf",
        "/usr/share/fonts/truetype/noto/NotoSansArabic-Regular.ttf",
        "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/truetype/noto/NotoColorEmoji.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/System/Library/Fonts/Supplemental/Devanagari Sangam MN.ttc",
        "/System/Library/Fonts/Supplemental/Arial Unicode.ttf",
        "/System/Library/Fonts/PingFang.ttc",
        "/System/Library/Fonts/Apple Color Emoji.ttc",
    };
    std::vector<std::string> out;
    for (const char* path : candidates) {
        if (file_exists(path)) out.push_back(path);
    }
    return out;
}

struct ScriptInfo {
    const char* tag;
    bool rtl;
};

ScriptInfo script_of(uint32_t cp) {
    struct Range {
        uint32_t lo, hi;
        const char* tag;
        bool rtl;
    };
    static const Range ranges[] = {
        {0x0590, 0x05FF, "Hebr", true}, {0x0600, 0x06FF, "Arab", true}, {0x0750, 0x077F, "Arab", true},
        {0x08A0, 0x08FF, "Arab", true}, {0xFB50, 0xFDFF, "Arab", true}, {0xFE70, 0xFEFF, "Arab", true},
        {0x0900, 0x097F, "Deva", false}, {0x0980, 0x09FF, "Beng", false}, {0x0A00, 0x0A7F, "Guru", false},
        {0x0A80, 0x0AFF, "Gujr", false}, {0x0B00, 0x0B7F, "Orya", false}, {0x0B80, 0x0BFF, "Taml", false},
        {0x0C00, 0x0C7F, "Telu", false}, {0x0C80, 0x0CFF, "Knda", false}, {0x0D00, 0x0D7F, "Mlym", false},
        {0x0D80, 0x0DFF, "Sinh", false}, {0x0E00, 0x0E7F, "Thai", false}, {0x0E80, 0x0EFF, "Laoo", false},
        {0x0F00, 0x0FFF, "Tibt", false}, {0x1000, 0x109F, "Mymr", false}, {0x1780, 0x17FF, "Khmr", false},
        {0xA8E0, 0xA8FF, "Deva", false},
    };
    for (const Range& r : ranges) {
        if (cp >= r.lo && cp <= r.hi) return {r.tag, r.rtl};
    }
    return {nullptr, false};
}

bool is_joiner(uint32_t cp) {
    return cp == 0x200C || cp == 0x200D || (cp >= 0x0300 && cp <= 0x036F) || (cp >= 0x1AB0 && cp <= 0x1AFF) ||
           (cp >= 0x20D0 && cp <= 0x20FF) || (cp >= 0xFE00 && cp <= 0xFE0F) || (cp >= 0xFE20 && cp <= 0xFE2F) ||
           (cp >= 0x1F3FB && cp <= 0x1F3FF) || (cp >= 0xE0100 && cp <= 0xE01EF);
}

uint32_t next_codepoint(const std::string& s, size_t& i) {
    unsigned char c = (unsigned char)s[i];
    int extra = c < 0x80 ? 0 : (c >> 5) == 0x6 ? 1 : (c >> 4) == 0xE ? 2 : (c >> 3) == 0x1E ? 3 : 0;
    uint32_t cp = extra == 0 ? c : extra == 1 ? (c & 0x1F) : extra == 2 ? (c & 0x0F) : (c & 0x07);
    i++;
    for (int k = 0; k < extra && i < s.size(); k++, i++) {
        unsigned char cc = (unsigned char)s[i];
        if ((cc & 0xC0) != 0x80) break;
        cp = (cp << 6) | (cc & 0x3F);
    }
    return cp;
}

bool is_ascii(const std::string& s) {
    for (char c : s) {
        if ((unsigned char)c >= 0x80) return false;
    }
    return true;
}

bool rtl_follows(const std::string& text, size_t i, const char* script) {
    while (i < text.size()) {
        uint32_t cp = next_codepoint(text, i);
        if ((cp < 0x80 && !std::isalpha((int)cp)) || cp == 0xA0 || is_joiner(cp)) continue;
        return script_of(cp).tag == script;
    }
    return false;
}

struct Segment {
    std::string text;
    TTF_Font* font = nullptr;
    const char* script = nullptr;
    bool rtl = false;
};

void prepare(const Segment& seg) {
    if (!seg.script) return;
    TTF_SetFontScriptName(seg.font, seg.script);
    TTF_SetFontDirection(seg.font, seg.rtl ? TTF_DIRECTION_RTL : TTF_DIRECTION_LTR);
}

void restore(const Segment& seg) {
    if (!seg.script) return;
    TTF_SetFontScriptName(seg.font, "Zzzz");
    TTF_SetFontDirection(seg.font, TTF_DIRECTION_LTR);
}

SDL_Color to_sdl_color(uint32_t rgb) {
    SDL_Color c;
    c.r = (Uint8)((rgb >> 16) & 0xFF);
    c.g = (Uint8)((rgb >> 8) & 0xFF);
        c.b = (Uint8)(rgb & 0xFF);
    c.a = 255;
    return c;
}

SDL_SystemCursor system_cursor(Cursor cursor) {
    switch (cursor) {
        case Cursor::Pointer:
        case Cursor::Grab:
        case Cursor::Grabbing: return SDL_SYSTEM_CURSOR_HAND;
        case Cursor::Text:
        case Cursor::VerticalText: return SDL_SYSTEM_CURSOR_IBEAM;
        case Cursor::Wait: return SDL_SYSTEM_CURSOR_WAIT;
        case Cursor::Progress: return SDL_SYSTEM_CURSOR_WAITARROW;
        case Cursor::Crosshair:
        case Cursor::Cell: return SDL_SYSTEM_CURSOR_CROSSHAIR;
        case Cursor::Move:
        case Cursor::AllScroll: return SDL_SYSTEM_CURSOR_SIZEALL;
        case Cursor::NotAllowed: return SDL_SYSTEM_CURSOR_NO;
        case Cursor::ResizeEW: return SDL_SYSTEM_CURSOR_SIZEWE;
        case Cursor::ResizeNS: return SDL_SYSTEM_CURSOR_SIZENS;
        case Cursor::ResizeNESW: return SDL_SYSTEM_CURSOR_SIZENESW;
        case Cursor::ResizeNWSE: return SDL_SYSTEM_CURSOR_SIZENWSE;
        default: return SDL_SYSTEM_CURSOR_ARROW;  // SDL2 has no help/zoom/copy/alias shapes
    }
}

}

namespace {

constexpr float kShapePi = 3.14159265f;

Uint32 argb(float a, uint32_t rgb) {
    int alpha = (int)std::lround(std::clamp(a, 0.0f, 1.0f) * 255.0f);
    return ((Uint32)alpha << 24) | (rgb & 0xFFFFFFu);
}

void fit_radii(const int in_x[4], const int in_y[4], int w, int h, float rx[4], float ry[4]) {
    float k = 1;
    auto limit = [&k](float sum, int side) {
        if (sum > side && sum > 0) k = std::min(k, side / sum);
    };
    limit((float)std::max(0, in_x[0]) + std::max(0, in_x[1]), w);
    limit((float)std::max(0, in_x[3]) + std::max(0, in_x[2]), w);
    limit((float)std::max(0, in_y[0]) + std::max(0, in_y[3]), h);
    limit((float)std::max(0, in_y[1]) + std::max(0, in_y[2]), h);
    for (int i = 0; i < 4; i++) {
        rx[i] = std::max(0, in_x[i]) * k;
        ry[i] = std::max(0, in_y[i]) * k;
        if (rx[i] <= 0 || ry[i] <= 0) rx[i] = ry[i] = 0;
    }
}

std::string radii_key(const float rx[4], const float ry[4]) {
    std::string k;
    for (int i = 0; i < 4; i++) {
        k += std::to_string((int)std::lround(rx[i] * 4)) + "," + std::to_string((int)std::lround(ry[i] * 4)) + ";";
    }
    return k;
}

bool inside_rounded(float x, float y, float w, float h, const float rx[4], const float ry[4]) {
    if (x < 0 || y < 0 || x > w || y > h) return false;
    float cx, cy, a, b;
    if (x < rx[0] && y < ry[0]) {
        a = rx[0]; b = ry[0]; cx = a; cy = b;
    } else if (x > w - rx[1] && y < ry[1]) {
        a = rx[1]; b = ry[1]; cx = w - a; cy = b;
    } else if (x > w - rx[2] && y > h - ry[2]) {
        a = rx[2]; b = ry[2]; cx = w - a; cy = h - b;
    } else if (x < rx[3] && y > h - ry[3]) {
        a = rx[3]; b = ry[3]; cx = a; cy = h - b;
    } else {
        return true;
    }
    float dx = (x - cx) / a;
    float dy = (y - cy) / b;
    return dx * dx + dy * dy <= 1;
}

float rounded_coverage(int px, int py, float w, float h, const float rx[4], const float ry[4]) {
    float x0 = (float)px, y0 = (float)py, x1 = x0 + 1, y1 = y0 + 1;
    if (x1 <= 0 || y1 <= 0 || x0 >= w || y0 >= h) return 0;
    bool corner = (x0 < rx[0] && y0 < ry[0]) || (x1 > w - rx[1] && y0 < ry[1]) ||
                  (x1 > w - rx[2] && y1 > h - ry[2]) || (x0 < rx[3] && y1 > h - ry[3]);
    if (!corner) return (std::min(x1, w) - std::max(x0, 0.0f)) * (std::min(y1, h) - std::max(y0, 0.0f));
    int hits = 0;
    for (int j = 0; j < 4; j++) {
        for (int i = 0; i < 4; i++) {
            if (inside_rounded(x0 + (i + 0.5f) / 4, y0 + (j + 0.5f) / 4, w, h, rx, ry)) hits++;
        }
    }
    return hits / 16.0f;
}

float rounded_distance(float x, float y, float w, float h, const float rx[4], const float ry[4]) {
    float hx = w / 2, hy = h / 2;
    float px = x - hx, py = y - hy;
    int corner = py < 0 ? (px < 0 ? 0 : 1) : (px < 0 ? 3 : 2);
    float r = std::min(std::min(hx, hy), (rx[corner] + ry[corner]) / 2);
    float qx = std::fabs(px) - hx + r;
    float qy = std::fabs(py) - hy + r;
    float outside = std::hypot(std::max(qx, 0.0f), std::max(qy, 0.0f));
    return outside + std::min(std::max(qx, qy), 0.0f) - r;
}



struct GradientSampler {
    struct Stop {
        float t;
        float c[4];
    };
    std::vector<Stop> stops;
    bool radial = false;
    bool repeating = false;
    float cx = 0, cy = 0, ux = 0, uy = -1, length = 1, rx = 1, ry = 1;

    static float resolve(const Length& l, float base) { return l.px + l.percent * base / 100.0f; }

    GradientSampler(const Gradient& g, float w, float h) {
        radial = g.radial;
        repeating = g.repeating;
        if (!radial) {
            float theta = g.angle * kShapePi / 180.0f;
            if (g.to_x != 0 && g.to_y != 0) theta = std::atan2(g.to_x * h, -g.to_y * w);
            ux = std::sin(theta);
            uy = -std::cos(theta);
            length = std::max(0.001f, std::fabs(w * ux) + std::fabs(h * uy));
            cx = w / 2;
            cy = h / 2;
        } else {
            cx = resolve(g.at_x, w);
            cy = resolve(g.at_y, h);
            float sx_min = std::min(std::fabs(cx), std::fabs(w - cx));
            float sx_max = std::max(std::fabs(cx), std::fabs(w - cx));
            float sy_min = std::min(std::fabs(cy), std::fabs(h - cy));
            float sy_max = std::max(std::fabs(cy), std::fabs(h - cy));
            const float root2 = 1.41421356f;
            switch (g.size) {
                case 0:
                    rx = sx_min;
                    ry = sy_min;
                    if (g.circle) rx = ry = std::min(sx_min, sy_min);
                    break;
                case 1:
                    if (g.circle) {
                        rx = ry = std::hypot(sx_min, sy_min);
                    } else {
                        rx = sx_min * root2;
                        ry = sy_min * root2;
                    }
                    break;
                case 2:
                    rx = sx_max;
                    ry = sy_max;
                    if (g.circle) rx = ry = std::max(sx_max, sy_max);
                    break;
                case 4:
                    rx = resolve(g.size_x, w);
                    ry = g.circle ? rx : resolve(g.size_y, h);
                    break;
                default:
                    if (g.circle) {
                        rx = ry = std::hypot(sx_max, sy_max);
                    } else {
                        rx = sx_max * root2;
                        ry = sy_max * root2;
                    }
                    break;
            }
            rx = std::max(rx, 0.001f);
            ry = std::max(ry, 0.001f);
            length = rx;
        }

        size_t n = g.stops.size();
        if (n == 0) return;
        std::vector<float> pos(n, 0);
        std::vector<bool> known(n, false);
        for (size_t i = 0; i < n; i++) {
            if (g.stops[i].has_pos) {
                pos[i] = resolve(g.stops[i].pos, length) / length;
                known[i] = true;
            }
        }
        if (!known[0]) {
            pos[0] = 0;
            known[0] = true;
        }
        if (!known[n - 1]) {
            pos[n - 1] = 1;
            known[n - 1] = true;
        }
        float highest = pos[0];
        for (size_t i = 1; i < n; i++) {
            if (!known[i]) continue;
            pos[i] = std::max(pos[i], highest);
            highest = pos[i];
        }
        for (size_t i = 1; i < n; i++) {
            if (known[i]) continue;
            size_t j = i;
            while (!known[j]) j++;
            float a = pos[i - 1], b = pos[j];
            for (size_t k = i; k < j; k++) pos[k] = a + (b - a) * (float)(k - i + 1) / (float)(j - i + 1);
            i = j;
        }
        for (size_t i = 0; i < n; i++) {
            const GradientStop& s = g.stops[i];
            float a = std::clamp(s.alpha, 0.0f, 1.0f);
            Stop st;
            st.t = pos[i];
            st.c[0] = ((s.rgb >> 16) & 0xFF) / 255.0f * a;
            st.c[1] = ((s.rgb >> 8) & 0xFF) / 255.0f * a;
            st.c[2] = (s.rgb & 0xFF) / 255.0f * a;
            st.c[3] = a;
            stops.push_back(st);
        }
    }

    void at(float x, float y, float out[4]) const {
        for (int c = 0; c < 4; c++) out[c] = 0;
        if (stops.empty()) return;
        float t;
        if (radial) {
            float ex = (x - cx) / rx, ey = (y - cy) / ry;
            t = std::sqrt(ex * ex + ey * ey);
        } else {
            t = ((x - cx) * ux + (y - cy) * uy) / length + 0.5f;
        }
        float first = stops.front().t, last = stops.back().t;
        if (repeating && last - first > 1e-4f) {
            float span = last - first;
            t = first + std::fmod(t - first, span);
            if (t < first) t += span;
        }
        const Stop* pick = nullptr;
        if (t <= first) pick = &stops.front();
        if (t >= last) pick = &stops.back();
        if (!pick) {
            for (size_t i = 1; i < stops.size(); i++) {
                if (t > stops[i].t) continue;
                const Stop& a = stops[i - 1];
                const Stop& b = stops[i];
                float span = b.t - a.t;
                float k = span > 1e-6f ? (t - a.t) / span : 1.0f;
                for (int c = 0; c < 4; c++) out[c] = a.c[c] + (b.c[c] - a.c[c]) * k;
                return;
            }
            pick = &stops.back();
        }
        for (int c = 0; c < 4; c++) out[c] = pick->c[c];
    }
};

}  // namespace


struct Renderer::Impl {
    SDL_Window* window = nullptr;
    SDL_Renderer* renderer = nullptr;
    FontFiles files;
    std::map<FontKey, TTF_Font*> fonts;
    int web_generation = -1;
    std::vector<std::shared_ptr<const std::string>> web_bytes;
    std::vector<std::string> fallback_files;
    std::map<std::tuple<size_t, int, bool, bool>, TTF_Font*> fallback_fonts;
    std::unordered_map<uint64_t, int> coverage;
    std::map<std::string, SDL_Texture*> textures;
    std::unordered_map<std::string, SDL_Texture*> shapes;
    ImageStore* images = nullptr;
    std::unordered_map<uint64_t, SDL_Texture*> image_textures;
    MediaManager* media = nullptr;
    SDL_Texture* layer = nullptr;
    int layer_w = 0;
    int layer_h = 0;
    struct VideoTexture {
        SDL_Texture* texture = nullptr;
        int w = 0;
        int h = 0;
        uint64_t version = 0;
    };
    std::unordered_map<int, VideoTexture> video_textures;
    std::map<int, SDL_Cursor*> system_cursors;
    std::unordered_map<uint64_t, SDL_Cursor*> custom_cursors;
    SDL_Cursor* current_cursor = nullptr;
    bool cursor_hidden = false;

    SDL_Texture* image_texture(const ImageStore::FrameRef& frame) {
        auto it = image_textures.find(frame.key);
        if (it != image_textures.end()) return it->second;
        if (image_textures.size() > 512) clear_image_textures();
        SDL_Texture* texture = SDL_CreateTextureFromSurface(renderer, frame.surface);
        if (texture) {
            SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND);
            SDL_SetTextureScaleMode(texture, SDL_ScaleModeLinear);
        }
        image_textures[frame.key] = texture;
        return texture;
    }

    void clear_image_textures() {
        for (auto& kv : image_textures) {
            if (kv.second) SDL_DestroyTexture(kv.second);
        }
        image_textures.clear();
    }

    void forget_evicted() {
        if (!images) return;
        for (uint64_t key : images->take_evicted()) {
            auto it = image_textures.find(key);
            if (it != image_textures.end()) {
                if (it->second) SDL_DestroyTexture(it->second);
                image_textures.erase(it);
            }
            auto c = custom_cursors.find(key);
            if (c != custom_cursors.end()) {
                if (c->second == current_cursor) {
                    SDL_SetCursor(cursor_for(SDL_SYSTEM_CURSOR_ARROW));
                    current_cursor = nullptr;
                }
                if (c->second) SDL_FreeCursor(c->second);
                custom_cursors.erase(c);
            }
        }
    }

    SDL_Cursor* cursor_for(SDL_SystemCursor id) {
        auto it = system_cursors.find((int)id);
        if (it != system_cursors.end()) return it->second;
        SDL_Cursor* c = SDL_CreateSystemCursor(id);
        system_cursors[(int)id] = c;
        return c;
    }

    void free_cursors() {
        SDL_SetCursor(SDL_GetDefaultCursor());
        for (auto& kv : system_cursors) {
            if (kv.second) SDL_FreeCursor(kv.second);
        }
        for (auto& kv : custom_cursors) {
            if (kv.second) SDL_FreeCursor(kv.second);
        }
        system_cursors.clear();
        custom_cursors.clear();
        current_cursor = nullptr;
    }

    void fill(const SDL_Rect& d, uint32_t rgb, uint8_t alpha, float angle) {
        if (alpha == 0 || d.w <= 0 || d.h <= 0) return;
        if (angle == 0) {
            SDL_SetRenderDrawColor(renderer, (Uint8)((rgb >> 16) & 0xFF), (Uint8)((rgb >> 8) & 0xFF),
                                   (Uint8)(rgb & 0xFF), alpha);
            SDL_RenderFillRect(renderer, &d);
            return;
        }
        float cx = d.x + d.w / 2.0f;
        float cy = d.y + d.h / 2.0f;
        float rad = angle * 3.14159265f / 180.0f;
        float c = std::cos(rad);
        float s = std::sin(rad);
        const float corners[4][2] = {{-d.w / 2.0f, -d.h / 2.0f},
                                     {d.w / 2.0f, -d.h / 2.0f},
                                     {d.w / 2.0f, d.h / 2.0f},
                                     {-d.w / 2.0f, d.h / 2.0f}};
        SDL_Color color = to_sdl_color(rgb);
        color.a = alpha;
        SDL_Vertex v[4];
        for (int i = 0; i < 4; i++) {
            v[i].position.x = cx + corners[i][0] * c - corners[i][1] * s;
            v[i].position.y = cy + corners[i][0] * s + corners[i][1] * c;
            v[i].color = color;
            v[i].tex_coord.x = 0;
            v[i].tex_coord.y = 0;
        }
        const int indices[6] = {0, 1, 2, 0, 2, 3};
        SDL_RenderGeometry(renderer, nullptr, v, 4, indices, 6);
    }

    void draw_image(const RectCmd& r, int dx, int dy, const SDL_Rect& clip) {
        if (!images || r.alpha == 0 || r.w <= 0 || r.h <= 0 || r.tile_w <= 0 || r.tile_h <= 0) return;
        ImageStore::FrameRef frame = images->frame(r.image, r.tile_w, r.tile_h);
        if (!frame.surface) return;
        SDL_Texture* texture = image_texture(frame);
        if (!texture) return;
        SDL_SetTextureAlphaMod(texture, r.alpha);

        if (r.angle != 0) {
            SDL_FRect dest{(float)(r.tile_x + dx), (float)(r.tile_y + dy), (float)r.tile_w, (float)r.tile_h};
            SDL_FPoint centre{r.x + r.w / 2.0f - r.tile_x, r.y + r.h / 2.0f - r.tile_y};
            SDL_RenderCopyExF(renderer, texture, nullptr, &dest, r.angle, &centre, SDL_FLIP_NONE);
            return;
        }

        SDL_Rect area{r.x + dx, r.y + dy, r.w, r.h};
        SDL_Rect visible;
        if (!SDL_IntersectRect(&area, &clip, &visible)) return;

        int ox = r.tile_x + dx;
        int oy = r.tile_y + dy;
        int x0 = ox, x1 = ox + 1;
        int y0 = oy, y1 = oy + 1;
        if (r.repeat_x) {
            x0 = ox + (int)std::floor((visible.x - ox) / (double)r.tile_w) * r.tile_w;
            x1 = visible.x + visible.w;
        }
        if (r.repeat_y) {
            y0 = oy + (int)std::floor((visible.y - oy) / (double)r.tile_h) * r.tile_h;
            y1 = visible.y + visible.h;
        }

        SDL_RenderSetClipRect(renderer, &visible);
        int drawn = 0;
        for (int y = y0; y < y1 && drawn < 4096; y += r.tile_h) {
            for (int x = x0; x < x1 && drawn < 4096; x += r.tile_w) {
                SDL_Rect dest{x, y, r.tile_w, r.tile_h};
                SDL_RenderCopy(renderer, texture, nullptr, &dest);
                drawn++;
            }
        }
        SDL_RenderSetClipRect(renderer, &clip);
    }

    void clear_shapes() {
        for (auto& kv : shapes) {
            if (kv.second) SDL_DestroyTexture(kv.second);
        }
        shapes.clear();
    }

    template <typename Paint>
    SDL_Texture* shape(const std::string& key, int w, int h, Paint paint) {
        auto it = shapes.find(key);
        if (it != shapes.end()) return it->second;
        if (w <= 0 || h <= 0 || w > 4096 || h > 4096) return nullptr;
        if (shapes.size() > 400) clear_shapes();
        SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ARGB8888);
        if (!surface) return nullptr;
        SDL_LockSurface(surface);
        for (int y = 0; y < h; y++) {
            Uint32* row = (Uint32*)((Uint8*)surface->pixels + y * surface->pitch);
            for (int x = 0; x < w; x++) row[x] = paint(x, y);
        }
        SDL_UnlockSurface(surface);
        SDL_Texture* texture = SDL_CreateTextureFromSurface(renderer, surface);
        SDL_FreeSurface(surface);
        if (texture) SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND);
        shapes[key] = texture;
        return texture;
    }

    // Draws a texture whose middle row/column is uniform, stretching only the middle.
    void nine_patch(SDL_Texture* t, int tw, int th, int l, int r, int top, int bottom, const SDL_Rect& d) {
        int sx[4] = {0, tw, tw, tw}, dx[4] = {d.x, d.x + d.w, d.x + d.w, d.x + d.w};
        int sy[4] = {0, th, th, th}, dy[4] = {d.y, d.y + d.h, d.y + d.h, d.y + d.h};
        int nx = 1, ny = 1;
        if (tw != d.w) {
            nx = 3;
            sx[1] = l; sx[2] = tw - r; sx[3] = tw;
            dx[1] = d.x + l; dx[2] = d.x + d.w - r; dx[3] = d.x + d.w;
        }
        if (th != d.h) {
            ny = 3;
            sy[1] = top; sy[2] = th - bottom; sy[3] = th;
            dy[1] = d.y + top; dy[2] = d.y + d.h - bottom; dy[3] = d.y + d.h;
        }
        for (int j = 0; j < ny; j++) {
            for (int i = 0; i < nx; i++) {
                SDL_Rect src{sx[i], sy[j], sx[i + 1] - sx[i], sy[j + 1] - sy[j]};
                SDL_Rect dst{dx[i], dy[j], dx[i + 1] - dx[i], dy[j + 1] - dy[j]};
                if (src.w > 0 && src.h > 0 && dst.w > 0 && dst.h > 0) SDL_RenderCopy(renderer, t, &src, &dst);
            }
        }
    }

    void rounded_fill(const RectCmd& r, const SDL_Rect& d) {
        if (r.alpha == 0 || d.w <= 0 || d.h <= 0) return;
        float rx[4], ry[4];
        fit_radii(r.rx, r.ry, d.w, d.h, rx, ry);
        int left = (int)std::ceil(std::max(rx[0], rx[3]));
        int right = (int)std::ceil(std::max(rx[1], rx[2]));
        int top = (int)std::ceil(std::max(ry[0], ry[1]));
        int bottom = (int)std::ceil(std::max(ry[2], ry[3]));
        int tw = d.w > left + right + 2 ? left + right + 2 : d.w;
        int th = d.h > top + bottom + 2 ? top + bottom + 2 : d.h;
        std::string key = "f" + radii_key(rx, ry) + std::to_string(tw) + "x" + std::to_string(th);
        SDL_Texture* t = shape(key, tw, th, [&](int x, int y) {
            return argb(rounded_coverage(x, y, (float)tw, (float)th, rx, ry), 0xFFFFFF);
        });
        if (!t) {
            fill(d, r.color, r.alpha, 0);
            return;
        }
        SDL_SetTextureColorMod(t, (Uint8)((r.color >> 16) & 0xFF), (Uint8)((r.color >> 8) & 0xFF),
                               (Uint8)(r.color & 0xFF));
        SDL_SetTextureAlphaMod(t, r.alpha);
        nine_patch(t, tw, th, left, right, top, bottom, d);
    }

    void rounded_ring(const RectCmd& r, const SDL_Rect& d) {
        if (r.alpha == 0 || d.w <= 0 || d.h <= 0) return;
        float rx[4], ry[4];
        fit_radii(r.rx, r.ry, d.w, d.h, rx, ry);
        const int bt = r.ring[0], br = r.ring[1], bb = r.ring[2], bl = r.ring[3];
        const int side_x[4] = {bl, br, br, bl};
        const int side_y[4] = {bt, bt, bb, bb};
        float irx[4], iry[4];
        for (int i = 0; i < 4; i++) {
            irx[i] = std::max(0.0f, rx[i] - side_x[i]);
            iry[i] = std::max(0.0f, ry[i] - side_y[i]);
            if (irx[i] <= 0 || iry[i] <= 0) irx[i] = iry[i] = 0;
        }
        int left = std::max((int)std::ceil(std::max(rx[0], rx[3])), bl);
        int right = std::max((int)std::ceil(std::max(rx[1], rx[2])), br);
        int top = std::max((int)std::ceil(std::max(ry[0], ry[1])), bt);
        int bottom = std::max((int)std::ceil(std::max(ry[2], ry[3])), bb);
        int tw = d.w > left + right + 2 ? left + right + 2 : d.w;
        int th = d.h > top + bottom + 2 ? top + bottom + 2 : d.h;
        std::string key = "r" + radii_key(rx, ry) + std::to_string(tw) + "x" + std::to_string(th);
        for (int i = 0; i < 4; i++) key += "|" + std::to_string(r.ring[i]) + ":" + std::to_string(r.ring_color[i]);
        SDL_Texture* t = shape(key, tw, th, [&](int x, int y) {
            float outer = rounded_coverage(x, y, (float)tw, (float)th, rx, ry);
            if (outer <= 0) return (Uint32)0;
            float inner = rounded_coverage(x - bl, y - bt, (float)(tw - bl - br), (float)(th - bt - bb), irx, iry);
            float c = outer - inner;
            if (c <= 0) return (Uint32)0;
            float px = x + 0.5f, py = y + 0.5f;
            int hs = px < tw / 2.0f ? 3 : 1;
            int vs = py < th / 2.0f ? 0 : 2;
            float hd = hs == 3 ? px : tw - px;
            float vd = vs == 0 ? py : th - py;
            float hw = (float)r.ring[hs], vw = (float)r.ring[vs];
            int side = hw <= 0 ? vs : (vw <= 0 ? hs : (vd / vw < hd / hw ? vs : hs));
            uint32_t colour = r.ring_color[side];
            if ((colour >> 24) != 0) return (Uint32)0;
            return argb(c, colour);
        });
        if (!t) return;
        SDL_SetTextureColorMod(t, 255, 255, 255);
        SDL_SetTextureAlphaMod(t, r.alpha);
        nine_patch(t, tw, th, left, right, top, bottom, d);
    }

    void draw_gradient(const RectCmd& r, const SDL_Rect& d) {
        if (!r.gradient || r.alpha == 0 || d.w <= 0 || d.h <= 0) return;
        float rx[4], ry[4];
        fit_radii(r.rx, r.ry, d.w, d.h, rx, ry);
        bool rounded = r.rounded();
        int tw = std::min(d.w, 1024), th = std::min(d.h, 1024);
        float sx = (float)d.w / tw, sy = (float)d.h / th;
        std::string key = "g" + r.gradient->key + "|" + std::to_string(d.w) + "x" + std::to_string(d.h) +
                          radii_key(rx, ry);
        GradientSampler sampler(*r.gradient, (float)d.w, (float)d.h);
        SDL_Texture* t = shape(key, tw, th, [&](int x, int y) {
            float c[4];
            sampler.at((x + 0.5f) * sx, (y + 0.5f) * sy, c);
            float cover = rounded ? rounded_coverage((int)(x * sx), (int)(y * sy), (float)d.w, (float)d.h, rx, ry) : 1.0f;
            float a = c[3] * cover;
            if (a <= 0.002f || c[3] <= 0) return (Uint32)0;
            uint32_t rgb = ((uint32_t)std::lround(std::clamp(c[0] / c[3], 0.0f, 1.0f) * 255) << 16) |
                           ((uint32_t)std::lround(std::clamp(c[1] / c[3], 0.0f, 1.0f) * 255) << 8) |
                           (uint32_t)std::lround(std::clamp(c[2] / c[3], 0.0f, 1.0f) * 255);
            return argb(a, rgb);
        });
        if (!t) return;
        SDL_SetTextureColorMod(t, 255, 255, 255);
        SDL_SetTextureAlphaMod(t, r.alpha);
        if (r.angle != 0) {
            SDL_RenderCopyEx(renderer, t, nullptr, &d, r.angle, nullptr, SDL_FLIP_NONE);
        } else {
            SDL_RenderCopy(renderer, t, nullptr, &d);
        }
    }

    void draw_shadow(const RectCmd& r, int ox, int oy) {
        if (r.alpha == 0) return;
        float blur = (float)std::max(0, r.blur);
        float sigma = blur / 2;
        float scale = sigma > 0 ? 1.0f / (sigma * 1.41421356f) : 0;
        int pad = (int)std::ceil(blur * 1.5f);
        SDL_Texture* t = nullptr;
        SDL_Rect dest;
        int tw = 0, th = 0, left = 0, right = 0, top = 0, bottom = 0;

        if (r.shadow == 1) {
            int W = r.w + 2 * r.spread, H = r.h + 2 * r.spread;
            if (W <= 0 || H <= 0) return;
            int gx[4], gy[4];
            for (int i = 0; i < 4; i++) {
                gx[i] = r.rx[i] > 0 ? std::max(0, r.rx[i] + r.spread) : 0;
                gy[i] = r.ry[i] > 0 ? std::max(0, r.ry[i] + r.spread) : 0;
            }
            float rx[4], ry[4];
            fit_radii(gx, gy, W, H, rx, ry);
            left = 2 * pad + (int)std::ceil(std::max(rx[0], rx[3]));
            right = 2 * pad + (int)std::ceil(std::max(rx[1], rx[2]));
            top = 2 * pad + (int)std::ceil(std::max(ry[0], ry[1]));
            bottom = 2 * pad + (int)std::ceil(std::max(ry[2], ry[3]));
            int fw = W + 2 * pad, fh = H + 2 * pad;
            tw = fw > left + right + 2 ? left + right + 2 : fw;
            th = fh > top + bottom + 2 ? top + bottom + 2 : fh;
            float bw = (float)(tw - 2 * pad), bh = (float)(th - 2 * pad);
            std::string key = "s" + std::to_string(tw) + "x" + std::to_string(th) + "b" + std::to_string(r.blur) +
                              radii_key(rx, ry);
            t = shape(key, tw, th, [&](int x, int y) {
                float c;
                if (sigma <= 0) {
                    c = rounded_coverage(x - pad, y - pad, bw, bh, rx, ry);
                } else {
                    c = 0.5f * std::erfc(rounded_distance(x + 0.5f - pad, y + 0.5f - pad, bw, bh, rx, ry) * scale);
                }
                return argb(c, 0xFFFFFF);
            });
            dest = SDL_Rect{r.x + ox + r.shadow_dx - r.spread - pad, r.y + oy + r.shadow_dy - r.spread - pad, fw, fh};
        } else {
            if (r.w <= 0 || r.h <= 0) return;
            float rx[4], ry[4];
            fit_radii(r.rx, r.ry, r.w, r.h, rx, ry);
            int hole_x[4], hole_y[4];
            for (int i = 0; i < 4; i++) {
                hole_x[i] = r.rx[i] > 0 ? std::max(0, r.rx[i] - r.spread) : 0;
                hole_y[i] = r.ry[i] > 0 ? std::max(0, r.ry[i] - r.spread) : 0;
            }
            float hrx[4], hry[4];
            fit_radii(hole_x, hole_y, std::max(1, r.w - 2 * r.spread), std::max(1, r.h - 2 * r.spread), hrx, hry);
            int mx = std::abs(r.shadow_dx) + std::abs(r.spread) + 2 * pad;
            int my = std::abs(r.shadow_dy) + std::abs(r.spread) + 2 * pad;
            left = mx + (int)std::ceil(std::max(std::max(rx[0], rx[3]), std::max(hrx[0], hrx[3])));
            right = mx + (int)std::ceil(std::max(std::max(rx[1], rx[2]), std::max(hrx[1], hrx[2])));
            top = my + (int)std::ceil(std::max(std::max(ry[0], ry[1]), std::max(hry[0], hry[1])));
            bottom = my + (int)std::ceil(std::max(std::max(ry[2], ry[3]), std::max(hry[2], hry[3])));
            tw = r.w > left + right + 2 ? left + right + 2 : r.w;
            th = r.h > top + bottom + 2 ? top + bottom + 2 : r.h;
            float hx = (float)(r.shadow_dx + r.spread), hy = (float)(r.shadow_dy + r.spread);
            float hw = (float)(tw - 2 * r.spread), hh = (float)(th - 2 * r.spread);
            std::string key = "n" + std::to_string(tw) + "x" + std::to_string(th) + "|" + std::to_string(r.shadow_dx) +
                              "," + std::to_string(r.shadow_dy) + "," + std::to_string(r.spread) + "," +
                              std::to_string(r.blur) + radii_key(rx, ry) + radii_key(hrx, hry);
            t = shape(key, tw, th, [&](int x, int y) {
                float box = rounded_coverage(x, y, (float)tw, (float)th, rx, ry);
                if (box <= 0) return (Uint32)0;
                float hole = 0;
                if (hw > 0 && hh > 0) {
                    if (sigma <= 0) {
                        hole = rounded_coverage(x - (int)hx, y - (int)hy, hw, hh, hrx, hry);
                    } else {
                        hole = 0.5f * std::erfc(rounded_distance(x + 0.5f - hx, y + 0.5f - hy, hw, hh, hrx, hry) * scale);
                    }
                }
                return argb(box * (1 - hole), 0xFFFFFF);
            });
            dest = SDL_Rect{r.x + ox, r.y + oy, r.w, r.h};
        }
        if (!t) return;
        SDL_SetTextureColorMod(t, (Uint8)((r.color >> 16) & 0xFF), (Uint8)((r.color >> 8) & 0xFF),
                               (Uint8)(r.color & 0xFF));
        SDL_SetTextureAlphaMod(t, r.alpha);
        nine_patch(t, tw, th, left, right, top, bottom, dest);
    }

    SDL_Texture* video_texture(int id) {
        MediaManager::VideoView view;
        if (!media || !media->video_view(id, view) || view.width <= 0 || view.height <= 0) return nullptr;
        VideoTexture& t = video_textures[id];
        if (!t.texture || t.w != view.width || t.h != view.height) {
            if (t.texture) SDL_DestroyTexture(t.texture);
            t.texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_IYUV, SDL_TEXTUREACCESS_STREAMING, view.width,
                                          view.height);
            t.w = view.width;
            t.h = view.height;
            t.version = 0;
            if (!t.texture) return nullptr;
            SDL_SetTextureScaleMode(t.texture, SDL_ScaleModeLinear);
        }
        if (t.version != view.version) {
            SDL_UpdateYUVTexture(t.texture, nullptr, view.planes[0], view.pitch[0], view.planes[1], view.pitch[1],
                                 view.planes[2], view.pitch[2]);
            t.version = view.version;
        }
        return t.texture;
    }

    void forget_videos() {
        for (auto it = video_textures.begin(); it != video_textures.end();) {
            if (media && media->alive(it->first)) {
                ++it;
                continue;
            }
            if (it->second.texture) SDL_DestroyTexture(it->second.texture);
            it = video_textures.erase(it);
        }
    }

    void clear_videos() {
        for (auto& kv : video_textures) {
            if (kv.second.texture) SDL_DestroyTexture(kv.second.texture);
        }
        video_textures.clear();
    }

    void triangle(float x0, float y0, float x1, float y1, float x2, float y2, uint32_t rgb) {
        SDL_Color color = to_sdl_color(rgb);
        color.a = 255;
        SDL_Vertex v[3];
        const float points[3][2] = {{x0, y0}, {x1, y1}, {x2, y2}};
        for (int i = 0; i < 3; i++) {
            v[i].position.x = points[i][0];
            v[i].position.y = points[i][1];
            v[i].color = color;
            v[i].tex_coord.x = 0;
            v[i].tex_coord.y = 0;
        }
        SDL_RenderGeometry(renderer, nullptr, v, 3, nullptr, 0);
    }

    void media_text(const std::string& text, int x, int y, int w, int h, int px, uint32_t color, bool centre) {
        FontKey key;
        key.px = px;
        int tw = 0, th = 0;
        SDL_Texture* texture = texture_for(text, key, color, tw, th);
        if (!texture || w <= 0) return;
        int shown = std::min(tw, w);
        SDL_Rect src{0, 0, shown, th};
        SDL_Rect dest{centre ? x + (w - shown) / 2 : x, y + (h - th) / 2, shown, th};
        SDL_RenderCopy(renderer, texture, &src, &dest);
    }

    void draw_controls(const MediaInfo& info, const SDL_Rect& box) {
        MediaControls c = media_controls(box.x, box.y, box.w, box.h, info.audio);
        uint32_t ink = info.audio ? 0x202124 : 0xFFFFFF;
        uint32_t accent = info.audio ? 0x1A73E8 : 0xFFFFFF;
        if (info.audio) {
            fill(box, 0xF1F3F4, 255, 0);
        } else {
            fill(SDL_Rect{c.bar.x, c.bar.y, c.bar.w, c.bar.h}, 0x000000, 150, 0);
        }
        float px = c.play.x + c.play.w / 2.0f;
        float py = c.play.y + c.play.h / 2.0f;
        if (info.paused) {
            triangle(px - 5, py - 7, px - 5, py + 7, px + 7, py, ink);
        } else {
            fill(SDL_Rect{(int)px - 6, (int)py - 7, 4, 14}, ink, 255, 0);
            fill(SDL_Rect{(int)px + 2, (int)py - 7, 4, 14}, ink, 255, 0);
        }
        if (c.time.w > 0) {
            std::string text = media_time(info.current) + " / " +
                               (info.duration > 0 ? media_time(info.duration) : std::string("--:--"));
            media_text(text, c.time.x, c.time.y, c.time.w, c.time.h, 12, ink, false);
        }
        if (c.track.w > 0) {
            SDL_Rect track{c.track.x, c.track.y, c.track.w, c.track.h};
            fill(track, ink, 70, 0);
            if (info.duration > 0) {
                int buffered = (int)(c.track.w * std::clamp(info.buffered_end / info.duration, 0.0, 1.0));
                int played = (int)(c.track.w * std::clamp(info.current / info.duration, 0.0, 1.0));
                fill(SDL_Rect{track.x, track.y, buffered, track.h}, ink, 110, 0);
                fill(SDL_Rect{track.x, track.y, played, track.h}, accent, 255, 0);
                fill(SDL_Rect{track.x + played - 5, track.y - 3, 10, 10}, accent, 255, 0);
            }
        }
        float mx = c.mute.x + 6.0f;
        float my = c.mute.y + c.mute.h / 2.0f;
        fill(SDL_Rect{(int)mx, (int)my - 3, 4, 6}, ink, 255, 0);
        triangle(mx + 4, my - 3, mx + 10, my - 8, mx + 10, my + 8, ink);
        triangle(mx + 4, my - 3, mx + 10, my + 8, mx + 4, my + 3, ink);
        if (info.muted || info.volume <= 0) {
            fill(SDL_Rect{(int)mx + 11, (int)my - 1, 9, 2}, ink, 255, 45);
            fill(SDL_Rect{(int)mx + 11, (int)my - 1, 9, 2}, ink, 255, -45);
        } else {
            fill(SDL_Rect{(int)mx + 13, (int)my - 3, 2, 6}, ink, 255, 0);
            fill(SDL_Rect{(int)mx + 17, (int)my - 6, 2, 12}, ink, 255, 0);
        }
    }

    void draw_media(const RectCmd& r, int dx, int dy, const SDL_Rect& clip) {
        if (!media) return;
        MediaInfo info = media->info(r.video);
        SDL_Rect box{r.x + dx, r.y + dy, r.w, r.h};
        if (!info.audio) {
            SDL_Texture* texture = video_texture(r.video);
            if (texture) {
                fill(box, 0x000000, r.alpha, 0);
                int vw = info.width > 0 ? info.width : 16;
                int vh = info.height > 0 ? info.height : 9;
                double scale = std::min((double)box.w / vw, (double)box.h / vh);
                int w = std::max(1, (int)std::lround(vw * scale));
                int h = std::max(1, (int)std::lround(vh * scale));
                SDL_Rect dest{box.x + (box.w - w) / 2, box.y + (box.h - h) / 2, w, h};
                SDL_SetTextureAlphaMod(texture, r.alpha);
                SDL_RenderCopy(renderer, texture, nullptr, &dest);
            } else if (r.image >= 0) {
                draw_image(r, dx, dy, clip);
            }
            if (info.error) {
                fill(box, 0x202124, r.alpha, 0);
                media_text("This video can't be played", box.x, box.y, box.w, box.h, 14, 0xE8EAED, true);
                return;
            }
        }
        if (info.controls || info.audio) draw_controls(info, box);
    }

    void masked_image(const RectCmd& r, int ox, int oy, const SDL_Rect& clip) {
        if (!images || r.alpha == 0 || r.w <= 0 || r.h <= 0 || r.tile_w <= 0 || r.tile_h <= 0) return;
        if (r.w > 2048 || r.h > 2048) {
            draw_image(r, ox, oy, clip);
            return;
        }
        ImageStore::FrameRef frame = images->frame(r.image, r.tile_w, r.tile_h);
        if (!frame.surface) return;
        float rx[4], ry[4];
        fit_radii(r.rx, r.ry, r.w, r.h, rx, ry);
        int offx = r.x - r.tile_x, offy = r.y - r.tile_y;
        std::string key = "i" + std::to_string(frame.key) + "|" + std::to_string(r.w) + "x" + std::to_string(r.h) +
                          "|" + std::to_string(offx) + "," + std::to_string(offy) + "|" + std::to_string(r.tile_w) +
                          "x" + std::to_string(r.tile_h) + (r.repeat_x ? "X" : "") + (r.repeat_y ? "Y" : "") +
                          radii_key(rx, ry);
        SDL_Texture* t = nullptr;
        auto it = shapes.find(key);
        if (it != shapes.end()) {
            t = it->second;
        } else {
            SDL_Surface* src = SDL_ConvertSurfaceFormat(frame.surface, SDL_PIXELFORMAT_ARGB8888, 0);
            if (!src) return;
            SDL_LockSurface(src);
            t = shape(key, r.w, r.h, [&](int x, int y) {
                float c = rounded_coverage(x, y, (float)r.w, (float)r.h, rx, ry);
                if (c <= 0) return (Uint32)0;
                int u = x + offx, v = y + offy;
                if (r.repeat_x) u = ((u % r.tile_w) + r.tile_w) % r.tile_w;
                if (r.repeat_y) v = ((v % r.tile_h) + r.tile_h) % r.tile_h;
                if (u < 0 || v < 0 || u >= r.tile_w || v >= r.tile_h) return (Uint32)0;
                int su = (int)((long long)u * src->w / r.tile_w);
                int sv = (int)((long long)v * src->h / r.tile_h);
                Uint32 p = ((Uint32*)((Uint8*)src->pixels + sv * src->pitch))[su];
                Uint32 a = (Uint32)std::lround(((p >> 24) & 0xFF) * c);
                return (a << 24) | (p & 0xFFFFFFu);
            });
            SDL_UnlockSurface(src);
            SDL_FreeSurface(src);
        }
        if (!t) return;
        SDL_SetTextureColorMod(t, 255, 255, 255);
        SDL_SetTextureAlphaMod(t, r.alpha);
        SDL_Rect dest{r.x + ox, r.y + oy, r.w, r.h};
        SDL_RenderCopy(renderer, t, nullptr, &dest);
    }

    void sync_web_fonts() {
        int generation = webfonts::generation();
        if (generation == web_generation) return;
        web_generation = generation;
        for (auto it = fonts.begin(); it != fonts.end();) {
            if (it->first.family > 0) {
                if (it->second) TTF_CloseFont(it->second);
                it = fonts.erase(it);
            } else {
                ++it;
            }
        }
        web_bytes.clear();
        coverage.clear();
        clear_textures();
    }

    // A downloaded @font-face font; FreeType reads TTF, OTF, WOFF and WOFF2 from memory.
    TTF_Font* open_web_font(const FontKey& key) {
        const WebFontFace* face = webfonts::match(key.family, key.weight, key.italic);
        if (!face || !face->bytes) return nullptr;
        SDL_RWops* rw = SDL_RWFromConstMem(face->bytes->data(), (int)face->bytes->size());
        if (!rw) return nullptr;
        TTF_Font* font = TTF_OpenFontRW(rw, 1, key.px > 0 ? key.px : 16);
        if (!font) return nullptr;
        web_bytes.push_back(face->bytes);
        set_font_weight(font, key.weight, key.px > 0 ? key.px : 16);
        int style = TTF_STYLE_NORMAL;
        if (key.weight >= 600 && face->weight_max < 600) style |= TTF_STYLE_BOLD;
        if (key.italic && !face->italic) style |= TTF_STYLE_ITALIC;
        if (style != TTF_STYLE_NORMAL) TTF_SetFontStyle(font, style);
        return font;
    }

    TTF_Font* font_for(const FontKey& wanted) {
        sync_web_fonts();
        FontKey key = wanted;
        key.spacing = 0;
        auto it = fonts.find(key);
        if (it != fonts.end()) return it->second;

        if (key.family > 0) {
            if (TTF_Font* web = open_web_font(key)) {
                fonts[key] = web;
                return web;
            }
        }

        const std::string* path = &files.regular;
        if (key.mono) {
            path = &files.mono;
        } else if (key.bold) {
            path = &files.bold;
        } else if (key.italic) {
            path = &files.italic;
        }

        int px = key.px > 0 ? key.px : 16;
        TTF_Font* font = TTF_OpenFont(path->c_str(), px);
        if (!font) {
            fonts[key] = nullptr;
            return nullptr;
        }

        int style = TTF_STYLE_NORMAL;
        if (key.bold && path != &files.bold) style |= TTF_STYLE_BOLD;
        if (key.italic && path != &files.italic) style |= TTF_STYLE_ITALIC;
        if (style != TTF_STYLE_NORMAL) TTF_SetFontStyle(font, style);

        fonts[key] = font;
        return font;
    }

    TTF_Font* fallback_font(size_t index, const FontKey& key) {
        int px = key.px > 0 ? key.px : 16;
        auto id = std::make_tuple(index, px, key.bold, key.italic);
        auto it = fallback_fonts.find(id);
        if (it != fallback_fonts.end()) return it->second;
        TTF_Font* font = TTF_OpenFont(fallback_files[index].c_str(), px);
        if (font) {
            int style = TTF_STYLE_NORMAL;
            if (key.bold) style |= TTF_STYLE_BOLD;
            if (key.italic) style |= TTF_STYLE_ITALIC;
            if (style != TTF_STYLE_NORMAL) TTF_SetFontStyle(font, style);
        }
        fallback_fonts[id] = font;
        return font;
    }

    int font_index_for(uint32_t cp, const FontKey& key, TTF_Font* primary) {
        uint64_t id = ((uint64_t)key.family << 40) |
                      ((uint64_t)(key.mono ? 3 : key.bold ? 1 : key.italic ? 2 : 0) << 32) | cp;
        auto it = coverage.find(id);
        if (it != coverage.end()) return it->second;
        int chosen = -1;
        if (!TTF_GlyphIsProvided32(primary, cp)) {
            for (size_t i = 0; i < fallback_files.size(); i++) {
                TTF_Font* f = fallback_font(i, key);
                if (f && TTF_GlyphIsProvided32(f, cp)) {
                    chosen = (int)i;
                    break;
                }
            }
        }
        coverage[id] = chosen;
        return chosen;
    }

    std::vector<Segment> segments(const std::string& text, const FontKey& key) {
        std::vector<Segment> out;
        TTF_Font* primary = font_for(key);
        if (!primary) return out;
        if (is_ascii(text)) {
            out.push_back(Segment{text, primary, nullptr, false});
            return out;
        }
        int current = -2;
        size_t i = 0;
        while (i < text.size()) {
            size_t start = i;
            uint32_t cp = next_codepoint(text, i);
            ScriptInfo info = script_of(cp);
            int index = current;
            if (current == -2 || !is_joiner(cp)) index = font_index_for(cp, key, primary);
            bool neutral = (cp < 0x80 && !std::isalpha((int)cp)) || cp == 0xA0 || is_joiner(cp);
            bool new_script = !neutral && !out.empty() && info.tag != out.back().script &&
                              (info.tag || out.back().script);
            if (neutral && !out.empty() && out.back().rtl && !rtl_follows(text, i, out.back().script)) {
                new_script = true;
                info = ScriptInfo{nullptr, false};
                index = -1;
            }
            if (out.empty() || index != current || new_script) {
                TTF_Font* font = index >= 0 ? fallback_font((size_t)index, key) : primary;
                out.push_back(Segment{"", font ? font : primary, nullptr, false});
                current = index;
            }
            Segment& seg = out.back();
            if (info.tag && !seg.script) {
                seg.script = info.tag;
                seg.rtl = info.rtl;
            }
            seg.text.append(text, start, i - start);
        }
        return out;
    }

    int measure_text(const std::string& text, const FontKey& key) {
        int total = 0;
        for (const Segment& seg : segments(text, key)) {
            int w = 0, h = 0;
            prepare(seg);
            if (TTF_SizeUTF8(seg.font, seg.text.c_str(), &w, &h) == 0) total += w;
            restore(seg);
        }
        return total;
    }

    SDL_Surface* render_text(const std::string& text, const FontKey& key, uint32_t color) {
        std::vector<Segment> parts = segments(text, key);
        if (parts.empty()) return nullptr;
        SDL_Color fg = to_sdl_color(color);
        if (parts.size() == 1 && !parts[0].script && parts[0].font == font_for(key)) {
            return TTF_RenderUTF8_Blended(parts[0].font, text.c_str(), fg);
        }
        TTF_Font* primary = font_for(key);
        int base = TTF_FontAscent(primary);
        std::vector<SDL_Surface*> pieces;
        std::vector<int> offsets;
        int width = 0;
        int height = TTF_FontHeight(primary);
        for (const Segment& seg : parts) {
            prepare(seg);
            SDL_Surface* piece = TTF_RenderUTF8_Blended(seg.font, seg.text.c_str(), fg);
            restore(seg);
            if (!piece) continue;
            int offset = base - TTF_FontAscent(seg.font);
            pieces.push_back(piece);
            offsets.push_back(offset);
            width += piece->w;
            height = std::max(height, offset + piece->h);
        }
        if (pieces.empty()) return nullptr;
        SDL_Surface* out = SDL_CreateRGBSurfaceWithFormat(0, std::max(1, width), std::max(1, height), 32,
                                                          SDL_PIXELFORMAT_ARGB8888);
        if (out) {
            SDL_FillRect(out, nullptr, SDL_MapRGBA(out->format, fg.r, fg.g, fg.b, 0));
            int x = 0;
            for (size_t i = 0; i < pieces.size(); i++) {
                SDL_SetSurfaceBlendMode(pieces[i], SDL_BLENDMODE_NONE);
                SDL_Rect dest{x, offsets[i], pieces[i]->w, pieces[i]->h};
                SDL_BlitSurface(pieces[i], nullptr, out, &dest);
                x += pieces[i]->w;
            }
        }
        for (SDL_Surface* piece : pieces) SDL_FreeSurface(piece);
        return out;
    }

    // letter-spacing: each character is drawn on its own and placed with the extra gap.
    SDL_Surface* render_spaced(const std::string& text, const FontKey& key, uint32_t color) {
        std::vector<SDL_Surface*> pieces;
        std::vector<int> xs;
        double x = 0;
        int width = 1, height = 1;
        size_t i = 0;
        while (i < text.size()) {
            size_t start = i;
            next_codepoint(text, i);
            if (i <= start) i = start + 1;
            std::string piece = text.substr(start, i - start);
            SDL_Surface* glyph = piece == " " ? nullptr : render_text(piece, key, color);
            int left = (int)std::lround(x);
            if (glyph) {
                pieces.push_back(glyph);
                xs.push_back(left);
                width = std::max(width, left + glyph->w);
                height = std::max(height, glyph->h);
            }
            x += measure_text(piece, key) + key.spacing;
        }
        if (pieces.empty()) return nullptr;
        width = std::max(width, (int)std::lround(x));
        SDL_Color fg = to_sdl_color(color);
        SDL_Surface* out = SDL_CreateRGBSurfaceWithFormat(0, width, height, 32, SDL_PIXELFORMAT_ARGB8888);
        if (out) {
            SDL_FillRect(out, nullptr, SDL_MapRGBA(out->format, fg.r, fg.g, fg.b, 0));
            for (size_t k = 0; k < pieces.size(); k++) {
                SDL_SetSurfaceBlendMode(pieces[k], SDL_BLENDMODE_BLEND);
                SDL_Rect dest{xs[k], 0, pieces[k]->w, pieces[k]->h};
                SDL_BlitSurface(pieces[k], nullptr, out, &dest);
            }
        }
        for (SDL_Surface* glyph : pieces) SDL_FreeSurface(glyph);
        return out;
    }

    SDL_Texture* texture_for(const std::string& text, const FontKey& key, uint32_t color, int& w,
                             int& h) {
        char prefix[96];
        std::snprintf(prefix, sizeof(prefix), "%d|%d%d%d|%d|%d|%.2f|%06X|", key.px, key.bold ? 1 : 0,
                      key.italic ? 1 : 0, key.mono ? 1 : 0, key.family, key.weight, key.spacing,
                      (unsigned)(color & 0xFFFFFF));
        std::string cache_key = std::string(prefix) + text;

        auto it = textures.find(cache_key);
        if (it != textures.end() && it->second) {
            SDL_QueryTexture(it->second, nullptr, nullptr, &w, &h);
            return it->second;
        }

        TTF_Font* font = font_for(key);
        if (!font || text.empty()) return nullptr;

        SDL_Surface* surface = key.spacing != 0 ? render_spaced(text, key, color) : render_text(text, key, color);
        if (!surface) return nullptr;

        SDL_Texture* texture = SDL_CreateTextureFromSurface(renderer, surface);
        w = surface->w;
        h = surface->h;
        SDL_FreeSurface(surface);
        if (!texture) return nullptr;

        if (textures.size() > 3000) clear_textures();
        textures[cache_key] = texture;
        return texture;
    }

    void clear_textures() {
        for (auto& kv : textures) {
            if (kv.second) SDL_DestroyTexture(kv.second);
        }
        textures.clear();
    }

    void set_draw_color(uint32_t rgb) {
        SDL_SetRenderDrawColor(renderer, (Uint8)((rgb >> 16) & 0xFF), (Uint8)((rgb >> 8) & 0xFF),
                               (Uint8)(rgb & 0xFF), 255);
    }
};

Renderer::Renderer() : impl_(new Impl) {}

Renderer::~Renderer() {
    shutdown();
    delete impl_;
    impl_ = nullptr;
}

bool Renderer::init(int width, int height, std::string& err) {
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        err = std::string("SDL_Init failed: ") + SDL_GetError();
        return false;
    }
    if (TTF_Init() != 0) {
        err = std::string("TTF_Init failed: ") + TTF_GetError();
        return false;
    }
    if (!find_fonts(impl_->files, err)) return false;
    impl_->fallback_files = find_fallback_fonts();

    impl_->window = SDL_CreateWindow("minibrowser", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                     width, height, SDL_WINDOW_RESIZABLE);
    if (!impl_->window) {
        err = std::string("SDL_CreateWindow failed: ") + SDL_GetError();
        return false;
    }

    impl_->renderer = SDL_CreateRenderer(impl_->window, -1, SDL_RENDERER_ACCELERATED);
    if (!impl_->renderer) {
        impl_->renderer = SDL_CreateRenderer(impl_->window, -1, SDL_RENDERER_SOFTWARE);
    }
    if (!impl_->renderer) {
        err = std::string("SDL_CreateRenderer failed: ") + SDL_GetError();
        return false;
    }
    SDL_SetRenderDrawBlendMode(impl_->renderer, SDL_BLENDMODE_BLEND);

    return true;
}

void Renderer::shutdown() {
    if (!impl_) return;

    impl_->clear_shapes();
    impl_->clear_textures();
    impl_->clear_image_textures();
    impl_->clear_videos();
    drop_layer();
    if (SDL_WasInit(SDL_INIT_VIDEO)) impl_->free_cursors();
    for (auto& kv : impl_->fonts) {
        if (kv.second) TTF_CloseFont(kv.second);
    }
    impl_->fonts.clear();
    for (auto& kv : impl_->fallback_fonts) {
        if (kv.second) TTF_CloseFont(kv.second);
    }
    impl_->fallback_fonts.clear();
    if (impl_->renderer) {
        SDL_DestroyRenderer(impl_->renderer);
        impl_->renderer = nullptr;
    }
    if (impl_->window) {
        SDL_DestroyWindow(impl_->window);
        impl_->window = nullptr;
    }

    if (TTF_WasInit()) TTF_Quit();
    SDL_Quit();
}

int Renderer::measure(const std::string& utf8, const FontKey& font) {
    TTF_Font* f = impl_->font_for(font);
    if (!f || utf8.empty()) return 0;
    int w = impl_->measure_text(utf8, font);
    if (font.spacing != 0) {
        int count = 0;
        for (unsigned char c : utf8) {
            if ((c & 0xC0) != 0x80) count++;
        }
        w += (int)std::lround(font.spacing * count);
    }
    return std::max(0, w);
}

int Renderer::line_height(const FontKey& font) {
    TTF_Font* f = impl_->font_for(font);
    if (!f) return font.px;
    return (int)(TTF_FontHeight(f) * 1.2f);
}

SDL_Surface* Renderer::text_surface(const std::string& utf8, const FontKey& font, uint32_t color) {
    if (utf8.empty() || !impl_->font_for(font)) return nullptr;
    SDL_Surface* s = impl_->render_text(utf8, font, color);
    if (!s || s->format->format == SDL_PIXELFORMAT_ARGB8888) return s;
    SDL_Surface* converted = SDL_ConvertSurfaceFormat(s, SDL_PIXELFORMAT_ARGB8888, 0);
    SDL_FreeSurface(s);
    return converted;
}

int Renderer::descent(const FontKey& font) {
    TTF_Font* f = impl_->font_for(font);
    if (!f) return font.px / 4;
    return -TTF_FontDescent(f);
}

int Renderer::ascent(const FontKey& font) {
    TTF_Font* f = impl_->font_for(font);
    if (!f) return font.px;
    return TTF_FontAscent(f);
}

void Renderer::begin_frame() {
    impl_->forget_evicted();
    impl_->forget_videos();
    impl_->set_draw_color(0xFFFFFF);
    SDL_RenderClear(impl_->renderer);
}

void Renderer::fill_rect(const Rect& rect, uint32_t color) {
    SDL_Rect dest{rect.x, rect.y, rect.w, rect.h};
    impl_->set_draw_color(color);
    SDL_RenderFillRect(impl_->renderer, &dest);
}

bool Renderer::save_screenshot(const std::string& path) {
    int w = 0, h = 0;
    if (SDL_GetRendererOutputSize(impl_->renderer, &w, &h) != 0) return false;
    SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ARGB8888);
    if (!surface) return false;
    bool ok = SDL_RenderReadPixels(impl_->renderer, nullptr, SDL_PIXELFORMAT_ARGB8888,
                                   surface->pixels, surface->pitch) == 0 &&
              SDL_SaveBMP(surface, path.c_str()) == 0;
    SDL_FreeSurface(surface);
    return ok;
}

void Renderer::draw_list(const DisplayList& list, int dx, int page_dy, const Rect& clip, int fixed_dy) {
    if (fixed_dy == kSameOffset) fixed_dy = page_dy;
    SDL_Rect clip_rect{clip.x, clip.y, clip.w, clip.h};
    SDL_RenderSetClipRect(impl_->renderer, &clip_rect);

    auto own_clip = [&](int x, int y, int cx, int cy, int cw, int ch, SDL_Rect& out) {
        out = clip_rect;
        if (cw < 0) return true;
        SDL_Rect own{x + cx, y + cy, cw, ch};
        return SDL_IntersectRect(&clip_rect, &own, &out) == SDL_TRUE;
    };

    auto draw_rect = [&](const RectCmd& r) {
        const int dy = r.fixed ? fixed_dy : page_dy;
        SDL_Rect dest{r.x + dx, r.y + dy, r.w, r.h};
        int reach = r.angle != 0 ? std::max(r.w, r.h) : 0;  // a turned box can reach past its rectangle
        if (r.shadow == 1) reach = std::max(reach, std::abs(r.shadow_dy) + std::abs(r.spread) + r.blur * 2);
        if (dest.y + dest.h + reach < clip.y || dest.y - reach > clip.y + clip.h) return;
        SDL_Rect area;
        if (!own_clip(dest.x, dest.y, r.clip_x, r.clip_y, r.clip_w, r.clip_h, area)) return;
        bool clipped = r.clip_w >= 0;
        if (clipped) SDL_RenderSetClipRect(impl_->renderer, &area);
        if (r.video >= 0) {
            impl_->draw_media(r, dx, dy, area);
        } else if (r.image >= 0) {
            if (r.rounded() && r.angle == 0) {
                impl_->masked_image(r, dx, dy, area);
            } else {
                impl_->draw_image(r, dx, dy, area);
            }
        } else if (r.shadow != 0) {
            impl_->draw_shadow(r, dx, dy);
        } else if (r.gradient) {
            impl_->draw_gradient(r, dest);
        } else if (r.ring[0] > 0 || r.ring[1] > 0 || r.ring[2] > 0 || r.ring[3] > 0) {
            impl_->rounded_ring(r, dest);
        } else if (r.rounded() && r.angle == 0) {
            impl_->rounded_fill(r, dest);
        } else {
            impl_->fill(dest, r.color, r.alpha, r.angle);
        }
        if (clipped) SDL_RenderSetClipRect(impl_->renderer, &clip_rect);
    };

    auto draw_text = [&](const TextRun& run) {
        if (run.hidden || run.alpha == 0) return;
        const int dy = run.fixed ? fixed_dy : page_dy;
        int screen_y = run.y + dy;
        int reach = run.angle != 0 ? std::max(run.w, run.h) : 0;
        if (screen_y + run.h + reach < clip.y || screen_y - reach > clip.y + clip.h) return;
        SDL_Rect area;
        if (!own_clip(run.x + dx, screen_y, run.clip_x, run.clip_y, run.clip_w, run.clip_h, area)) return;
        bool clipped = run.clip_w >= 0;

        int w = 0, h = 0;
        SDL_Texture* texture = impl_->texture_for(run.text, run.font, run.color, w, h);
        if (!texture) return;
        if (clipped) SDL_RenderSetClipRect(impl_->renderer, &area);

        SDL_SetTextureAlphaMod(texture, run.alpha);
        bool plain = run.angle == 0 && run.scale_x == 1 && run.scale_y == 1;
        if (plain) {
            SDL_Rect dest{run.x + dx, screen_y, w, h};
            SDL_RenderCopy(impl_->renderer, texture, nullptr, &dest);
        } else {
            SDL_FRect dest{(float)(run.x + dx), (float)screen_y, w * run.scale_x, h * run.scale_y};
            SDL_RenderCopyExF(impl_->renderer, texture, nullptr, &dest, run.angle, nullptr, SDL_FLIP_NONE);
        }
        SDL_SetTextureAlphaMod(texture, 255);

        if (run.underline && run.angle == 0) {
            int lw = (int)std::lround(w * run.scale_x);
            int lh = (int)std::lround(h * run.scale_y);
            SDL_Rect line{run.x + dx, screen_y + lh - 2, lw, 1};
            impl_->fill(line, run.color, run.alpha, 0);
        }
        if (clipped) SDL_RenderSetClipRect(impl_->renderer, &clip_rect);
    };

    int top = 0;
    for (const RectCmd& r : list.rects) top = std::max(top, r.layer);
    for (const TextRun& run : list.texts) top = std::max(top, run.layer);
    if (top == 0) {
        for (const RectCmd& r : list.rects) {
            if (!r.marker) draw_rect(r);
        }
        for (const TextRun& run : list.texts) draw_text(run);
    } else {
        std::vector<const RectCmd*> rects;
        std::vector<const TextRun*> texts;
        rects.reserve(list.rects.size());
        texts.reserve(list.texts.size());
        for (const RectCmd& r : list.rects) {
            if (!r.marker) rects.push_back(&r);
        }
        for (const TextRun& run : list.texts) texts.push_back(&run);
        std::stable_sort(rects.begin(), rects.end(), [](const RectCmd* a, const RectCmd* b) { return a->layer < b->layer; });
        std::stable_sort(texts.begin(), texts.end(), [](const TextRun* a, const TextRun* b) { return a->layer < b->layer; });
        size_t ri = 0, ti = 0;
        while (ri < rects.size() || ti < texts.size()) {
            int layer = std::min(ri < rects.size() ? rects[ri]->layer : top, ti < texts.size() ? texts[ti]->layer : top);
            while (ri < rects.size() && rects[ri]->layer == layer) draw_rect(*rects[ri++]);
            while (ti < texts.size() && texts[ti]->layer == layer) draw_text(*texts[ti++]);
        }
    }

    SDL_RenderSetClipRect(impl_->renderer, nullptr);
}

void Renderer::end_frame() {
    SDL_RenderPresent(impl_->renderer);
}

bool Renderer::begin_layer() {
    if (!impl_->renderer || !SDL_RenderTargetSupported(impl_->renderer)) return false;
    int w = 0, h = 0;
    if (SDL_GetRendererOutputSize(impl_->renderer, &w, &h) != 0 || w <= 0 || h <= 0) return false;
    if (!impl_->layer || impl_->layer_w != w || impl_->layer_h != h) {
        drop_layer();
        impl_->layer = SDL_CreateTexture(impl_->renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, w, h);
        if (!impl_->layer) return false;
        SDL_SetTextureBlendMode(impl_->layer, SDL_BLENDMODE_NONE);
        impl_->layer_w = w;
        impl_->layer_h = h;
    }
    if (SDL_SetRenderTarget(impl_->renderer, impl_->layer) != 0) return false;
    impl_->set_draw_color(0xFFFFFF);
    SDL_RenderClear(impl_->renderer);
    return true;
}

void Renderer::end_layer() {
    SDL_SetRenderTarget(impl_->renderer, nullptr);
}

void Renderer::draw_layer(const Rect& area) {
    if (!impl_->layer) return;
    SDL_Rect rect{area.x, area.y, area.w, area.h};
    SDL_RenderCopy(impl_->renderer, impl_->layer, &rect, &rect);
}

void Renderer::drop_layer() {
    if (impl_->layer) SDL_DestroyTexture(impl_->layer);
    impl_->layer = nullptr;
    impl_->layer_w = impl_->layer_h = 0;
}

void Renderer::set_title(const std::string& title) {
    if (impl_->window) SDL_SetWindowTitle(impl_->window, title.c_str());
}

bool Renderer::toggle_fullscreen() {
    if (!impl_->window) return false;
    bool on = (SDL_GetWindowFlags(impl_->window) & SDL_WINDOW_FULLSCREEN_DESKTOP) != 0;
    SDL_SetWindowFullscreen(impl_->window, on ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP);
    return !on;
}

void Renderer::set_images(ImageStore* images) {
    impl_->images = images;
}

void Renderer::set_media(MediaManager* media) {
    impl_->media = media;
}

void Renderer::set_cursor(Cursor cursor, int custom_image, int hot_x, int hot_y) {
    if (!impl_->window) return;
    if (cursor == Cursor::None && custom_image < 0) {
        if (!impl_->cursor_hidden) SDL_ShowCursor(SDL_DISABLE);
        impl_->cursor_hidden = true;
        return;
    }

    SDL_Cursor* wanted = nullptr;
    if (custom_image >= 0 && impl_->images) {
        ImageStore::FrameRef frame = impl_->images->frame(custom_image, 0, 0);
        if (frame.surface && frame.surface->w <= 128 && frame.surface->h <= 128) {
            auto it = impl_->custom_cursors.find(frame.key);
            if (it != impl_->custom_cursors.end()) {
                wanted = it->second;
            } else {
                int hx = std::max(0, std::min(hot_x, frame.surface->w - 1));
                int hy = std::max(0, std::min(hot_y, frame.surface->h - 1));
                wanted = SDL_CreateColorCursor(frame.surface, hx, hy);
                impl_->custom_cursors[frame.key] = wanted;
            }
        }
    }
    if (!wanted) {
        if (cursor == Cursor::None) {
            if (!impl_->cursor_hidden) SDL_ShowCursor(SDL_DISABLE);
            impl_->cursor_hidden = true;
            return;
        }
        wanted = impl_->cursor_for(system_cursor(cursor));
    }
    if (impl_->cursor_hidden) {
        SDL_ShowCursor(SDL_ENABLE);
        impl_->cursor_hidden = false;
    }
    if (wanted && wanted != impl_->current_cursor) {
        SDL_SetCursor(wanted);
        impl_->current_cursor = wanted;
    }
}

void Renderer::set_window_icon(int image) {
    if (!impl_->window || !impl_->images || image < 0) return;
    ImageStore::FrameRef frame = impl_->images->frame(image, 32, 32);
    if (frame.surface) SDL_SetWindowIcon(impl_->window, frame.surface);
}

void Renderer::window_size(int& width, int& height) const {
    width = 0;
    height = 0;
    if (impl_->window) SDL_GetWindowSize(impl_->window, &width, &height);
}