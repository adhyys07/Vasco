#include "ui/render.h"

#include <SDL.h>
#include <SDL_ttf.h>

#include <cstdio>
#include <map>
#include <string>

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

SDL_Color to_sdl_color(uint32_t rgb) {
    SDL_Color c;
    c.r = (Uint8)((rgb >> 16) & 0xFF);
    c.g = (Uint8)((rgb >> 8) & 0xFF);
    c.b = (Uint8)(rgb & 0xFF);
    c.a = 255;
    return c;
}

}

struct Renderer::Impl {
    SDL_Window* window = nullptr;
    SDL_Renderer* renderer = nullptr;
    FontFiles files;
    std::map<FontKey, TTF_Font*> fonts;
    std::map<std::string, SDL_Texture*> textures;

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

        SDL_Surface* surface = TTF_RenderUTF8_Blended(font, text.c_str(), to_sdl_color(color));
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

    return true;
}

void Renderer::shutdown() {
    if (!impl_) return;

    impl_->clear_textures();
    for (auto& kv : impl_->fonts) {
        if (kv.second) TTF_CloseFont(kv.second);
    }
    impl_->fonts.clear();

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
    int w = 0, h = 0;
    if (TTF_SizeUTF8(f, utf8.c_str(), &w, &h) != 0) return 0;
    return w;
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

    for (const RectCmd& r : list.rects) {
        SDL_Rect dest{r.x + dx, r.y + dy, r.w, r.h};
        if (dest.y + dest.h < clip.y || dest.y > clip.y + clip.h) continue;
        impl_->set_draw_color(r.color);
        SDL_RenderFillRect(impl_->renderer, &dest);
    }

    for (const TextRun& run : list.texts) {
        if (run.hidden) continue;
        int screen_y = run.y + dy;
        if (screen_y + run.h < clip.y || screen_y > clip.y + clip.h) continue;  

        int w = 0, h = 0;
        SDL_Texture* texture = impl_->texture_for(run.text, run.font, run.color, w, h);
        if (!texture) continue;

        SDL_Rect dest{run.x + dx, screen_y, w, h};
        SDL_RenderCopy(impl_->renderer, texture, nullptr, &dest);

        if (run.underline) {
            SDL_Rect line{dest.x, dest.y + h - 2, w, 1};
            impl_->set_draw_color(run.color);
            SDL_RenderFillRect(impl_->renderer, &line);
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

void Renderer::window_size(int& width, int& height) const {
    width = 0;
    height = 0;
    if (impl_->window) SDL_GetWindowSize(impl_->window, &width, &height);
}