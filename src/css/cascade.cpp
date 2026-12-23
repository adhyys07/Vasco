#include "css/cascade.h"
#include "css/fonts.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <tuple>

namespace {

const char* kUserAgentCss = R"CSS(
html, body, div, p, ul, ol, menu, dir, dl, dt, dd, pre, blockquote, hr,
h1, h2, h3, h4, h5, h6, address, center, header, footer, main, nav, section, article,
aside, figure, figcaption, form, fieldset, legend, details, summary, hgroup, search,
table, caption, thead, tbody, tfoot, tr, listing, xmp, plaintext, frameset,
frame { display: block; }
head, title, script, style, meta, link, base, template, datalist, area, map, param,
source, track, dialog, col, colgroup, embed, object, noembed, noframes,
rp, noscript, [hidden], input[type="hidden"], audio:not([controls]) { display: none; }
dialog[open] { display: block; }
li { display: list-item; }
table { text-align: start; }
td, th { display: table-cell; }
body { margin: 8px; }
p, dl { margin-top: 1em; margin-bottom: 1em; }
blockquote, figure { margin: 1em 40px; }
dd { margin-left: 40px; }
ul, ol, menu, dir { margin-top: 1em; margin-bottom: 1em; padding-left: 40px; }
ol { list-style-type: decimal; }
ul ul, ul ol, ol ul, ol ol, ul menu, menu ul, ol menu, menu ol, menu menu {
  margin-top: 0; margin-bottom: 0;
}
h1 { font-size: 2em; margin-top: 0.67em; margin-bottom: 0.67em; font-weight: bold; }
h2 { font-size: 1.5em; margin-top: 0.83em; margin-bottom: 0.83em; font-weight: bold; }
h3 { font-size: 1.17em; margin-top: 1em; margin-bottom: 1em; font-weight: bold; }
h4 { margin-top: 1.33em; margin-bottom: 1.33em; font-weight: bold; }
h5 { font-size: 0.83em; margin-top: 1.67em; margin-bottom: 1.67em; font-weight: bold; }
h6 { font-size: 0.67em; margin-top: 2.33em; margin-bottom: 2.33em; font-weight: bold; }
pre, code, kbd, samp, tt, listing, xmp, plaintext { font-family: monospace; }
pre, listing, xmp, plaintext { white-space: pre; margin-top: 1em; margin-bottom: 1em; }
b, strong, th { font-weight: bold; }
i, em, cite, var, dfn, address { font-style: italic; }
u, ins { text-decoration: underline; }
a:link { color: #0000ee; text-decoration: underline; cursor: pointer; }
small, sub, sup { font-size: smaller; }
sub { vertical-align: sub; }
sup { vertical-align: super; }
big { font-size: larger; }
hr { border-top: 1px solid #a0a0a0; margin-top: 0.5em; margin-bottom: 0.5em; }
center { text-align: -webkit-center; }
caption { text-align: center; }
fieldset { margin-left: 2px; margin-right: 2px; padding: 0.35em 0.75em 0.625em;
           border: 2px groove #c0c0c0; }
mark { background-color: yellow; color: black; }
)CSS";

bool is_space(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

std::string to_lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

std::string trim(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && is_space(s[start])) start++;
    size_t end = s.size();
    while (end > start && is_space(s[end - 1])) end--;
    return s.substr(start, end - start);
}

bool starts_with(const std::string& s, const char* prefix) {
    return s.compare(0, std::strlen(prefix), prefix) == 0;
}

bool ends_with(const std::string& s, const char* suffix) {
    size_t n = std::strlen(suffix);
    return s.size() >= n && s.compare(s.size() - n, n, suffix) == 0;
}

size_t matching_paren(const std::string& s, size_t open) {
    int depth = 0;
    char quote = 0;
    for (size_t i = open; i < s.size(); i++) {
        char c = s[i];
        if (quote) {
            if (c == quote) quote = 0;
            continue;
        }
        if (c == '"' || c == '\'') {
            quote = c;
        } else if (c == '(') {
            depth++;
        } else if (c == ')') {
            depth--;
            if (depth == 0) return i;
        }
    }
    return std::string::npos;
}

std::vector<std::string> split_top_level(const std::string& s, char separator) {
    std::vector<std::string> out;
    std::string current;
    int depth = 0;
    char quote = 0;
    for (char c : s) {
        if (quote) {
            current += c;
            if (c == quote) quote = 0;
            continue;
        }
        if (c == '"' || c == '\'') {
            quote = c;
            current += c;
            continue;
        }
        if (c == '(') depth++;
        if (c == ')' && depth > 0) depth--;
        bool split = depth == 0 && (separator == ' ' ? is_space(c) : c == separator);
        if (split) {
            std::string piece = trim(current);
            if (!piece.empty()) out.push_back(piece);
            current.clear();
            continue;
        }
        current += c;
    }
    std::string piece = trim(current);
    if (!piece.empty()) out.push_back(piece);
    return out;
}

const std::unordered_map<std::string, uint32_t>& named_colors() {
    static const std::unordered_map<std::string, uint32_t> colors = {
        {"black", 0x000000}, {"silver", 0xC0C0C0}, {"gray", 0x808080}, {"grey", 0x808080},
        {"white", 0xFFFFFF}, {"maroon", 0x800000}, {"red", 0xFF0000}, {"purple", 0x800080},
        {"fuchsia", 0xFF00FF}, {"magenta", 0xFF00FF}, {"green", 0x008000}, {"lime", 0x00FF00},
        {"olive", 0x808000}, {"yellow", 0xFFFF00}, {"navy", 0x000080}, {"blue", 0x0000FF},
        {"teal", 0x008080}, {"aqua", 0x00FFFF}, {"cyan", 0x00FFFF}, {"orange", 0xFFA500},
        {"aliceblue", 0xF0F8FF}, {"antiquewhite", 0xFAEBD7}, {"aquamarine", 0x7FFFD4},
        {"azure", 0xF0FFFF}, {"beige", 0xF5F5DC}, {"bisque", 0xFFE4C4},
        {"blanchedalmond", 0xFFEBCD}, {"blueviolet", 0x8A2BE2}, {"brown", 0xA52A2A},
        {"burlywood", 0xDEB887}, {"cadetblue", 0x5F9EA0}, {"chartreuse", 0x7FFF00},
        {"chocolate", 0xD2691E}, {"coral", 0xFF7F50}, {"cornflowerblue", 0x6495ED},
        {"cornsilk", 0xFFF8DC}, {"crimson", 0xDC143C}, {"darkblue", 0x00008B},
        {"darkcyan", 0x008B8B}, {"darkgoldenrod", 0xB8860B}, {"darkgray", 0xA9A9A9},
        {"darkgrey", 0xA9A9A9}, {"darkgreen", 0x006400}, {"darkkhaki", 0xBDB76B},
        {"darkmagenta", 0x8B008B}, {"darkolivegreen", 0x556B2F}, {"darkorange", 0xFF8C00},
        {"darkorchid", 0x9932CC}, {"darkred", 0x8B0000}, {"darksalmon", 0xE9967A},
        {"darkseagreen", 0x8FBC8F}, {"darkslateblue", 0x483D8B}, {"darkslategray", 0x2F4F4F},
        {"darkslategrey", 0x2F4F4F}, {"darkturquoise", 0x00CED1}, {"darkviolet", 0x9400D3},
        {"deeppink", 0xFF1493}, {"deepskyblue", 0x00BFFF}, {"dimgray", 0x696969},
        {"dimgrey", 0x696969}, {"dodgerblue", 0x1E90FF}, {"firebrick", 0xB22222},
        {"floralwhite", 0xFFFAF0}, {"forestgreen", 0x228B22}, {"gainsboro", 0xDCDCDC},
        {"ghostwhite", 0xF8F8FF}, {"gold", 0xFFD700}, {"goldenrod", 0xDAA520},
        {"greenyellow", 0xADFF2F}, {"honeydew", 0xF0FFF0}, {"hotpink", 0xFF69B4},
        {"indianred", 0xCD5C5C}, {"indigo", 0x4B0082}, {"ivory", 0xFFFFF0},
        {"khaki", 0xF0E68C}, {"lavender", 0xE6E6FA}, {"lavenderblush", 0xFFF0F5},
        {"lawngreen", 0x7CFC00}, {"lemonchiffon", 0xFFFACD}, {"lightblue", 0xADD8E6},
        {"lightcoral", 0xF08080}, {"lightcyan", 0xE0FFFF}, {"lightgoldenrodyellow", 0xFAFAD2},
        {"lightgray", 0xD3D3D3}, {"lightgrey", 0xD3D3D3}, {"lightgreen", 0x90EE90},
        {"lightpink", 0xFFB6C1}, {"lightsalmon", 0xFFA07A}, {"lightseagreen", 0x20B2AA},
        {"lightskyblue", 0x87CEFA}, {"lightslategray", 0x778899}, {"lightslategrey", 0x778899},
        {"lightsteelblue", 0xB0C4DE}, {"lightyellow", 0xFFFFE0}, {"limegreen", 0x32CD32},
        {"linen", 0xFAF0E6}, {"mediumaquamarine", 0x66CDAA}, {"mediumblue", 0x0000CD},
        {"mediumorchid", 0xBA55D3}, {"mediumpurple", 0x9370DB}, {"mediumseagreen", 0x3CB371},
        {"mediumslateblue", 0x7B68EE}, {"mediumspringgreen", 0x00FA9A},
        {"mediumturquoise", 0x48D1CC}, {"mediumvioletred", 0xC71585},
        {"midnightblue", 0x191970}, {"mintcream", 0xF5FFFA}, {"mistyrose", 0xFFE4E1},
        {"moccasin", 0xFFE4B5}, {"navajowhite", 0xFFDEAD}, {"oldlace", 0xFDF5E6},
        {"olivedrab", 0x6B8E23}, {"orangered", 0xFF4500}, {"orchid", 0xDA70D6},
        {"palegoldenrod", 0xEEE8AA}, {"palegreen", 0x98FB98}, {"paleturquoise", 0xAFEEEE},
        {"palevioletred", 0xDB7093}, {"papayawhip", 0xFFEFD5}, {"peachpuff", 0xFFDAB9},
        {"peru", 0xCD853F}, {"pink", 0xFFC0CB}, {"plum", 0xDDA0DD},
        {"powderblue", 0xB0E0E6}, {"rebeccapurple", 0x663399}, {"rosybrown", 0xBC8F8F},
        {"royalblue", 0x4169E1}, {"saddlebrown", 0x8B4513}, {"salmon", 0xFA8072},
        {"sandybrown", 0xF4A460}, {"seagreen", 0x2E8B57}, {"seashell", 0xFFF5EE},
        {"sienna", 0xA0522D}, {"skyblue", 0x87CEEB}, {"slateblue", 0x6A5ACD},
        {"slategray", 0x708090}, {"slategrey", 0x708090}, {"snow", 0xFFFAFA},
        {"springgreen", 0x00FF7F}, {"steelblue", 0x4682B4}, {"tan", 0xD2B48C},
        {"thistle", 0xD8BFD8}, {"tomato", 0xFF6347}, {"turquoise", 0x40E0D0},
        {"violet", 0xEE82EE}, {"wheat", 0xF5DEB3}, {"whitesmoke", 0xF5F5F5},
        {"yellowgreen", 0x9ACD32}, {"canvas", 0xFFFFFF}, {"canvastext", 0x000000},
        {"linktext", 0x0000EE}, {"buttonface", 0xEFEFEF}, {"buttontext", 0x000000},
        {"field", 0xFFFFFF}, {"fieldtext", 0x000000}, {"graytext", 0x808080},
    };
    return colors;
}

bool parse_number(const std::string& s, double& out) {
    if (s.empty()) return false;
    char* end = nullptr;
    out = std::strtod(s.c_str(), &end);
    return end != s.c_str() && *end == '\0';
}

bool parse_channel(const std::string& t, double& out) {
    if (!t.empty() && t.back() == '%') {
        if (!parse_number(t.substr(0, t.size() - 1), out)) return false;
        out *= 2.55;
    } else if (!parse_number(t, out)) {
        return false;
    }
    out = std::max(0.0, std::min(255.0, out));
    return true;
}

bool parse_alpha(const std::string& t, double& out) {
    if (!t.empty() && t.back() == '%') {
        if (!parse_number(t.substr(0, t.size() - 1), out)) return false;
        out /= 100.0;
    } else if (!parse_number(t, out)) {
        return false;
    }
    out = std::max(0.0, std::min(1.0, out));
    return true;
}

bool parse_percent(const std::string& t, double& out) {
    std::string v = (!t.empty() && t.back() == '%') ? t.substr(0, t.size() - 1) : t;
    if (!parse_number(v, out)) return false;
    out = std::max(0.0, std::min(100.0, out)) / 100.0;
    return true;
}

bool parse_hue(const std::string& t, double& degrees) {
    const char* units[] = {"deg", "grad", "rad", "turn"};
    const double scale[] = {1.0, 0.9, 57.29577951308232, 360.0};
    for (int i = 0; i < 4; i++) {
        if (ends_with(t, units[i])) {
            if (!parse_number(t.substr(0, t.size() - std::strlen(units[i])), degrees)) return false;
            degrees *= scale[i];
            return true;
        }
    }
    return parse_number(t, degrees);
}

uint32_t pack_rgb(double r, double g, double b) {
    auto channel = [](double v) {
        return (uint32_t)std::max(0.0, std::min(255.0, std::round(v)));
    };
    return (channel(r) << 16) | (channel(g) << 8) | channel(b);
}

uint32_t hsl_to_rgb(double h, double s, double l) {
    h = std::fmod(std::fmod(h, 360.0) + 360.0, 360.0) / 360.0;
    auto hue = [](double p, double q, double t) {
        if (t < 0) t += 1;
        if (t > 1) t -= 1;
        if (t < 1.0 / 6) return p + (q - p) * 6 * t;
        if (t < 1.0 / 2) return q;
        if (t < 2.0 / 3) return p + (q - p) * (2.0 / 3 - t) * 6;
        return p;
    };
    double q = l < 0.5 ? l * (1 + s) : l + s - l * s;
    double p = 2 * l - q;
    return pack_rgb(hue(p, q, h + 1.0 / 3) * 255, hue(p, q, h) * 255,
                    hue(p, q, h - 1.0 / 3) * 255);
}

uint32_t blend_with_white(uint32_t rgb, double alpha) {
    double r = (rgb >> 16) & 0xFF, g = (rgb >> 8) & 0xFF, b = rgb & 0xFF;
    return pack_rgb(r * alpha + 255 * (1 - alpha), g * alpha + 255 * (1 - alpha),
                    b * alpha + 255 * (1 - alpha));
}

bool finish_color(uint32_t rgb, double alpha, uint32_t& out, bool& transparent) {
    if (alpha <= 0.01) {
        transparent = true;
        out = 0;
        return true;
    }
    out = alpha < 1 ? blend_with_white(rgb, alpha) : rgb;
    return true;
}

bool parse_color(const std::string& raw, uint32_t current, uint32_t& out, bool& transparent) {
    std::string v = to_lower(trim(raw));
    transparent = false;
    if (v.empty()) return false;
    if (v == "transparent") {
        transparent = true;
        out = 0;
        return true;
    }
    if (v == "currentcolor") {
        out = current;
        return true;
    }

    if (v[0] == '#') {
        std::string hex = v.substr(1);
        for (char c : hex) {
            if (!std::isxdigit((unsigned char)c)) return false;
        }
        auto digit = [&](size_t i) { return (uint32_t)std::strtoul(hex.substr(i, 1).c_str(), nullptr, 16); };
        auto pair = [&](size_t i) { return (uint32_t)std::strtoul(hex.substr(i, 2).c_str(), nullptr, 16); };
        double alpha = 1;
        uint32_t rgb = 0;
        if (hex.size() == 3 || hex.size() == 4) {
            rgb = (digit(0) * 17 << 16) | (digit(1) * 17 << 8) | (digit(2) * 17);
            if (hex.size() == 4) alpha = digit(3) * 17 / 255.0;
        } else if (hex.size() == 6 || hex.size() == 8) {
            rgb = (pair(0) << 16) | (pair(2) << 8) | pair(4);
            if (hex.size() == 8) alpha = pair(6) / 255.0;
        } else {
            return false;
        }
        return finish_color(rgb, alpha, out, transparent);
    }

    size_t paren = v.find('(');
    if (paren != std::string::npos && v.back() == ')') {
        std::string fn = trim(v.substr(0, paren));
        std::string args = v.substr(paren + 1, v.size() - paren - 2);
        if (fn == "light-dark") {
            std::vector<std::string> choices = split_top_level(args, ',');
            return !choices.empty() && parse_color(choices[0], current, out, transparent);
        }
        for (char& c : args) {
            if (c == ',' || c == '/') c = ' ';
        }
        std::vector<std::string> parts = split_top_level(args, ' ');
        if (parts.size() < 3) return false;
        double alpha = 1;
        if (parts.size() >= 4 && !parse_alpha(parts[3], alpha)) return false;

        if (fn == "rgb" || fn == "rgba") {
            double r = 0, g = 0, b = 0;
            if (!parse_channel(parts[0], r) || !parse_channel(parts[1], g) ||
                !parse_channel(parts[2], b)) {
                return false;
            }
            return finish_color(pack_rgb(r, g, b), alpha, out, transparent);
        }
        if (fn == "hsl" || fn == "hsla") {
            double h = 0, s = 0, l = 0;
            if (!parse_hue(parts[0], h) || !parse_percent(parts[1], s) || !parse_percent(parts[2], l)) {
                return false;
            }
            return finish_color(hsl_to_rgb(h, s, l), alpha, out, transparent);
        }
        return false;
    }

    auto it = named_colors().find(v);
    if (it == named_colors().end()) return false;
    out = it->second;
    return true;
}

struct LengthContext {
    double font_px = 16;
    double root_px = 16;
    double vw = 1024;
    double vh = 768;
};

struct CalcValue {
    double px = 0;
    double pct = 0;
    double num = 0;
    bool is_num = false;
};

class CalcParser {
public:
    CalcParser(const std::string& text, const LengthContext& ctx) : s_(text), ctx_(ctx) {}

    bool parse(CalcValue& out) {
        out = expr();
        skip_ws();
        return ok_ && i_ == s_.size();
    }

private:
    const std::string& s_;
    const LengthContext& ctx_;
    size_t i_ = 0;
    bool ok_ = true;

    void skip_ws() {
        while (i_ < s_.size() && is_space(s_[i_])) i_++;
    }

    static CalcValue scale(CalcValue v, double k) {
        v.px *= k;
        v.pct *= k;
        v.num *= k;
        return v;
    }

    static bool pure_px(const CalcValue& v) { return !v.is_num && v.pct == 0; }

    CalcValue expr() {
        CalcValue v = term();
        while (ok_) {
            skip_ws();
            if (i_ >= s_.size() || (s_[i_] != '+' && s_[i_] != '-')) break;
            double sign = s_[i_] == '+' ? 1 : -1;
            i_++;
            CalcValue rhs = term();
            if (v.is_num != rhs.is_num) {
                ok_ = false;
                break;
            }
            v.px += sign * rhs.px;
            v.pct += sign * rhs.pct;
            v.num += sign * rhs.num;
        }
        return v;
    }

    CalcValue term() {
        CalcValue v = factor();
        while (ok_) {
            skip_ws();
            if (i_ >= s_.size() || (s_[i_] != '*' && s_[i_] != '/')) break;
            char op = s_[i_++];
            CalcValue rhs = factor();
            if (op == '*') {
                if (v.is_num) {
                    v = scale(rhs, v.num);
                } else if (rhs.is_num) {
                    v = scale(v, rhs.num);
                } else {
                    ok_ = false;
                }
            } else if (!rhs.is_num || rhs.num == 0) {
                ok_ = false;
            } else {
                v = scale(v, 1.0 / rhs.num);
            }
        }
        return v;
    }

    CalcValue function(const std::string& name) {
        std::vector<CalcValue> args;
        while (ok_) {
            args.push_back(expr());
            skip_ws();
            if (i_ < s_.size() && s_[i_] == ',') {
                i_++;
                continue;
            }
            if (i_ < s_.size() && s_[i_] == ')') {
                i_++;
                break;
            }
            ok_ = false;
        }
        CalcValue v;
        if (!ok_ || args.empty()) {
            ok_ = false;
            return v;
        }
        bool all_px = std::all_of(args.begin(), args.end(), pure_px);
        if (name == "calc") return args[0];
        if (name == "min" || name == "max") {
            if (!all_px) return args[0];
            v = args[0];
            for (const CalcValue& a : args) {
                v.px = name == "min" ? std::min(v.px, a.px) : std::max(v.px, a.px);
            }
            return v;
        }
        if (name == "clamp" && args.size() == 3) {
            if (!all_px) return args[1];
            v = args[1];
            v.px = std::max(args[0].px, std::min(args[1].px, args[2].px));
            return v;
        }
        ok_ = false;
        return v;
    }

    CalcValue factor() {
        skip_ws();
        CalcValue v;
        if (i_ >= s_.size()) {
            ok_ = false;
            return v;
        }
        if (s_[i_] == '(') {
            i_++;
            v = expr();
            skip_ws();
            if (i_ < s_.size() && s_[i_] == ')') {
                i_++;
            } else {
                ok_ = false;
            }
            return v;
        }
        if (std::isalpha((unsigned char)s_[i_])) {
            size_t start = i_;
            while (i_ < s_.size() && (std::isalpha((unsigned char)s_[i_]) || s_[i_] == '-')) i_++;
            std::string name = to_lower(s_.substr(start, i_ - start));
            if (i_ >= s_.size() || s_[i_] != '(') {
                ok_ = false;
                return v;
            }
            i_++;
            return function(name);
        }

        const char* start = s_.c_str() + i_;
        char* end = nullptr;
        double n = std::strtod(start, &end);
        if (end == start) {
            ok_ = false;
            return v;
        }
        i_ += (size_t)(end - start);
        size_t unit_start = i_;
        while (i_ < s_.size() && (std::isalpha((unsigned char)s_[i_]) || s_[i_] == '%')) i_++;
        std::string unit = to_lower(s_.substr(unit_start, i_ - unit_start));

        if (unit.empty()) {
            v.is_num = true;
            v.num = n;
        } else if (unit == "%") {
            v.pct = n;
        } else if (unit == "px") {
            v.px = n;
        } else if (unit == "em") {
            v.px = n * ctx_.font_px;
        } else if (unit == "rem") {
            v.px = n * ctx_.root_px;
        } else if (unit == "ex" || unit == "ch") {
            v.px = n * ctx_.font_px * 0.5;
        } else if (unit == "pt") {
            v.px = n * 4.0 / 3.0;
        } else if (unit == "pc") {
            v.px = n * 16.0;
        } else if (unit == "in") {
            v.px = n * 96.0;
        } else if (unit == "cm") {
            v.px = n * 96.0 / 2.54;
        } else if (unit == "mm") {
            v.px = n * 96.0 / 25.4;
        } else if (unit == "vw" || unit == "svw" || unit == "lvw" || unit == "dvw") {
            v.px = n * ctx_.vw / 100.0;
        } else if (unit == "vh" || unit == "svh" || unit == "lvh" || unit == "dvh") {
            v.px = n * ctx_.vh / 100.0;
        } else if (unit == "vmin") {
            v.px = n * std::min(ctx_.vw, ctx_.vh) / 100.0;
        } else if (unit == "vmax") {
            v.px = n * std::max(ctx_.vw, ctx_.vh) / 100.0;
        } else {
            ok_ = false;
        }
        return v;
    }
};

bool parse_length(const std::string& raw, const LengthContext& ctx, Length& out, bool allow_auto) {
    std::string v = to_lower(trim(raw));
    if (v.empty()) return false;
    if (v == "auto") {
        if (!allow_auto) return false;
        out = auto_length();
        return true;
    }
    CalcValue value;
    CalcParser parser(v, ctx);
    if (!parser.parse(value)) return false;
    if (value.is_num) {
        if (value.num != 0) return false;
        out = Length{};
        return true;
    }
    out = Length{};
    out.px = (float)value.px;
    out.percent = (float)value.pct;
    return true;
}

bool parse_border_width(const std::string& raw, const LengthContext& ctx, int& out) {
    std::string v = to_lower(trim(raw));
    if (v == "thin") {
        out = 1;
    } else if (v == "medium") {
        out = 3;
    } else if (v == "thick") {
        out = 5;
    } else {
        Length l;
        if (!parse_length(v, ctx, l, false) || l.percent != 0) return false;
        out = std::max(0, l.resolve(0));
        if (l.px > 0 && out == 0) out = 1;
    }
    return true;
}

bool parse_font_size(const std::string& v, int parent_px, const LengthContext& ctx, int& out) {
    static const std::pair<const char*, int> keywords[] = {
        {"xx-small", 9}, {"x-small", 10}, {"small", 13},   {"medium", 16},
        {"large", 18},   {"x-large", 24}, {"xx-large", 32}, {"xxx-large", 48},
    };
    for (const auto& k : keywords) {
        if (v == k.first) {
            out = k.second;
            return true;
        }
    }
    if (v == "smaller") {
        out = std::max(1, (int)std::lround(parent_px * 0.83));
        return true;
    }
    if (v == "larger") {
        out = (int)std::lround(parent_px * 1.2);
        return true;
    }

    LengthContext c = ctx;
    c.font_px = parent_px;
    Length l;
    if (!parse_length(v, c, l, false)) return false;
    double px = l.px + l.percent * parent_px / 100.0;
    out = std::max(0, std::min(200, (int)std::lround(px)));
    return true;
}

bool parse_media_px(const std::string& raw, double& out) {
    LengthContext ctx;
    Length l;
    if (!parse_length(raw, ctx, l, false) || l.percent != 0) return false;
    out = l.px;
    return true;
}

bool g_prefers_dark = false;

bool media_feature(const std::string& text, int w, int h) {
    std::string f = trim(text);
    size_t colon = f.find(':');
    if (colon != std::string::npos) {
        std::string name = trim(f.substr(0, colon));
        std::string value = trim(f.substr(colon + 1));
        double px = 0;
        if (name == "min-width") return parse_media_px(value, px) && w >= px;
        if (name == "max-width") return parse_media_px(value, px) && w <= px;
        if (name == "width") return parse_media_px(value, px) && w == px;
        if (name == "min-height") return parse_media_px(value, px) && h >= px;
        if (name == "max-height") return parse_media_px(value, px) && h <= px;
        if (name == "height") return parse_media_px(value, px) && h == px;
        if (name == "orientation") return value == (h >= w ? "portrait" : "landscape");
        if (name == "prefers-color-scheme") return value == (g_prefers_dark ? "dark" : "light");
        if (name == "prefers-reduced-motion" || name == "prefers-contrast" ||
            name == "prefers-reduced-transparency" || name == "prefers-reduced-data") {
            return value == "no-preference";
        }
        if (name == "forced-colors" || name == "inverted-colors") return value == "none";
        if (name == "hover" || name == "any-hover") return value == "hover";
        if (name == "pointer" || name == "any-pointer") return value == "fine";
        if (name == "display-mode") return value == "browser";
        if (name == "scripting") return value == "none";
        if (name == "update") return value == "fast";
        if (name.find("resolution") != std::string::npos ||
            name.find("device-pixel-ratio") != std::string::npos) {
            double ratio = std::strtod(value.c_str(), nullptr);
            if (ends_with(value, "dpi")) ratio /= 96.0;
            if (ends_with(value, "dpcm")) ratio /= 37.8;
            if (name.find("min") != std::string::npos) return ratio <= 1.0;
            if (name.find("max") != std::string::npos) return ratio >= 1.0;
            return ratio == 1.0;
        }
        if (name == "color" || name == "min-color") return true;
        return false;
    }

    if (f.find_first_of("<>=") != std::string::npos) {
        std::vector<std::string> operands;
        std::vector<std::string> ops;
        std::string current;
        for (size_t i = 0; i < f.size(); i++) {
            char c = f[i];
            if (c == '<' || c == '>' || c == '=') {
                operands.push_back(trim(current));
                current.clear();
                std::string op(1, c);
                if (c != '=' && i + 1 < f.size() && f[i + 1] == '=') {
                    op += '=';
                    i++;
                }
                ops.push_back(op);
            } else {
                current += c;
            }
        }
        operands.push_back(trim(current));
        if (ops.empty() || ops.size() > 2 || operands.size() != ops.size() + 1) return false;

        auto value_of = [&](const std::string& t, double& out) {
            if (t == "width") {
                out = w;
                return true;
            }
            if (t == "height") {
                out = h;
                return true;
            }
            return parse_media_px(t, out);
        };
        for (size_t k = 0; k < ops.size(); k++) {
            double a = 0, b = 0;
            if (!value_of(operands[k], a) || !value_of(operands[k + 1], b)) return false;
            const std::string& op = ops[k];
            bool ok = (op == "<" && a < b) || (op == "<=" && a <= b) || (op == ">" && a > b) ||
                      (op == ">=" && a >= b) || (op == "=" && a == b);
            if (!ok) return false;
        }
        return true;
    }

    return f == "color" || f == "hover" || f == "pointer" || f == "any-hover" ||
           f == "any-pointer";
}

std::vector<std::string> split_word(const std::string& text, const std::string& word) {
    std::vector<std::string> out;
    std::string needle = " " + word + " ";
    int depth = 0;
    size_t start = 0;
    for (size_t i = 0; i < text.size(); i++) {
        char c = text[i];
        if (c == '(') depth++;
        if (c == ')' && depth > 0) depth--;
        if (depth == 0 && text.compare(i, needle.size(), needle) == 0) {
            out.push_back(trim(text.substr(start, i - start)));
            start = i + needle.size();
            i = start - 1;
        }
    }
    out.push_back(trim(text.substr(start)));
    return out;
}

bool media_condition(const std::string& text, int w, int h, int depth) {
    std::string t = trim(text);
    if (t.empty()) return true;
    if (depth > 8) return false;
    if (starts_with(t, "not ")) return !media_condition(t.substr(4), w, h, depth + 1);
    if (starts_with(t, "only ")) return media_condition(t.substr(5), w, h, depth + 1);

    std::vector<std::string> ors = split_word(t, "or");
    if (ors.size() > 1) {
        for (const std::string& part : ors) {
            if (media_condition(part, w, h, depth + 1)) return true;
        }
        return false;
    }
    std::vector<std::string> ands = split_word(t, "and");
    if (ands.size() > 1) {
        for (const std::string& part : ands) {
            if (!media_condition(part, w, h, depth + 1)) return false;
        }
        return true;
    }

    if (t[0] == '(' && matching_paren(t, 0) == t.size() - 1) {
        std::string inner = trim(t.substr(1, t.size() - 2));
        if (!inner.empty() && (inner[0] == '(' || starts_with(inner, "not "))) {
            return media_condition(inner, w, h, depth + 1);
        }
        return media_feature(inner, w, h);
    }
    return t == "all" || t == "screen";
}

LengthContext length_context(int font_px, int root_px, int vw, int vh) {
    LengthContext ctx;
    ctx.font_px = font_px;
    ctx.root_px = root_px;
    ctx.vw = vw;
    ctx.vh = vh;
    return ctx;
}

int side_of(const std::string& p) {
    if (p.find("top") != std::string::npos) return 0;
    if (p.find("right") != std::string::npos) return 1;
    if (p.find("bottom") != std::string::npos) return 2;
    if (p.find("left") != std::string::npos) return 3;
    return -1;
}

std::string logical_to_physical(const std::string& prop) {
    static const std::pair<const char*, const char*> map[] = {
        {"inline-start", "left"}, {"inline-end", "right"},
        {"block-start", "top"},   {"block-end", "bottom"},
    };
    for (const auto& m : map) {
        size_t pos = prop.find(m.first);
        if (pos != std::string::npos) {
            return prop.substr(0, pos) + m.second + prop.substr(pos + std::strlen(m.first));
        }
    }
    return prop;
}

bool is_border_style(const std::string& v) {
    static const char* styles[] = {"none",  "hidden", "dotted", "dashed", "solid",
                                   "double", "groove", "ridge",  "inset",  "outset"};
    for (const char* s : styles) {
        if (v == s) return true;
    }
    return false;
}

bool is_global_keyword(const std::string& v) {
    return v == "inherit" || v == "initial" || v == "unset" || v == "revert" ||
           v == "revert-layer";
}

void set_sides(std::unordered_map<std::string, std::string>& out, const std::string& prefix,
               const std::string& suffix, std::vector<std::string> values) {
    if (values.empty() || values.size() > 4) return;
    std::string top = values[0];
    std::string right = values.size() > 1 ? values[1] : top;
    std::string bottom = values.size() > 2 ? values[2] : top;
    std::string left = values.size() > 3 ? values[3] : right;
    out[prefix + "top" + suffix] = top;
    out[prefix + "right" + suffix] = right;
    out[prefix + "bottom" + suffix] = bottom;
    out[prefix + "left" + suffix] = left;
}

std::string unprefixed(const std::string& prop) {
    for (const char* vendor : {"-webkit-", "-moz-", "-o-", "-ms-"}) {
        if (!starts_with(prop, vendor)) continue;
        std::string bare = prop.substr(std::strlen(vendor));
        if (starts_with(bare, "animation") || starts_with(bare, "transition") || starts_with(bare, "transform")) {
            return bare;
        }
    }
    return prop;
}

std::string space_slashes(const std::string& s) {
    std::string out;
    int depth = 0;
    char quote = 0;
    for (char c : s) {
        if (quote) {
            if (c == quote) quote = 0;
        } else if (c == '"' || c == '\'') {
            quote = c;
        } else if (c == '(') {
            depth++;
        } else if (c == ')' && depth > 0) {
            depth--;
        } else if (c == '/' && depth == 0) {
            out += " / ";
            continue;
        }
        out += c;
    }
    return out;
}

void expand(const std::string& raw_prop, const std::string& value,
            std::unordered_map<std::string, std::string>& out) {
    std::string prop = unprefixed(logical_to_physical(raw_prop));
    std::string lower = to_lower(trim(value));
    bool global = is_global_keyword(lower);
    std::vector<std::string> tokens =
        global ? std::vector<std::string>{lower} : split_top_level(value, ' ');

    if (prop == "margin" || prop == "padding") {
        set_sides(out, prop + "-", "", tokens);
    } else if (prop == "inset") {
        set_sides(out, "", "", tokens);
    } else if (prop == "margin-inline" || prop == "padding-inline") {
        std::string base = prop.substr(0, prop.find('-'));
        if (tokens.empty()) return;
        out[base + "-left"] = tokens[0];
        out[base + "-right"] = tokens.size() > 1 ? tokens[1] : tokens[0];
    } else if (prop == "margin-block" || prop == "padding-block") {
        std::string base = prop.substr(0, prop.find('-'));
        if (tokens.empty()) return;
        out[base + "-top"] = tokens[0];
        out[base + "-bottom"] = tokens.size() > 1 ? tokens[1] : tokens[0];
    } else if (prop == "border-width" || prop == "border-style" || prop == "border-color") {
        set_sides(out, "border-", prop.substr(6), tokens);
    } else if (prop == "border" || prop == "border-top" || prop == "border-right" ||
               prop == "border-bottom" || prop == "border-left" || prop == "border-inline" ||
               prop == "border-block") {
        std::string width = "medium", style = "none", color = "currentcolor";
        if (global) {
            width = style = color = lower;
        } else {
            for (const std::string& token : tokens) {
                std::string t = to_lower(token);
                if (is_border_style(t)) {
                    style = t;
                } else if (t == "thin" || t == "medium" || t == "thick" ||
                           std::isdigit((unsigned char)t[0]) || t[0] == '.' ||
                           starts_with(t, "calc(")) {
                    width = t;
                } else {
                    color = token;
                }
            }
        }
        std::vector<std::string> sides;
        if (prop == "border") sides = {"top", "right", "bottom", "left"};
        if (prop == "border-inline") sides = {"left", "right"};
        if (prop == "border-block") sides = {"top", "bottom"};
        if (sides.empty()) sides.push_back(prop.substr(7));
        for (const std::string& side : sides) {
            out["border-" + side + "-width"] = width;
            out["border-" + side + "-style"] = style;
            out["border-" + side + "-color"] = color;
        }
    }   else if (prop == "background") {
        static const char* const longhands[] = {"background-color", "background-image", "background-repeat",
                                                "background-size", "background-position"};
        if (global) {
            for (const char* p : longhands) out[p] = lower;
            return;
        }
        std::vector<std::string> layers = split_top_level(value, ',');
        std::string color = "transparent";
        if (!layers.empty()) {
            for (const std::string& token : split_top_level(layers.back(), ' ')) {
                uint32_t parsed = 0;
                bool transparent = false;
                if (parse_color(token, 0, parsed, transparent)) color = token;
            }
        }
        std::string image = "none", repeat = "repeat", position = "0% 0%", size = "auto";
        bool settled = false;
        for (const std::string& layer : layers) {
            std::string layer_image, layer_repeat, layer_position, layer_size;
            bool after_slash = false;
            for (const std::string& token : split_top_level(space_slashes(layer), ' ')) {
                std::string t = to_lower(token);
                uint32_t parsed = 0;
                bool transparent = false;
                bool function = t.find('(') != std::string::npos && !starts_with(t, "calc(");
                if (t == "/") {
                    after_slash = true;
                } else if (starts_with(t, "url(") || starts_with(t, "image-set(") ||
                           starts_with(t, "-webkit-image-set(") || t.find("gradient(") != std::string::npos) {
                    layer_image = token;
                } else if (t == "repeat" || t == "repeat-x" || t == "repeat-y" || t == "no-repeat" ||
                           t == "space" || t == "round") {
                    layer_repeat += (layer_repeat.empty() ? "" : " ") + t;
                } else if (t == "none" || t == "scroll" || t == "fixed" || t == "local" || t == "text" ||
                           ends_with(t, "-box") || function || parse_color(token, 0, parsed, transparent)) {
                    continue;
                } else {
                    std::string& target = after_slash ? layer_size : layer_position;
                    target += (target.empty() ? "" : " ") + t;
                }
            }
            if (layer_image.empty()) continue;
            image = image == "none" ? layer_image : image + ", " + layer_image;
            if (settled) continue;
            repeat = layer_repeat.empty() ? "repeat" : layer_repeat;
            position = layer_position.empty() ? "0% 0%" : layer_position;
            size = layer_size.empty() ? "auto" : layer_size;
            settled = to_lower(layer_image).find("gradient(") == std::string::npos;
        }
        out["background-color"] = color;
        out["background-image"] = image;
        out["background-repeat"] = repeat;
        out["background-position"] = position;
        out["background-size"] = size;
    } else if (prop == "font") {
        if (global) {
            out["font-style"] = out["font-weight"] = out["font-size"] = out["font-family"] = out["line-height"] = lower;
            return;
        }
        std::string style = "normal", weight = "normal", size, family;
        std::string line_height = "normal";
        bool want_line_height = false;
        size_t i = 0;
        for (; i < tokens.size(); i++) {
            std::string t = to_lower(tokens[i]);
            if (t == "italic" || t == "oblique") {
                style = t;
            } else if (t == "bold" || t == "bolder" || t == "lighter" ||
                       (std::isdigit((unsigned char)t[0]) && t.find_first_not_of("0123456789") == std::string::npos)) {
                weight = t;
            } else if (t == "normal" || t == "small-caps" || ends_with(t, "condensed") ||
                       ends_with(t, "expanded")) {
                continue;
            } else {
                size_t slash = t.find('/');
                size = t.substr(0, slash);
                if (slash != std::string::npos) {
                    line_height = t.substr(slash + 1);
                    want_line_height = line_height.empty();
                }
                break;
            }
        }
        if (size.empty()) return;
        for (i = i + 1; i < tokens.size(); i++) {
            if (want_line_height) {
                line_height = tokens[i];
                want_line_height = false;
                continue;
            }
            if (family.empty() && tokens[i][0] == '/') {
                line_height = tokens[i].substr(1);
                want_line_height = line_height.empty();
                continue;
            }
            if (!family.empty()) family += ' ';
            family += tokens[i];
        }
        out["font-style"] = style;
        out["font-weight"] = weight;
        out["font-size"] = size;
        out["font-family"] = family;
        out["line-height"] = line_height.empty() ? "normal" : line_height;
    } else if (prop == "text-decoration") {
        out["text-decoration-line"] = value;
    } else if (prop == "list-style") {
        std::string type = global ? lower : "disc";
        for (const std::string& token : tokens) {
            std::string t = to_lower(token);
            if (t == "inside" || t == "outside" || starts_with(t, "url(")) continue;
            type = t;
        }
        out["list-style-type"] = type;
        } else if (prop == "animation" || prop == "transition") {
        bool animation = prop == "animation";
        static const char* const animation_parts[] = {
            "animation-name", "animation-duration", "animation-timing-function", "animation-delay",
            "animation-iteration-count", "animation-direction", "animation-fill-mode", "animation-play-state"};
        static const char* const transition_parts[] = {"transition-property", "transition-duration",
                                                       "transition-timing-function", "transition-delay"};
        if (global) {
            if (animation) {
                for (const char* p : animation_parts) out[p] = lower;
            } else {
                for (const char* p : transition_parts) out[p] = lower;
            }
            return;
        }
        std::vector<std::string> lists[8];
        for (const std::string& layer : split_top_level(value, ',')) {
            std::string name = animation ? "none" : "all", duration = "0s", timing = "ease", delay = "0s";
            std::string count = "1", direction = "normal", fill = "none", state = "running";
            int times = 0;
            for (const std::string& token : split_top_level(layer, ' ')) {
                std::string t = to_lower(token);
                bool number = std::isdigit((unsigned char)t[0]) || t[0] == '.' || t[0] == '-' || t[0] == '+';
                if (number && ends_with(t, "s")) {
                    (times++ == 0 ? duration : delay) = t;
                } else if (t == "linear" || starts_with(t, "ease") || starts_with(t, "cubic-bezier(") ||
                           starts_with(t, "steps(") || starts_with(t, "linear(") || t == "step-start" ||
                           t == "step-end") {
                    timing = t;
                } else if (animation && (t == "infinite" || number)) {
                    count = t;
                } else if (animation && (t == "normal" || t == "reverse" || t == "alternate" ||
                                         t == "alternate-reverse")) {
                    direction = t;
                } else if (animation && (t == "forwards" || t == "backwards" || t == "both")) {
                    fill = t;
                } else if (animation && (t == "running" || t == "paused")) {
                    state = t;
                } else {
                    name = animation ? token : t;  
                }
            }
            const std::string parts[8] = {name, duration, timing, delay, count, direction, fill, state};
            for (int k = 0; k < 8; k++) lists[k].push_back(parts[k]);
        }
        auto join = [](const std::vector<std::string>& list) {
            std::string joined;
            for (const std::string& item : list) joined += (joined.empty() ? "" : ", ") + item;
            return joined;
        };
        if (animation) {
            for (int k = 0; k < 8; k++) out[animation_parts[k]] = join(lists[k]);
        } else {
            static const int from[] = {0, 1, 2, 3};
            for (int k = 0; k < 4; k++) out[transition_parts[k]] = join(lists[from[k]]);
        }
    } else if (prop == "flex-flow") {
        for (const std::string& token : tokens) {
            std::string t = to_lower(token);
            if (starts_with(t, "row") || starts_with(t, "column")) out["flex-direction"] = t;
            if (t == "wrap" || t == "nowrap" || t == "wrap-reverse") out["flex-wrap"] = t;
        }
    } else if (prop == "flex") {
        if (global) {
            out["flex-grow"] = out["flex-shrink"] = out["flex-basis"] = lower;
        } else if (lower == "none") {
            out["flex-grow"] = "0";
            out["flex-shrink"] = "0";
            out["flex-basis"] = "auto";
        } else if (lower == "auto") {
            out["flex-grow"] = "1";
            out["flex-shrink"] = "1";
            out["flex-basis"] = "auto";
        } else {
            std::vector<std::string> numbers;
            std::string basis;
            for (const std::string& token : tokens) {
                std::string t = to_lower(trim(token));
                bool number = !t.empty() && t.find_first_not_of("0123456789.") == std::string::npos;
                if (number && numbers.size() < 2) {
                    numbers.push_back(t);
                } else {
                    basis = t;
                }
            }
            out["flex-grow"] = numbers.empty() ? "1" : numbers[0];
            out["flex-shrink"] = numbers.size() > 1 ? numbers[1] : "1";
            out["flex-basis"] = !basis.empty() ? basis : numbers.empty() ? "auto" : "0%";
        }
    } else if (prop == "gap" || prop == "grid-gap") {
        if (tokens.empty()) return;
        out["row-gap"] = tokens[0];
        out["column-gap"] = tokens.size() > 1 ? tokens[1] : tokens[0];
    } else if (prop == "grid-row-gap" || prop == "grid-column-gap") {
        out[prop.substr(5)] = value;
    } else if (prop == "place-items" || prop == "place-self") {
        if (!tokens.empty()) out[prop == "place-items" ? "align-items" : "align-self"] = tokens[0];
    } else if (prop == "place-content") {
        if (!tokens.empty()) out["justify-content"] = tokens.size() > 1 ? tokens[1] : tokens[0];
    } else if (prop == "grid-column") {
        std::vector<std::string> sides = global ? std::vector<std::string>{lower} : split_top_level(value, '/');
        if (sides.empty()) return;
        out["grid-column-start"] = trim(sides[0]);
        out["grid-column-end"] = sides.size() > 1 ? trim(sides[1]) : "auto";
    } else {
        out[prop] = value;
    }
}

FlexAlign parse_flex_align(const std::string& v) {
    if (v == "auto") return FlexAlign::Auto;
    if (v == "flex-start" || v == "start" || v == "left" || v == "self-start") return FlexAlign::Start;
    if (v == "flex-end" || v == "end" || v == "right" || v == "self-end") return FlexAlign::End;
    if (v.find("center") != std::string::npos) return FlexAlign::Center;
    if (v == "stretch") return FlexAlign::Stretch;
    if (v.find("baseline") != std::string::npos) return FlexAlign::Baseline;
    if (v == "space-between") return FlexAlign::SpaceBetween;
    if (v == "space-around") return FlexAlign::SpaceAround;
    if (v == "space-evenly") return FlexAlign::SpaceEvenly;
    return FlexAlign::Normal;
}

bool parse_track(const std::string& raw, const LengthContext& ctx, GridTrack& out) {
    std::string t = trim(raw);
    out = GridTrack{};
    if (t.empty()) return false;
    if (ends_with(t, "fr") && t.find('(') == std::string::npos) {
        out.fr = (float)std::atof(t.c_str());
        out.min_auto = true;
        return out.fr > 0;
    }
    if (starts_with(t, "minmax(") && t.back() == ')') {
        std::vector<std::string> args = split_top_level(t.substr(7, t.size() - 8), ',');
        GridTrack low, high;
        if (args.size() != 2 || !parse_track(args[0], ctx, low) || !parse_track(args[1], ctx, high)) return false;
        out.min = low.min;
        out.min_auto = low.min_auto || low.fr > 0;
        out.max = high.max;
        out.max_auto = high.max_auto;
        out.fr = high.fr;
        return true;
    }
    if (t == "auto" || t == "min-content" || t == "max-content" || starts_with(t, "fit-content(")) {
        out.min_auto = out.max_auto = true;
        return true;
    }
    Length l;
    if (!parse_length(t, ctx, l, false)) return false;
    out.min = out.max = l;
    return true;
}

bool parse_grid_template(const std::string& v, const LengthContext& ctx, GridTemplate& out) {
    for (const std::string& raw : split_top_level(v, ' ')) {
        std::string token = trim(raw);
        if (token.empty() || token.find('[') != std::string::npos || token.find(']') != std::string::npos) continue;
        if (starts_with(token, "repeat(") && token.back() == ')') {
            std::vector<std::string> args = split_top_level(token.substr(7, token.size() - 8), ',');
            GridTemplate inner;
            if (args.size() != 2 || !parse_grid_template(args[1], ctx, inner) || inner.tracks.empty()) return false;
            std::string count = trim(args[0]);
            if (count == "auto-fill" || count == "auto-fit") {
                out.auto_repeat = true;
                out.auto_fit = count == "auto-fit";
                out.repeat = inner.tracks;
                out.repeat_at = out.tracks.size();
            } else {
                int n = std::clamp(std::atoi(count.c_str()), 1, 100);
                for (int i = 0; i < n; i++) out.tracks.insert(out.tracks.end(), inner.tracks.begin(), inner.tracks.end());
            }
            continue;
        }
        GridTrack track;
        if (!parse_track(token, ctx, track)) return false;
        out.tracks.push_back(track);
    }
    return !out.tracks.empty() || out.auto_repeat;
}

bool is_inherited(const std::string& p) {
    return p == "color" || p == "font-size" || p == "font-weight" || p == "font-style" ||
           p == "font-family" || p == "text-align" || p == "white-space" ||
           p == "list-style-type" || p == "text-transform" || p == "visibility" ||
           p == "text-decoration-line" || p == "cursor" || p == "line-height" || p == "letter-spacing" ||
           p == "word-break" || p == "overflow-wrap" || p == "word-wrap";
}

void copy_property(const std::string& p, ComputedStyle& d, const ComputedStyle& s) {
    int side = side_of(p);
    if (p == "display") {
        d.display = s.display;
        d.table_cell = s.table_cell;
        d.flex_container = s.flex_container;
        d.grid_container = s.grid_container;
        d.atomic = s.atomic;
    } else if (p == "float") {
        d.floating = s.floating;
        d.float_right = s.float_right;
    } else if (p == "visibility") {
        d.visible = s.visible;
    } else if (p == "color") {
        d.color = s.color;
    } else if (p == "background-color") {
        d.has_background = s.has_background;
        d.background = s.background;
    } else if (p == "background-image") {
        d.background_image.url = s.background_image.url;
        d.gradient = s.gradient;
        d.gradient_on_top = s.gradient_on_top;
    } else if (p == "box-shadow" || p == "-webkit-box-shadow") {
        d.shadows = s.shadows;
    } else if (p.find("radius") != std::string::npos) {
        for (int i = 0; i < 4; i++) {
            d.radius_x[i] = s.radius_x[i];
            d.radius_y[i] = s.radius_y[i];
        }
    } else if (p == "font-size") {
        d.font_px = s.font_px;
    } else if (p == "font-weight") {
        d.bold = s.bold;
        d.font_weight = s.font_weight;
    } else if (p == "font-style") {
        d.italic = s.italic;
    } else if (p == "font-family") {
        d.mono = s.mono;
        d.font_family = s.font_family;
    } else if (p == "line-height") {
        d.line_height_mode = s.line_height_mode;
        d.line_height_value = s.line_height_value;
    } else if (p == "letter-spacing") {
        d.letter_spacing = s.letter_spacing;
    } else if (p == "word-break") {
        d.break_all = s.break_all;
    } else if (p == "overflow-wrap" || p == "word-wrap") {
        d.wrap_anywhere = s.wrap_anywhere;
    } else if (p == "text-overflow") {
        d.text_ellipsis = s.text_ellipsis;
    } else if (p == "vertical-align") {
        d.vertical_align = s.vertical_align;
        d.vertical_shift = s.vertical_shift;
    } else if (p == "translate" || p == "rotate" || p == "scale") {
        d.individual = s.individual;
    } else if (p == "transform-origin") {
        d.origin_x = s.origin_x;
        d.origin_y = s.origin_y;
    } else if (p == "text-decoration-line") {
        d.underline = s.underline;
    } else if (p == "text-align") {
        d.text_align = s.text_align;
        d.center_blocks = s.center_blocks;
    } else if (p == "white-space") {
        d.pre = s.pre;
        d.nowrap = s.nowrap;
    } else if (p == "list-style-type") {
        d.list_style = s.list_style;
    } else if (p == "text-transform") {
        d.text_transform = s.text_transform;
    } else if (p == "width") {
        d.width = s.width;
    } else if (p == "max-width") {
        d.max_width = s.max_width;
    } else if (p == "height") {
        d.height = s.height;
    } else if (p == "box-sizing") {
        d.border_box = s.border_box;
    } else if (p == "position") {
        d.position = s.position;
    } else if (side >= 0 && starts_with(p, "margin-")) {
        d.margin[side] = s.margin[side];
    } else if (side >= 0 && starts_with(p, "padding-")) {
        d.padding[side] = s.padding[side];
    } else if (side >= 0 && starts_with(p, "border-") && ends_with(p, "-width")) {
        d.border_width_raw[side] = s.border_width_raw[side];
    } else if (side >= 0 && starts_with(p, "border-") && ends_with(p, "-style")) {
        d.border_none[side] = s.border_none[side];
    } else if (side >= 0 && starts_with(p, "border-") && ends_with(p, "-color")) {
        d.border_color[side] = s.border_color[side];
        d.border_color_set[side] = s.border_color_set[side];
        d.border_visible[side] = s.border_visible[side];
    } else if (p == "cursor") {
        d.cursor = s.cursor;
        d.cursor_url = s.cursor_url;
        d.cursor_hot_x = s.cursor_hot_x;
        d.cursor_hot_y = s.cursor_hot_y;
    } else if (p == "opacity") {
        d.opacity = s.opacity;
        d.opacity_zero = s.opacity_zero;
    } else if (p == "transform") {
        d.transform = s.transform;
    } else if (p == "object-fit") {
        d.object_fit = s.object_fit;
    } else if (starts_with(p, "background-")) {
        d.background_image = s.background_image;
    } else if (starts_with(p, "animation") || starts_with(p, "transition")) {
        d.motion = s.motion;
    }
}

bool substitute_vars(const std::string& value, const CssVariables* vars, std::string& out,
                     int depth) {
    if (depth > 8) return false;
    out.clear();
    size_t i = 0;
    while (i < value.size()) {
        size_t pos = value.find("var(", i);
        if (pos == std::string::npos) {
            out.append(value, i, std::string::npos);
            return true;
        }
        out.append(value, i, pos - i);
        size_t open = pos + 3;
        size_t close = matching_paren(value, open);
        if (close == std::string::npos) return false;

        std::string inner = value.substr(open + 1, close - open - 1);
        size_t comma = std::string::npos;
        int nesting = 0;
        for (size_t k = 0; k < inner.size(); k++) {
            if (inner[k] == '(') nesting++;
            if (inner[k] == ')') nesting--;
            if (inner[k] == ',' && nesting == 0) {
                comma = k;
                break;
            }
        }
        std::string name = trim(inner.substr(0, comma));

        std::string piece;
        const std::string* found = vars ? vars->find(name) : nullptr;
        if (found) {
            piece = *found;
        } else if (comma != std::string::npos) {
            if (!substitute_vars(inner.substr(comma + 1), vars, piece, depth + 1)) return false;
        } else {
            return false;
        }
        if (piece.find("var(") != std::string::npos) {
            std::string nested;
            if (!substitute_vars(piece, vars, nested, depth + 1)) return false;
            piece = nested;
        }
        out += piece;
        i = close + 1;
    }
    return true;
}

std::string legacy_color(const std::string& v) {
    std::string t = trim(v);
    bool hex = !t.empty() && (t.size() == 3 || t.size() == 6) &&
               t.find_first_not_of("0123456789abcdefABCDEF") == std::string::npos;
    return hex ? "#" + t : t;
}

std::string legacy_length(const std::string& v) {
    std::string t = trim(v);
    if (!t.empty() && t.find_first_not_of("0123456789") == std::string::npos) return t + "px";
    return t;
}

std::vector<Declaration> presentational_hints(const Node* el) {
    std::vector<Declaration> out;
    auto add = [&](const std::string& p, const std::string& v) {
        if (!v.empty()) out.push_back(Declaration{p, v, false});
    };
    const std::string& tag = el->tag;

    if (tag == "body" || tag == "table" || tag == "tr" || tag == "td" || tag == "th") {
        add("background-color", legacy_color(el->attr("bgcolor")));
    }
    if (tag == "body") add("color", legacy_color(el->attr("text")));
    if (tag == "font") {
        add("color", legacy_color(el->attr("color")));
        add("font-family", el->attr("face"));
        const std::string& size = el->attr("size");
        if (!size.empty()) {
            int n = std::atoi(size.c_str());
            if (size[0] == '+' || size[0] == '-') n += 3;
            n = std::max(1, std::min(7, n));
            static const int sizes[] = {10, 13, 16, 18, 24, 32, 48};
            add("font-size", std::to_string(sizes[n - 1]) + "px");
        }
    }
    if (tag == "td" || tag == "th") {
        add("width", legacy_length(el->attr("width")));
    }
    if (tag == "table") {
        add("width", legacy_length(el->attr("width")));
        if (to_lower(el->attr("align")) == "center") {
            add("margin-left", "auto");
            add("margin-right", "auto");
        }
    }
    if (tag == "div" || tag == "p" || tag == "td" || tag == "th" || tag == "tr" ||
        tag == "caption" || (tag.size() == 2 && tag[0] == 'h' && tag[1] >= '1' && tag[1] <= '6')) {
        std::string align = to_lower(trim(el->attr("align")));
        bool legacy_block = tag == "div" || tag == "td" || tag == "th" || tag == "tr";
        if (align == "center") add("text-align", legacy_block ? "-webkit-center" : "center");
        if (align == "left" || align == "right" || align == "justify") add("text-align", align);
    }
    if (tag == "ul" || tag == "ol") {
        std::string type = el->attr("type");
        if (type == "disc" || type == "circle" || type == "square") add("list-style-type", type);
        if (type == "1" || type == "a" || type == "A" || type == "i" || type == "I") {
            add("list-style-type", "decimal");
        }
    }
    return out;
}

const Node* element_parent(const Node* n) {
    const Node* p = n->parent;
    return (p && p->type == NodeType::Element) ? p : nullptr;
}

// Shadow DOM in the flat tree: a host's light children take their inherited values from the
// <slot> they are shown in, not from the host.
const Node* shadow_root_child(const Node* n) {
    if (n->children.empty()) return nullptr;
    const Node* first = n->children[0].get();
    return first->type == NodeType::Element && first->tag == "vasco-shadow-root" ? first : nullptr;
}

const Node* find_slot(const Node* n, const std::string& name) {
    for (const auto& c : n->children) {
        const Node* child = c.get();
        if (child->type != NodeType::Element || child->tag == "vasco-shadow-root") continue;
        if (child->tag == "slot" && child->attr("name") == name) return child;
        if (const Node* found = find_slot(child, name)) return found;
    }
    return nullptr;
}

const Node* assigned_slot(const Node* light) {
    const Node* host = light->parent;
    const Node* root = host ? shadow_root_child(host) : nullptr;
    if (!root || root == light) return nullptr;
    std::string name = light->type == NodeType::Element ? light->attr("slot") : std::string();
    return find_slot(root, name);
}

const Node* slot_host_of(const Node* slot) {
    for (const Node* p = slot->parent; p; p = p->parent) {
        if (p->type == NodeType::Element && p->tag == "vasco-shadow-root") return p->parent;
    }
    return nullptr;
}

bool is_form_control(const Node* el) {
    const std::string& t = el->tag;
    return t == "input" || t == "button" || t == "select" || t == "textarea" || t == "option";
}

int element_index(const Node* el, bool from_end, bool same_type) {
    const Node* parent = el->parent;
    if (!parent) return 1;
    int index = 0;
    auto counts = [&](const Node* child) {
        return child->type == NodeType::Element && (!same_type || child->tag == el->tag);
    };
    if (!from_end) {
        for (const auto& child : parent->children) {
            if (counts(child.get())) index++;
            if (child.get() == el) return index;
        }
    } else {
        for (auto it = parent->children.rbegin(); it != parent->children.rend(); ++it) {
            if (counts(it->get())) index++;
            if (it->get() == el) return index;
        }
    }
    return index;
}

struct DynamicState {
    const Node* hover = nullptr;
    const Node* active = nullptr;
    const Node* focus = nullptr;
};

DynamicState g_dynamic;

bool chain_contains(const Node* from, const Node* el) {
    for (const Node* n = from; n; n = n->parent) {
        if (n == el) return true;
    }
    return false;
}

bool compound_dynamic(const CompoundSelector& c) {
    for (const PseudoClass& p : c.pseudos) {
        if (p.kind == PseudoKind::Hover || p.kind == PseudoKind::Active || p.kind == PseudoKind::Focus ||
            p.kind == PseudoKind::FocusWithin) {
            return true;
        }
        for (const CompoundSelector& arg : p.args) {
            if (compound_dynamic(arg)) return true;
        }
    }
    return false;
}

bool nth_match(int a, int b, int k) {
    if (a == 0) return k == b;
    int d = k - b;
    return d % a == 0 && d / a >= 0;
}

class Matcher {
public:
    void clear() { cache_.clear(); }
    // The shadow host whose stylesheet is being matched, for :host and ::slotted().
    void set_host(const Node* host) { host_ = host; }

    const std::vector<std::string>& classes(const Node* el) {
        auto it = cache_.find(el);
        if (it != cache_.end()) return it->second;
        std::vector<std::string> list;
        const std::string& attr = el->attr("class");
        size_t i = 0;
        while (i < attr.size()) {
            while (i < attr.size() && is_space(attr[i])) i++;
            size_t start = i;
            while (i < attr.size() && !is_space(attr[i])) i++;
            if (i > start) list.push_back(attr.substr(start, i - start));
        }
        return cache_.emplace(el, std::move(list)).first->second;
    }

    bool matches(const Selector& selector, const Node* el) {
        return match_from(selector, selector.parts.size() - 1, el);
    }

    bool compound(const CompoundSelector& c, const Node* el) {
        if (!c.tag.empty() && c.tag != el->tag) return false;
        for (const PseudoClass& p : c.pseudos) {
            if (p.kind == PseudoKind::Never) return false;
        }
        if (!c.id.empty() && el->attr("id") != c.id) return false;
        if (!c.classes.empty()) {
            const std::vector<std::string>& have = classes(el);
            for (const std::string& name : c.classes) {
                if (std::find(have.begin(), have.end(), name) == have.end()) return false;
            }
        }
        for (const AttributeSelector& a : c.attributes) {
            auto it = el->attrs.find(a.name);
            if (it == el->attrs.end() || !attribute(a, it->second)) return false;
        }
        for (const PseudoClass& p : c.pseudos) {
            if (!pseudo(p, el)) return false;
        }
        return true;
    }

private:
    std::unordered_map<const Node*, std::vector<std::string>> cache_;
    const Node* host_ = nullptr;

    bool match_from(const Selector& sel, size_t index, const Node* el) {
        if (!compound(sel.parts[index], el)) return false;
        if (index == 0) return true;

        char combinator = sel.combinators[index - 1];
        if (combinator == '>') {
            const Node* parent = element_parent(el);
            return parent && match_from(sel, index - 1, parent);
        }
        if (combinator == ' ') {
            for (const Node* p = element_parent(el); p; p = element_parent(p)) {
                if (match_from(sel, index - 1, p)) return true;
                if (p == host_) break;
            }
            return false;
        }

        const Node* parent = el->parent;
        if (!parent) return false;
        const Node* previous = nullptr;
        for (const auto& child : parent->children) {
            if (child.get() == el) break;
            if (child->type != NodeType::Element) continue;
            if (combinator == '~' && match_from(sel, index - 1, child.get())) return true;
            previous = child.get();
        }
        return combinator == '+' && previous && match_from(sel, index - 1, previous);
    }

    static bool attribute(const AttributeSelector& a, const std::string& actual) {
        std::string have = a.ignore_case ? to_lower(actual) : actual;
        std::string want = a.ignore_case ? to_lower(a.value) : a.value;
        switch (a.op) {
            case 0:
                return true;
            case '=':
                return have == want;
            case '~': {
                size_t i = 0;
                while (i < have.size()) {
                    while (i < have.size() && is_space(have[i])) i++;
                    size_t start = i;
                    while (i < have.size() && !is_space(have[i])) i++;
                    if (i > start && have.compare(start, i - start, want) == 0 &&
                        i - start == want.size()) {
                        return true;
                    }
                }
                return false;
            }
            case '|':
                return have == want || have.compare(0, want.size() + 1, want + "-") == 0;
            case '^':
                return !want.empty() && have.compare(0, want.size(), want) == 0;
            case '$':
                return !want.empty() && have.size() >= want.size() &&
                       have.compare(have.size() - want.size(), want.size(), want) == 0;
            case '*':
                return !want.empty() && have.find(want) != std::string::npos;
        }
        return false;
    }

    bool pseudo(const PseudoClass& p, const Node* el) {
        switch (p.kind) {
            case PseudoKind::NthChild:
                return nth_match(p.a, p.b, element_index(el, false, false));
            case PseudoKind::NthLastChild:
                return nth_match(p.a, p.b, element_index(el, true, false));
            case PseudoKind::NthOfType:
                return nth_match(p.a, p.b, element_index(el, false, true));
            case PseudoKind::NthLastOfType:
                return nth_match(p.a, p.b, element_index(el, true, true));
            case PseudoKind::OnlyChild:
                return element_index(el, false, false) == 1 && element_index(el, true, false) == 1;
            case PseudoKind::OnlyOfType:
                return element_index(el, false, true) == 1 && element_index(el, true, true) == 1;
            case PseudoKind::Root:
                return el->tag == "html";
            case PseudoKind::Empty:
                for (const auto& child : el->children) {
                    if (child->type == NodeType::Element) return false;
                    if (child->type == NodeType::Text && !child->text.empty()) return false;
                }
                return true;
            case PseudoKind::Link:
                return (el->tag == "a" || el->tag == "area") && el->attrs.count("href") > 0;
            case PseudoKind::Checked:
                return el->attrs.count("checked") > 0 ||
                       (el->tag == "option" && el->attrs.count("selected") > 0);
            case PseudoKind::Disabled:
                return el->attrs.count("disabled") > 0;
            case PseudoKind::Enabled:
                return is_form_control(el) && el->attrs.count("disabled") == 0;
            case PseudoKind::Not:
                for (const CompoundSelector& c : p.args) {
                    if (compound(c, el)) return false;
                }
                return true;
            case PseudoKind::Is:
                for (const CompoundSelector& c : p.args) {
                    if (compound(c, el)) return true;
                }
                return false;
            case PseudoKind::Hover:
                return chain_contains(g_dynamic.hover, el);
            case PseudoKind::Active:
                return chain_contains(g_dynamic.active, el);
            case PseudoKind::Focus:
                return el == g_dynamic.focus;
            case PseudoKind::FocusWithin:
                return chain_contains(g_dynamic.focus, el);
            case PseudoKind::Host:
            case PseudoKind::Slotted: {
                if (!host_) return false;
                bool place = p.kind == PseudoKind::Host ? el == host_
                                                        : el->parent == host_ && el->tag != "vasco-shadow-root";
                if (!place) return false;
                if (p.args.empty()) return true;
                for (const CompoundSelector& c : p.args) {
                    if (compound(c, el)) return true;
                }
                return false;
            }
            case PseudoKind::Before:
            case PseudoKind::After:
            case PseudoKind::Never:
                return false;
        }
        return false;
    }
};

constexpr double kPi = 3.14159265358979323846;

std::string css_unquote(const std::string& s) {
    std::string t = trim(s);
    if (t.size() >= 2 && (t[0] == '"' || t[0] == '\'') && t.back() == t[0]) return t.substr(1, t.size() - 2);
    return t;
}

std::string first_url(const std::string& value) {
    std::string l = to_lower(value);
    size_t at = l.find("url(");
    if (at == std::string::npos) {
        size_t set = l.find("image-set(");
        if (set == std::string::npos) return "";
        size_t quote = value.find_first_of("\"'", set);
        if (quote == std::string::npos) return "";
        size_t end = value.find(value[quote], quote + 1);
        return end == std::string::npos ? "" : value.substr(quote + 1, end - quote - 1);
    }
    size_t close = matching_paren(value, at + 3);
    if (close == std::string::npos) return "";
    return css_unquote(value.substr(at + 4, close - at - 4));
}

bool parse_angle(const std::string& raw, float& deg) {
    std::string t = to_lower(trim(raw));
    char* end = nullptr;
    double n = std::strtod(t.c_str(), &end);
    if (end == t.c_str()) return false;
    std::string unit = trim(end);
    if (unit == "deg" || (unit.empty() && n == 0)) {
        deg = (float)n;
    } else if (unit == "rad") {
        deg = (float)(n * 180.0 / kPi);
    } else if (unit == "turn") {
        deg = (float)(n * 360.0);
    } else if (unit == "grad") {
        deg = (float)(n * 0.9);
    } else {
        return false;
    }
    return true;
}

bool parse_factor(const std::string& raw, float& out) {
    std::string t = trim(raw);
    char* end = nullptr;
    double n = std::strtod(t.c_str(), &end);
    if (end == t.c_str()) return false;
    if (*end == '%') {
        n /= 100.0;
    } else if (*end != '\0') {
        return false;
    }
    out = (float)n;
    return true;
}

bool parse_color_alpha(const std::string& raw, uint32_t current, uint32_t& rgb, float& alpha) {
    std::string v = to_lower(trim(raw));
    alpha = 1;
    bool transparent = false;
    if (v == "transparent") {
        rgb = 0;
        alpha = 0;
        return true;
    }
    if (!v.empty() && v[0] == '#' && (v.size() == 5 || v.size() == 9)) {
        for (size_t i = 1; i < v.size(); i++) {
            if (!std::isxdigit((unsigned char)v[i])) return false;
        }
        if (v.size() == 5) {
            alpha = (float)(std::strtoul(v.substr(4, 1).c_str(), nullptr, 16) * 17 / 255.0);
            v = v.substr(0, 4);
        } else {
            alpha = (float)(std::strtoul(v.substr(7, 2).c_str(), nullptr, 16) / 255.0);
            v = v.substr(0, 7);
        }
        return parse_color(v, current, rgb, transparent);
    }
    size_t paren = v.find('(');
    if (paren != std::string::npos && v.back() == ')') {
        std::string fn = trim(v.substr(0, paren));
        if (fn == "rgb" || fn == "rgba" || fn == "hsl" || fn == "hsla") {
            std::string args = v.substr(paren + 1, v.size() - paren - 2);
            for (char& c : args) {
                if (c == ',' || c == '/') c = ' ';
            }
            std::vector<std::string> parts = split_top_level(args, ' ');
            if (parts.size() < 3) return false;
            if (parts.size() >= 4) {
                double a = 1;
                if (!parse_alpha(parts[3], a)) return false;
                alpha = (float)a;
            }
            std::string base = fn.substr(0, 3) + "(" + parts[0] + " " + parts[1] + " " + parts[2] + ")";
            return parse_color(base, current, rgb, transparent);
        }
    }
    if (!parse_color(v, current, rgb, transparent)) return false;
    if (transparent) alpha = 0;
    return true;
}

bool parse_position_pair(const std::vector<std::string>& words, const LengthContext& ctx, Length& x, Length& y) {
    x = Length();
    x.percent = 50;
    y = x;
    if (words.empty() || words.size() > 2) return false;
    bool set_x = false;
    for (size_t k = 0; k < words.size(); k++) {
        const std::string& w = words[k];
        Length len;
        Length p;
        if (w == "left" || w == "top") {
            p.percent = 0;
        } else if (w == "right" || w == "bottom") {
            p.percent = 100;
        } else if (w == "center") {
            p.percent = 50;
        } else if (parse_length(w, ctx, len, false)) {
            if (k == 0) {
                x = len;
                set_x = true;
            } else {
                y = len;
            }
            continue;
        } else {
            return false;
        }
        bool horizontal = w == "left" || w == "right" || (w == "center" && !set_x);
        if (horizontal) {
            x = p;
            set_x = true;
        } else {
            y = p;
        }
    }
    return true;
}

bool parse_linear_direction(const std::string& raw, bool legacy, Gradient& g) {
    std::string t = to_lower(trim(raw));
    float deg = 0;
    if (parse_angle(t, deg)) {
        g.angle = legacy ? 90 - deg : deg;
        return true;
    }
    std::vector<std::string> words = split_top_level(t, ' ');
    bool to = !words.empty() && words[0] == "to";
    if (to) {
        words.erase(words.begin());
    } else if (!legacy) {
        return false;
    }
    if (words.empty() || words.size() > 2) return false;
    int x = 0, y = 0;
    for (const std::string& w : words) {
        if (w == "left") x = -1;
        else if (w == "right") x = 1;
        else if (w == "top") y = -1;
        else if (w == "bottom") y = 1;
        else if (w != "center") return false;
    }
    if (!to) {
        x = -x;
        y = -y;
    }
    if (x != 0 && y != 0) {
        g.to_x = x;
        g.to_y = y;
        return true;
    }
    if (y < 0) g.angle = 0;
    else if (x > 0) g.angle = 90;
    else if (y > 0) g.angle = 180;
    else if (x < 0) g.angle = 270;
    else return false;
    return true;
}

bool parse_radial_shape(const std::string& raw, const LengthContext& ctx, Gradient& g) {
    std::vector<std::string> words = split_top_level(to_lower(trim(raw)), ' ');
    std::vector<Length> sizes;
    bool explicit_shape = false;
    size_t i = 0;
    for (; i < words.size(); i++) {
        const std::string& w = words[i];
        Length len;
        if (w == "at") break;
        if (w == "circle") {
            g.circle = true;
            explicit_shape = true;
        } else if (w == "ellipse") {
            g.circle = false;
            explicit_shape = true;
        } else if (w == "closest-side" || w == "contain") {
            g.size = 0;
        } else if (w == "closest-corner") {
            g.size = 1;
        } else if (w == "farthest-side") {
            g.size = 2;
        } else if (w == "farthest-corner" || w == "cover") {
            g.size = 3;
        } else if (parse_length(w, ctx, len, false)) {
            sizes.push_back(len);
        } else {
            return false;
        }
    }
    if (sizes.size() == 1) {
        g.size = 4;
        g.size_x = g.size_y = sizes[0];
        if (!explicit_shape) g.circle = true;
    } else if (sizes.size() >= 2) {
        g.size = 4;
        g.size_x = sizes[0];
        g.size_y = sizes[1];
        g.circle = false;
    }
    if (i < words.size()) {
        std::vector<std::string> rest(words.begin() + (long)i + 1, words.end());
        if (!parse_position_pair(rest, ctx, g.at_x, g.at_y)) return false;
    }
    return true;
}

bool parse_gradient(const std::string& raw, uint32_t current, const LengthContext& ctx, Gradient& g) {
    std::string v = trim(raw);
    std::string l = to_lower(v);
    g = Gradient();
    g.at_x.percent = 50;
    g.at_y.percent = 50;
    bool legacy = false;
    for (const char* prefix : {"-webkit-", "-moz-", "-o-", "-ms-"}) {
        if (starts_with(l, prefix)) {
            size_t n = std::string(prefix).size();
            l = l.substr(n);
            v = v.substr(n);
            legacy = true;
            break;
        }
    }
    if (starts_with(l, "repeating-")) {
        g.repeating = true;
        l = l.substr(10);
        v = v.substr(10);
    }
    if (starts_with(l, "radial-gradient(")) {
        g.radial = true;
    } else if (!starts_with(l, "linear-gradient(")) {
        return false;
    }
    size_t open = l.find('(');
    size_t close = matching_paren(l, open);
    if (close == std::string::npos) return false;
    std::vector<std::string> args = split_top_level(v.substr(open + 1, close - open - 1), ',');
    if (args.empty()) return false;

    size_t first = 0;
    uint32_t probe = 0;
    float probe_alpha = 1;
    std::vector<std::string> head = split_top_level(args[0], ' ');
    if (!head.empty() && !parse_color_alpha(head[0], current, probe, probe_alpha)) {
        bool ok = g.radial ? parse_radial_shape(args[0], ctx, g) : parse_linear_direction(args[0], legacy, g);
        first = 1;
        if (!ok && g.radial && legacy) {
            ok = parse_position_pair(split_top_level(to_lower(args[0]), ' '), ctx, g.at_x, g.at_y);
            if (ok && args.size() > 1) {
                std::vector<std::string> next = split_top_level(args[1], ' ');
                if (!next.empty() && !parse_color_alpha(next[0], current, probe, probe_alpha) &&
                    parse_radial_shape(args[1], ctx, g)) {
                    first = 2;
                }
            }
        }
        if (!ok) return false;
    }

    for (size_t i = first; i < args.size(); i++) {
        std::vector<std::string> parts = split_top_level(args[i], ' ');
        if (parts.empty()) continue;
        GradientStop stop;
        if (!parse_color_alpha(parts[0], current, stop.rgb, stop.alpha)) {
            if (parts.size() >= 2 && parse_color_alpha(parts.back(), current, stop.rgb, stop.alpha)) {
                std::string colour = parts.back();
                parts.pop_back();
                parts.insert(parts.begin(), colour);
            } else {
                Length hint;
                if (parts.size() == 1 && parse_length(parts[0], ctx, hint, false)) continue;
                return false;
            }
        }
        Length p1, p2;
        bool has1 = parts.size() >= 2 && parse_length(parts[1], ctx, p1, false);
        bool has2 = parts.size() >= 3 && parse_length(parts[2], ctx, p2, false);
        stop.has_pos = has1;
        stop.pos = p1;
        g.stops.push_back(stop);
        if (has1 && has2) {
            stop.pos = p2;
            g.stops.push_back(stop);
        }
    }
    if (g.stops.empty()) return false;
    if (g.stops.size() == 1) g.stops.push_back(g.stops[0]);
    g.key = to_lower(trim(raw)) + "|" + std::to_string(current) + "|" + std::to_string((int)ctx.font_px);
    return true;
}

void set_gradient(const std::string& raw, uint32_t current, const LengthContext& ctx, ComputedStyle& s) {
    s.gradient.reset();
    s.gradient_on_top = false;
    int index = 0, url_index = -1, gradient_index = -1;
    for (const std::string& layer : split_top_level(raw, ',')) {
        std::string l = to_lower(trim(layer));
        bool picture = l.find("url(") != std::string::npos || l.find("image-set(") != std::string::npos;
        if (picture && url_index < 0) url_index = index;
        if (!picture && !s.gradient && l.find("gradient(") != std::string::npos) {
            auto g = std::make_shared<Gradient>();
            if (parse_gradient(layer, current, ctx, *g)) {
                s.gradient = g;
                gradient_index = index;
            }
        }
        index++;
    }
    s.gradient_on_top = s.gradient && url_index >= 0 && gradient_index < url_index;
}

bool parse_box_shadow(const std::string& raw, uint32_t current, const LengthContext& ctx,
                      std::vector<BoxShadow>& out) {
    out.clear();
    for (const std::string& layer : split_top_level(raw, ',')) {
        BoxShadow sh;
        sh.rgb = current;
        int lengths[4] = {0, 0, 0, 0};
        int count = 0;
        for (const std::string& token : split_top_level(layer, ' ')) {
            std::string t = to_lower(token);
            Length len;
            if (t == "inset") {
                sh.inset = true;
            } else if (count < 4 && parse_length(t, ctx, len, false) && len.percent == 0) {
                lengths[count++] = len.resolve(0);
            } else if (!parse_color_alpha(token, current, sh.rgb, sh.alpha)) {
                return false;
            }
        }
        if (count < 2) return false;
        sh.dx = lengths[0];
        sh.dy = lengths[1];
        sh.blur = std::max(0, lengths[2]);
        sh.spread = lengths[3];
        if (sh.alpha > 0 && out.size() < 8) out.push_back(sh);
    }
    return true;
}

bool parse_radius_values(const std::string& raw, const LengthContext& ctx, std::vector<Length>& out) {
    out.clear();
    for (const std::string& t : split_top_level(raw, ' ')) {
        Length l;
        if (!parse_length(t, ctx, l, false)) return false;
        out.push_back(l);
    }
    return !out.empty() && out.size() <= 4;
}

void expand_corners(const std::vector<Length>& v, Length out[4]) {
    out[0] = v[0];
    out[1] = v.size() > 1 ? v[1] : v[0];
    out[2] = v.size() > 2 ? v[2] : v[0];
    out[3] = v.size() > 3 ? v[3] : out[1];
}

bool parse_border_radius(const std::string& raw, const LengthContext& ctx, ComputedStyle& s) {
    std::vector<std::string> halves = split_top_level(trim(raw), '/');
    if (halves.empty() || halves.size() > 2) return false;
    std::vector<Length> hx, hy;
    if (!parse_radius_values(halves[0], ctx, hx)) return false;
    if (halves.size() == 2) {
        if (!parse_radius_values(halves[1], ctx, hy)) return false;
    } else {
        hy = hx;
    }
    expand_corners(hx, s.radius_x);
    expand_corners(hy, s.radius_y);
    return true;
}

int radius_corner(const std::string& prop) {
    static const char* const names[4][3] = {
        {"border-top-left-radius", "border-start-start-radius", "-webkit-border-top-left-radius"},
        {"border-top-right-radius", "border-start-end-radius", "-webkit-border-top-right-radius"},
        {"border-bottom-right-radius", "border-end-end-radius", "-webkit-border-bottom-right-radius"},
        {"border-bottom-left-radius", "border-end-start-radius", "-webkit-border-bottom-left-radius"}};
    for (int i = 0; i < 4; i++) {
        for (const char* n : names[i]) {
            if (prop == n) return i;
        }
    }
    return -1;
}

// Composes the transform functions in order as a 2D matrix, then splits it into the translate,
// rotate and scale the layout applies. Percentage translations stay relative to the box size.
// Skew has no counterpart in the renderer and is left out of the result.
void parse_transform(const std::string& v, const LengthContext& ctx, Transform& out) {
    out = Transform{};
    double ma = 1, mb = 0, mc = 0, md = 1;
    double e_px = 0, e_w = 0, e_h = 0, f_px = 0, f_w = 0, f_h = 0;
    double turned = 0;
    auto translate = [&](const Length& x, const Length& y) {
        e_px += ma * x.px + mc * y.px;
        e_w += ma * x.percent;
        e_h += mc * y.percent;
        f_px += mb * x.px + md * y.px;
        f_w += mb * x.percent;
        f_h += md * y.percent;
    };
    auto linear = [&](double p, double q, double r, double t) {
        double na = ma * p + mc * r, nb = mb * p + md * r;
        double nc = ma * q + mc * t, nd = mb * q + md * t;
        ma = na;
        mb = nb;
        mc = nc;
        md = nd;
    };
    size_t i = 0;
    while (i < v.size()) {
        size_t open = v.find('(', i);
        if (open == std::string::npos) break;
        std::string name = to_lower(trim(v.substr(i, open - i)));
        size_t close = matching_paren(v, open);
        if (close == std::string::npos) break;
        std::vector<std::string> args = split_top_level(v.substr(open + 1, close - open - 1), ',');
        i = close + 1;

        auto length = [&](size_t k, Length& into) {
            return k < args.size() && parse_length(args[k], ctx, into, false);
        };
        auto number = [&](size_t k, double& value) {
            if (k >= args.size()) return false;
            char* end = nullptr;
            value = std::strtod(args[k].c_str(), &end);
            return end != args[k].c_str();
        };
        float a = 1, b = 1;
        Length x, y;
        if (name == "translate" || name == "translate3d") {
            if (length(0, x)) {
                length(1, y);
                translate(x, y);
            }
        } else if (name == "translatex") {
            if (length(0, x)) translate(x, y);
        } else if (name == "translatey") {
            if (length(0, y)) translate(x, y);
        } else if (name == "scale" || name == "scale3d") {
            if (!args.empty() && parse_factor(args[0], a)) {
                b = a;
                if (args.size() > 1) parse_factor(args[1], b);
                linear(a, 0, 0, b);
            }
        } else if (name == "scalex") {
            if (!args.empty() && parse_factor(args[0], a)) linear(a, 0, 0, 1);
        } else if (name == "scaley") {
            if (!args.empty() && parse_factor(args[0], a)) linear(1, 0, 0, a);
        } else if (name == "rotate" || name == "rotatez" || name == "rotate3d") {
            double z = 1;
            bool ok = false;
            if (name == "rotate3d") {
                ok = args.size() == 4 && number(2, z) && z != 0 && parse_angle(args[3], a);
                if (z < 0) a = -a;
            } else {
                ok = !args.empty() && parse_angle(args[0], a);
            }
            if (ok) {
                double rad = a * kPi / 180.0;
                linear(std::cos(rad), -std::sin(rad), std::sin(rad), std::cos(rad));
                turned += a;
            }
        } else if (name == "skew" || name == "skewx" || name == "skewy") {
            float ax = 0, ay = 0;
            if (name == "skewy") {
                if (!args.empty()) parse_angle(args[0], ay);
            } else {
                if (!args.empty()) parse_angle(args[0], ax);
                if (name == "skew" && args.size() > 1) parse_angle(args[1], ay);
            }
            linear(1, std::tan(ax * kPi / 180.0), std::tan(ay * kPi / 180.0), 1);
        } else if ((name == "matrix" && args.size() == 6) || (name == "matrix3d" && args.size() == 16)) {
            bool flat = name == "matrix";
            double m[16] = {};
            bool ok = true;
            for (size_t k = 0; k < args.size(); k++) ok = ok && number(k, m[k]);
            if (!ok) continue;
            Length tx, ty;
            tx.px = (float)(flat ? m[4] : m[12]);
            ty.px = (float)(flat ? m[5] : m[13]);
            translate(tx, ty);
            double c = flat ? m[2] : m[4], d = flat ? m[3] : m[5];
            linear(m[0], c, m[1], d);
            turned += std::atan2(m[1], m[0]) * 180.0 / kPi;
        }
    }

    double det = ma * md - mb * mc;
    double h = std::hypot(ma, mb);
    double sx = 0, sy = 0, angle = 0;
    if (h < 1e-9) {
        sy = std::hypot(mc, md);
    } else if (det >= 0) {
        sx = h;
        angle = std::atan2(mb, ma) * 180.0 / kPi;
        sy = det / h;
    } else {
        sx = -h;
        angle = std::atan2(-mb, -ma) * 180.0 / kPi;
        sy = det / sx;
    }
    angle += 360.0 * std::round((turned - angle) / 360.0);
    if (std::fabs(angle) < 1e-6) angle = 0;
    out.scale_x = std::fabs(sx - 1) < 1e-6 ? 1.0f : (float)sx;
    out.scale_y = std::fabs(sy - 1) < 1e-6 ? 1.0f : (float)sy;
    out.rotate_deg = (float)angle;
    out.translate_x.px = (float)e_px;
    out.translate_x.percent = (float)e_w;
    out.translate_x_of_h = (float)e_h;
    out.translate_y.px = (float)f_px;
    out.translate_y.percent = (float)f_h;
    out.translate_y_of_w = (float)f_w;
    for (float* f : {&out.translate_x.px, &out.translate_x.percent, &out.translate_x_of_h, &out.translate_y.px,
                     &out.translate_y.percent, &out.translate_y_of_w}) {
        if (std::fabs(*f) < 1e-4f) *f = 0;
    }
    out.none = out.scale_x == 1 && out.scale_y == 1 && out.rotate_deg == 0 && out.translate_x.px == 0 &&
               out.translate_x.percent == 0 && out.translate_y.px == 0 && out.translate_y.percent == 0 &&
               out.translate_x_of_h == 0 && out.translate_y_of_w == 0;
}

void parse_individual(const std::string& prop, const std::string& v, const LengthContext& ctx, Transform& out) {
    std::vector<std::string> parts = split_top_level(v, ' ');
    bool none = v == "none" || parts.empty();
    if (prop == "translate") {
        out.translate_x = Length{};
        out.translate_y = Length{};
        Length l;
        if (!none && parse_length(parts[0], ctx, l, false)) out.translate_x = l;
        if (!none && parts.size() > 1 && parse_length(parts[1], ctx, l, false)) out.translate_y = l;
    } else if (prop == "rotate") {
        out.rotate_deg = 0;
        float a = 0;
        if (!none && parse_angle(parts.back(), a)) {
            bool flat = parts.size() == 1 || (parts.size() == 2 && parts[0] == "z");
            if (parts.size() == 4) {
                double x = std::strtod(parts[0].c_str(), nullptr);
                double y = std::strtod(parts[1].c_str(), nullptr);
                double z = std::strtod(parts[2].c_str(), nullptr);
                flat = x == 0 && y == 0 && z != 0;
                if (z < 0) a = -a;
            }
            if (flat) out.rotate_deg = a;
        }
    } else {
        out.scale_x = out.scale_y = 1;
        float a = 1, b = 1;
        if (!none && parse_factor(parts[0], a)) {
            b = a;
            if (parts.size() > 1) parse_factor(parts[1], b);
            out.scale_x = a;
            out.scale_y = b;
        }
    }
    out.none = out.scale_x == 1 && out.scale_y == 1 && out.rotate_deg == 0 && out.translate_x.px == 0 &&
               out.translate_x.percent == 0 && out.translate_y.px == 0 && out.translate_y.percent == 0;
}

void parse_origin(const std::string& v, const LengthContext& ctx, Length& x, Length& y) {
    x = Length{false, 0, 50};
    y = Length{false, 0, 50};
    std::vector<std::string> parts = split_top_level(v, ' ');
    bool x_set = false;
    for (size_t i = 0; i < parts.size() && i < 2; i++) {
        const std::string& t = parts[i];
        int axis = -2;
        float pct = 50;
        if (t == "left" || t == "right") axis = 0;
        if (t == "top" || t == "bottom") axis = 1;
        if (t == "center") axis = -1;
        if (t == "right" || t == "bottom") pct = 100;
        if (t == "left" || t == "top") pct = 0;
        if (axis != -2) {
            Length l{false, 0, pct};
            if (axis == 1 || (axis == -1 && x_set)) {
                y = l;
            } else {
                x = l;
                x_set = true;
            }
            continue;
        }
        Length l;
        if (!parse_length(t, ctx, l, false)) continue;
        if (i == 0) {
            x = l;
            x_set = true;
        } else {
            y = l;
        }
    }
}

bool cursor_keyword(const std::string& v, Cursor& out) {
    static const std::pair<const char*, Cursor> names[] = {
        {"auto", Cursor::Auto}, {"default", Cursor::Default}, {"none", Cursor::None},
        {"pointer", Cursor::Pointer}, {"hand", Cursor::Pointer}, {"text", Cursor::Text},
        {"vertical-text", Cursor::VerticalText}, {"wait", Cursor::Wait}, {"progress", Cursor::Progress},
        {"help", Cursor::Help}, {"context-menu", Cursor::ContextMenu}, {"crosshair", Cursor::Crosshair},
        {"cell", Cursor::Cell}, {"move", Cursor::Move}, {"all-scroll", Cursor::AllScroll},
        {"not-allowed", Cursor::NotAllowed}, {"no-drop", Cursor::NotAllowed}, {"grab", Cursor::Grab},
        {"-webkit-grab", Cursor::Grab}, {"grabbing", Cursor::Grabbing}, {"-webkit-grabbing", Cursor::Grabbing},
        {"copy", Cursor::Copy}, {"alias", Cursor::Alias}, {"e-resize", Cursor::ResizeEW},
        {"w-resize", Cursor::ResizeEW}, {"ew-resize", Cursor::ResizeEW}, {"col-resize", Cursor::ResizeEW},
        {"n-resize", Cursor::ResizeNS}, {"s-resize", Cursor::ResizeNS}, {"ns-resize", Cursor::ResizeNS},
        {"row-resize", Cursor::ResizeNS}, {"ne-resize", Cursor::ResizeNESW}, {"sw-resize", Cursor::ResizeNESW},
        {"nesw-resize", Cursor::ResizeNESW}, {"nw-resize", Cursor::ResizeNWSE}, {"se-resize", Cursor::ResizeNWSE},
        {"nwse-resize", Cursor::ResizeNWSE}, {"zoom-in", Cursor::ZoomIn}, {"-webkit-zoom-in", Cursor::ZoomIn},
        {"zoom-out", Cursor::ZoomOut}, {"-webkit-zoom-out", Cursor::ZoomOut},
    };
    for (const auto& n : names) {
        if (v == n.first) {
            out = n.second;
            return true;
        }
    }
    return false;
}

// cursor: url(a.cur) 4 12, url(b.png), pointer
void parse_cursor(const std::string& raw, ComputedStyle& s) {
    s.cursor = Cursor::Auto;
    s.cursor_url.clear();
    s.cursor_hot_x = s.cursor_hot_y = 0;
    for (const std::string& part : split_top_level(raw, ',')) {
        std::string lower = to_lower(part);
        if (starts_with(lower, "url(") || lower.find("image-set(") != std::string::npos) {
            if (!s.cursor_url.empty()) continue;
            s.cursor_url = first_url(part);
            size_t close = matching_paren(part, part.find('('));
            if (close == std::string::npos) continue;
            std::vector<std::string> hot = split_top_level(part.substr(close + 1), ' ');
            if (hot.size() >= 2) {
                s.cursor_hot_x = std::atoi(hot[0].c_str());
                s.cursor_hot_y = std::atoi(hot[1].c_str());
            }
        } else if (cursor_keyword(trim(lower), s.cursor)) {
            return;
        }
    }
}

void parse_background_repeat(const std::string& v, BackgroundImage& bg) {
    std::vector<std::string> t = split_top_level(v.substr(0, v.find(',')), ' ');
    if (t.empty()) return;
    if (t[0] == "repeat-x") {
        bg.repeat_x = true;
        bg.repeat_y = false;
    } else if (t[0] == "repeat-y") {
        bg.repeat_x = false;
        bg.repeat_y = true;
    } else {
        bg.repeat_x = t[0] != "no-repeat";
        bg.repeat_y = (t.size() > 1 ? t[1] : t[0]) != "no-repeat";
    }
}

void parse_background_size(const std::string& v, const LengthContext& ctx, BackgroundImage& bg) {
    std::string first = trim(v.substr(0, v.find(',')));
    bg.size = BackgroundSize::Auto;
    bg.size_w = bg.size_h = auto_length();
    if (first == "cover" || first == "contain") {
        bg.size = first == "cover" ? BackgroundSize::Cover : BackgroundSize::Contain;
        return;
    }
    std::vector<std::string> t = split_top_level(first, ' ');
    Length w = auto_length(), h = auto_length();
    if (t.empty() || !parse_length(t[0], ctx, w, true)) return;
    if (t.size() > 1 && !parse_length(t[1], ctx, h, true)) return;
    if (w.is_auto() && h.is_auto()) return;
    bg.size = BackgroundSize::Explicit;
    bg.size_w = w;
    bg.size_h = h;
}

void parse_background_position(const std::string& v, const LengthContext& ctx, BackgroundImage& bg) {
    // axis: 0 = horizontal keyword, 1 = vertical keyword, 2 = either (center or a length)
    std::vector<std::pair<Length, int>> values;
    for (const std::string& token : split_top_level(v.substr(0, v.find(',')), ' ')) {
        Length l;
        int axis = 2;
        if (token == "left" || token == "right") {
            axis = 0;
            l.percent = token == "left" ? 0 : 100;
        } else if (token == "top" || token == "bottom") {
            axis = 1;
            l.percent = token == "top" ? 0 : 100;
        } else if (token == "center") {
            l.percent = 50;
        } else if (!parse_length(token, ctx, l, false)) {
            return;
        }
        values.push_back({l, axis});
        if (values.size() == 2) break;
    }
    if (values.empty()) return;
    Length x, y;
    x.percent = y.percent = 50;
    if (values.size() == 1) {
        (values[0].second == 1 ? y : x) = values[0].first;
    } else {
        bool swap = values[0].second == 1 || values[1].second == 0;
        x = values[swap ? 1 : 0].first;
        y = values[swap ? 0 : 1].first;
    }
    bg.position_x = x;
    bg.position_y = y;
}

void set_motion(const std::string& prop, const std::string& value, ComputedStyle& s) {
    auto spec = std::make_shared<MotionSpec>(s.motion ? *s.motion : MotionSpec{});
    std::string* field = nullptr;
    if (prop == "animation-name") field = &spec->animation_name;
    if (prop == "animation-duration") field = &spec->animation_duration;
    if (prop == "animation-timing-function") field = &spec->animation_timing;
    if (prop == "animation-delay") field = &spec->animation_delay;
    if (prop == "animation-iteration-count") field = &spec->animation_iterations;
    if (prop == "animation-direction") field = &spec->animation_direction;
    if (prop == "animation-fill-mode") field = &spec->animation_fill;
    if (prop == "animation-play-state") field = &spec->animation_play_state;
    if (prop == "transition-property") field = &spec->transition_property;
    if (prop == "transition-duration") field = &spec->transition_duration;
    if (prop == "transition-timing-function") field = &spec->transition_timing;
    if (prop == "transition-delay") field = &spec->transition_delay;
    if (!field) return;
    *field = value;
    s.motion = spec;
}

const Stylesheet& user_agent_sheet() {
    static const Stylesheet sheet = parse_stylesheet(kUserAgentCss);
    return sheet;
}

void put_utf8(std::string& out, unsigned long cp) {
    if (cp == 0 || cp > 0x10FFFF) cp = 0xFFFD;
    if (cp < 0x80) {
        out += (char)cp;
    } else if (cp < 0x800) {
        out += (char)(0xC0 | (cp >> 6));
        out += (char)(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += (char)(0xE0 | (cp >> 12));
        out += (char)(0x80 | ((cp >> 6) & 0x3F));
        out += (char)(0x80 | (cp & 0x3F));
    } else {
        out += (char)(0xF0 | (cp >> 18));
        out += (char)(0x80 | ((cp >> 12) & 0x3F));
        out += (char)(0x80 | ((cp >> 6) & 0x3F));
        out += (char)(0x80 | (cp & 0x3F));
    }
}

// The text a `content` value produces: strings, attr(), quotes. Icon-font code points are dropped.
std::string content_text(const std::string& raw, const Node* el) {
    std::string out;
    size_t i = 0;
    while (i < raw.size()) {
        char c = raw[i];
        if (c == '"' || c == '\'') {
            i++;
            while (i < raw.size() && raw[i] != c) {
                if (raw[i] == '\\' && i + 1 < raw.size()) {
                    i++;
                    if (std::isxdigit((unsigned char)raw[i])) {
                        size_t start = i;
                        while (i < raw.size() && i - start < 6 && std::isxdigit((unsigned char)raw[i])) i++;
                        unsigned long cp = std::strtoul(raw.substr(start, i - start).c_str(), nullptr, 16);
                        if (i < raw.size() && is_space(raw[i])) i++;
                        if (cp >= 0xE000 && cp <= 0xF8FF) continue;
                        put_utf8(out, cp);
                    } else if (raw[i] == '\n') {
                        i++;
                    } else {
                        out += raw[i++];
                    }
                    continue;
                }
                out += raw[i++];
            }
            i++;
            continue;
        }
        if (is_space(c)) {
            i++;
            continue;
        }
        size_t start = i;
        while (i < raw.size() && !is_space(raw[i]) && raw[i] != '(' && raw[i] != '"' && raw[i] != '\'') i++;
        std::string word = to_lower(raw.substr(start, i - start));
        std::string arg;
        if (i < raw.size() && raw[i] == '(') {
            size_t close = matching_paren(raw, i);
            if (close == std::string::npos) break;
            arg = trim(raw.substr(i + 1, close - i - 1));
            i = close + 1;
        }
        if (word == "attr") {
            out += el->attr(to_lower(arg.substr(0, arg.find_first_of(" ,"))));
        } else if (word == "open-quote") {
            out += "\xE2\x80\x9C";
        } else if (word == "close-quote") {
            out += "\xE2\x80\x9D";
        }
        if (i == start) i++;
    }
    return out;
}

bool takes_no_pseudo(const std::string& tag) {
    static const char* const tags[] = {"img",    "input", "br",     "meta",   "link",     "area",
                                       "base",   "col",   "embed",  "source", "track",    "wbr",
                                       "select", "textarea", "iframe", "video", "audio", "canvas",
                                       "svg",    "script", "style", "head",   "title"};
    for (const char* t : tags) {
        if (tag == t) return true;
    }
    return false;
}

class StyleEngine {
public:
    StyleEngine(int vw, int vh) : vw_(vw), vh_(vh) {}

    StyleEngine(const std::vector<Stylesheet>& sheets, int vw, int vh) : vw_(vw), vh_(vh) {        int order = 0;
        add_sheet(user_agent_sheet(), 0, order);
        for (const Stylesheet& sheet : sheets) add_sheet(sheet, 2, order);
    }

    void run(const Node* document, StyleMap& out) {
        matcher_.clear();
        ancestor_keys_.clear();
        if (!document) return;
        ComputedStyle initial;
        for (const auto& child : document->children) visit(child.get(), initial, out);
    }

    void restyle(const Node* el, StyleMap& out) {
        static const ComputedStyle initial;
        if (!el || el->type != NodeType::Element) return;
        const Node* parent = element_parent(el);
        if (const Node* slot = assigned_slot(el)) {
            if (out.count(slot)) parent = slot;
        }
        const ComputedStyle* parent_style = &initial;
        if (parent) {
            auto it = out.find(parent);
            if (it == out.end() || it->second.display == DisplayKind::None) return;
            parent_style = &it->second;
        }
        erase_subtree(el, out);
        std::vector<const Node*> chain;
        for (const Node* p = parent; p; p = element_parent(p)) chain.push_back(p);
        root_font_px_ = 16;
        if (!chain.empty()) {
            auto root = out.find(chain.back());
            if (root != out.end() && chain.back()->tag == "html") root_font_px_ = std::max(1, root->second.font_px);
        }
        for (auto it = chain.rbegin(); it != chain.rend(); ++it) enter(*it, 1);
        visit(el, *parent_style, out);
        for (const Node* p : chain) enter(p, -1);
    }

    void forget() {
        matcher_.clear();
        ancestor_keys_.clear();
    }

    void apply_extra(const std::vector<Declaration>& decls, ComputedStyle& s, const ComputedStyle& parent,
                     int root_font_px) {
        root_font_px_ = std::max(1, root_font_px);
        std::unordered_map<std::string, std::string> winners;
        for (const Declaration& d : decls) {
            if (starts_with(d.property, "--")) continue;
            std::string value = d.value;
            if (value.find("var(") != std::string::npos) {
                std::string substituted;
                if (!substitute_vars(value, s.variables.get(), substituted, 0)) continue;
                value = substituted;
            }
            expand(d.property, value, winners);
        }
        for (const char* prop : {"font-size", "font-weight", "font-style", "font-family", "color"}) {
            auto it = winners.find(prop);
            if (it == winners.end()) continue;
            apply(prop, it->second, s, parent);
            winners.erase(it);
        }
        for (const auto& kv : winners) apply(kv.first, kv.second, s, parent);
        for (int i = 0; i < 4; i++) {
            s.border_width[i] = s.border_none[i] ? 0 : s.border_width_raw[i];
            if (!s.border_color_set[i]) s.border_color[i] = s.color;
        }
    }

private:
    struct Entry {
        const Selector* selector;
        const StyleRule* rule;
        int origin;
        int order;
        std::vector<size_t> ancestors;
        const Node* scope = nullptr;
        const Node* host = nullptr;
        bool host_rule = false;
        bool slotted_rule = false;
    };

    struct Matched {
        const Declaration* decl;
        int rank;
        int specificity;
        int order;
        int index;
    };

    struct Index {
        std::unordered_map<std::string, std::vector<Entry>> by_id, by_class, by_tag, by_attr;
        std::vector<Entry> universal;
    };

    Index normal_, pseudo_;
    std::unordered_map<size_t, int> ancestor_keys_;
    Matcher matcher_;
    int vw_, vh_;
    int root_font_px_ = 16;
    bool pseudo_rules_ = false;
    const Node* el_scope_ = nullptr;

    // The shadow root an element belongs to, or null in the document tree.
    static const Node* shadow_scope(const Node* el) {
        for (const Node* p = el->parent; p; p = p->parent) {
            if (p->type == NodeType::Element && p->tag == "vasco-shadow-root") return p;
        }
        return nullptr;
    }

    // Shadow DOM: a shadow tree's own sheets style only that tree (and its host through :host),
    // and the document's sheets stop at the shadow boundary. Inherited values still flow in.
    bool in_scope(const Entry& entry, const Node* el) const {
        if (entry.origin == 0) return true;
        if (el->tag == "vasco-shadow-root") return false;
        if (!entry.scope) return el_scope_ == nullptr;
        if (el_scope_ == entry.scope) return true;
        if (entry.host_rule && el == entry.host) return true;
        return entry.slotted_rule && el->parent == entry.host;
    }

    void add_sheet(const Stylesheet& sheet, int origin, int& order) {
        for (const StyleRule& rule : sheet.rules) {
            bool applies = true;
            for (const std::string& query : rule.media) {
                if (!media_matches(query, vw_, vh_)) {
                    applies = false;
                    break;
                }
            }
            if (!applies) continue;

            int rule_order = order++;
            for (const Selector& selector : rule.selectors) {
                const CompoundSelector& last = selector.parts.back();
                if (!last.pseudo_element.empty()) pseudo_rules_ = true;
                Entry entry{&selector, &rule, origin, rule_order, {}};
                entry.scope = sheet.scope;
                entry.host = sheet.scope_host;
                for (const PseudoClass& p : last.pseudos) {
                    if (p.kind == PseudoKind::Host) entry.host_rule = true;
                    if (p.kind == PseudoKind::Slotted) entry.slotted_rule = true;
                }
                for (size_t i = 0; i + 1 < selector.parts.size(); i++) {
                    char combinator = selector.combinators[i];
                    if (combinator != ' ' && combinator != '>') continue;
                    const CompoundSelector& c = selector.parts[i];
                    if (!c.id.empty()) entry.ancestors.push_back(key_hash('#', c.id));
                    for (const std::string& name : c.classes) entry.ancestors.push_back(key_hash('.', name));
                    if (!c.tag.empty()) entry.ancestors.push_back(key_hash('<', c.tag));
                }
                Index& index = last.pseudo_element.empty() ? normal_ : pseudo_;
                bool root = false;
                for (const PseudoClass& p : last.pseudos) {
                    if (p.kind == PseudoKind::Root) root = true;
                }
                if (!last.id.empty()) {
                    index.by_id[last.id].push_back(entry);
                } else if (!last.classes.empty()) {
                    index.by_class[last.classes[0]].push_back(entry);
                } else if (!last.tag.empty()) {
                    index.by_tag[last.tag].push_back(entry);
                } else if (root) {
                    index.by_tag["html"].push_back(entry);
                } else if (!last.attributes.empty()) {
                    index.by_attr[last.attributes[0].name].push_back(entry);
                } else {
                    index.universal.push_back(entry);
                }
            }
        }
    }

    void visit(const Node* node, const ComputedStyle& parent, StyleMap& out) {
        if (node->type != NodeType::Element) return;
        ComputedStyle style = compute(node, parent);
        if (node->tag == "html") root_font_px_ = std::max(1, style.font_px);
        ComputedStyle& stored = out.emplace(node, std::move(style)).first->second;
        if (stored.display == DisplayKind::None) return;
        if (pseudo_rules_ && !takes_no_pseudo(node->tag)) {
            stored.before_node = make_pseudo(node, stored, "before", out);
            stored.after_node = make_pseudo(node, stored, "after", out);
        }
        bool slot = node->tag == "slot";
        bool has_elements = slot;
        for (const auto& child : node->children) {
            if (child->type == NodeType::Element) has_elements = true;
        }
        if (!has_elements) return;
        const Node* shadow = shadow_root_child(node);
        enter(node, 1);
        for (const auto& child : node->children) {
            if (shadow && child.get() != shadow) continue;
            visit(child.get(), stored, out);
        }
        if (slot) {
            if (const Node* host = slot_host_of(node)) {
                for (const auto& child : host->children) {
                    if (child->type == NodeType::Element && assigned_slot(child.get()) == node) {
                        visit(child.get(), stored, out);
                    }
                }
            }
        }
        if (shadow) {
            for (const auto& child : node->children) {
                if (child.get() != shadow && !out.count(child.get())) visit(child.get(), stored, out);
            }
        }
        enter(node, -1);
    }

    static void erase_subtree(const Node* node, StyleMap& out) {
        if (node->type != NodeType::Element) return;
        auto it = out.find(node);
        if (it != out.end()) {
            const Node* before = it->second.before_node.get();
            const Node* after = it->second.after_node.get();
            if (before) out.erase(before);
            if (after) out.erase(after);
            out.erase(node);
        }
        for (const auto& child : node->children) erase_subtree(child.get(), out);
    }

    static size_t key_hash(char kind, const std::string& name) {
        return std::hash<std::string>()(name) * 31 + (unsigned char)kind;
    }

    void count_key(size_t key, int delta) {
        auto it = ancestor_keys_.find(key);
        if (it == ancestor_keys_.end()) {
            if (delta > 0) ancestor_keys_.emplace(key, delta);
            return;
        }
        it->second += delta;
        if (it->second <= 0) ancestor_keys_.erase(it);
    }

    void enter(const Node* el, int delta) {
        count_key(key_hash('<', el->tag), delta);
        const std::string& id = el->attr("id");
        if (!id.empty()) count_key(key_hash('#', id), delta);
        for (const std::string& name : matcher_.classes(el)) count_key(key_hash('.', name), delta);
    }

    bool ancestors_possible(const Entry& entry) const {
        for (size_t key : entry.ancestors) {
            if (ancestor_keys_.find(key) == ancestor_keys_.end()) return false;
        }
        return true;
    }

    void collect(const std::vector<Entry>& list, const Node* el, const std::string& pseudo,
                 std::vector<Matched>& matched) {
        for (const Entry& entry : list) {
            if (entry.selector->parts.back().pseudo_element != pseudo) continue;
            if (!entry.ancestors.empty() && !ancestors_possible(entry)) continue;
            if (!in_scope(entry, el)) continue;
            matcher_.set_host(entry.host);
            bool hit = matcher_.matches(*entry.selector, el);
            matcher_.set_host(nullptr);
            if (!hit) continue;
            int index = 0;
            for (const Declaration& decl : entry.rule->declarations) {
                int rank = entry.origin == 0 ? (decl.important ? 6 : 0) : (decl.important ? 4 : 2);
                matched.push_back(Matched{&decl, rank, entry.selector->specificity, entry.order, index++});
            }
        }
    }

    static ComputedStyle inherit_from(const ComputedStyle& p) {
        ComputedStyle s;
        s.visible = p.visible;
        s.color = p.color;
        s.font_px = p.font_px;
        s.bold = p.bold;
        s.italic = p.italic;
        s.mono = p.mono;
        s.font_family = p.font_family;
        s.font_weight = p.font_weight;
        s.line_height_mode = p.line_height_mode;
        s.line_height_value = p.line_height_value;
        s.letter_spacing = p.letter_spacing;
        s.nowrap = p.nowrap;
        s.wrap_anywhere = p.wrap_anywhere;
        s.break_all = p.break_all;
        s.underline = p.underline;
        s.pre = p.pre;
        s.text_align = p.text_align;
        s.center_blocks = p.center_blocks;
        s.text_transform = p.text_transform;
        s.list_style = p.list_style;
        s.text_hidden = p.text_hidden;
        s.variables = p.variables;
        s.cursor = p.cursor;
        s.cursor_url = p.cursor_url;
        s.cursor_hot_x = p.cursor_hot_x;
        s.cursor_hot_y = p.cursor_hot_y;
        return s;
    }

    void gather(const Node* el, const std::string& pseudo, std::vector<Matched>& matched) {
        const Index& index = pseudo.empty() ? normal_ : pseudo_;
        el_scope_ = shadow_scope(el);
        const std::string& id = el->attr("id");
        if (!id.empty()) {
            auto it = index.by_id.find(id);
            if (it != index.by_id.end()) collect(it->second, el, pseudo, matched);
        }
        if (!index.by_class.empty()) {
            for (const std::string& name : matcher_.classes(el)) {
                auto it = index.by_class.find(name);
                if (it != index.by_class.end()) collect(it->second, el, pseudo, matched);
            }
        }
        auto tag_it = index.by_tag.find(el->tag);
        if (tag_it != index.by_tag.end()) collect(tag_it->second, el, pseudo, matched);
        if (!index.by_attr.empty()) {
            for (const auto& attr : el->attrs) {
                auto it = index.by_attr.find(attr.first);
                if (it != index.by_attr.end()) collect(it->second, el, pseudo, matched);
            }
        }
        collect(index.universal, el, pseudo, matched);
    }

    ComputedStyle compute(const Node* el, const ComputedStyle& parent) {
        std::vector<Matched> matched;
        gather(el, std::string(), matched);

        std::vector<Declaration> hints = presentational_hints(el);
        for (size_t i = 0; i < hints.size(); i++) {
            matched.push_back(Matched{&hints[i], 1, 0, 0, (int)i});
        }
        std::vector<Declaration> inline_decls;
        auto style_attr = el->attrs.find("style");
        if (style_attr != el->attrs.end()) inline_decls = parse_declarations(style_attr->second);
        for (size_t i = 0; i < inline_decls.size(); i++) {
            matched.push_back(Matched{&inline_decls[i], inline_decls[i].important ? 5 : 3, 0, 0, (int)i});
        }
        return resolve(matched, parent);
    }

    ComputedStyle resolve(std::vector<Matched>& matched, const ComputedStyle& parent) {
        std::sort(matched.begin(), matched.end(), [](const Matched& a, const Matched& b) {
            return std::tie(a.rank, a.specificity, a.order, a.index) <
                   std::tie(b.rank, b.specificity, b.order, b.index);
        });

        ComputedStyle s = inherit_from(parent);
        apply_variables(matched, s);

        std::unordered_map<std::string, std::string> winners;
        for (const Matched& m : matched) {
            const std::string& prop = m.decl->property;
            if (starts_with(prop, "--")) continue;
            const std::string* value = &m.decl->value;
            std::string substituted;
            if (value->find("var(") != std::string::npos) {
                if (!substitute_vars(*value, s.variables.get(), substituted, 0)) continue;
                value = &substituted;
            }
            expand(prop, *value, winners);
        }

        static const char* const first[] = {"font-size", "font-weight", "font-style",
                                            "font-family", "color"};
        for (const char* prop : first) {
            auto it = winners.find(prop);
            if (it == winners.end()) continue;
            apply(prop, it->second, s, parent);
            winners.erase(it);
        }
        for (const auto& kv : winners) apply(kv.first, kv.second, s, parent);

        finish(s, parent);
        return s;
    }

    bool compute_pseudo(const Node* el, const ComputedStyle& host, const std::string& which,
                        ComputedStyle& out) {
        std::vector<Matched> matched;
        gather(el, which, matched);
        bool has_content = false;
        for (const Matched& m : matched) {
            if (m.decl->property == "content") has_content = true;
        }
        if (!has_content) return false;
        out = resolve(matched, host);
        return out.content && out.display != DisplayKind::None;
    }

    std::shared_ptr<const Node> make_pseudo(const Node* host, const ComputedStyle& host_style,
                                            const char* which, StyleMap& out) {
        ComputedStyle ps;
        if (!compute_pseudo(host, host_style, which, ps)) return nullptr;
        auto node = std::make_shared<Node>();
        node->type = NodeType::Element;
        node->tag = std::string("::") + which;
        node->parent = const_cast<Node*>(host);
        std::string text = content_text(*ps.content, host);
        if (!text.empty()) node->add_child(Node::make_text(text));
        out.emplace(node.get(), std::move(ps));
        return node;
    }

    void apply_variables(const std::vector<Matched>& matched, ComputedStyle& s) {
        std::shared_ptr<CssVariables> vars;
        for (const Matched& m : matched) {
            const std::string& prop = m.decl->property;
            if (!starts_with(prop, "--")) continue;
            const CssVariables* current = vars ? vars.get() : s.variables.get();
            std::string value = m.decl->value;
            if (value.find("var(") != std::string::npos) {
                std::string resolved;
                if (!substitute_vars(value, current, resolved, 0)) continue;
                value = resolved;
            }
            if (!vars) {
                if (current) {
                    const std::string* have = current->find(prop);
                    if (have && *have == value) continue;
                }
                vars = std::make_shared<CssVariables>();
                vars->parent = s.variables;
            }
            vars->own[prop] = value;
        }
        if (vars) s.variables = vars;
    }

    void apply(const std::string& prop, const std::string& raw, ComputedStyle& s,
            const ComputedStyle& parent) {
        if (starts_with(prop, "background-") ||
            (starts_with(prop, "border-") &&
             (ends_with(prop, "-width") || ends_with(prop, "-style") || ends_with(prop, "-color")))) {
            s.author_box = true;
        }
        std::string v = to_lower(trim(raw));
        if (v == "inherit" || ((v == "unset" || v == "revert" || v == "revert-layer") && is_inherited(prop))) {
            copy_property(prop, s, parent);
            return;
        }
        if (is_global_keyword(v)) {
            static const ComputedStyle initial;
            copy_property(prop, s, initial);
            return;
        }

        LengthContext ctx = length_context(s.font_px, root_font_px_, vw_, vh_);
        int side = side_of(prop);

        if (prop == "display") {
            s.table_cell = false;
            s.flex_container = false;
            s.grid_container = v.find("grid") != std::string::npos;
            s.atomic = false;
            if (v == "none" || v == "table-column" || v == "table-column-group") {
                s.display = DisplayKind::None;
            } else if (v.find("list-item") != std::string::npos) {
                s.display = DisplayKind::ListItem;
            } else if (v == "table-cell") {
                s.display = DisplayKind::Inline;
                s.table_cell = true;
            } else if (v.find("inline") != std::string::npos || v == "contents" || v == "ruby") {
                s.display = DisplayKind::Inline;
                s.atomic = v != "inline" && v != "contents" && v != "ruby";
                s.flex_container = v.find("flex") != std::string::npos;
            } else {
                s.display = DisplayKind::Block;
                s.flex_container = v.find("flex") != std::string::npos;
            }
        } else if (prop == "visibility") {
            if (v == "hidden" || v == "collapse") s.visible = false;
            if (v == "visible") s.visible = true;
        } else if (prop == "color") {
            uint32_t c = 0;
            bool transparent = false;
            if (parse_color(v, parent.color, c, transparent) && !transparent) s.color = c;
        } else if (prop == "background-color") {
            uint32_t c = 0;
            bool transparent = false;
            if (parse_color(v, s.color, c, transparent)) {
                s.has_background = !transparent;
                s.background = c;
            }
        } else if (prop == "font-size") {
            int px = 0;
            if (parse_font_size(v, parent.font_px, ctx, px)) s.font_px = px;
        } else if (prop == "font-weight") {
            int pw = parent.font_weight;
            if (v == "bold") {
                s.font_weight = 700;
            } else if (v == "normal") {
                s.font_weight = 400;
            } else if (v == "bolder") {
                s.font_weight = pw < 350 ? 400 : pw < 550 ? 700 : 900;
            } else if (v == "lighter") {
                s.font_weight = pw < 550 ? 100 : pw < 750 ? 400 : 700;
            } else if (!v.empty() && std::isdigit((unsigned char)v[0])) {
                s.font_weight = std::clamp(std::atoi(v.c_str()), 1, 1000);
            }
            s.bold = s.font_weight >= 600;
        } else if (prop == "font-style") {
            if (v == "normal") s.italic = false;
            if (starts_with(v, "italic") || starts_with(v, "oblique")) s.italic = true;
        } else if (prop == "font-family") {
            s.mono = v.find("mono") != std::string::npos || v.find("courier") != std::string::npos ||
                     v.find("consolas") != std::string::npos || v.find("menlo") != std::string::npos;
            s.font_family = webfonts::resolve_family(v);

        } else if (prop == "text-decoration-line") {
            if (v.find("underline") != std::string::npos) {
                s.underline = true;
            } else if (v.find("none") != std::string::npos || v.find("line-through") != std::string::npos ||
                       v.find("overline") != std::string::npos) {
                s.underline = false;
            }
        } else if (prop == "text-align") {
            if (v == "left" || v == "start" || v == "justify") {
                s.text_align = TextAlign::Left;
                s.center_blocks = false;
            } else if (v == "center") {
                s.text_align = TextAlign::Center;
                s.center_blocks = false;
            } else if (v == "right" || v == "end") {
                s.text_align = TextAlign::Right;
                s.center_blocks = false;
            } else if (v == "-webkit-center" || v == "-moz-center" || v == "-khtml-center") {
                s.text_align = TextAlign::Center;
                s.center_blocks = true;
            }
        } else if (prop == "white-space") {
            s.pre = v == "pre" || v == "pre-wrap" || v == "break-spaces";
            s.nowrap = v == "nowrap" || v == "pre";
        } else if (prop == "text-wrap-mode" || prop == "text-wrap") {
            if (v == "nowrap") s.nowrap = true;
            if (v == "wrap" || v == "balance" || v == "pretty" || v == "stable") s.nowrap = false;
        } else if (prop == "list-style-type") {
            if (v == "none") {
                s.list_style = ListStyle::None;
            } else if (v == "disc" || v == "circle" || v == "square" || starts_with(v, "disclosure") ||
                       v[0] == '"' || v[0] == '\'') {
                s.list_style = ListStyle::Disc;
            } else {
                s.list_style = ListStyle::Decimal;
            }
        } else if (prop == "text-transform") {
            if (v == "uppercase") s.text_transform = TextTransform::Upper;
            if (v == "lowercase") s.text_transform = TextTransform::Lower;
            if (v == "capitalize") s.text_transform = TextTransform::Capitalize;
            if (v == "none") s.text_transform = TextTransform::None;
        } else if (prop == "line-height") {
            char* end = nullptr;
            double n = std::strtod(v.c_str(), &end);
            if (v == "normal") {
                s.line_height_mode = 0;
            } else if (end != v.c_str() && trim(end).empty()) {
                if (n >= 0) {
                    s.line_height_mode = 2;
                    s.line_height_value = (float)n;
                }
            } else {
                Length l;
                if (parse_length(v, ctx, l, false)) {
                    float px = l.px + l.percent * (float)s.font_px / 100.0f;
                    if (px >= 0) {
                        s.line_height_mode = 1;
                        s.line_height_value = px;
                    }
                }
            }
        } else if (prop == "letter-spacing") {
            Length l;
            if (v == "normal") {
                s.letter_spacing = 0;
            } else if (parse_length(v, ctx, l, false)) {
                s.letter_spacing = std::clamp(l.px + l.percent * (float)s.font_px / 100.0f, -50.0f, 100.0f);
            }
        } else if (prop == "overflow-wrap" || prop == "word-wrap") {
            s.wrap_anywhere = v == "anywhere" || v == "break-word";
        } else if (prop == "word-break") {
            s.break_all = v == "break-all" || v == "break-word";
        } else if (prop == "text-overflow") {
            s.text_ellipsis = v.find("ellipsis") != std::string::npos;
        } else if (prop == "vertical-align") {
            static const char* const names[] = {"baseline", "sub", "super", "middle",
                                                "top", "text-top", "bottom", "text-bottom"};
            s.vertical_align = 0;
            bool named = false;
            for (int i = 0; i < 8; i++) {
                if (v == names[i]) {
                    s.vertical_align = i;
                    named = true;
                }
            }
            Length l;
            if (!named && parse_length(v, ctx, l, false)) {
                s.vertical_align = 8;
                s.vertical_shift = l;
            }
        } else if (side >= 0 && starts_with(prop, "margin-")) {
            Length l;
            if (parse_length(v, ctx, l, true)) s.margin[side] = l;
        } else if (side >= 0 && starts_with(prop, "padding-")) {
            Length l;
            if (parse_length(v, ctx, l, false)) {
                if (l.px < 0) l.px = 0;
                if (l.percent < 0) l.percent = 0;
                s.padding[side] = l;
            }
        } else if (side >= 0 && starts_with(prop, "border-") && ends_with(prop, "-width")) {
            int w = 0;
            if (parse_border_width(v, ctx, w)) s.border_width_raw[side] = w;
        } else if (side >= 0 && starts_with(prop, "border-") && ends_with(prop, "-style")) {
            if (is_border_style(v)) s.border_none[side] = v == "none" || v == "hidden";
        } else if (side >= 0 && starts_with(prop, "border-") && ends_with(prop, "-color")) {
            uint32_t c = 0;
            bool transparent = false;
            if (parse_color(v, s.color, c, transparent)) {
                s.border_color[side] = c;
                s.border_color_set[side] = true;
                s.border_visible[side] = !transparent;
            }
        } else if (prop == "width" || prop == "height") {
            Length l;
            if (parse_length(v, ctx, l, true)) (prop == "width" ? s.width : s.height) = l;
        } else if (prop == "max-width") {
            Length l;
            if (v == "none") {
                s.max_width = auto_length();
            } else if (parse_length(v, ctx, l, false)) {
                s.max_width = l;
            }
        } else if (prop == "max-height") {
            Length l;
            s.max_height_zero = parse_length(v, ctx, l, false) && l.is_fixed() && l.px <= 0;
            if (v == "none") {
                s.max_height = auto_length();
            } else if (parse_length(v, ctx, l, false)) {
                s.max_height = l;
            }
        } else if (prop == "box-sizing") {
            s.border_box = v == "border-box";
        } else if (prop == "flex-direction") {
            s.flex_column = starts_with(v, "column");
            s.flex_reverse = ends_with(v, "-reverse");
        } else if (prop == "flex-wrap") {
            s.flex_wrap = starts_with(v, "wrap");
        } else if (prop == "justify-content") {
            s.justify_content = parse_flex_align(v);
        } else if (prop == "align-items") {
            s.align_items = parse_flex_align(v);
        } else if (prop == "align-self") {
            s.align_self = parse_flex_align(v);
        } else if (prop == "flex-grow" || prop == "flex-shrink") {
            float n = (float)std::atof(v.c_str());
            if (n >= 0) (prop == "flex-grow" ? s.flex_grow : s.flex_shrink) = n;
        } else if (prop == "flex-basis") {
            Length l;
            if (v == "auto" || v == "content") {
                s.flex_basis = auto_length();
            } else if (parse_length(v, ctx, l, false)) {
                s.flex_basis = l;
            }
        } else if (prop == "order") {
            s.order = std::atoi(v.c_str());
        } else if (prop == "row-gap" || prop == "column-gap") {
            Length l;
            if (v == "normal" || parse_length(v, ctx, l, false)) (prop == "row-gap" ? s.row_gap : s.column_gap) = l;
        } else if (prop == "grid-template-columns") {
            auto grid = std::make_shared<GridTemplate>();
            s.grid_columns = parse_grid_template(v, ctx, *grid) ? grid : nullptr;
        } else if (prop == "grid-column-start" || prop == "grid-column-end") {
            bool span = v.find("span") != std::string::npos;
            int n = std::atoi((span ? trim(v.substr(v.find("span") + 4)) : v).c_str());
            if (span) {
                s.grid_column_span = std::clamp(n > 0 ? n : 1, 1, 100);
            } else if (n != 0) {
                (prop == "grid-column-start" ? s.grid_column_start : s.grid_column_end) = n;
            }
        } else if (prop == "position") {
            if (v == "static") s.position = Position::Static;
            if (v == "relative") s.position = Position::Relative;
            if (v == "absolute") s.position = Position::Absolute;
            if (v == "fixed") s.position = Position::Fixed;
            if (v == "sticky") s.position = Position::Sticky;
        } else if (prop == "left" || prop == "top" || prop == "right" || prop == "bottom") {
            Length l;
            if (parse_length(v, ctx, l, true)) {
                if (prop == "left") s.left_len = l;
                if (prop == "top") s.top_len = l;
                if (prop == "right") s.right_len = l;
                if (prop == "bottom") s.bottom_len = l;
            }
            if (prop != "bottom" && parse_length(v, ctx, l, true) && l.is_fixed()) {
                int px = l.resolve(0);
                if (prop == "left") {
                    s.left_px = px;
                    s.has_left = true;
                } else if (prop == "top") {
                    s.top_px = px;
                    s.has_top = true;
                } else {
                    s.right_px = px;
                    s.has_right = true;
                }
            }
        } else if (prop == "z-index") {
            CalcValue value;
            CalcParser parser(v, ctx);
            s.z_index = v != "auto" && parser.parse(value) && value.is_num ? (int)std::lround(value.num) : 0;
        } else if (prop == "appearance" || prop == "-webkit-appearance" || prop == "-moz-appearance") {            s.appearance_none = v == "none";
        } else if (prop == "mask" || prop == "mask-image" || prop == "-webkit-mask" ||
                   prop == "-webkit-mask-image") {
            s.masked = v != "none";
        } else if (prop == "float") {
            s.floating = v == "left" || v == "right" || v == "inline-start" || v == "inline-end";
            s.float_right = v == "right" || v == "inline-end";
        } else if (prop == "clip") {
            s.clip_hidden = starts_with(v, "rect(");
        } else if (prop == "clip-path") {
            s.clip_hidden = v.find("inset(50%") != std::string::npos ||
                            v.find("inset(100%") != std::string::npos ||
                            v.find("circle(0") != std::string::npos;
        } else if (prop == "overflow" || prop == "overflow-x" || prop == "overflow-y") {
            if (v == "visible" && prop == "overflow") {
                s.overflow_hidden = false;
                s.overflow_scroll = false;
            }
            if (v.find("hidden") != std::string::npos || v.find("clip") != std::string::npos) {
                s.overflow_hidden = true;
            }
            if (v.find("auto") != std::string::npos || v.find("scroll") != std::string::npos ||
                v.find("overlay") != std::string::npos) {
                s.overflow_scroll = true;
            }
        } else if (prop == "opacity") {
            char* end = nullptr;
            double n = std::strtod(v.c_str(), &end);
            if (end != v.c_str()) {
                if (*end == '%') n /= 100.0;
                s.opacity = (float)std::clamp(n, 0.0, 1.0);
                s.opacity_zero = s.opacity <= 0.0f;
            }
        } else if (prop == "transform") {
            parse_transform(v, ctx, s.transform);
        } else if (prop == "translate" || prop == "rotate" || prop == "scale") {
            parse_individual(prop, v, ctx, s.individual);
        } else if (prop == "transform-origin") {
            parse_origin(v, ctx, s.origin_x, s.origin_y);
        } else if (prop == "cursor") {
            parse_cursor(trim(raw), s);
        } else if (prop == "border-radius" || prop == "-webkit-border-radius" || prop == "-moz-border-radius") {
            parse_border_radius(v, ctx, s);
        } else if (radius_corner(prop) >= 0) {
            std::vector<Length> pair;
            if (parse_radius_values(v, ctx, pair) && pair.size() <= 2) {
                int i = radius_corner(prop);
                s.radius_x[i] = pair[0];
                s.radius_y[i] = pair.size() > 1 ? pair[1] : pair[0];
            }
        } else if (prop == "box-shadow" || prop == "-webkit-box-shadow") {
            if (v == "none") {
                s.shadows.reset();
            } else {
                auto list = std::make_shared<std::vector<BoxShadow>>();
                if (parse_box_shadow(trim(raw), s.color, ctx, *list)) {
                    if (list->empty()) {
                        s.shadows.reset();
                    } else {
                        s.shadows = list;
                    }
                }
            }
        } else if (prop == "background-image") {
            s.background_image.url = v == "none" ? "" : first_url(trim(raw));
            set_gradient(trim(raw), s.color, ctx, s);
        } else if (prop == "background-repeat") {
            parse_background_repeat(v, s.background_image);
        } else if (prop == "background-size") {
            parse_background_size(v, ctx, s.background_image);
        } else if (prop == "background-position") {
            parse_background_position(v, ctx, s.background_image);
        } else if (prop == "object-fit") {
            if (v == "fill") s.object_fit = ObjectFit::Fill;
            if (v == "contain") s.object_fit = ObjectFit::Contain;
            if (v == "cover") s.object_fit = ObjectFit::Cover;
            if (v == "none") s.object_fit = ObjectFit::None;
            if (v == "scale-down") s.object_fit = ObjectFit::ScaleDown;
        } else if (starts_with(prop, "animation-") || starts_with(prop, "transition-")) {
            set_motion(prop, trim(raw), s);
        } else if (prop == "content") {
            if (v == "none" || v == "normal" || v == "initial") {
                s.content.reset();
            } else {
                s.content = std::make_shared<const std::string>(trim(raw));
            }
        } else if (prop == "text-indent") {
            Length l;
            s.indent_hidden = parse_length(v, ctx, l, false) && l.is_fixed() && l.px <= -999;
            s.text_hidden = s.indent_hidden;
        }
    }

    void finish(ComputedStyle& s, const ComputedStyle& parent) {
        for (int i = 0; i < 4; i++) {
            s.border_width[i] = s.border_none[i] ? 0 : s.border_width_raw[i];
            if (!s.border_color_set[i]) s.border_color[i] = s.color;
        }
        s.rounded = false;
        for (int i = 0; i < 4; i++) {
            bool has_x = s.radius_x[i].px > 0 || s.radius_x[i].percent > 0;
            bool has_y = s.radius_y[i].px > 0 || s.radius_y[i].percent > 0;
            if (has_x && has_y) s.rounded = true;
        }

        bool out_of_flow = s.position == Position::Absolute || s.position == Position::Fixed;
        int fixed_w = s.width.is_fixed() ? s.width.resolve(0) : 9999;
        int fixed_h = s.height.is_fixed() ? s.height.resolve(0) : 9999;
        if (out_of_flow && (fixed_w <= 1 || fixed_h <= 1 || s.clip_hidden || s.left_px <= -999 ||
                            s.top_px <= -999)) {
            s.display = DisplayKind::None;
        }
        if ((s.overflow_hidden || s.overflow_scroll) && (fixed_h == 0 || s.max_height_zero)) {
            s.display = DisplayKind::None;
        }
        if (s.masked) s.has_background = false;

        if (parent.flex_container || parent.grid_container || out_of_flow) {
            s.floating = false;
            s.float_right = false;
        }
        bool block_level = s.display == DisplayKind::Block || s.display == DisplayKind::ListItem;
        if (s.floating && (block_level || (s.display == DisplayKind::Inline && !s.table_cell))) {
            s.display = DisplayKind::Inline;
            s.atomic = true;
        }

        s.flex_row = s.flex_container && !s.flex_column;
        if (s.display != DisplayKind::None && parent.flex_container) {
            if (parent.flex_row) {
                s.display = DisplayKind::Inline;
                s.flex_item = true;
                s.atomic = true;
            } else if (s.display == DisplayKind::Inline && !s.atomic && !s.table_cell) {
                s.display = DisplayKind::Block;
            }
        }
        if (s.table_cell) s.atomic = true;
    }
};

}  // namespace

void set_prefers_dark_scheme(bool dark) { g_prefers_dark = dark; }

bool css_color(const std::string& text, uint32_t& rgb, float& alpha) {
    std::string t = to_lower(trim(text));
    if (t.empty() || t == "currentcolor" || t == "inherit" || t == "initial") return false;
    return parse_color_alpha(t, 0, rgb, alpha);
}

bool media_matches(const std::string& query, int viewport_width, int viewport_height) {
    std::string q = to_lower(trim(query));
    if (q.empty() || q == "all") return true;
    for (char& c : q) {
        if (is_space(c)) c = ' ';
    }
    for (const std::string& part : split_top_level(q, ',')) {
        if (media_condition(part, viewport_width, viewport_height, 0)) return true;
    }
    return false;
}

StyleMap compute_styles(const Node* document, const std::vector<Stylesheet>& author_sheets,
                        int viewport_width, int viewport_height) {
    StyleMap styles;
    StyleEngine engine(author_sheets, viewport_width, viewport_height);
    engine.run(document, styles);
    return styles;
}

struct StyleResolver::Impl {
    Impl(const std::vector<Stylesheet>& sheets, int vw, int vh) : engine(sheets, vw, vh) {}
    StyleEngine engine;
};

StyleResolver::StyleResolver() = default;
StyleResolver::~StyleResolver() = default;

void StyleResolver::build(const std::vector<Stylesheet>& author_sheets, int viewport_width, int viewport_height) {
    impl_ = std::make_unique<Impl>(author_sheets, viewport_width, viewport_height);
}

void StyleResolver::reset() { impl_.reset(); }

StyleMap StyleResolver::compute(const Node* document) {
    StyleMap styles;
    if (impl_) impl_->engine.run(document, styles);
    return styles;
}

void StyleResolver::restyle(const std::vector<const Node*>& roots, StyleMap& styles) {
    if (!impl_) return;
    impl_->engine.forget();
    for (const Node* root : roots) {
        bool covered = false;
        for (const Node* other : roots) {
            if (other == root) continue;
            for (const Node* p = root->parent; p; p = p->parent) {
                if (p == other) covered = true;
            }
        }
        if (!covered) impl_->engine.restyle(root, styles);
    }
}

void apply_declarations(const std::vector<Declaration>& declarations, const ComputedStyle& parent,
                        int viewport_width, int viewport_height, int root_font_px, ComputedStyle& s) {
    StyleEngine engine(viewport_width, viewport_height);
    engine.apply_extra(declarations, s, parent, root_font_px);
}


bool element_matches(const Node* element, const std::vector<Selector>& selectors) {
    if (!element || element->type != NodeType::Element) return false;
    Matcher matcher;
    for (const Selector& selector : selectors) {
        if (!selector.parts.back().pseudo_element.empty()) continue;
        if (matcher.matches(selector, element)) return true;
    }
    return false;
}

void select_elements(const Node* root, const std::vector<Selector>& selectors, bool first_only,
                     std::vector<const Node*>& out) {
    if (!root) return;
    Matcher matcher;
    std::vector<const Node*> stack;
    for (auto it = root->children.rbegin(); it != root->children.rend(); ++it) stack.push_back(it->get());
    while (!stack.empty()) {
        const Node* node = stack.back();
        stack.pop_back();
        if (node->type != NodeType::Element) continue;
        for (const Selector& selector : selectors) {
            if (!selector.parts.back().pseudo_element.empty()) continue;
            if (matcher.matches(selector, node)) {
                out.push_back(node);
                if (first_only) return;
                break;
            }
        }
        for (auto it = node->children.rbegin(); it != node->children.rend(); ++it) stack.push_back(it->get());
    }
}


void set_dynamic_state(const Node* hover, const Node* active, const Node* focus) {
    g_dynamic.hover = hover;
    g_dynamic.active = active;
    g_dynamic.focus = focus;
}

bool uses_dynamic_pseudos(const std::vector<Stylesheet>& sheets) {
    for (const Stylesheet& sheet : sheets) {
        for (const StyleRule& rule : sheet.rules) {
            for (const Selector& selector : rule.selectors) {
                for (const CompoundSelector& part : selector.parts) {
                    if (compound_dynamic(part)) return true;
                }
            }
        }
    }
    return false;
}

static int dynamic_kinds(const CompoundSelector& c) {
    int kinds = 0;
    for (const PseudoClass& p : c.pseudos) {
        if (p.kind == PseudoKind::Hover) kinds |= DynamicSelectors::kHover;
        if (p.kind == PseudoKind::Active) kinds |= DynamicSelectors::kActive;
        if (p.kind == PseudoKind::Focus || p.kind == PseudoKind::FocusWithin) kinds |= DynamicSelectors::kFocus;
        for (const CompoundSelector& arg : p.args) kinds |= dynamic_kinds(arg);
    }
    return kinds;
}

void DynamicSelectors::build(const std::vector<Stylesheet>& sheets) {
    parts_.clear();
    for (const Stylesheet& sheet : sheets) {
        for (const StyleRule& rule : sheet.rules) {
            for (const Selector& selector : rule.selectors) {
                for (size_t i = 0; i < selector.parts.size(); i++) {
                    const CompoundSelector& c = selector.parts[i];
                    int kinds = dynamic_kinds(c);
                    if (!kinds) continue;
                    Part part;
                    part.compound = c;
                    part.kinds = kinds;
                    part.bare = c.tag.empty() && c.id.empty() && c.classes.empty() && c.attributes.empty();
                    if (i + 1 < selector.parts.size()) {
                        part.combinator = selector.combinators[i];
                        if (part.bare) part.next = selector.parts[i + 1];
                    }
                    parts_.push_back(std::move(part));
                }
            }
        }
    }
}

namespace {

bool any_descendant(Matcher& matcher, const CompoundSelector& c, const Node* el, bool children_only) {
    for (const auto& child : el->children) {
        if (child->type != NodeType::Element) continue;
        if (matcher.compound(c, child.get())) return true;
        if (!children_only && any_descendant(matcher, c, child.get(), false)) return true;
    }
    return false;
}

bool related_match(Matcher& matcher, const CompoundSelector& next, char combinator, const Node* el) {
    if (combinator == ' ' || combinator == '>') return any_descendant(matcher, next, el, combinator == '>');
    const Node* parent = el->parent;
    if (!parent) return false;
    bool after = false;
    for (const auto& child : parent->children) {
        if (child.get() == el) {
            after = true;
            continue;
        }
        if (!after || child->type != NodeType::Element) continue;
        if (matcher.compound(next, child.get())) return true;
        if (combinator == '+') return false;
    }
    return false;
}

}  // namespace

void DynamicSelectors::affected(const std::vector<const Node*>& elements, int kinds,
                                std::vector<const Node*>& roots) const {
    if (parts_.empty() || elements.empty()) return;
    DynamicState saved = g_dynamic;
    Matcher matcher;
    for (const Node* el : elements) {
        if (!el || el->type != NodeType::Element) continue;
        bool self = false;
        bool siblings = false;
        for (const Part& part : parts_) {
            if (!(part.kinds & kinds)) continue;
            bool sibling_part = part.combinator == '+' || part.combinator == '~';
            if (self && (siblings || !sibling_part)) continue;
            g_dynamic = DynamicState{el, el, el};
            bool matched = matcher.compound(part.compound, el);
            if (!matched) {
                g_dynamic = DynamicState{};
                matched = matcher.compound(part.compound, el);
            }
            if (!matched) continue;
            if (part.bare && part.combinator) {
                g_dynamic = saved;
                if (!related_match(matcher, part.next, part.combinator, el)) continue;
            }
            self = true;
            if (sibling_part) siblings = true;
            if (siblings) break;
        }
        if (!self) continue;
        roots.push_back(el);
        if (!siblings || !el->parent) continue;
        bool after = false;
        for (const auto& child : el->parent->children) {
            if (child.get() == el) {
                after = true;
                continue;
            }
            if (after && child->type == NodeType::Element) roots.push_back(child.get());
        }
    }
    g_dynamic = saved;
}