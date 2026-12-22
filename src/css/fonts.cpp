#include "css/fonts.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <unordered_map>

namespace {

struct Registry {
    std::unordered_map<std::string, int> families;
    std::vector<WebFontFace> faces;
    std::unordered_map<std::string, std::shared_ptr<const std::string>> loaded;
    int generation = 0;
};

Registry& registry() {
    static Registry r;
    return r;
}

std::string lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

std::string trim(const std::string& s) {
    size_t b = 0, e = s.size();
    while (b < e && std::isspace((unsigned char)s[b])) b++;
    while (e > b && std::isspace((unsigned char)s[e - 1])) e--;
    return s.substr(b, e - b);
}

std::string unquote(const std::string& raw) {
    std::string s = trim(raw);
    if (s.size() >= 2 && (s[0] == '"' || s[0] == '\'') && s.back() == s[0]) return s.substr(1, s.size() - 2);
    return s;
}

std::vector<std::string> split_commas(const std::string& s) {
    std::vector<std::string> out;
    std::string cur;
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
        } else if (c == ',' && depth == 0) {
            out.push_back(trim(cur));
            cur.clear();
            continue;
        }
        cur += c;
    }
    if (!trim(cur).empty()) out.push_back(trim(cur));
    return out;
}

bool is_generic(const std::string& name) {
    static const char* const generics[] = {"serif", "sans-serif", "monospace", "cursive", "fantasy",
                                           "system-ui", "ui-serif", "ui-sans-serif", "ui-monospace",
                                           "ui-rounded", "math", "emoji", "fangsong"};
    for (const char* g : generics) {
        if (name == g) return true;
    }
    return false;
}

int weight_of(const std::string& token) {
    if (token == "normal") return 400;
    if (token == "bold") return 700;
    int n = std::atoi(token.c_str());
    return n > 0 ? std::clamp(n, 1, 1000) : 400;
}

void parse_weight(const std::string& raw, int& lo, int& hi) {
    lo = hi = 400;
    std::string v = lower(trim(raw));
    if (v.empty()) return;
    size_t space = v.find(' ');
    lo = weight_of(trim(v.substr(0, space)));
    hi = space == std::string::npos ? lo : weight_of(trim(v.substr(space + 1)));
    if (hi < lo) std::swap(lo, hi);
}

// True when the unicode-range includes basic Latin letters (or there is no range).
bool covers_latin(const std::string& raw) {
    std::string range = lower(trim(raw));
    if (range.empty()) return true;
    for (const std::string& piece : split_commas(range)) {
        std::string p = trim(piece);
        if (p.size() < 3 || p.compare(0, 2, "u+") != 0) continue;
        p = p.substr(2);
        std::string from = p, to = p;
        size_t dash = p.find('-');
        if (dash != std::string::npos) {
            from = p.substr(0, dash);
            to = p.substr(dash + 1);
        } else if (p.find('?') != std::string::npos) {
            std::replace(from.begin(), from.end(), '?', '0');
            std::replace(to.begin(), to.end(), '?', 'f');
        }
        long lo = std::strtol(from.c_str(), nullptr, 16);
        long hi = std::strtol(to.c_str(), nullptr, 16);
        if (lo <= 0x7A && hi >= 0x41) return true;
    }
    return false;
}

// The url()s in a src list whose format SDL_ttf (FreeType) can open, in order.
std::vector<std::string> usable_sources(const std::string& src) {
    std::vector<std::string> out;
    for (const std::string& piece : split_commas(src)) {
        std::string low = lower(piece);
        size_t at = low.find("url(");
        if (at == std::string::npos) continue;
        size_t close = low.find(')', at);
        if (close == std::string::npos) continue;
        std::string url = unquote(piece.substr(at + 4, close - at - 4));
        size_t format_at = low.find("format(");
        std::string format;
        if (format_at != std::string::npos) {
            size_t end = low.find(')', format_at);
            if (end != std::string::npos) format = unquote(low.substr(format_at + 7, end - format_at - 7));
        }
        if (!format.empty() && format.find("woff") == std::string::npos && format.find("truetype") == std::string::npos &&
            format.find("opentype") == std::string::npos) {
            continue;
        }
        std::string path = lower(url.substr(0, url.find_first_of("?#")));
        if (format.empty() && path.size() >= 4 &&
            (path.compare(path.size() - 4, 4, ".eot") == 0 || path.compare(path.size() - 4, 4, ".svg") == 0)) {
            continue;
        }
        if (!url.empty()) out.push_back(url);
    }
    return out;
}

std::string percent_decode(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '%' && i + 2 < s.size() && std::isxdigit((unsigned char)s[i + 1]) &&
            std::isxdigit((unsigned char)s[i + 2])) {
            out += (char)std::strtol(s.substr(i + 1, 2).c_str(), nullptr, 16);
            i += 2;
        } else {
            out += s[i];
        }
    }
    return out;
}

bool decode_data_url(const std::string& url, std::string& out) {
    if (lower(url.substr(0, 5)) != "data:") return false;
    size_t comma = url.find(',');
    if (comma == std::string::npos) return false;
    std::string data = percent_decode(url.substr(comma + 1));
    if (lower(url.substr(0, comma)).find(";base64") == std::string::npos) {
        out = data;
        return true;
    }
    int value = 0, bits = 0;
    for (char c : data) {
        int d;
        if (c >= 'A' && c <= 'Z') d = c - 'A';
        else if (c >= 'a' && c <= 'z') d = c - 'a' + 26;
        else if (c >= '0' && c <= '9') d = c - '0' + 52;
        else if (c == '+' || c == '-') d = 62;
        else if (c == '/' || c == '_') d = 63;
        else continue;
        value = (value << 6) | d;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out += (char)((value >> bits) & 0xFF);
        }
    }
    return true;
}

int distance(const WebFontFace& f, int weight, bool italic) {
    int d = 0;
    if (weight < f.weight_min) d = f.weight_min - weight;
    if (weight > f.weight_max) d = weight - f.weight_max;
    if (f.italic != italic) d += 1000;
    if (!f.latin) d += 5000;
    return d;
}

const WebFontFace* best_face(int family, int weight, bool italic, bool loaded_only) {
    const WebFontFace* best = nullptr;
    int best_d = 0;
    for (const WebFontFace& f : registry().faces) {
        if (f.family != family || (loaded_only && !f.bytes)) continue;
        int d = distance(f, weight, italic);
        if (!best || d < best_d) {
            best = &f;
            best_d = d;
        }
    }
    return best;
}

}  // namespace

namespace webfonts {

void reset(const std::vector<Stylesheet>& sheets) {
    Registry& r = registry();
    r.families.clear();
    r.faces.clear();
    for (const Stylesheet& sheet : sheets) {
        for (const FontFaceRule& rule : sheet.font_faces) {
            std::string family = lower(unquote(rule.family));
            std::vector<std::string> sources = usable_sources(rule.src);
            if (family.empty() || sources.empty()) continue;
            auto it = r.families.find(family);
            if (it == r.families.end()) it = r.families.emplace(family, (int)r.families.size() + 1).first;
            WebFontFace face;
            face.family = it->second;
            parse_weight(rule.weight, face.weight_min, face.weight_max);
            std::string style = lower(trim(rule.style));
            face.italic = style.compare(0, 6, "italic") == 0 || style.compare(0, 7, "oblique") == 0;
            face.latin = covers_latin(rule.unicode_range);
            face.url = sources[0];
            face.fallbacks.assign(sources.begin() + 1, sources.end());
            const std::string& url = face.url;
            auto hit = r.loaded.find(url);
            if (hit != r.loaded.end()) {
                face.bytes = hit->second;
            } else {
                std::string bytes;
                if (decode_data_url(url, bytes) && !bytes.empty()) {
                    face.bytes = std::make_shared<const std::string>(std::move(bytes));
                    r.loaded[url] = face.bytes;
                }
            }
            r.faces.push_back(std::move(face));
        }
    }
    r.generation++;
}

int resolve_family(const std::string& font_family) {
    Registry& r = registry();
    if (r.families.empty()) return 0;
    for (const std::string& piece : split_commas(font_family)) {
        std::string name = lower(unquote(piece));
        auto it = r.families.find(name);
        if (it != r.families.end()) return it->second;
        if (is_generic(name)) return 0;
    }
    return 0;
}

std::vector<std::string> urls_for(const std::vector<FontUse>& uses) {
    std::vector<std::string> out;
    for (const FontUse& use : uses) {
        const WebFontFace* f = best_face(std::get<0>(use), std::get<1>(use), std::get<2>(use), false);
        if (!f || f->bytes) continue;
        if (std::find(out.begin(), out.end(), f->url) == out.end()) out.push_back(f->url);
    }
    return out;
}

bool deliver(const std::string& url, std::shared_ptr<const std::string> bytes) {
    Registry& r = registry();
    if (!bytes || bytes->empty()) return false;
    r.loaded[url] = bytes;
    bool used = false;
    for (WebFontFace& f : r.faces) {
        if (f.url != url) continue;
        f.bytes = bytes;
        used = true;
    }
    if (used) r.generation++;
    return used;
}

bool fail(const std::string& url) {
    bool retry = false;
    for (WebFontFace& f : registry().faces) {
        if (f.url != url || f.bytes || f.fallbacks.empty()) continue;
        f.url = f.fallbacks.front();
        f.fallbacks.erase(f.fallbacks.begin());
        retry = true;
    }
    return retry;
}

const WebFontFace* match(int family, int weight, bool italic) {
    return best_face(family, weight, italic, true);
}

int generation() { return registry().generation; }

}  // namespace webfonts