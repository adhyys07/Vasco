#include "ui/render.h"

#include <SDL.h>
#include <SDL_ttf.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <map>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

#include "ui/images.h"

namespace {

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

struct Renderer::Impl {
    SDL_Window* window = nullptr;
    SDL_Renderer* renderer = nullptr;
    FontFiles files;
    std::map<FontKey, TTF_Font*> fonts;
    std::vector<std::string> fallback_files;
    std::map<std::tuple<size_t, int, bool, bool>, TTF_Font*> fallback_fonts;
    std::unordered_map<uint64_t, int> coverage;
    std::map<std::string, SDL_Texture*> textures;
    ImageStore* images = nullptr;
    std::unordered_map<uint64_t, SDL_Texture*> image_textures;  // by ImageStore frame key
    std::map<int, SDL_Cursor*> system_cursors;
    std::unordered_map<uint64_t, SDL_Cursor*> custom_cursors;   // by frame key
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

    TTF_Font* font_for(const FontKey& key) {
        auto it = fonts.find(key);
        if (it != fonts.end()) return it->second;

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
        uint64_t id = ((uint64_t)(key.mono ? 3 : key.bold ? 1 : key.italic ? 2 : 0) << 32) | cp;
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

    SDL_Texture* texture_for(const std::string& text, const FontKey& key, uint32_t color, int& w,
                             int& h) {
        char prefix[64];
        std::snprintf(prefix, sizeof(prefix), "%d|%d%d%d|%06X|", key.px, key.bold ? 1 : 0,
                      key.italic ? 1 : 0, key.mono ? 1 : 0, (unsigned)(color & 0xFFFFFF));
        std::string cache_key = std::string(prefix) + text;

        auto it = textures.find(cache_key);
        if (it != textures.end() && it->second) {
            SDL_QueryTexture(it->second, nullptr, nullptr, &w, &h);
            return it->second;
        }

        TTF_Font* font = font_for(key);
        if (!font || text.empty()) return nullptr;

        SDL_Surface* surface = render_text(text, key, color);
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

    impl_->clear_textures();
    impl_->clear_image_textures();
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
    return impl_->measure_text(utf8, font);
}

int Renderer::line_height(const FontKey& font) {
    TTF_Font* f = impl_->font_for(font);
    if (!f) return font.px;
    return (int)(TTF_FontHeight(f) * 1.2f);
}

int Renderer::ascent(const FontKey& font) {
    TTF_Font* f = impl_->font_for(font);
    if (!f) return font.px;
    return TTF_FontAscent(f);
}

void Renderer::begin_frame() {
    impl_->forget_evicted();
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

void Renderer::draw_list(const DisplayList& list, int dx, int dy, const Rect& clip) {
    SDL_Rect clip_rect{clip.x, clip.y, clip.w, clip.h};
    SDL_RenderSetClipRect(impl_->renderer, &clip_rect);

    auto draw_rect = [&](const RectCmd& r) {
        SDL_Rect dest{r.x + dx, r.y + dy, r.w, r.h};
        int reach = r.angle != 0 ? std::max(r.w, r.h) : 0;  // a turned box can reach past its rectangle
        if (dest.y + dest.h + reach < clip.y || dest.y - reach > clip.y + clip.h) return;
        if (r.image >= 0) {
            impl_->draw_image(r, dx, dy, clip_rect);
        } else {
            impl_->fill(dest, r.color, r.alpha, r.angle);
        }
    };

    auto draw_text = [&](const TextRun& run) {
        if (run.hidden || run.alpha == 0) return;
        int screen_y = run.y + dy;
        int reach = run.angle != 0 ? std::max(run.w, run.h) : 0;
        if (screen_y + run.h + reach < clip.y || screen_y - reach > clip.y + clip.h) return;

        int w = 0, h = 0;
        SDL_Texture* texture = impl_->texture_for(run.text, run.font, run.color, w, h);
        if (!texture) return;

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
    };

    int top = 0;
    for (const RectCmd& r : list.rects) top = std::max(top, r.layer);
    for (const TextRun& run : list.texts) top = std::max(top, run.layer);
    if (top == 0) {
        for (const RectCmd& r : list.rects) draw_rect(r);
        for (const TextRun& run : list.texts) draw_text(run);
    } else {
        std::vector<const RectCmd*> rects;
        std::vector<const TextRun*> texts;
        rects.reserve(list.rects.size());
        texts.reserve(list.texts.size());
        for (const RectCmd& r : list.rects) rects.push_back(&r);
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