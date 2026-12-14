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
        Timing timing;
        bool cached = false;
        std::vector<ComputedStyle> frame_styles;  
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
    };

    struct Frame {
        float offset = 0;
        std::vector<Declaration> declarations;
        std::vector<int> fields;
        bool has_timing = false;  
        Timing timing;
    };

    void set_keyframes(const std::vector<Stylesheet>& sheets);
    void reset();
    
    void restyled(const StyleMap& previous, const StyleMap& styles, double now_ms);

    void apply(StyleMap& styles, const Node* document, int viewport_width, int viewport_height,
               double now_ms);

    bool active() const { return !animations_.empty() || !transitions_.empty(); }
    bool due(double now_ms) const { return next_wake_ >= 0 && now_ms >= next_wake_; }
    int next_frame_delay(double now_ms) const;  // ms until the next change, -1 when nothing moves

private:
    struct Inherited {
        bool active = false;
        uint32_t from = 0;
        uint32_t to = 0;
    };

    void update_animations(const Node* node, const ComputedStyle& s, double now);
    void update_transitions(const Node* node, const ComputedStyle& s, const StyleMap& previous,
                            double now);
    void walk(const Node* node, StyleMap& styles, const ComputedStyle& parent, Inherited inherited,
              double now);
    void animate(Running& a, const std::vector<Frame>& frames, double progress,
                 const ComputedStyle& parent, ComputedStyle& s);
    void wake_at(double when) {
        if (next_wake_ < 0 || when < next_wake_) next_wake_ = when;
    }

    std::unordered_map<std::string, std::vector<Frame>> keyframes_;
    std::unordered_map<const Node*, std::vector<Running>> animations_;
    std::unordered_map<const Node*, std::vector<Transition>> transitions_;
    std::unordered_map<const Node*, ComputedStyle> base_;  // cascade values of nodes we changed
    std::vector<const Node*> touched_;
    double next_wake_ = -1;
    int viewport_width_ = 0;
    int viewport_height_ = 0;
    int root_font_px_ = 16;
};

double animation_clock_ms();
