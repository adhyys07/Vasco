#pragma once
#include <memory>
#include <string>

#include "dom/dom.h"
#include "net/url.h"

struct JsState;
struct ExtMessage;
class ExtensionManager;
class Animator;

class JsEngine {
public:
    JsEngine();
    ~JsEngine();
    JsEngine(const JsEngine&) = delete;
    JsEngine& operator=(const JsEngine&) = delete;
        
    void set_extensions(ExtensionManager* extensions);
    void set_animator(Animator* animator);
    void reset();
    // extension/role are set for background pages ("background"); extension pages are detected from the URL.
    void start(Node* document, const Url& url, int viewport_width, int viewport_height,
               const std::string& extension = "", const std::string& role = "");
    void set_viewport(int width, int height);

    bool fire(const Node* target, const std::string& type, bool bubbles = true, bool cancelable = true);
    // animationstart/end/iteration and transitionrun/start/end/cancel.
    void fire_motion(const Node* target, const std::string& type, const std::string& name, double elapsed_s);
    // "finish" for an Animation made by element.animate().
    void animation_event(int id, const std::string& type);
    void run_code(const std::string& code, const std::string& name);
    void run_timers();
    int next_timer_delay();
    bool deliver(const ExtMessage& message);

    bool take_navigation(Url& target);
    bool take_dirty(bool& stylesheets_changed);

private:
    std::unique_ptr<JsState> state_;
    ExtensionManager* extensions_ = nullptr;
    Animator* animator_ = nullptr;

};