#pragma once
#include <string>

#include "layout/layout.h"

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
    void set_title(const std::string& title);
    bool toggle_fullscreen();
    void window_size(int& width, int& height) const;

    void set_images(ImageStore* images);
    void set_media(MediaManager* media);
    void set_cursor(Cursor cursor, int custom_image = -1, int hot_x = 0, int hot_y = 0);
    void set_window_icon(int image);

private:
	struct Impl;
	Impl* impl_ = nullptr;
};