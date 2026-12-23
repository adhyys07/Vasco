#include "ui/pip.h"

#include <algorithm>
#include <cmath>

#include "media/media.h"

namespace {

constexpr int kDefaultWidth = 400;
constexpr int kMargin = 24;
constexpr int kButton = 44;
constexpr int kTrackHeight = 4;

bool inside(const SDL_Rect& r, int x, int y) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }

}  // namespace

PipWindow::~PipWindow() { close(); }

bool PipWindow::open(MediaManager* media, int id, const std::string& title) {
    if (!media) return false;
    MediaInfo info = media->info(id);
    if (!info.exists || !info.has_video) return false;
    if (window_ && id_ == id) {
        SDL_RaiseWindow(window_);
        return true;
    }
    close();
    int vw = info.width > 0 ? info.width : 16;
    int vh = info.height > 0 ? info.height : 9;
    int w = kDefaultWidth;
    int h = std::max(120, (int)std::lround(w * (double)vh / vw));
    if (h > w * 2) {
        h = w * 2;
        w = std::max(120, (int)std::lround(h * (double)vw / vh));
    }
    int x = SDL_WINDOWPOS_UNDEFINED;
    int y = SDL_WINDOWPOS_UNDEFINED;
    SDL_Rect usable;
    if (SDL_GetDisplayUsableBounds(0, &usable) == 0) {
        x = usable.x + usable.w - w - kMargin;
        y = usable.y + usable.h - h - kMargin;
    }
    std::string caption = title.empty() ? std::string("Picture in picture") : title + " - Picture in picture";
    window_ = SDL_CreateWindow(caption.c_str(), x, y, w, h,
                               SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALWAYS_ON_TOP | SDL_WINDOW_ALLOW_HIGHDPI);
    if (!window_) {
        SDL_Log("pip: could not open a window: %s", SDL_GetError());
        return false;
    }
    SDL_SetWindowMinimumSize(window_, 160, 90);
    renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!renderer_) renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_SOFTWARE);
    if (!renderer_) {
        SDL_DestroyWindow(window_);
        window_ = nullptr;
        return false;
    }
    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
    media_ = media;
    id_ = id;
    version_ = 0;
    dirty_ = true;
    hover_ = false;
    last_second_ = -1;
    SDL_Log("pip: showing video %d in its own window", id);
    draw();
    return true;
}

void PipWindow::close() {
    if (texture_) SDL_DestroyTexture(texture_);
    if (renderer_) SDL_DestroyRenderer(renderer_);
    if (window_) SDL_DestroyWindow(window_);
    texture_ = nullptr;
    renderer_ = nullptr;
    window_ = nullptr;
    tex_w_ = tex_h_ = 0;
    id_ = -1;
    media_ = nullptr;
}

bool PipWindow::owns(const SDL_Event& e) const {
    if (!window_) return false;
    Uint32 wid = SDL_GetWindowID(window_);
    switch (e.type) {
        case SDL_WINDOWEVENT: return e.window.windowID == wid;
        case SDL_MOUSEMOTION: return e.motion.windowID == wid;
        case SDL_MOUSEBUTTONDOWN:
        case SDL_MOUSEBUTTONUP: return e.button.windowID == wid;
        case SDL_MOUSEWHEEL: return e.wheel.windowID == wid;
        case SDL_KEYDOWN:
        case SDL_KEYUP: return e.key.windowID == wid;
        case SDL_TEXTINPUT: return e.text.windowID == wid;
        case SDL_TEXTEDITING: return e.edit.windowID == wid;
        default: return false;
    }
}

PipWindow::Layout PipWindow::layout() const {
    Layout l;
    int w = 0, h = 0;
    if (renderer_) SDL_GetRendererOutputSize(renderer_, &w, &h);
    double aspect = tex_w_ > 0 && tex_h_ > 0 ? (double)tex_w_ / tex_h_ : 16.0 / 9.0;
    int vw = w;
    int vh = (int)std::lround(w / aspect);
    if (vh > h) {
        vh = h;
        vw = (int)std::lround(h * aspect);
    }
    l.video = SDL_Rect{(w - vw) / 2, (h - vh) / 2, vw, vh};
    int button = std::min(kButton, std::max(24, std::min(w, h) / 4));
    l.play = SDL_Rect{(w - button) / 2, (h - button) / 2, button, button};
    int small = std::max(20, button * 2 / 3);
    l.close = SDL_Rect{w - small - 8, 8, small, small};
    l.track = SDL_Rect{12, h - 14, std::max(0, w - 24), kTrackHeight};
    return l;
}

PipWindow::Action PipWindow::handle(const SDL_Event& e) {
    if (!window_) return Action::None;
    if (e.type == SDL_WINDOWEVENT) {
        switch (e.window.event) {
            case SDL_WINDOWEVENT_CLOSE: return Action::Close;
            case SDL_WINDOWEVENT_ENTER:
                hover_ = true;
                dirty_ = true;
                break;
            case SDL_WINDOWEVENT_LEAVE:
                hover_ = false;
                dirty_ = true;
                break;
            default: dirty_ = true; break;
        }
        return Action::None;
    }
    if (e.type == SDL_MOUSEMOTION) {
        if (!hover_) dirty_ = true;
        hover_ = true;
        return Action::None;
    }
    if (e.type == SDL_KEYDOWN) {
        SDL_Keycode key = e.key.keysym.sym;
        if (key == SDLK_ESCAPE) return Action::Close;
        if (key == SDLK_SPACE || key == SDLK_k) return Action::Toggle;
        if ((key == SDLK_LEFT || key == SDLK_RIGHT) && media_) {
            MediaInfo info = media_->info(id_);
            seek_to_ = std::max(0.0, info.current + (key == SDLK_LEFT ? -5.0 : 5.0));
            if (info.duration > 0) seek_to_ = std::min(seek_to_, info.duration);
            return Action::Seek;
        }
        return Action::None;
    }
    if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT) {
        int ww = 0, wh = 0, ow = 0, oh = 0;
        SDL_GetWindowSize(window_, &ww, &wh);
        SDL_GetRendererOutputSize(renderer_, &ow, &oh);
        int x = ww > 0 ? e.button.x * ow / ww : e.button.x;
        int y = wh > 0 ? e.button.y * oh / wh : e.button.y;
        Layout l = layout();
        if (inside(l.close, x, y)) return Action::Close;
        SDL_Rect track_hit{l.track.x, l.track.y - 8, l.track.w, l.track.h + 16};
        if (inside(track_hit, x, y) && media_ && l.track.w > 0) {
            MediaInfo info = media_->info(id_);
            if (info.duration > 0 && !std::isinf(info.duration)) {
                seek_to_ = info.duration * std::clamp((x - l.track.x) / (double)l.track.w, 0.0, 1.0);
                return Action::Seek;
            }
        }
        return Action::Toggle;
    }
    return Action::None;
}

bool PipWindow::update_texture() {
    MediaManager::VideoView view;
    if (!media_ || !media_->video_view(id_, view) || view.width <= 0 || view.height <= 0) return false;
    if (!texture_ || tex_w_ != view.width || tex_h_ != view.height) {
        if (texture_) SDL_DestroyTexture(texture_);
        texture_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_IYUV, SDL_TEXTUREACCESS_STREAMING, view.width,
                                     view.height);
        tex_w_ = view.width;
        tex_h_ = view.height;
        version_ = 0;
        if (!texture_) return false;
        SDL_SetTextureScaleMode(texture_, SDL_ScaleModeLinear);
    }
    if (version_ == view.version) return false;
    SDL_UpdateYUVTexture(texture_, nullptr, view.planes[0], view.pitch[0], view.planes[1], view.pitch[1],
                         view.planes[2], view.pitch[2]);
    version_ = view.version;
    return true;
}

void PipWindow::fill(const SDL_Rect& r, uint8_t red, uint8_t green, uint8_t blue, uint8_t alpha) {
    SDL_SetRenderDrawColor(renderer_, red, green, blue, alpha);
    SDL_RenderFillRect(renderer_, &r);
}

void PipWindow::icon_play(const SDL_Rect& r, bool paused) {
    SDL_Color white{255, 255, 255, 255};
    if (paused) {
        float x0 = r.x + r.w * 0.32f, x1 = r.x + r.w * 0.76f;
        float y0 = r.y + r.h * 0.22f, y1 = r.y + r.h * 0.78f;
        SDL_Vertex v[3] = {{{x0, y0}, white, {0, 0}}, {{x1, (y0 + y1) / 2}, white, {0, 0}}, {{x0, y1}, white, {0, 0}}};
        SDL_RenderGeometry(renderer_, nullptr, v, 3, nullptr, 0);
    } else {
        int bw = std::max(3, r.w / 6);
        int top = r.y + r.h / 4, height = r.h / 2;
        fill(SDL_Rect{r.x + r.w / 2 - bw - bw / 2, top, bw, height}, 255, 255, 255, 255);
        fill(SDL_Rect{r.x + r.w / 2 + bw / 2, top, bw, height}, 255, 255, 255, 255);
    }
}

void PipWindow::icon_close(const SDL_Rect& r) {
    SDL_SetRenderDrawColor(renderer_, 255, 255, 255, 255);
    int pad = r.w / 4;
    for (int t = -1; t <= 1; t++) {
        SDL_RenderDrawLine(renderer_, r.x + pad + t, r.y + pad, r.x + r.w - pad + t, r.y + r.h - pad);
        SDL_RenderDrawLine(renderer_, r.x + r.w - pad + t, r.y + pad, r.x + pad + t, r.y + r.h - pad);
    }
}

void PipWindow::draw() {
    if (!window_ || !media_) return;
    bool fresh = update_texture();
    MediaInfo info = media_->info(id_);
    int second = (int)info.current;
    if (info.paused != was_paused_ || (hover_ && second != last_second_)) dirty_ = true;
    if (!fresh && !dirty_) return;
    was_paused_ = info.paused;
    last_second_ = second;
    dirty_ = false;

    SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255);
    SDL_RenderClear(renderer_);
    Layout l = layout();
    if (texture_) SDL_RenderCopy(renderer_, texture_, nullptr, &l.video);
    if (hover_ || info.paused) {
        int w = 0, h = 0;
        SDL_GetRendererOutputSize(renderer_, &w, &h);
        fill(SDL_Rect{0, 0, w, h}, 0, 0, 0, 90);
        fill(SDL_Rect{l.play.x - 6, l.play.y - 6, l.play.w + 12, l.play.h + 12}, 0, 0, 0, 120);
        icon_play(l.play, info.paused);
        icon_close(l.close);
        if (info.duration > 0 && !std::isinf(info.duration) && l.track.w > 0) {
            fill(l.track, 255, 255, 255, 80);
            int done = (int)std::lround(l.track.w * std::clamp(info.current / info.duration, 0.0, 1.0));
            fill(SDL_Rect{l.track.x, l.track.y, done, l.track.h}, 255, 255, 255, 230);
        }
    }
    SDL_RenderPresent(renderer_);
}
