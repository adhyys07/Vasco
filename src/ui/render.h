#pragma once
#include <string>

#include "layout/layout.h"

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
    void draw_list(const DisplayList& list, int dx, int dy, const Rect& clip);
    bool save_screenshot(const std::string& path);
    void end_frame();
    void set_title(const std::string& title);
    void window_size(int& width, int& height) const;

private:
	struct Impl;
	Impl* impl_ = nullptr;
};