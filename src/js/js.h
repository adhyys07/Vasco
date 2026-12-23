#pragma once
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "dom/dom.h"
#include "net/url.h"

struct JsState;
struct ExtMessage;
class ExtensionManager;
class Animator;
class MediaManager;

// Where an element was placed by the last layout, in CSS pixels. y is in document coordinates,
// or in viewport coordinates for position: fixed boxes.
struct LayoutBox {
    int x = 0, y = 0, w = 0, h = 0;
    bool fixed = false;
    int border[4] = {0, 0, 0, 0};
    int padding[4] = {0, 0, 0, 0};
};

// What the page's JavaScript can ask the browser about layout: sizes, positions, scrolling and
// computed styles. Implemented by the browser window.
class LayoutBridge {
public:
    virtual ~LayoutBridge() = default;
    virtual bool layout_box(const Node* node, bool flush, LayoutBox& out) = 0;
    virtual int layout_scroll() = 0;
    virtual void layout_scroll_to(int y) = 0;
    virtual int layout_height() = 0;
    virtual bool layout_box_scroll(const Node* node, int& offset, int& extent) = 0;
    virtual void layout_set_box_scroll(const Node* node, int offset) = 0;
    virtual const Node* layout_element_at(int x, int y) = 0;
    virtual bool layout_style(const Node* node, std::vector<std::pair<std::string, std::string>>& out) = 0;
    virtual std::string layout_variable(const Node* node, const std::string& name) = 0;
    virtual int layout_generation_id() = 0;
};

class JsEngine {
public:
    JsEngine();
    ~JsEngine();
    JsEngine(const JsEngine&) = delete;
    JsEngine& operator=(const JsEngine&) = delete;
        
    void set_extensions(ExtensionManager* extensions);
    void set_animator(Animator* animator);
    void set_media(MediaManager* media);
    void set_layout(LayoutBridge* layout);
    // Receives everything the page logs: console.*, uncaught errors, alert() and the like.
    void set_console(std::function<void(const std::string& level, const std::string& text)> sink);
    void reset();
    void start(Node* document, const Url& url, int viewport_width, int viewport_height,
               const std::string& extension = "", const std::string& role = "");
    void set_viewport(int width, int height);

    bool fire(const Node* target, const std::string& type, bool bubbles = true, bool cancelable = true);
    void fire_motion(const Node* target, const std::string& type, const std::string& name, double elapsed_s);
    void animation_event(int id, const std::string& type);
    void run_code(const std::string& code, const std::string& name);
    void run_timers();
    int next_timer_delay();
    bool deliver(const ExtMessage& message);

    bool take_navigation(Url& target);
    bool take_dirty(bool& stylesheets_changed);
    // The elements whose subtrees need styling again after script changed the DOM; false when
    // too much changed to say, and the whole document needs it.
    bool take_restyle_roots(std::vector<const Node*>& roots);

private:
    std::unique_ptr<JsState> state_;
    ExtensionManager* extensions_ = nullptr;
    Animator* animator_ = nullptr;
    MediaManager* media_ = nullptr;
    LayoutBridge* layout_ = nullptr;
    std::function<void(const std::string&, const std::string&)> console_;

};