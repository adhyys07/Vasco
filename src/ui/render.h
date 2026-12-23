#pragma once
#include <string>

#include "layout/layout.h"

struct SDL_Surface;
class ImageStore;
class MediaManager;

class Renderer : public FontMetrics {
public:
	Renderer();
	~Renderer() override;

	bool init(int width, int height, std::string& err);
	void shutdown();

	int measure(const std::string& utf8, const FontKey& font) override;
    int line_height(const FontKey& font) override;
    int ascent(const FontKey& font) override;
 
    void begin_frame();
    void fill_rect(const Rect& rect, uint32_t color);
    static constexpr int kSameOffset = -1000000;
    void draw_list(const DisplayList& list, int dx, int dy, const Rect& clip, int fixed_dy = kSameOffset);
    bool save_screenshot(const std::string& path);
    void end_frame();
    // Partial repaint: the page is drawn once into an offscreen layer the size of the window, and
    // later frames copy it instead of drawing every command again.
    bool begin_layer();
    void end_layer();
    void draw_layer(const Rect& area);
    void drop_layer();
    void set_title(const std::string& title);
    bool toggle_fullscreen();
    void window_size(int& width, int& height) const;

    void set_images(ImageStore* images);
    void set_media(MediaManager* media);
    void set_cursor(Cursor cursor, int custom_image = -1, int hot_x = 0, int hot_y = 0);
    void set_window_icon(int image);
    // Text drawn into a new ARGB surface, for <canvas> fillText. The caller frees it.
    SDL_Surface* text_surface(const std::string& utf8, const FontKey& font, uint32_t color);
    int descent(const FontKey& font);

private:
	struct Impl;
	Impl* impl_ = nullptr;
};