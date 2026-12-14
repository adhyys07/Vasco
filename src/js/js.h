#pragma once
#include <memory>
#include <string>

#include "dom/dom.h"
#include "net/url.h"

struct JsState;

class JsEngine {
public:
    JsEngine();
    ~JsEngine();
    JsEngine(const JsEngine&) = delete;
    JsEngine& operator=(const JsEngine&) = delete;

    void reset();
    void start(Node* document, const Url& url, int viewport_width, int viewport_height);
    void set_viewport(int width, int height);

    bool fire(const Node* target, const std::string& type, bool bubbles = true, bool cancelable = true);
    void run_code(const std::string& code, const std::string& name);
    void run_timers();
    int next_timer_delay();

    bool take_navigation(Url& target);
    bool take_dirty(bool& stylesheets_changed);

private:
    std::unique_ptr<JsState> state_;
};