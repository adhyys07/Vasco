#include "css/animation.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <limits>

double animation_clock_ms() {
    using namespace std::chrono;
    static const steady_clock::time_point origin = steady_clock::now();
    return duration<double, std::milli>(steady_clock::now() - origin).count();
}

namespace {

const double kFrameMs = 16;

enum : int {
    kOpacity,
    kColor,
    kBackground,
    kTransform,
    kWidth,
    kHeight,
    kMargin,                  // + side (top, right, bottom, left)
    kPadding = kMargin + 4,
    kBorderColor = kPadding + 4,
    kFieldCount = kBorderColor + 4
};

std::string trim(const std::string& s) {
    size_t b = 0, e = s.size();
    while (b < e && std::isspace((unsigned char)s[b])) ++b;
    while (e > b && std::isspace((unsigned char)s[e - 1])) --e;
    return s.substr(b, e - b);
}

std::string lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

std::string unquote(const std::string& raw) {
    std::string s = trim(raw);
    if (s.size() >= 2 && (s[0] == '"' || s[0] == '\'') && s.back() == s[0]) return s.substr(1, s.size() - 2);
    return s;
}

std::vector<std::string> split_list(const std::string& s) {
    std::vector<std::string> out;
    int depth = 0;
    std::string cur;
    for (char c : s) {
        if (c == '(') ++depth;
        if (c == ')' && depth > 0) --depth;
        if (c == ',' && depth == 0) {
            std::string t = trim(cur);
            if (!t.empty()) out.push_back(t);
            cur.clear();
        } else {
            cur += c;
        }
    }
    std::string t = trim(cur);
    if (!t.empty()) out.push_back(t);
    return out;
}

std::string strip_vendor(const std::string& name) {
    for (const char* prefix : {"-webkit-", "-moz-", "-o-", "-ms-"}) {
        size_t n = std::char_traits<char>::length(prefix);
        if (name.compare(0, n, prefix) == 0) return name.substr(n);
    }
    return name;
}

double parse_time(const std::string& raw) {
    std::string s = lower(trim(raw));
    char* end = nullptr;
    double v = std::strtod(s.c_str(), &end);
    if (end == s.c_str()) return 0;
    std::string unit = trim(end);
    if (unit == "ms") return v;
    if (unit == "s") return v * 1000;
    return 0;
}

Animator::Timing bezier(double x1, double y1, double x2, double y2) {
    Animator::Timing t;
    t.kind = Animator::Timing::Kind::Bezier;
    t.x1 = std::min(1.0, std::max(0.0, x1));
    t.y1 = y1;
    t.x2 = std::min(1.0, std::max(0.0, x2));
    t.y2 = y2;
    return t;
}

Animator::Timing steps(int n, bool jump_start, bool jump_end) {
    Animator::Timing t;
    t.kind = Animator::Timing::Kind::Steps;
    t.steps = std::max(1, n);
    t.jump_start = jump_start;
    t.jump_end = jump_end;
    if (!jump_start && !jump_end && t.steps < 2) t.steps = 2;  // jump-none needs two steps
    return t;
}

Animator::Timing parse_timing(const std::string& raw) {
    std::string s = lower(trim(raw));
    Animator::Timing linear;
    linear.kind = Animator::Timing::Kind::Linear;
    if (s == "linear" || s.compare(0, 7, "linear(") == 0) return linear;
    if (s == "ease-in") return bezier(0.42, 0, 1, 1);
    if (s == "ease-out") return bezier(0, 0, 0.58, 1);
    if (s == "ease-in-out") return bezier(0.42, 0, 0.58, 1);
    if (s == "step-start") return steps(1, true, false);
    if (s == "step-end") return steps(1, false, true);
    size_t open = s.find('(');
    size_t close = s.rfind(')');
    if (open != std::string::npos && close != std::string::npos && close > open) {
        std::string fn = trim(s.substr(0, open));
        std::vector<std::string> args = split_list(s.substr(open + 1, close - open - 1));
        if (fn == "cubic-bezier" && args.size() == 4) {
            double v[4];
            for (int i = 0; i < 4; ++i) v[i] = std::strtod(args[i].c_str(), nullptr);
            return bezier(v[0], v[1], v[2], v[3]);
        }
        if (fn == "steps" && !args.empty()) {
            int n = std::atoi(args[0].c_str());
            std::string pos = args.size() > 1 ? args[1] : "end";
            if (pos == "start" || pos == "jump-start") return steps(n, true, false);
            if (pos == "jump-none") return steps(n, false, false);
            if (pos == "jump-both") return steps(n, true, true);
            return steps(n, false, true);
        }
    }
    return bezier(0.25, 0.1, 0.25, 1);  // ease, also the fallback
}

double bez(double a, double b, double u) {
    double v = 1 - u;
    return 3 * v * v * u * a + 3 * v * u * u * b + u * u * u;
}

double bez_slope(double a, double b, double u) {
    double v = 1 - u;
    return 3 * v * v * a + 6 * v * u * (b - a) + 3 * u * u * (1 - b);
}

void push_field(std::vector<int>& out, int field) {
    if (std::find(out.begin(), out.end(), field) == out.end()) out.push_back(field);
}

int side_index(const std::string& side) {
    if (side == "top") return 0;
    if (side == "right") return 1;
    if (side == "bottom") return 2;
    if (side == "left") return 3;
    return -1;
}

std::vector<int> fields_for(const std::string& raw) {
    std::string name = strip_vendor(lower(trim(raw)));
    std::vector<int> out;
    if (name == "all") {
        for (int f = 0; f < kFieldCount; ++f) out.push_back(f);
    } else if (name == "opacity") {
        out.push_back(kOpacity);
    } else if (name == "color") {
        out.push_back(kColor);
    } else if (name == "background" || name == "background-color") {
        out.push_back(kBackground);
    } else if (name == "transform") {
        out.push_back(kTransform);
    } else if (name == "width") {
        out.push_back(kWidth);
    } else if (name == "height") {
        out.push_back(kHeight);
    } else if (name == "margin" || name == "padding") {
        int first = name == "margin" ? kMargin : kPadding;
        for (int i = 0; i < 4; ++i) out.push_back(first + i);
    } else if (name == "border" || name == "border-color") {
        for (int i = 0; i < 4; ++i) out.push_back(kBorderColor + i);
    } else if (name.compare(0, 7, "margin-") == 0 || name.compare(0, 8, "padding-") == 0) {
        bool margin = name[0] == 'm';
        int side = side_index(name.substr(margin ? 7 : 8));
        if (side >= 0) out.push_back((margin ? kMargin : kPadding) + side);
    } else if (name.compare(0, 7, "border-") == 0) {
        std::string rest = name.substr(7);
        if (rest.size() > 6 && rest.compare(rest.size() - 6, 6, "-color") == 0) rest.resize(rest.size() - 6);
        int side = side_index(rest);
        if (side >= 0) out.push_back(kBorderColor + side);
    }
    return out;
}

bool same_length(const Length& a, const Length& b) {
    return a.automatic == b.automatic && a.px == b.px && a.percent == b.percent;
}

bool field_equal(const ComputedStyle& a, const ComputedStyle& b, int f) {
    switch (f) {
        case kOpacity: return a.opacity == b.opacity;
        case kColor: return a.color == b.color;
        case kBackground:
            return a.has_background == b.has_background && (!a.has_background || a.background == b.background);
        case kTransform: {
            const Transform& x = a.transform;
            const Transform& y = b.transform;
            if (x.none || y.none) return x.none == y.none;
            return same_length(x.translate_x, y.translate_x) && same_length(x.translate_y, y.translate_y) &&
                   x.scale_x == y.scale_x && x.scale_y == y.scale_y && x.rotate_deg == y.rotate_deg;
        }
        case kWidth: return same_length(a.width, b.width);
        case kHeight: return same_length(a.height, b.height);
        default: break;
    }
    if (f >= kMargin && f < kMargin + 4) return same_length(a.margin[f - kMargin], b.margin[f - kMargin]);
    if (f >= kPadding && f < kPadding + 4) return same_length(a.padding[f - kPadding], b.padding[f - kPadding]);
    if (f >= kBorderColor && f < kBorderColor + 4) {
        return a.border_color[f - kBorderColor] == b.border_color[f - kBorderColor];
    }
    return true;
}

float mix(float a, float b, double t) {
    return (float)(a + (b - a) * t);
}

uint32_t mix_color(uint32_t a, uint32_t b, double t) {
    uint32_t out = 0;
    for (int shift = 0; shift <= 16; shift += 8) {
        double v = std::round(mix((float)((a >> shift) & 0xFF), (float)((b >> shift) & 0xFF), t));
        v = std::min(255.0, std::max(0.0, v));
        out |= (uint32_t)v << shift;
    }
    return out;
}

Length mix_length(const Length& a, const Length& b, double t) {
    if (a.automatic || b.automatic) return t < 0.5 ? a : b;
    Length out;
    out.px = mix(a.px, b.px, t);
    out.percent = mix(a.percent, b.percent, t);
    return out;
}

void lerp_field(const ComputedStyle& from, const ComputedStyle& to, double t, int f, ComputedStyle& out) {
    switch (f) {
        case kOpacity:
            out.opacity = std::min(1.0f, std::max(0.0f, mix(from.opacity, to.opacity, t)));
            out.opacity_zero = out.opacity <= 0;
            return;
        case kColor:
            out.color = mix_color(from.color, to.color, t);
            return;
        case kBackground:
            if (from.has_background && to.has_background) {
                out.has_background = true;
                out.background = mix_color(from.background, to.background, t);
            } else {
                const ComputedStyle& src = t < 0.5 ? from : to;
                out.has_background = src.has_background;
                out.background = src.background;
            }
            return;
        case kTransform: {
            const Transform& a = from.transform;
            const Transform& b = to.transform;
            Transform r;
            r.none = a.none && b.none;
            r.translate_x = mix_length(a.translate_x, b.translate_x, t);
            r.translate_y = mix_length(a.translate_y, b.translate_y, t);
            r.scale_x = mix(a.scale_x, b.scale_x, t);
            r.scale_y = mix(a.scale_y, b.scale_y, t);
            r.rotate_deg = mix(a.rotate_deg, b.rotate_deg, t);
            out.transform = r;
            return;
        }
        case kWidth:
            out.width = mix_length(from.width, to.width, t);
            return;
        case kHeight:
            out.height = mix_length(from.height, to.height, t);
            return;
        default: break;
    }
    if (f >= kMargin && f < kMargin + 4) {
        int i = f - kMargin;
        out.margin[i] = mix_length(from.margin[i], to.margin[i], t);
    } else if (f >= kPadding && f < kPadding + 4) {
        int i = f - kPadding;
        Length l = mix_length(from.padding[i], to.padding[i], t);
        l.px = std::max(0.0f, l.px);  
        l.percent = std::max(0.0f, l.percent);
        out.padding[i] = l;
    } else if (f >= kBorderColor && f < kBorderColor + 4) {
        int i = f - kBorderColor;
        out.border_color[i] = mix_color(from.border_color[i], to.border_color[i], t);
        out.border_color_set[i] = true;
    }
}

bool animation_progress(const Animator::Running& a, double now, double& p, double& wake) {
    wake = -1;
    double clock = a.paused ? a.paused_at : now;
    double local = clock - a.start - a.paused_total - a.delay;
    double iterations = a.iterations;
    double active = (a.duration > 0 && iterations > 0) ? a.duration * iterations : 0;
    double iteration = 0;
    double frac = 0;
    if (local < 0) {
        if (!a.paused) wake = now - local;
        if (!a.fill_backwards) return false;
    } else if (local >= active) {
        if (!a.fill_forwards) return false;
        if (std::isinf(iterations)) {
            frac = 1;
        } else {
            iteration = std::floor(iterations);
            frac = iterations - iteration;
            if (frac == 0 && iterations > 0) {
                iteration -= 1;
                frac = 1;
            }
        }
    } else {
        if (!a.paused) wake = now + kFrameMs;
        double overall = local / a.duration;
        iteration = std::floor(overall);
        frac = overall - iteration;
    }
    bool odd = std::fmod(iteration, 2.0) >= 1.0;
    bool reverse = a.direction == 1 || (a.direction == 2 && odd) || (a.direction == 3 && !odd);
    p = reverse ? 1 - frac : frac;
    return true;
}

}  // namespace

double Animator::Timing::at(double t) const {
    t = std::min(1.0, std::max(0.0, t));
    switch (kind) {
        case Kind::Linear:
            return t;
        case Kind::Steps: {
            double step = std::floor(t * steps);
            if (jump_start) step += 1;
            int jumps = steps + (jump_start && jump_end ? 1 : 0) - (!jump_start && !jump_end ? 1 : 0);
            return std::min(1.0, std::max(0.0, step / std::max(1, jumps)));
        }
        case Kind::Bezier:
            break;
    }
    if (t <= 0 || t >= 1) return t;
    double u = t;
    for (int i = 0; i < 8; ++i) {
        double x = bez(x1, x2, u) - t;
        if (std::fabs(x) < 1e-6) return bez(y1, y2, u);
        double d = bez_slope(x1, x2, u);
        if (std::fabs(d) < 1e-6) break;
        u -= x / d;
        if (u < 0 || u > 1) break;
    }
    double lo = 0, hi = 1;
    u = t;
    for (int i = 0; i < 40; ++i) {
        double x = bez(x1, x2, u);
        if (std::fabs(x - t) < 1e-7) break;
        if (x < t) lo = u; else hi = u;
        u = (lo + hi) / 2;
    }
    return bez(y1, y2, u);
}

void Animator::set_keyframes(const std::vector<Stylesheet>& sheets) {
    keyframes_.clear();
    for (const Stylesheet& sheet : sheets) {
        for (const KeyframesRule& rule : sheet.keyframes) {
            std::vector<Frame> frames;
            for (const Keyframe& keyframe : rule.frames) {
                Frame frame;
                for (const Declaration& decl : keyframe.declarations) {
                    if (decl.important) continue;  
                    std::string prop = strip_vendor(lower(trim(decl.property)));
                    if (prop == "animation-timing-function") {
                        frame.has_timing = true;
                        frame.timing = parse_timing(decl.value);
                        continue;
                    }
                    std::vector<int> fields = fields_for(prop);
                    if (fields.empty()) continue;
                    frame.declarations.push_back(decl);
                    for (int f : fields) push_field(frame.fields, f);
                }
                for (float offset : keyframe.offsets) {
                    if (offset < 0 || offset > 1) continue;
                    Frame copy = frame;
                    copy.offset = offset;
                    frames.push_back(std::move(copy));
                }
            }
            std::stable_sort(frames.begin(), frames.end(),
                             [](const Frame& a, const Frame& b) { return a.offset < b.offset; });
            keyframes_[rule.name] = std::move(frames); 
        }
    }
    for (auto& entry : animations_) {
        for (Running& a : entry.second) a.cached = false;
    }
}

void Animator::reset() {
    animations_.clear();
    transitions_.clear();
    base_.clear();
    touched_.clear();
    next_wake_ = -1;
}

int Animator::next_frame_delay(double now_ms) const {
    if (next_wake_ < 0) return -1;
    double wait = next_wake_ - now_ms;
    return wait <= 0 ? 0 : (int)std::ceil(wait);
}

void Animator::restyled(const StyleMap& previous, const StyleMap& styles, double now) {
    for (auto it = animations_.begin(); it != animations_.end();) {
        it = styles.count(it->first) ? std::next(it) : animations_.erase(it);
    }
    for (auto it = transitions_.begin(); it != transitions_.end();) {
        it = styles.count(it->first) ? std::next(it) : transitions_.erase(it);
    }
    for (const auto& entry : styles) {
        update_transitions(entry.first, entry.second, previous, now);
        update_animations(entry.first, entry.second, now);
    }
    base_.clear();
    touched_.clear();
}

void Animator::update_transitions(const Node* node, const ComputedStyle& s, const StyleMap& previous,
                                  double now) {
    if (!s.motion || s.motion->transition_duration.empty()) return;
    auto prev = previous.find(node);
    if (prev == previous.end()) return;  // new element: no transition
    const ComputedStyle& current = prev->second;  // what is on screen, animated values included
    auto base = base_.find(node);
    const ComputedStyle& old_target = base != base_.end() ? base->second : current;

    std::vector<std::string> props = split_list(s.motion->transition_property);
    if (props.empty()) props.push_back("all");
    std::vector<std::string> durations = split_list(s.motion->transition_duration);
    std::vector<std::string> delays = split_list(s.motion->transition_delay);
    std::vector<std::string> timings = split_list(s.motion->transition_timing);
    if (durations.empty()) return;

    int listing[kFieldCount];
    std::fill(listing, listing + kFieldCount, -1);
    for (size_t i = 0; i < props.size(); ++i) {
        for (int f : fields_for(props[i])) listing[f] = (int)i;
    }

    for (int f = 0; f < kFieldCount; ++f) {
        if (listing[f] < 0 || field_equal(old_target, s, f)) continue;
        size_t i = (size_t)listing[f];
        double duration = parse_time(durations[i % durations.size()]);
        double delay = delays.empty() ? 0 : parse_time(delays[i % delays.size()]);
        std::vector<Transition>& list = transitions_[node];
        list.erase(std::remove_if(list.begin(), list.end(), [f](const Transition& t) { return t.field == f; }),
                   list.end());
        if (duration <= 0 || field_equal(current, s, f)) {
            if (list.empty()) transitions_.erase(node);
            continue;
        }
        Transition t;
        t.field = f;
        t.from = current;
        t.to = s;
        t.start = now;
        t.delay = delay;
        t.duration = duration;
        t.timing = parse_timing(timings.empty() ? "ease" : timings[i % timings.size()]);
        list.push_back(std::move(t));
    }
}

void Animator::update_animations(const Node* node, const ComputedStyle& s, double now) {
    std::vector<std::string> names;
    if (s.motion) names = split_list(s.motion->animation_name);
    bool any = false;
    for (const std::string& n : names) {
        std::string name = unquote(n);
        if (!name.empty() && lower(name) != "none") any = true;
    }
    if (!any) {
        animations_.erase(node);
        return;
    }
    const MotionSpec& m = *s.motion;
    std::vector<std::string> durations = split_list(m.animation_duration);
    std::vector<std::string> timings = split_list(m.animation_timing);
    std::vector<std::string> delays = split_list(m.animation_delay);
    std::vector<std::string> counts = split_list(m.animation_iterations);
    std::vector<std::string> directions = split_list(m.animation_direction);
    std::vector<std::string> fills = split_list(m.animation_fill);
    std::vector<std::string> states = split_list(m.animation_play_state);
    auto pick = [](const std::vector<std::string>& list, size_t i, const char* fallback) {
        return list.empty() ? std::string(fallback) : lower(list[i % list.size()]);
    };

    std::vector<Running> old;
    auto found = animations_.find(node);
    if (found != animations_.end()) old.swap(found->second);

    std::vector<Running> fresh;
    for (size_t i = 0; i < names.size(); ++i) {
        std::string name = unquote(names[i]);
        if (name.empty() || lower(name) == "none") continue;
        Running a;
        auto same = std::find_if(old.begin(), old.end(), [&](const Running& r) { return r.name == name; });
        if (same != old.end()) {
            a = std::move(*same);  // same name: keeps running from where it was
            same->name.clear();
        } else {
            a.name = name;
            a.start = now;
        }
        a.duration = std::max(0.0, parse_time(pick(durations, i, "0s")));
        a.delay = parse_time(pick(delays, i, "0s"));
        a.timing = parse_timing(pick(timings, i, "ease"));
        std::string count = pick(counts, i, "1");
        a.iterations = count == "infinite" ? std::numeric_limits<double>::infinity()
                                           : std::max(0.0, std::strtod(count.c_str(), nullptr));
        std::string direction = pick(directions, i, "normal");
        a.direction = direction == "reverse" ? 1 : direction == "alternate" ? 2
                    : direction == "alternate-reverse" ? 3 : 0;
        std::string fill = pick(fills, i, "none");
        a.fill_backwards = fill == "backwards" || fill == "both";
        a.fill_forwards = fill == "forwards" || fill == "both";
        bool paused = pick(states, i, "running") == "paused";
        if (paused && !a.paused) {
            a.paused = true;
            a.paused_at = now;
        } else if (!paused && a.paused) {
            a.paused_total += now - a.paused_at;
            a.paused = false;
        }
        a.cached = false;
        fresh.push_back(std::move(a));
    }
    if (fresh.empty()) {
        animations_.erase(node);
    } else {
        animations_[node] = std::move(fresh);
    }
}

void Animator::apply(StyleMap& styles, const Node* document, int viewport_width, int viewport_height,
                     double now) {
    for (const Node* node : touched_) {
        auto base = base_.find(node);
        auto it = styles.find(node);
        if (base != base_.end() && it != styles.end()) it->second = base->second;
    }
    touched_.clear();
    base_.clear();
    next_wake_ = -1;
    if (!document || !active()) return;

    if (viewport_width != viewport_width_ || viewport_height != viewport_height_) {
        viewport_width_ = viewport_width;
        viewport_height_ = viewport_height;
        for (auto& entry : animations_) {
            for (Running& a : entry.second) a.cached = false;
        }
    }
    root_font_px_ = 16;
    for (const auto& child : document->children) {
        if (child->type != NodeType::Element || child->tag != "html") continue;
        auto it = styles.find(child.get());
        if (it != styles.end()) root_font_px_ = std::max(1, it->second.font_px);
    }

    ComputedStyle initial;
    for (const auto& child : document->children) walk(child.get(), styles, initial, Inherited{}, now);

    for (auto it = transitions_.begin(); it != transitions_.end();) {
        it = it->second.empty() ? transitions_.erase(it) : std::next(it);
    }
}

void Animator::walk(const Node* node, StyleMap& styles, const ComputedStyle& parent, Inherited inherited,
                    double now) {
    if (node->type != NodeType::Element) return;
    auto it = styles.find(node);
    if (it == styles.end()) return;
    ComputedStyle& s = it->second;
    auto tr = transitions_.find(node);
    auto an = animations_.find(node);
    Inherited next;

    if (tr != transitions_.end() || an != animations_.end() || inherited.active) {
        base_.emplace(node, s);
        touched_.push_back(node);
        uint32_t base_color = s.color;
        if (inherited.active && s.color == inherited.from) s.color = inherited.to;

        if (tr != transitions_.end()) {
            std::vector<Transition>& list = tr->second;
            for (size_t i = 0; i < list.size();) {
                Transition& t = list[i];
                double local = now - t.start - t.delay;
                if (local >= t.duration) {
                    list.erase(list.begin() + (long)i);  // finished: the cascade value stays
                    continue;
                }
                if (local < 0) {
                    lerp_field(t.from, t.to, 0.0, t.field, s);
                    wake_at(t.start + t.delay);
                } else {
                    lerp_field(t.from, t.to, t.timing.at(local / t.duration), t.field, s);
                    wake_at(now + kFrameMs);
                }
                ++i;
            }
        }
        if (an != animations_.end()) {
            for (Running& a : an->second) {
                auto frames = keyframes_.find(a.name);
                if (frames == keyframes_.end() || frames->second.empty()) continue;
                double progress = 0, wake = -1;
                bool effect = animation_progress(a, now, progress, wake);
                if (wake >= 0) wake_at(wake);
                if (effect) animate(a, frames->second, progress, parent, s);
            }
        }
        if (s.color != base_color) next = Inherited{true, base_color, s.color};
    }

    for (const auto& child : node->children) walk(child.get(), styles, s, next, now);
}

void Animator::animate(Running& a, const std::vector<Frame>& frames, double p, const ComputedStyle& parent,
                       ComputedStyle& s) {
    if (!a.cached || a.frame_styles.size() != frames.size()) {
        a.frame_styles.clear();
        a.frame_styles.reserve(frames.size());
        for (const Frame& frame : frames) {
            ComputedStyle fs = s;
            apply_declarations(frame.declarations, parent, viewport_width_, viewport_height_, root_font_px_, fs);
            a.frame_styles.push_back(std::move(fs));
        }
        a.cached = true;
    }

    const ComputedStyle base = s;
    bool used[kFieldCount] = {};
    for (const Frame& frame : frames) {
        for (int f : frame.fields) used[f] = true;
    }

    struct Key {
        double offset;
        const ComputedStyle* style;
        const Timing* timing;
    };
    std::vector<Key> keys;
    for (int f = 0; f < kFieldCount; ++f) {
        if (!used[f]) continue;
        keys.clear();
        for (size_t i = 0; i < frames.size(); ++i) {
            const std::vector<int>& fields = frames[i].fields;
            if (std::find(fields.begin(), fields.end(), f) == fields.end()) continue;
            keys.push_back(Key{frames[i].offset, &a.frame_styles[i],
                               frames[i].has_timing ? &frames[i].timing : &a.timing});
        }
        if (keys.empty()) continue;
        // Missing 0% / 100% keyframes take the element's own value.
        if (keys.front().offset > 0) keys.insert(keys.begin(), Key{0, &base, &a.timing});
        if (keys.back().offset < 1) keys.push_back(Key{1, &base, &a.timing});

        size_t i = 0;
        while (i + 2 < keys.size() && p >= keys[i + 1].offset) ++i;
        const Key& from = keys[i];
        const Key& to = keys[std::min(i + 1, keys.size() - 1)];
        double span = to.offset - from.offset;
        double local = span > 0 ? (p - from.offset) / span : 1.0;
        local = std::min(1.0, std::max(0.0, local));
        lerp_field(*from.style, *to.style, from.timing->at(local), f, s);
    }
}