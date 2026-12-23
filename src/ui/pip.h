#pragma once

#include <SDL.h>

#include <cstdint>
#include <string>

class MediaManager;

// A small always-on-top window that shows one video while the page is elsewhere.
class PipWindow {
public:
    enum class Action { None, Toggle, Close, Seek };

    ~PipWindow();

    bool open(MediaManager* media, int id, const std::string& title);
    void close();
    bool is_open() const { return window_ != nullptr; }
    int video() const { return id_; }

    bool owns(const SDL_Event& e) const;
    Action handle(const SDL_Event& e);
    double seek_target() const { return seek_to_; }

    void draw();

private:
    struct Layout {
        SDL_Rect video{0, 0, 0, 0};
        SDL_Rect play{0, 0, 0, 0};
        SDL_Rect close{0, 0, 0, 0};
        SDL_Rect track{0, 0, 0, 0};
    };
    Layout layout() const;
    bool update_texture();
    void fill(const SDL_Rect& r, uint8_t red, uint8_t green, uint8_t blue, uint8_t alpha);
    void icon_play(const SDL_Rect& r, bool paused);
    void icon_close(const SDL_Rect& r);

    MediaManager* media_ = nullptr;
    int id_ = -1;
    SDL_Window* window_ = nullptr;
    SDL_Renderer* renderer_ = nullptr;
    SDL_Texture* texture_ = nullptr;
    int tex_w_ = 0;
    int tex_h_ = 0;
    uint64_t version_ = 0;
    bool hover_ = false;
    bool dirty_ = true;
    bool was_paused_ = true;
    int last_second_ = -1;
    double seek_to_ = 0;
};
