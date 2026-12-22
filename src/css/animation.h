#pragma once
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "css/cascade.h"

class Animator {
public:
    struct Timing {
        enum class Kind { Linear, Bezier, Steps } kind = Kind::Bezier;
        double x1 = 0.25, y1 = 0.1, x2 = 0.25, y2 = 1.0;  // "ease"
        int steps = 1;
        bool jump_start = false;
        bool jump_end = true;
        double at(double t) const;
    };

    struct Running {
        std::string name;
        double start = 0;
        double duration = 0;
        double delay = 0;
        double iterations = 1;
        int direction = 0;
        bool fill_backwards = false;
        bool fill_forwards = false;
        bool paused = false;
        double paused_at = 0;
        double paused_total = 0;
        double rate = 1;
        Timing timing;
        bool cached = false;
        std::vector<ComputedStyle> frame_styles;
        int phase = -1;      
        double iteration_seen = 0;
    };

    struct Transition
    {
        int field = 0;
        ComputedStyle from;
        ComputedStyle to;
        double start = 0;
        double delay = 0;
        double duration = 0;
        Timing timing;
        bool started = false;
    };

    struct Frame {
        float offset = 0;
        std::vector<Declaration> declarations;
        std::vector<int> fields;
        bool has_timing = false;
        Timing timing;
    };

    struct MotionEvent {
        const Node* node = nullptr;
        std::string type;
        std::string name;
        double elapsed = 0;
        int animation = 0;
    };

    // One keyframe of element.animate(): offset 0..1, CSS declarations, optional easing.
    struct ScriptFrame {
        float offset = 0;
        std::string css;
        std::string easing;
    };

    struct ScriptTiming {
        double duration = 0;
        double delay = 0;
        double iterations = 1;  // < 0: infinite
        std::string direction = "normal";
        std::string fill = "auto";
        std::string easing = "linear";
    };

    void set_keyframes(const std::vector<Stylesheet>& sheets);
    void reset();

    void restyled(const StyleMap& previous, const StyleMap& styles, double now_ms);

    void apply(StyleMap& styles, const Node* document, int viewport_width, int viewport_height,
               double now_ms);

    bool active() const { return !animations_.empty() || !transitions_.empty() || !scripted_.empty(); }
    bool due(double now_ms) const { return next_wake_ >= 0 && now_ms >= next_wake_; }
    int next_frame_delay(double now_ms) const;  // ms until the next change, -1 when nothing moves

    std::vector<MotionEvent> take_events();
    bool has_events() const { return !events_.empty(); }

    // Web Animations: element.animate() and the Animation object's controls.
    int script_animate(const Node* node, const std::vector<ScriptFrame>& frames, const ScriptTiming& timing,
                       double now_ms);
    void script_control(int id, const std::string& op, double value, double now_ms);
    bool script_state(int id, double now_ms, double& current_time, std::string& state) const;

private:
    struct Inherited {
        bool active = false;
        uint32_t from = 0;
        uint32_t to = 0;
    };

    struct Scripted {
        const Node* node = nullptr;
        Running run;
        std::vector<Frame> frames;
        bool finished = false;
    };

    void update_animations(const Node* node, const ComputedStyle& s, double now);
    void update_transitions(const Node* node, const ComputedStyle& s, const StyleMap& previous,
                            double now);
    void walk(const Node* node, StyleMap& styles, const ComputedStyle& parent, Inherited inherited,
              double now);
    void animate(Running& a, const std::vector<Frame>& frames, double progress,
                 const ComputedStyle& parent, ComputedStyle& s);
    void note_phase(const Node* node, Running& a, int phase, double iteration);
    void emit(const Node* node, const char* type, const std::string& name, double elapsed_ms, int animation = 0);
    void wake_at(double when) {
        if (next_wake_ < 0 || when < next_wake_) next_wake_ = when;
    }

    std::unordered_map<std::string, std::vector<Frame>> keyframes_;
    std::unordered_map<const Node*, std::vector<Running>> animations_;
    std::unordered_map<const Node*, std::vector<Transition>> transitions_;
    std::unordered_map<int, Scripted> scripted_;
    std::unordered_map<const Node*, std::vector<int>> scripted_nodes_;
    std::unordered_map<const Node*, ComputedStyle> base_;  // cascade values of nodes we changed
    std::vector<const Node*> touched_;
    std::vector<MotionEvent> events_;
    int next_script_id_ = 1;
    double next_wake_ = -1;
    int viewport_width_ = 0;
    int viewport_height_ = 0;
    int root_font_px_ = 16;
};

double animation_clock_ms();