#include <SDL.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <deque>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

#include "core/session_journal.h"
#include "css/animation.h"
#include "css/cascade.h"
#include "css/css.h"
#include "css/fonts.h"
#include "dom/dom.h"
#include "dom/forms.h"
#include "dom/html.h"
#include "layout/layout.h"
#include "net/adblock.h"
#include "net/passwords.h"
#include "net/http.h"
#include "net/profile.h"
#include "net/storage.h"
#include "net/url.h"
#include "ui/canvas.h"
#include "ui/pip.h"
#include "ui/chrome.h"
#include "ui/crash.h"
#include "ui/findbar.h"
#include "ui/images.h"
#include "ui/render.h"
#include "ui/settings.h"
#include "js/js.h"
#include "ext/extensions.h"
#include "media/media.h"

namespace {

const char* kDefaultUrl = "http://info.cern.ch/hypertext/WWW/TheProject.html";
constexpr int kLineScroll = 60;

std::string g_self_name = "minibrowser";

const char* app_title() {
    return private_mode() ? "minibrowser (Incognito)" : "minibrowser";
}

bool launch_incognito_window() {
    char* base = SDL_GetBasePath();
    std::string exe = std::string(base ? base : "") + g_self_name;
    SDL_free(base);
#ifdef _WIN32
    std::string quoted = "\"" + exe + "\"";
    auto pid = _spawnl(_P_NOWAIT, exe.c_str(), quoted.c_str(), "--incognito", (const char*)nullptr);
    if (pid == -1) {
        std::printf("could not open an incognito window: %s\n", exe.c_str());
        return false;
    }
    return true;
#else
    pid_t pid = fork();
    if (pid == 0) {
        execl(exe.c_str(), exe.c_str(), "--incognito", (char*)nullptr);
        _exit(127);
    }
    if (pid < 0) {
        std::printf("could not open an incognito window: %s\n", exe.c_str());
        return false;
    }
    return true;
#endif
}

std::string escape_html(const std::string& text) {
    std::string out;
    for (char c : text) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            default: out += c; break;
        }
    }
    return out;
}

std::string error_page(const std::string& message, const std::string& address) {
    return "<html><head><title>Could not load page</title></head><body>"
           "<h1>Could not load page</h1><p>" + escape_html(message) + "</p>"
           "<p><tt>" + escape_html(address) + "</tt></p></body></html>";
}

int hex_value(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::string url_decode(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '+') {
            out += ' ';
        } else if (s[i] == '%' && i + 2 < s.size() && hex_value(s[i + 1]) >= 0 && hex_value(s[i + 2]) >= 0) {
            out += (char)(hex_value(s[i + 1]) * 16 + hex_value(s[i + 2]));
            i += 2;
        } else {
            out += s[i];
        }
    }
    return out;
}

std::string url_encode(const std::string& s) {
    static const char* const digits = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out += (char)c;
        } else if (c == ' ') {
            out += '+';
        } else {
            out += '%';
            out += digits[c >> 4];
            out += digits[c & 15];
        }
    }
    return out;
}

// The decoded value of ?name=... in a path ("" if absent).
std::string query_param(const std::string& path, const std::string& name) {
    size_t q = path.find('?');
    if (q == std::string::npos) return "";
    std::string query = path.substr(q + 1);
    size_t start = 0;
    while (start <= query.size()) {
        size_t amp = query.find('&', start);
        if (amp == std::string::npos) amp = query.size();
        std::string pair = query.substr(start, amp - start);
        size_t eq = pair.find('=');
        if (url_decode(pair.substr(0, eq)) == name) {
            return eq == std::string::npos ? "" : url_decode(pair.substr(eq + 1));
        }
        start = amp + 1;
    }
    return "";
}

// Google's "unusual traffic" page: https://www.google.com/sorry/index?continue=...
bool is_google_block(const Url& url) {
    const std::string& h = url.host;
    bool google = h == "google.com" || h.rfind("google.", 0) == 0 || h.find(".google.") != std::string::npos;
    return google && url.path.rfind("/sorry/", 0) == 0;
}

bool is_google_search(const Url& url) {
    const std::string& h = url.host;
    bool google = h == "google.com" || h.rfind("google.", 0) == 0 || h.rfind("www.google.", 0) == 0;
    bool search = url.path == "/search" || url.path.rfind("/search?", 0) == 0;
    return google && search && query_param(url.path, "tbm").empty() && query_param(url.path, "udm").empty();
}

// youtube.com and youtu.be links, opened on a privacy front-end (an Invidious instance) whose
// watch pages play the video in a plain <video> element.
bool youtube_redirect(const Url& url, const std::string& frontend, Url& out) {
    static const char* const kHosts[] = {"youtube.com", "www.youtube.com", "m.youtube.com", "music.youtube.com", "youtu.be",
                                         "www.youtube-nocookie.com", "youtube-nocookie.com"};
    bool known = false;
    for (const char* h : kHosts) known = known || url.host == h;
    if (!known || (url.scheme != "http" && url.scheme != "https")) return false;
    std::string route = url.path.substr(0, url.path.find_first_of("?#"));
    std::string query = url.path.substr(route.size());
    std::string extra = query.size() > 1 && query[0] == '?' ? "&" + query.substr(1) : "";
    std::string target;
    if (url.host == "youtu.be") {
        if (route.size() < 2) return false;
        target = "/watch?v=" + route.substr(1) + extra;
    } else if (route.rfind("/shorts/", 0) == 0 || route.rfind("/live/", 0) == 0) {
        std::string id = route.substr(route.find('/', 1) + 1);
        if (id.empty()) return false;
        target = "/watch?v=" + id + extra;
    } else {
        target = url.path;
    }
    std::string err;
    return parse_url("https://" + frontend + target, out, err);
}

// Shown instead of Google's block page, whose reCAPTCHA cannot run here.
std::string blocked_page(const Url& blocked) {
    std::string next = query_param(blocked.path, "continue");
    Url target;
    std::string err;
    bool has_target = !next.empty() && parse_url(next, target, err) &&
                      (target.scheme == "http" || target.scheme == "https");
    std::string query = has_target ? query_param(target.path, "q") : "";

    std::string html =
        "<html><head><title>Google wants a CAPTCHA</title></head>"
        "<body style=\"font-family:arial,sans-serif;max-width:640px;margin:40px auto;padding:0 16px\">"
        "<h2>Google is asking you to prove you are not a robot</h2>"
        "<p>Google thinks the traffic from your network looks automated, so it put a reCAPTCHA in front "
        "of the search. reCAPTCHA only runs inside an iframe of a full browser engine, so it cannot work "
        "in Vasco.</p><ul>";
    if (!query.empty()) {
        html += "<li><p><a href=\"https://html.duckduckgo.com/html/?q=" + escape_html(url_encode(query)) +
                "\">Search for &quot;" + escape_html(query) +
                "&quot; on DuckDuckGo</a> (works without JavaScript)</p></li>";
    }
    if (has_target) {
        std::string address = escape_html(target.to_string());
        html += "<li><p><a href=\"vasco-open:" + address +
                "\">Open it in your default browser</a> and solve the CAPTCHA there</p></li>";
        html += "<li><p><a href=\"" + address +
                "\">Try Google again</a>. The block usually lifts after a few minutes without searches.</p></li>";
    }
    html += "</ul></body></html>";
    return html;
}

std::string collapse_whitespace(const std::string& text) {
    std::string out;
    bool space = false;
    for (char c : text) {
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            space = !out.empty();
        } else {
            if (space) out += ' ';
            out += c;
            space = false;
        }
    }
    return out;
}

Node* editable(const Node* node) {
    return const_cast<Node*>(node);
}

bool is_connected(const Node* node, const Node* root) {
    for (const Node* n = node; n; n = n->parent) {
        if (n == root) return true;
    }
    return false;
}

std::string lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

std::string trim(const std::string& s) {
    size_t start = s.find_first_not_of(" \t\r\n\f");
    if (start == std::string::npos) return "";
    size_t end = s.find_last_not_of(" \t\r\n\f");
    return s.substr(start, end - start + 1);
}

bool has_token(const std::string& list, const std::string& token) {
    std::string l = lower(list);
    size_t i = 0;
    while (i < l.size()) {
        while (i < l.size() && std::isspace((unsigned char)l[i])) i++;
        size_t start = i;
        while (i < l.size() && !std::isspace((unsigned char)l[i])) i++;
        if (l.compare(start, i - start, token) == 0 && i - start == token.size()) return true;
    }
    return false;
}

bool has_module_script(const Node* node) {
    if (node->type == NodeType::Element && node->tag == "script" && lower(trim(node->attr("type"))) == "module") {
        return true;
    }
    for (const auto& child : node->children) {
        if (has_module_script(child.get())) return true;
    }
    return false;
}

bool is_zero_opacity(std::string value) {
    value = lower(trim(value));
    size_t bang = value.find('!');
    if (bang != std::string::npos) value = trim(value.substr(0, bang));
    if (!value.empty() && value.back() == '%') value.pop_back();
    if (value.empty()) return false;
    char* end = nullptr;
    double number = std::strtod(value.c_str(), &end);
    return end && *end == '\0' && number == 0.0;
}

bool strip_zero_opacity(const std::string& style, std::string& out) {
    std::vector<std::string> parts;
    std::string current;
    int depth = 0;
    char quote = 0;
    for (char c : style) {
        if (quote) {
            if (c == quote) quote = 0;
        } else if (c == '"' || c == '\'') {
            quote = c;
        } else if (c == '(') {
            depth++;
        } else if (c == ')' && depth > 0) {
            depth--;
        } else if (c == ';' && depth == 0) {
            parts.push_back(current);
            current.clear();
            continue;
        }
        current += c;
    }
    parts.push_back(current);
    bool removed = false;
    out.clear();
    for (const std::string& part : parts) {
        size_t colon = part.find(':');
        if (colon != std::string::npos && lower(trim(part.substr(0, colon))) == "opacity" &&
            is_zero_opacity(part.substr(colon + 1))) {
            removed = true;
            continue;
        }
        if (trim(part).empty()) continue;
        if (!out.empty()) out += ';';
        out += part;
    }
    return removed;
}

int reveal_script_hidden(Node* node) {
    int revealed = 0;
    if (node->type == NodeType::Element) {
        auto it = node->attrs.find("style");
        if (it != node->attrs.end()) {
            std::string cleaned;
            if (strip_zero_opacity(it->second, cleaned)) {
                it->second = cleaned;
                revealed++;
            }
        }
    }
    for (const auto& child : node->children) revealed += reveal_script_hidden(child.get());
    return revealed;
}

const Node* find_refresh(const Node* node) {
    if (node->type == NodeType::Element) {
        if (node->tag == "template" || node->tag == "noscript") return nullptr;
        if (node->tag == "meta" && lower(node->attr("http-equiv")) == "refresh") return node;
    }
    for (const auto& child : node->children) {
        if (const Node* found = find_refresh(child.get())) return found;
    }
    return nullptr;
}

bool refresh_target(const std::string& content, std::string& target) {
    size_t sep = content.find_first_of(";,");
    double delay = std::atof(content.substr(0, sep).c_str());
    if (delay > 2 || sep == std::string::npos) return false;
    std::string rest = trim(content.substr(sep + 1));
    if (lower(rest.substr(0, 4)) == "url=") rest = trim(rest.substr(4));
    if (!rest.empty() && (rest[0] == '\'' || rest[0] == '"')) {
        char quote = rest[0];
        size_t end = rest.find(quote, 1);
        rest = rest.substr(1, end == std::string::npos ? std::string::npos : end - 1);
    }
    target = trim(rest);
    return !target.empty();
}

std::string absolutize_urls(const std::string& value, const Url& base) {
    std::string low = lower(value);
    std::string out;
    size_t i = 0;
    for (;;) {
        size_t at = low.find("url(", i);
        if (at == std::string::npos) break;
        if (at > 0 && (std::isalnum((unsigned char)low[at - 1]) || low[at - 1] == '-')) {
            out += value.substr(i, at + 4 - i);
            i = at + 4;
            continue;
        }
        size_t open = at + 4;
        while (open < value.size() && std::isspace((unsigned char)value[open])) open++;
        size_t close;
        std::string raw;
        if (open < value.size() && (value[open] == '"' || value[open] == '\'')) {
            size_t end_quote = value.find(value[open], open + 1);
            if (end_quote == std::string::npos) break;
            raw = value.substr(open + 1, end_quote - open - 1);
            close = value.find(')', end_quote);
        } else {
            close = value.find(')', open);
            if (close != std::string::npos) raw = trim(value.substr(open, close - open));
        }
        if (close == std::string::npos) break;
        out += value.substr(i, at - i);
        Url resolved;
        std::string err;
        if (raw.empty() || raw[0] == '#' || lower(raw.substr(0, 5)) == "data:" ||
            !resolve_url(base, raw, resolved, err)) {
            out += value.substr(at, close + 1 - at);
        } else {
            out += "url(\"" + resolved.to_string() + "\")";
        }
        i = close + 1;
    }
    out += value.substr(i);
    return out;
}

void absolutize_sheet(Stylesheet& sheet, const Url& base) {
    auto fix = [&](std::vector<Declaration>& declarations) {
        for (Declaration& d : declarations) {
            if (lower(d.value).find("url(") != std::string::npos) d.value = absolutize_urls(d.value, base);
        }
    };
    for (StyleRule& rule : sheet.rules) fix(rule.declarations);
    for (KeyframesRule& keyframes : sheet.keyframes) {
        for (Keyframe& frame : keyframes.frames) fix(frame.declarations);
    }
    for (FontFaceRule& face : sheet.font_faces) face.src = absolutize_urls(face.src, base);
}

std::string pick_srcset(const std::string& srcset, int viewport_width) {
    struct Candidate {
        std::string url;
        double density = 0;
        double width = 0;
    };
    std::vector<Candidate> list;
    size_t i = 0;
    while (i < srcset.size()) {
        while (i < srcset.size() && (std::isspace((unsigned char)srcset[i]) || srcset[i] == ',')) i++;
        size_t start = i;
        while (i < srcset.size() && !std::isspace((unsigned char)srcset[i])) i++;
        std::string url = srcset.substr(start, i - start);
        bool ended = false;
        while (!url.empty() && url.back() == ',') {
            url.pop_back();
            ended = true;
        }
        Candidate c;
        c.url = url;
        if (!ended) {
            size_t comma = srcset.find(',', i);
            std::string descriptors = srcset.substr(i, comma == std::string::npos ? std::string::npos : comma - i);
            i = comma == std::string::npos ? srcset.size() : comma + 1;
            std::string d = lower(trim(descriptors));
            if (!d.empty()) {
                double v = std::atof(d.c_str());
                if (d.back() == 'x') c.density = v;
                if (d.back() == 'w') c.width = v;
            }
        }
        if (c.density == 0 && c.width == 0) c.density = 1;
        if (!c.url.empty()) list.push_back(c);
    }
    if (list.empty()) return "";

    const Candidate* best = nullptr;
    for (const Candidate& c : list) {
        if (c.width > 0) {
            bool fits = c.width >= viewport_width;
            if (!best || (fits && (best->width < viewport_width || c.width < best->width)) ||
                (!fits && best->width < viewport_width && c.width > best->width)) {
                best = &c;
            }
        } else {
            bool fits = c.density >= 1;
            if (!best || (fits && (best->density < 1 || c.density < best->density)) ||
                (!fits && best->density < 1 && c.density > best->density)) {
                best = &c;
            }
        }
    }
    return best ? best->url : list.front().url;
}

bool supported_image_type(const std::string& type) {
    std::string t = lower(trim(type));
    if (t.empty()) return true;
    for (const char* ok : {"image/png", "image/jpeg", "image/jpg", "image/gif", "image/webp", "image/avif",
                           "image/jxl", "image/svg+xml", "image/bmp", "image/x-icon", "image/vnd.microsoft.icon",
                           "image/tiff", "image/apng"}) {
        if (t == ok) return true;
    }
    return false;
}

std::string hex_color(uint32_t rgb) {
    char buf[8];
    std::snprintf(buf, sizeof(buf), "#%06X", (unsigned)(rgb & 0xFFFFFF));
    return buf;
}

std::string escape_xml(const std::string& text) {
    std::string out;
    for (char c : text) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            default: out += c; break;
        }
    }
    return out;
}

std::string replace_current_color(const std::string& value, const std::string& color) {
    std::string low = lower(value);
    std::string out;
    size_t i = 0;
    for (size_t at; (at = low.find("currentcolor", i)) != std::string::npos; i = at + 12) {
        out += value.substr(i, at - i) + color;
    }
    return out + value.substr(i);
}

// The HTML parser lower-cases names; SVG needs these in camel case.
const std::map<std::string, std::string>& svg_names() {
    static const std::map<std::string, std::string> names = {
        {"viewbox", "viewBox"},
        {"preserveaspectratio", "preserveAspectRatio"},
        {"lineargradient", "linearGradient"},
        {"radialgradient", "radialGradient"},
        {"gradientunits", "gradientUnits"},
        {"gradienttransform", "gradientTransform"},
        {"spreadmethod", "spreadMethod"},
        {"clippath", "clipPath"},
        {"clippathunits", "clipPathUnits"},
        {"textpath", "textPath"},
        {"foreignobject", "foreignObject"},
        {"patternunits", "patternUnits"},
        {"patterntransform", "patternTransform"},
        {"markerwidth", "markerWidth"},
        {"markerheight", "markerHeight"},
        {"refx", "refX"},
        {"refy", "refY"},
    };
    return names;
}

std::string svg_name(const std::string& name) {
    auto it = svg_names().find(name);
    return it == svg_names().end() ? name : it->second;
}

const Node* find_by_id(const Node* node, const std::string& id) {
    if (node->type == NodeType::Element && node->attr("id") == id) return node;
    for (const auto& child : node->children) {
        if (const Node* found = find_by_id(child.get(), id)) return found;
    }
    return nullptr;
}

constexpr int kStylesheetBudget = 30;
constexpr int kMaxImportDepth = 3;
constexpr int kMaxRefreshHops = 3;

Url about_url(const std::string& name) {
    Url url;
    url.scheme = "about";
    url.host.clear();
    url.port = 0;
    url.path = name;
    return url;
}

// What the address bar treats as an address; anything else is searched for. "?text" always searches.
bool looks_like_address(const std::string& typed) {
    std::string t = trim(typed);
    if (t.empty() || t[0] == '?') return false;
    if (t.find("://") != std::string::npos || lower(t.substr(0, 6)) == "about:") return true;
    if (t.find_first_of(" \t") != std::string::npos) return false;
    std::string host = lower(t.substr(0, t.find_first_of("/?#")));
    if (host.rfind("localhost", 0) == 0) return true;
    size_t dot = host.find('.');
    return dot != std::string::npos && dot > 0 && dot + 1 < host.size();
}

// The page is laid out in CSS pixels; zoom scales it to screen pixels when it is drawn.
DisplayList scale_list(const DisplayList& in, int zoom) {
    double z = zoom / 100.0;
    auto at = [z](int v) { return (int)std::lround(v * z); };
    auto span = [&](int start, int size) { return size > 0 ? std::max(1, at(start + size) - at(start)) : 0; };
    auto scale_clip = [&](auto& item) {
        if (item.clip_w < 0) return;
        item.clip_x = at(item.clip_x);
        item.clip_y = at(item.clip_y);
        item.clip_w = at(item.clip_w);
        item.clip_h = at(item.clip_h);
    };

    DisplayList out;
    out.background = in.background;
    out.height = at(in.height);
    out.rects.reserve(in.rects.size());
    for (RectCmd r : in.rects) {
        int w = span(r.x, r.w);
        int h = span(r.y, r.h);
        r.x = at(r.x);
        r.y = at(r.y);
        r.w = w;
        r.h = h;
        if (r.image >= 0) {
            int tw = span(r.tile_x, r.tile_w);
            int th = span(r.tile_y, r.tile_h);
            r.tile_x = at(r.tile_x);
            r.tile_y = at(r.tile_y);
            r.tile_w = tw;
            r.tile_h = th;
        }
        for (int i = 0; i < 4; i++) {
            r.rx[i] = at(r.rx[i]);
            r.ry[i] = at(r.ry[i]);
            if (r.ring[i] > 0) r.ring[i] = std::max(1, at(r.ring[i]));
        }
        r.shadow_dx = at(r.shadow_dx);
        r.shadow_dy = at(r.shadow_dy);
        r.blur = at(r.blur);
        r.spread = at(r.spread);
        scale_clip(r);
        out.rects.push_back(r);
    }
    out.texts.reserve(in.texts.size());
    for (const TextRun& t : in.texts) {
        TextRun run = t;
        run.x = at(t.x);
        run.y = at(t.y);
        run.w = at(t.w);
        run.h = at(t.h);
        run.font.px = std::max(1, at(t.font.px));
        scale_clip(run);
        out.texts.push_back(std::move(run));
    }
    for (WidgetBox b : in.widgets) {
        b.x = at(b.x);
        b.y = at(b.y);
        b.w = at(b.w);
        b.h = at(b.h);
        scale_clip(b);
        out.widgets.push_back(b);
    }
    return out;
}

const char* const kPageStyle =
    "<style>body{font-family:arial,sans-serif;max-width:760px;margin:32px auto;padding:0 16px;color:#202124}"
    "h1{font-size:28px}h2{font-size:18px;margin-top:28px}.row{margin:10px 0}.muted{color:#5f6368}"
    ".notice{background:#e6f4ea;padding:8px 12px}td{padding:4px 24px 4px 0}"
    "@media (prefers-color-scheme: dark){body{background:#202124;color:#e8eaed}a{color:#8ab4f8}"
    ".muted{color:#9aa0a6}.notice{background:#1e3a2a}}</style>";
const char* const kDot = " \xC2\xB7 ";

std::string checked_attr(bool on) { return on ? " checked" : ""; }
std::string selected_attr(bool on) { return on ? " selected" : ""; }

std::string plural(size_t n, const char* one, const char* many) {
    return std::to_string(n) + " " + (n == 1 ? one : many);
}

std::string settings_page(const Settings& s, const std::string& notice) {
    std::string html = std::string("<html><head><title>Settings</title>") + kPageStyle + "</head><body><h1>Settings</h1>";
    if (!notice.empty()) html += "<p class=\"notice\">" + escape_html(notice) + "</p>";
    html += "<form action=\"about:settings\" method=\"get\">"
            "<h2>Home page</h2><div class=\"row\">Opened at startup and by the home button<br>"
            "<input type=\"text\" name=\"home\" size=\"60\" value=\"" + escape_html(s.home_page) + "\"></div>"
            "<div class=\"row\"><input type=\"checkbox\" name=\"home_button\" value=\"1\"" + checked_attr(s.show_home_button) +
            "> Show the home button</div>"
            "<h2>Search engine</h2><div class=\"row\">Used for searches typed in the address bar<br><select name=\"search\">";
    for (const SearchEngine& engine : search_engines()) {
        html += "<option value=\"" + engine.id + "\"" + selected_attr(engine.id == s.search_engine) + ">" +
                escape_html(engine.name) + "</option>";
    }
    html += "</select></div><div class=\"row\"><input type=\"checkbox\" name=\"redirect_google\" value=\"1\"" +
            checked_attr(s.redirect_google) +
            "> Send Google searches to this search engine (Google blocks Vasco with a CAPTCHA)</div>"
            "<h2>Video</h2><div class=\"row\"><input type=\"checkbox\" name=\"redirect_youtube\" value=\"1\"" +
            checked_attr(s.redirect_youtube) +
            "> Open YouTube links on a privacy front-end (Invidious), which plays videos in a plain video player"
            "<br>Front-end address <input type=\"text\" name=\"youtube_frontend\" size=\"30\" value=\"" +
            escape_html(s.youtube_frontend) +
            "\"> <span class=\"muted\">(any Invidious instance, such as yewtu.be)</span></div>"
            "<h2>Ads and trackers</h2><div class=\"row\"><input type=\"checkbox\" name=\"block_ads\" value=\"1\"" +
            checked_attr(s.block_ads) + "> Block ads and trackers <span class=\"muted\">(" +
            std::to_string(adblock_rule_count()) + " rules, " + std::to_string(adblock_blocked_count()) +
            " requests blocked since Vasco started)</span><br><span class=\"muted\">For more rules, save an "
            "EasyList file as " + escape_html(profile_path("adblock.txt")) + " and restart Vasco.</span></div>"
            "<h2>Appearance</h2><div class=\"row\">Default zoom<br><select name=\"zoom\">";
    for (int level : zoom_levels()) {
        html += "<option value=\"" + std::to_string(level) + "\"" + selected_attr(level == s.default_zoom) + ">" +
                std::to_string(level) + "%</option>";
    }
    html += "</select></div><div class=\"row\"><input type=\"checkbox\" name=\"link_preview\" value=\"1\"" +
            checked_attr(s.show_link_preview) + "> Show a link's address at the bottom of the window</div>"
            "<div class=\"row\"><input type=\"checkbox\" name=\"dark_ui\" value=\"1\"" + checked_attr(s.dark_ui) +
            "> Dark theme for the toolbar, menus and Vasco's own pages <span class=\"muted\">(sites with a dark "
            "theme of their own switch to it too)</span></div>"
            "<div class=\"row\"><input type=\"checkbox\" name=\"force_dark_pages\" value=\"1\"" +
            checked_attr(s.force_dark_pages) + "> Show every web page in dark colors</div>"
            "<h2>On startup</h2><div class=\"row\"><input type=\"checkbox\" name=\"restore_session\" value=\"1\"" +
            checked_attr(s.restore_session) + "> Reopen the tabs from last time</div>"
            "<h2>Passwords</h2><div class=\"row\"><input type=\"checkbox\" name=\"offer_passwords\" value=\"1\"" +
            checked_attr(s.offer_passwords) + "> Offer to save passwords <a href=\"about:passwords\">Saved passwords</a></div>"
            "<div class=\"row\"><button type=\"submit\" name=\"save\" value=\"1\">Save settings</button></div></form>"
            "<h2>Privacy</h2>"
            "<div class=\"row\"><a href=\"about:settings?clear_history=1\">Clear browsing history</a> <span class=\"muted\">(" +
            plural(s.history.size(), "page", "pages") + ")</span></div>"
            "<div class=\"row\"><a href=\"about:settings?clear_cookies=1\">Clear cookies and site data</a> <span class=\"muted\">(signs you out of sites)</span></div>"
            "<div class=\"row\"><a href=\"about:settings?clear_zoom=1\">Reset zoom on all sites</a> <span class=\"muted\">(" +
            plural(s.site_zoom.size(), "site", "sites") + ")</span></div>"
            "<h2>More</h2><div class=\"row\"><a href=\"about:bookmarks\">Bookmarks</a>" + kDot +
            "<a href=\"about:history\">History</a>" + kDot + "<a href=\"about:vasco\">About Vasco</a></div></body></html>";
    return html;
}

std::string history_page(const Settings& s) {
    std::string html = std::string("<html><head><title>History</title>") + kPageStyle + "</head><body><h1>History</h1>";
    if (s.history.empty()) {
        html += "<p class=\"muted\">Pages you visit will show up here.</p>";
    } else {
        html += "<p><a href=\"about:history?clear=1\">Clear browsing history</a></p>";
    }
    std::string last_day;
    int shown = 0;
    for (auto it = s.history.rbegin(); it != s.history.rend() && shown < 500; ++it, ++shown) {
        std::time_t when = (std::time_t)it->time;
        std::tm local = *std::localtime(&when);
        char day[64];
        char clock[16];
        std::strftime(day, sizeof(day), "%A, %d %B %Y", &local);
        std::strftime(clock, sizeof(clock), "%H:%M", &local);
        if (last_day != day) {
            html += "<h2>" + std::string(day) + "</h2>";
            last_day = day;
        }
        std::string title = it->title.empty() ? it->url : it->title;
        html += "<div class=\"row\"><span class=\"muted\">" + std::string(clock) + "</span>  <a href=\"" +
                escape_html(it->url) + "\">" + escape_html(title) + "</a>  <a class=\"muted\" href=\"about:history?remove=" +
                url_encode(it->url) + "\">remove</a></div>";
    }
    html += "</body></html>";
    return html;
}

std::string bookmarks_page(const Settings& s) {
    std::string html = std::string("<html><head><title>Bookmarks</title>") + kPageStyle + "</head><body><h1>Bookmarks</h1>";
    if (s.bookmarks.empty()) {
        html += "<p class=\"muted\">No bookmarks yet. Press Ctrl+D, or click the heart in the address bar, to bookmark a page.</p>";
    }
    for (const Bookmark& b : s.bookmarks) {
        std::string title = b.title.empty() ? b.url : b.title;
        html += "<div class=\"row\"><a href=\"" + escape_html(b.url) + "\">" + escape_html(title) +
                "</a><br><span class=\"muted\">" + escape_html(b.url) + "</span>  <a class=\"muted\" href=\"about:bookmarks?remove=" +
                url_encode(b.url) + "\">remove</a></div>";
    }
    html += "</body></html>";
    return html;
}

std::string about_page() {
    static const char* const keys[][2] = {
        {"Ctrl +  /  Ctrl -", "Zoom in / out (also Ctrl + mouse wheel)"},
        {"Ctrl 0", "Reset zoom"},
        {"Ctrl F,  F3,  Shift F3", "Find on page, next match, previous match"},
        {"Ctrl L,  Alt D,  F6", "Go to the address bar"},
        {"Alt Left  /  Alt Right", "Back / forward"},
        {"Alt Home", "Home page"},
        {"F5,  Ctrl R", "Reload"},
        {"Ctrl D", "Bookmark this page"},
        {"Ctrl Shift O", "Bookmarks"},
        {"Ctrl H", "History"},
        {"Ctrl U", "View page source"},
        {"F11", "Full screen"},
        {"F12,  Ctrl Shift I", "DevTools: the page's console, errors and element tree"},
        {"F9", "Reader view: just the article, in a clean layout"},
        {"Ctrl J", "Downloads"},
        {"Alt F,  Alt E", "Open the menu"},
        {"Ctrl Shift Delete", "Clear browsing data"},
    };
    std::string html = std::string("<html><head><title>About Vasco</title>") + kPageStyle +
                       "</head><body><h1>Vasco</h1>"
                       "<p>A web browser built from scratch in C++17, for learning. It uses SDL2, SDL2_ttf, "
                       "SDL2_image, OpenSSL, QuickJS-ng and zlib.</p>"
                       "<p><a href=\"about:settings\">Settings</a>" + kDot + "<a href=\"about:bookmarks\">Bookmarks</a>" + kDot +
                       "<a href=\"about:history\">History</a></p><h2>Keyboard shortcuts</h2><table>";
    for (const auto& key : keys) {
        html += std::string("<tr><td><b>") + key[0] + "</b></td><td>" + key[1] + "</td></tr>";
    }
    html += "</table></body></html>";
    return html;
}

struct FetchJob {
    Url url;
    bool post = false;
    std::string body;
    Url referer;
    bool revalidate = false;
    HttpProgress progress;
    std::atomic<bool> done{false};
    bool ok = false;
    HttpResponse response;
    Url final_url;
    std::string err;
};

Uint32 g_wake_event = (Uint32)-1;

void start_fetch(const std::shared_ptr<FetchJob>& job) {
    std::thread([job] {
        http_set_thread_progress(&job->progress);
        http_set_thread_revalidate(job->revalidate);
        http_set_thread_navigation(true);
        if (job->post) {
            job->ok = http_post(job->url, job->body, "application/x-www-form-urlencoded", job->referer,
                                job->response, job->final_url, job->err);
        } else {
            job->ok = http_get(job->url, job->response, job->final_url, job->err);
        }
        http_set_thread_progress(nullptr);
        job->done = true;
        if (g_wake_event != (Uint32)-1) {
            SDL_Event e{};
            e.type = g_wake_event;
            SDL_PushEvent(&e);
        }
    }).detach();
}

std::string format_bytes(long long n) {
    char buf[32];
    if (n >= 1024LL * 1024) {
        std::snprintf(buf, sizeof(buf), "%.1f MB", n / 1048576.0);
    } else if (n >= 1024) {
        std::snprintf(buf, sizeof(buf), "%lld KB", n / 1024);
    } else {
        std::snprintf(buf, sizeof(buf), "%lld bytes", n);
    }
    return buf;
}


// ---- iframes: each one is a document of its own, fetched and parsed on a thread, then styled,
// laid out at the size of its box and drawn inside it. Frames run no script.

struct FrameJob {
    std::mutex m;
    bool done = false;
    bool ok = false;
    std::string error;
    Url url;
    std::unique_ptr<Node> doc;
    std::vector<Stylesheet> sheets;
};

void frame_sheet(const std::string& css, const Url& base, const std::string& media, std::vector<Stylesheet>& out,
                 int& budget, int depth) {
    Stylesheet sheet = parse_stylesheet(css);
    for (const CssImport& import : sheet.imports) {
        if (depth >= 2 || budget <= 0) break;
        Url url;
        Url final_url;
        std::string err;
        HttpResponse r;
        if (!resolve_url(base, import.url, url, err) || adblock_blocks(url)) continue;
        budget--;
        if (http_get(url, r, final_url, err) && r.status < 400) frame_sheet(r.body, final_url, import.media, out, budget, depth + 1);
    }
    if (!trim(media).empty()) {
        for (StyleRule& rule : sheet.rules) rule.media.insert(rule.media.begin(), media);
    }
    absolutize_sheet(sheet, base);
    out.push_back(std::move(sheet));
}

void frame_sheets(const Node* node, const Url& base, std::vector<Stylesheet>& out, int& budget) {
    if (node->type == NodeType::Element) {
        if (node->tag == "template" || node->tag == "noscript" || node->tag == "script") return;
        std::string media = node->attr("media");
        if (node->tag == "style") {
            frame_sheet(text_content(node), base, media, out, budget, 0);
            return;
        }
        const std::string& href = node->attr("href");
        if (node->tag == "link" && has_token(node->attr("rel"), "stylesheet") && !href.empty() && budget > 0) {
            Url url;
            Url final_url;
            std::string err;
            HttpResponse r;
            if (resolve_url(base, href, url, err) && !adblock_blocks(url)) {
                budget--;
                if (http_get(url, r, final_url, err) && r.status < 400) frame_sheet(r.body, final_url, media, out, budget, 0);
            }
        }
    }
    for (const auto& child : node->children) frame_sheets(child.get(), base, out, budget);
}

// X-Frame-Options and CSP frame-ancestors: pages that ask not to be framed are not shown.
bool frame_allowed(const HttpResponse& r, const Url& page, const Url& top) {
    bool same = page.scheme == top.scheme && page.host == top.host && page.port == top.port;
    auto xfo = r.headers.find("x-frame-options");
    if (xfo != r.headers.end()) {
        std::string v = lower(trim(xfo->second));
        if (v == "deny") return false;
        if (v == "sameorigin" && !same) return false;
    }
    auto csp = r.headers.find("content-security-policy");
    if (csp != r.headers.end()) {
        std::string v = lower(csp->second);
        size_t at = v.find("frame-ancestors");
        if (at != std::string::npos) {
            std::string list = v.substr(at + 15, v.find(';', at) == std::string::npos ? std::string::npos : v.find(';', at) - at - 15);
            if (list.find("'none'") != std::string::npos) return false;
            if (list.find('*') == std::string::npos && list.find(top.host) == std::string::npos &&
                !(same && list.find("'self'") != std::string::npos)) {
                return false;
            }
        }
    }
    return true;
}

void start_frame_job(std::shared_ptr<FrameJob> job, Url url, std::string srcdoc, bool has_srcdoc, Url top) {
    std::thread([job, url, srcdoc, has_srcdoc, top] {
        std::string html;
        Url final_url = url;
        bool ok = false;
        std::string error;
        if (has_srcdoc) {
            html = srcdoc;
            final_url = top;
            ok = true;
        } else if (adblock_blocks(url)) {
            error = "blocked";
        } else {
            HttpResponse r;
            if (!http_get(url, r, final_url, error)) {
            } else if (r.status >= 400) {
                error = "HTTP " + std::to_string(r.status);
            } else if (!frame_allowed(r, final_url, top)) {
                error = "the page does not allow framing";
            } else {
                auto type = r.headers.find("content-type");
                std::string t = type == r.headers.end() ? "" : lower(type->second);
                if (!t.empty() && t.find("html") == std::string::npos && t.find("xml") == std::string::npos &&
                    t.find("text/plain") == std::string::npos) {
                    error = "not a web page (" + t + ")";
                } else {
                    html = std::move(r.body);
                    ok = true;
                }
            }
        }
        std::unique_ptr<Node> doc;
        std::vector<Stylesheet> sheets;
        if (ok) {
            doc = parse_html(html);
            int budget = 12;
            if (doc) frame_sheets(doc.get(), final_url, sheets, budget);
        }
        {
            std::lock_guard<std::mutex> lock(job->m);
            job->ok = ok && doc;
            job->error = error;
            job->url = final_url;
            job->doc = std::move(doc);
            job->sheets = std::move(sheets);
            job->done = true;
        }
        if (g_wake_event != (Uint32)-1) {
            SDL_Event e{};
            e.type = g_wake_event;
            SDL_PushEvent(&e);
        }
    }).detach();
}

// ---- Dark theme.

bool g_dark_ui = false;

// The light colors used by the popup menus and the status bubble, and their dark versions.
uint32_t ui_color(uint32_t light) {
    if (!g_dark_ui) return light;
    switch (light) {
        case 0xFFFFFF: return 0x292A2D;
        case 0xCFCFCF: return 0x101114;
        case 0xB4B4B4: return 0x5F6368;
        case 0xE0E0E0: return 0x4A4B50;
        case 0xD2E3FC: return 0x394457;
        case 0xEDEDED: return 0x3C3D41;
        case 0xE8F0FE: return 0x33405A;
        case 0x1A1A1A: return 0xE8EAED;
        case 0xA8A8A8: return 0x7A7C80;
        case 0xB0B0B0: return 0x6A6C70;
        case 0xF1F3F4: return 0x35363A;
        case 0xC8C8C8: return 0x5F6368;
        case 0x3C4043: return 0xE8EAED;
        default: return light;
    }
}

// Forced dark pages: keeps a color's hue but moves its lightness, light backgrounds to dark and
// dark text to light. Colors that are already right (dark backgrounds, light text) barely move.
uint32_t dark_variant(uint32_t rgb, bool text) {
    float r = ((rgb >> 16) & 255) / 255.0f, g = ((rgb >> 8) & 255) / 255.0f, b = (rgb & 255) / 255.0f;
    float mx = std::max(r, std::max(g, b)), mn = std::min(r, std::min(g, b));
    float l = (mx + mn) / 2, d = mx - mn, h = 0, s = 0;
    if (d > 0) {
        s = l > 0.5f ? d / (2 - mx - mn) : d / (mx + mn);
        if (mx == r) h = (g - b) / d + (g < b ? 6 : 0);
        else if (mx == g) h = (b - r) / d + 2;
        else h = (r - g) / d + 4;
        h /= 6;
    }
    float edge = std::min(l, 1 - l);
    float nl = text ? 0.92f - edge * 0.8f : 0.08f + edge * 0.8f;
    if (!text) s *= 0.85f;
    auto channel = [](float p, float q, float t) {
        if (t < 0) t += 1;
        if (t > 1) t -= 1;
        if (t < 1.0f / 6) return p + (q - p) * 6 * t;
        if (t < 0.5f) return q;
        if (t < 2.0f / 3) return p + (q - p) * (2.0f / 3 - t) * 6;
        return p;
    };
    float out[3];
    for (int step = 0; step < 12; step++) {
        float q = nl < 0.5f ? nl * (1 + s) : nl + s - nl * s;
        float p = 2 * nl - q;
        out[0] = channel(p, q, h + 1.0f / 3);
        out[1] = channel(p, q, h);
        out[2] = channel(p, q, h - 1.0f / 3);
        // Saturated blues and reds look darker than their lightness says: brighten text until it reads.
        float luma = 0.2126f * out[0] + 0.7152f * out[1] + 0.0722f * out[2];
        if (!text || luma >= 0.55f || nl >= 0.95f) break;
        nl = std::min(0.95f, nl + 0.05f);
    }
    auto byte = [](float v) { return (uint32_t)std::lround(std::max(0.0f, std::min(1.0f, v)) * 255); };
    return (byte(out[0]) << 16) | (byte(out[1]) << 8) | byte(out[2]);
}

void darken_page(DisplayList& dl) {
    dl.background = dark_variant(dl.background, false);
    for (RectCmd& r : dl.rects) {
        if (r.marker || r.image >= 0 || r.video >= 0) continue;
        r.color = dark_variant(r.color, false);
        for (uint32_t& c : r.ring_color) c = dark_variant(c, false);
        if (r.gradient) {
            auto g = std::make_shared<Gradient>(*r.gradient);
            for (GradientStop& stop : g->stops) stop.rgb = dark_variant(stop.rgb, false);
            g->key += "#dark";
            r.gradient = g;
        }
    }
    for (TextRun& t : dl.texts) {
        t.color = dark_variant(t.color, true);
        if (t.has_background) t.background = dark_variant(t.background, false);
    }
}

// ---- Downloads.

struct DownloadEntry {
    std::string path;
    std::string url;
    long long size = 0;
    long long time = 0;
};

bool file_exists(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    return (bool)f;
}

std::string join_path(const std::string& dir, const std::string& name) {
#ifdef _WIN32
    return dir + "\\" + name;
#else
    return dir + "/" + name;
#endif
}

std::string downloads_dir() {
#ifdef _WIN32
    const char* home = std::getenv("USERPROFILE");
#else
    const char* home = std::getenv("HOME");
#endif
    if (!home || !*home) return profile_dir();
    std::string dir = join_path(home, "Downloads");
    make_dir(dir);
    return dir;
}

std::string header_of(const HttpResponse& r, const char* name) {
    auto it = r.headers.find(name);
    return it == r.headers.end() ? "" : it->second;
}

std::string mime_type(const HttpResponse& r) {
    std::string type = lower(trim(header_of(r, "content-type")));
    return trim(type.substr(0, type.find(';')));
}

// Files Vasco cannot show as a page: archives, programs, PDFs and anything the server marks as
// an attachment. Images, audio and video are shown instead, on a page of their own.
bool should_download(const HttpResponse& r) {
    if (lower(header_of(r, "content-disposition")).find("attachment") != std::string::npos) return true;
    std::string type = mime_type(r);
    if (type.empty() || type.rfind("text/", 0) == 0 || type.rfind("image/", 0) == 0 ||
        type.rfind("video/", 0) == 0 || type.rfind("audio/", 0) == 0) {
        return false;
    }
    for (const char* shown : {"html", "xml", "json", "javascript", "ecmascript", "mpegurl", "dash+xml"}) {
        if (type.find(shown) != std::string::npos) return false;
    }
    return true;
}

// "image", "video" or "audio" when the response is a bare media file, else "".
std::string media_kind(const HttpResponse& r) {
    std::string type = mime_type(r);
    for (const char* kind : {"image", "video", "audio"}) {
        if (type.rfind(std::string(kind) + "/", 0) == 0) return kind;
    }
    return "";
}

std::string media_document(const std::string& kind, const Url& url) {
    std::string src = escape_html(url.to_string());
    std::string name = url.path.substr(0, url.path.find_first_of("?#"));
    name = url_decode(name.substr(name.find_last_of('/') + 1));
    std::string html = "<html><head><title>" + escape_html(name.empty() ? url.host : name) +
                       "</title><style>body{margin:0;background:#0e0e0e;text-align:center}"
                       "img,video{max-width:100%;margin-top:8px}audio{margin-top:40px;width:80%}</style></head><body>";
    if (kind == "image") html += "<img src=\"" + src + "\" alt=\"\">";
    else if (kind == "video") html += "<video src=\"" + src + "\" controls autoplay></video>";
    else html += "<audio src=\"" + src + "\" controls autoplay></audio>";
    return html + "</body></html>";
}

std::string download_name(const HttpResponse& r, const Url& url) {
    std::string name;
    std::string disposition = header_of(r, "content-disposition");
    std::string low = lower(disposition);
    size_t at = low.find("filename*=");
    if (at != std::string::npos) {
        name = disposition.substr(at + 10);
        name = name.substr(0, name.find(';'));
        size_t quote = name.find("''");
        if (quote != std::string::npos) name = name.substr(quote + 2);
        name = url_decode(trim(name));
    } else if ((at = low.find("filename=")) != std::string::npos) {
        name = trim(disposition.substr(at + 9));
        if (!name.empty() && name[0] == '"') {
            name = name.substr(1, name.find('"', 1) - 1);
        } else {
            name = trim(name.substr(0, name.find(';')));
        }
    }
    if (name.empty()) {
        std::string path = url.path.substr(0, url.path.find_first_of("?#"));
        name = url_decode(path.substr(path.find_last_of('/') + 1));
    }
    std::string clean;
    for (char c : name) {
        unsigned char u = (unsigned char)c;
        clean += (u < 32 || std::string("\\/:*?\"<>|").find(c) != std::string::npos) ? '_' : c;
    }
    while (!clean.empty() && (clean.back() == '.' || clean.back() == ' ')) clean.pop_back();
    while (!clean.empty() && (clean[0] == '.' || clean[0] == ' ')) clean.erase(0, 1);
    if (clean.size() > 150) clean = clean.substr(clean.size() - 150);
    return clean.empty() ? "download" : clean;
}

// "name.zip", or "name (1).zip" and so on when that file is already there.
std::string unique_path(const std::string& dir, const std::string& name) {
    std::string path = join_path(dir, name);
    size_t dot = name.find_last_of('.');
    if (dot == 0 || dot == std::string::npos) dot = name.size();
    for (int i = 1; file_exists(path) && i < 1000; i++) {
        path = join_path(dir, name.substr(0, dot) + " (" + std::to_string(i) + ")" + name.substr(dot));
    }
    return path;
}

// Opens a file with its usual program, or shows it in the file manager.
void open_path(const std::string& path, bool reveal) {
#ifdef _WIN32
    std::string arg = reveal ? "/select,\"" + path + "\"" : "\"" + path + "\"";
    _spawnlp(_P_NOWAIT, "explorer.exe", "explorer.exe", arg.c_str(), (const char*)nullptr);
#else
    std::string target = reveal ? path.substr(0, path.find_last_of('/')) : path;
    pid_t pid = fork();
    if (pid == 0) {
        execlp("xdg-open", "xdg-open", target.c_str(), (char*)nullptr);
        _exit(127);
    }
#endif
}

// A tab that is not shown keeps just enough to come back: its address, history, scroll and the page HTML.
struct TabState {
    Url current;
    std::vector<Url> history;
    std::vector<Url> forward_history;
    std::string page_source;
    std::string title;
    int scroll = 0;
    bool has_page = false;
    bool trusted = false;
    Url pending;
    bool has_pending = false;
    bool pending_push = false;
};

struct FontJobs {
    std::mutex mutex;
    std::vector<std::pair<std::string, std::shared_ptr<const std::string>>> done;
    int running = 0;
};

struct Browser : LayoutBridge {
    Renderer renderer;
    Chrome chrome;
    std::unique_ptr<Node> document;
    DisplayList display_list;
    Url current;
    std::vector<Url> history;
    bool has_page = false;
    int scroll = 0;
    bool needs_paint = true;
    const Node* focused_control = nullptr;
    std::vector<Stylesheet> stylesheets;
    std::map<std::string, std::string> css_cache;
    StyleMap styles;
    int styled_width = -1;
    std::vector<const Node*> pending_restyle;
    bool pending_restyle_all = false;
    int styled_height = -1;
    bool has_refresh = false;
    Url refresh_url;
    std::string page_title;
    ExtensionManager extensions;
    std::vector<std::string> injected_css;
    bool has_extension_navigation = false;
    Url extension_navigation;
    int navigation_depth = 0;
    struct Navigation {
        std::shared_ptr<FetchJob> job;
        Url url;
        bool push_history = false;
        int hop = 0;
        bool fallback = false;
    } nav;
    ImageStore images;
    ImageMap image_map;
    bool images_dirty = true;
    Animator animator;
    MediaManager media;
    int mouse_x = -1;
    int mouse_y = -1;
    int favicon = -2;
    bool favicon_shown = false;
    bool https_fallback = false;
    bool trusted_page = false;    
    JsEngine js;
    Settings settings;
    int zoom = 100;
    int layout_generation = 0;
    std::unordered_map<const Node*, LayoutBox> js_boxes;
    int js_boxes_generation = -1;
    bool layout_settled = false;
    bool flushing_for_js = false;
    uint32_t js_flush_window = 0;
    double js_flush_spent = 0;
    int scroll_reported = 0;
    std::deque<std::pair<std::string, std::string>> console_entries;
    int console_dropped = 0;
    std::string devtools_html;
    // iframes, by their element. See FrameJob.
    struct Frame {
        std::string key;
        std::shared_ptr<FrameJob> job;
        Url url;
        std::unique_ptr<Node> doc;
        std::vector<Stylesheet> sheets;
        StyleMap styles;
        ImageMap images;
        DisplayList dl;
        int styled_w = -1, styled_h = -1;
        int scroll = 0;
        int x = 0, y = 0, w = 0, h = 0;
        bool fixed = false;
        bool shown = false;
    };
    std::unordered_map<const Node*, Frame> frames;
    int iframe_placeholder = -1;
    PasswordStore passwords;
    SavedLogin pending_login;
    SavedLogin login_offer;
    bool has_pending_login = false;
    bool autofilled = false;
    std::string reader_html;
    // <canvas>: what was last handed to the image store, and images made with new Image().
    std::unordered_map<const Node*, std::pair<int, uint64_t>> canvas_uploads;
    std::unordered_map<const Node*, int> loose_images;
    std::vector<DownloadEntry> downloads;
    std::string notice;
    Uint32 notice_until = 0;
    std::string session_written;
    DisplayList zoomed_list;
    int zoomed_generation = -1;
    int zoomed_zoom = -1;
    std::vector<Url> forward_history;
    std::string page_source;
    std::string hovered_link;
    const Node* hover_node = nullptr;
    const Node* active_node = nullptr;
    const Node* styled_hover = nullptr;
    const Node* styled_active = nullptr;
    const Node* styled_focus = nullptr;
    bool dynamic_rules = false;
    DynamicSelectors dynamic_selectors;
    StyleResolver style_resolver;
    std::shared_ptr<FontJobs> font_jobs = std::make_shared<FontJobs>();
    std::unordered_set<std::string> fonts_requested;

    struct TextPos {
        int run = -1;
        size_t offset = 0;
        bool inside = false;
    };
    struct PagePoint {
        int x = 0, y = 0;
    };
    PagePoint sel_anchor, sel_focus;
    bool selecting = false;
    bool has_selection = false;
    bool select_everything = false;

    enum class PopupAction {
        None, OpenLinkTab, CopyLink, Copy, SearchSelection, OpenImageTab, CopyImage,
        Back, Forward, Reload, SelectAll, ViewSource, Paste, ChooseOption, SavePassword, NeverPassword,
        PictureInPicture
    };
    struct PopupItem {
        std::string label;
        PopupAction action = PopupAction::None;
        std::string arg;
        bool enabled = true;
        bool checked = false;
    };
    struct Popup {
        bool open = false;
        bool is_select = false;
        const Node* node = nullptr;
        int x = 0, y = 0, w = 0;
        int first = 0;
        int visible = 0;
        int hover = -1;
        std::vector<PopupItem> items;
    };
    Popup popup;
    PipWindow pip;
    static constexpr int kPopupRow = 28;
    ScrollOffsets box_scroll;
    std::vector<TabState> tabs = std::vector<TabState>(1);
    int active_tab = 0;
    std::vector<TabState> closed_tabs;
    FindBar find_bar;
    struct FindMatch {
        std::vector<Rect> boxes;
    };
    std::vector<FindMatch> find_matches;
    int find_current = -1;

    bool fetch_css(const Url& url, std::string& css, int& budget) {
        std::string key = url.to_string();
        auto it = css_cache.find(key);
        if (it != css_cache.end()) {
            css = it->second;
            return true;
        }
        if (budget <= 0) return false;
        budget--;

        HttpResponse response;
        Url final_url;
        std::string err;
        if (!extensions.fetch(url, response, final_url, err) || response.status >= 400) {
            std::printf("css: %s failed: %s\n", key.c_str(),
                        err.empty() ? std::to_string(response.status).c_str() : err.c_str());
            return false;
        }
        std::printf("css: %s (%zu bytes)\n", key.c_str(), response.body.size());
        css_cache[key] = response.body;
        css = response.body;
        return true;
    }

    void add_sheet(const std::string& css, const Url& base, std::vector<std::string> media,
                   int depth, int& budget, const Node* scope = nullptr) {
        Stylesheet sheet = parse_stylesheet(css);
        sheet.scope = scope;
        sheet.scope_host = scope ? scope->parent : nullptr;
        for (const CssImport& import : sheet.imports) {
            if (depth >= kMaxImportDepth) break;
            Url url;
            std::string err;
            std::string text;
            if (!resolve_url(base, import.url, url, err) || !fetch_css(url, text, budget)) continue;
            std::vector<std::string> nested = media;
            if (!trim(import.media).empty()) nested.push_back(import.media);
            add_sheet(text, url, nested, depth + 1, budget, scope);
        }
        for (StyleRule& rule : sheet.rules) {
            rule.media.insert(rule.media.begin(), media.begin(), media.end());
        }
        absolutize_sheet(sheet, base);
        stylesheets.push_back(std::move(sheet));
    }

    void collect_stylesheets(const Node* node, int& budget, const Node* scope = nullptr) {
        if (node->type == NodeType::Element) {
            if (node->tag == "template" || node->tag == "noscript") return;
            if (node->tag == "vasco-shadow-root") scope = node;
            std::vector<std::string> media;
            std::string media_attr = trim(node->attr("media"));
            if (!media_attr.empty()) media.push_back(media_attr);

            if (node->tag == "style") {
                std::string type = lower(trim(node->attr("type")));
                if (type.empty() || type == "text/css") {
                    add_sheet(text_content(node), current, media, 0, budget, scope);
                }
                return;
            }
            const std::string& href = node->attr("href");
            if (node->tag == "link" && has_token(node->attr("rel"), "stylesheet") &&
                !has_token(node->attr("rel"), "alternate") && !href.empty()) {
                Url url;
                std::string err;
                std::string css;
                if (resolve_url(current, href, url, err) && fetch_css(url, css, budget)) {
                    add_sheet(css, url, media, 0, budget, scope);
                }
            }
        }
        for (const auto& child : node->children) collect_stylesheets(child.get(), budget, scope);
    }

    void find_stylesheet_links(const Node* node, std::vector<Url>& urls) {
        if (node->type == NodeType::Element) {
            if (node->tag == "template" || node->tag == "noscript" || node->tag == "style") return;
            const std::string& href = node->attr("href");
            if (node->tag == "link" && has_token(node->attr("rel"), "stylesheet") &&
                !has_token(node->attr("rel"), "alternate") && !href.empty()) {
                Url url;
                std::string err;
                if (resolve_url(current, href, url, err) && !is_extension_url(url) &&
                    !css_cache.count(url.to_string())) {
                    urls.push_back(url);
                }
            }
        }
        for (const auto& child : node->children) find_stylesheet_links(child.get(), urls);
    }

    void prefetch_stylesheets() {
        if (!document) return;
        std::vector<Url> found;
        find_stylesheet_links(document.get(), found);
        std::vector<Url> urls;
        std::unordered_set<std::string> seen;
        for (const Url& url : found) {
            if ((int)urls.size() >= kStylesheetBudget) break;
            if (seen.insert(url.to_string()).second) urls.push_back(url);
        }
        if (urls.size() < 2) return;
        std::vector<HttpResponse> responses(urls.size());
        std::vector<char> ok(urls.size(), 0);
        std::atomic<size_t> next{0};
        std::vector<std::thread> workers;
        size_t count = std::min<size_t>(6, urls.size());
        for (size_t i = 0; i < count; i++) {
            workers.emplace_back([&] {
                for (size_t k = next++; k < urls.size(); k = next++) {
                    Url final_url;
                    std::string err;
                    ok[k] = http_get(urls[k], responses[k], final_url, err) && responses[k].status < 400;
                }
            });
        }
        for (std::thread& worker : workers) worker.join();
        for (size_t k = 0; k < urls.size(); k++) {
            if (!ok[k]) continue;
            std::string key = urls[k].to_string();
            std::printf("css: %s (%zu bytes)\n", key.c_str(), responses[k].body.size());
            css_cache[key] = std::move(responses[k].body);
        }
    }

    void load_stylesheets() {
        style_resolver.reset();
        stylesheets.clear();
        prefetch_stylesheets();
        int budget = kStylesheetBudget;
        for (const ExtensionStylesheet& sheet : extensions.stylesheets_for(current)) {
            add_sheet(sheet.css, sheet.base, {}, 0, budget);
        }
        for (const std::string& css : injected_css) add_sheet(css, current, {}, 0, budget);
        if (document) collect_stylesheets(document.get(), budget);
        size_t rules = 0;
        for (const Stylesheet& sheet : stylesheets) rules += sheet.rules.size();
        std::printf("css: %zu stylesheets, %zu rules\n", stylesheets.size(), rules);
        animator.set_keyframes(stylesheets);
        webfonts::reset(stylesheets);
    }

    // Downloads the @font-face files the styled page uses, on worker threads.
    void request_fonts() {
        std::vector<FontUse> uses;
        for (const auto& kv : styles) {
            const ComputedStyle& s = kv.second;
            if (s.font_family <= 0) continue;
            FontUse use{s.font_family, s.font_weight, s.italic};
            if (std::find(uses.begin(), uses.end(), use) == uses.end()) uses.push_back(use);
        }
        for (const std::string& href : webfonts::urls_for(uses)) {
            if (!fonts_requested.insert(href).second) continue;
            Url url;
            std::string err;
            if (!parse_url(href, url, err)) continue;
            std::shared_ptr<FontJobs> jobs = font_jobs;
            {
                std::lock_guard<std::mutex> lock(jobs->mutex);
                jobs->running++;
            }
            std::thread([jobs, url, href] {
                HttpResponse response;
                Url final_url;
                std::string fetch_err;
                bool ok = http_get(url, response, final_url, fetch_err) && response.status < 400 &&
                          !response.body.empty();
                {
                    std::lock_guard<std::mutex> lock(jobs->mutex);
                    jobs->done.emplace_back(href, ok ? std::make_shared<const std::string>(std::move(response.body))
                                                     : nullptr);
                    jobs->running--;
                }
                if (g_wake_event != (Uint32)-1) {
                    SDL_Event e{};
                    e.type = g_wake_event;
                    SDL_PushEvent(&e);
                }
            }).detach();
        }
    }

    // Hands finished font downloads to the renderer and lays the page out again with them.
    void poll_fonts() {
        std::vector<std::pair<std::string, std::shared_ptr<const std::string>>> done;
        {
            std::lock_guard<std::mutex> lock(font_jobs->mutex);
            done.swap(font_jobs->done);
        }
        bool changed = false;
        bool retry = false;
        for (auto& item : done) {
            if (!item.second) {
                std::printf("font: %s failed\n", item.first.c_str());
                if (webfonts::fail(item.first)) retry = true;
                continue;
            }
            std::printf("font: %s (%zu bytes)\n", item.first.c_str(), item.second->size());
            if (webfonts::deliver(item.first, item.second)) changed = true;
        }
        if (retry) request_fonts();
        if (changed && document) relayout();
    }

    void wait_for_fonts(int timeout_ms) {
        Uint32 until = SDL_GetTicks() + (Uint32)timeout_ms;
        while (SDL_GetTicks() < until) {
            poll_fonts();
            bool busy = false;
            {
                std::lock_guard<std::mutex> lock(font_jobs->mutex);
                busy = font_jobs->running > 0 || !font_jobs->done.empty();
            }
            if (!busy) break;
            SDL_Delay(20);
        }
        poll_fonts();
    }

    void find_meta_refresh() {
        has_refresh = false;
        const Node* meta = document ? find_refresh(document.get()) : nullptr;
        std::string target;
        if (!meta || !refresh_target(meta->attr("content"), target)) return;
        std::string err;
        if (resolve_url(current, target, refresh_url, err) &&
            refresh_url.to_string() != current.to_string()) {
            has_refresh = true;
        }
    }

    void viewport(int& w, int& h) {
        renderer.window_size(w, h);
        if (w <= 0) w = 1024;
        h -= kToolbarHeight;
        if (h < 0) h = 0;
        w = std::max(1, w * 100 / zoom);
        h = h * 100 / zoom;
    }

        void load(const Url& start, bool push_history, const FormSubmission* form = nullptr, bool reload = false,
              int hop = 0) {
        stop_loading();
        Url url = start;
        if (!form && settings.redirect_google && settings.search_engine != "google" && is_google_search(url)) {
            std::string query = query_param(url.path, "q");
            Url other;
            std::string other_err;
            if (!query.empty() && parse_url(settings.search_url(query), other, other_err)) {
                std::printf("google search sent to %s: %s\n", settings.search_engine.c_str(),
                            other.to_string().c_str());
                url = other;
            }
        }
        Url frontend_url;
        if (!form && settings.redirect_youtube && !settings.youtube_frontend.empty() &&
            youtube_redirect(url, settings.youtube_frontend, frontend_url)) {
            std::printf("YouTube link opened on %s: %s\n", settings.youtube_frontend.c_str(),
                        frontend_url.to_string().c_str());
            url = frontend_url;
        }
        chrome.set_url(url.to_string());

        std::string internal;
        Url internal_url;
        if (url.scheme == "about" && internal_page(url, trusted_page, internal, internal_url)) {
            show(internal, internal_url, push_history);
            trusted_page = true;
            finish_navigation(hop);
            return;
        }
        if (!form && is_extension_url(url)) {
            HttpResponse response;
            Url final_url;
            std::string err;
            bool ok = extensions.fetch(url, response, final_url, err);
            present(ok, response, final_url, url, err, push_history);
            finish_navigation(hop);
            return;
        }

        auto job = std::make_shared<FetchJob>();
        job->url = url;
        job->revalidate = reload;
        if (form) {
            job->post = true;
            job->body = form->body;
            job->referer = current;
        }
        nav = Navigation{};
        nav.job = job;
        nav.url = url;
        nav.push_history = push_history;
        nav.hop = hop;
        nav.fallback = hop == 0 && https_fallback && !form && url.scheme == "https";
        https_fallback = false;
        start_fetch(job);
        chrome.set_loading(true);
        renderer.set_cursor(Cursor::Progress);
        needs_paint = true;
    }

    void reload() { load(current, false, nullptr, true); }

    void stop_loading() {
        if (!nav.job) return;
        nav.job->progress.cancel = true;
        nav.job.reset();
        chrome.set_loading(false);
        renderer.set_cursor(Cursor::Default);
        needs_paint = true;
    }

    void stop() {
        stop_loading();
        if (!chrome.focused()) chrome.set_url(current.to_string());
    }

    void present(bool ok, const HttpResponse& response, const Url& final_url, const Url& requested,
                 const std::string& err, bool push_history) {
        if (ok && is_google_block(final_url)) {
            std::printf("google block page: %s\n", final_url.to_string().c_str());
            show(blocked_page(final_url), final_url, push_history);
            trusted_page = true;
        } else if (ok && should_download(response)) {
            save_download(response, final_url, push_history);
        } else if (ok) {
            std::string kind = media_kind(response);
            show(kind.empty() ? response.body : media_document(kind, final_url), final_url, push_history);
            if (!private_mode() && (final_url.scheme == "http" || final_url.scheme == "https")) {
                settings.add_history(final_url.to_string(), page_title);
            }
        } else {
            std::printf("load failed: %s\n", err.c_str());
            show(error_page(err, requested.to_string()), requested, push_history);
        }
    }

    bool poll_navigation() {
        if (!nav.job || !nav.job->done.load()) return false;
        std::shared_ptr<FetchJob> job = nav.job;
        nav.job.reset();
        if (!job->ok && nav.fallback) {
            Url plain = job->url;
            plain.scheme = "http";
            plain.port = 80;
            std::printf("https failed (%s), trying %s\n", job->err.c_str(), plain.to_string().c_str());
            auto retry = std::make_shared<FetchJob>();
            retry->url = plain;
            retry->revalidate = job->revalidate;
            nav.job = retry;
            nav.fallback = false;
            start_fetch(retry);
            return true;
        }
        Navigation finished = nav;
        chrome.set_loading(false);
        renderer.set_cursor(Cursor::Default);
        http_set_thread_revalidate(job->revalidate);
        present(job->ok, job->response, job->final_url, finished.url, job->err, finished.push_history);
        http_set_thread_revalidate(false);
        needs_paint = true;
        finish_navigation(finished.hop);
        return true;
    }

    void finish_navigation(int hop) {
        Url next;
        bool redirect = js.take_navigation(next);
        if (!redirect && has_refresh) {
            next = refresh_url;
            redirect = true;
        }
        if (redirect && hop + 1 < kMaxRefreshHops) {
            std::printf("redirect -> %s\n", next.to_string().c_str());
            load(next, false, nullptr, false, hop + 1);
            return;
        }
        after_js();
        if (!nav.job) renderer.set_cursor(Cursor::Default);
        update_cursor();
    }

    void wait_for_navigation(int ms) {
        Uint32 start = SDL_GetTicks();
        while (nav.job && SDL_GetTicks() - start < (Uint32)ms) {
            if (!poll_navigation()) SDL_Delay(20);
        }
    }

    std::string loading_status() const {
        if (!nav.job) return "";
        long long got = nav.job->progress.received.load();
        long long total = nav.job->progress.total.load();
        std::string text = "Loading " + nav.url.host + "...";
        if (got > 0 && total > 0) {
            text += " " + format_bytes(got) + " of " + format_bytes(total);
        } else if (got > 0) {
            text += " " + format_bytes(got);
        }
        return text;
    }

    void show(const std::string& html, const Url& url, bool push_history) {
        clear_selection();
        close_popup();
        trusted_page = false;
        if (focused_control) {
            focused_control = nullptr;
            SDL_StopTextInput();
        }
        if (push_history && has_page) {
            history.push_back(current);
            forward_history.clear();
        }
        current = url;
        has_page = true;
        page_source = html;
        zoom = settings.zoom_for(url.host);
        find_current = -1;
        hovered_link.clear();
        hover_node = active_node = nullptr;
        styled_hover = styled_active = styled_focus = nullptr;
        dynamic_rules = false;
        style_resolver.reset();
        box_scroll.clear();

        styles.clear();
        display_list = DisplayList{};
        invalidate_page_cache();
        media.clear();
        js.reset();
        canvas::clear();
        canvas_uploads.clear();
        loose_images.clear();
        frames.clear();
        iframe_placeholder = -1;
        images.clear();
        image_map.clear();
        images_dirty = true;
        animator.reset();
        favicon = -2;
        favicon_shown = false;
        document = parse_html(html);
        if (has_module_script(document.get())) {
            int revealed = reveal_script_hidden(document.get());
            if (revealed > 0) std::printf("revealed %d elements waiting for module scripts\n", revealed);
        }

        int w = 0, h = 0;
        viewport(w, h);
        layout_settled = false;
        js_boxes.clear();
        console_entries.clear();
        console_dropped = 0;
        js_boxes_generation = -1;
        js.start(document.get(), current, w, h);
        bool sheets_changed = false;
        js.take_dirty(sheets_changed);
        std::vector<const Node*> ignored_roots;
        js.take_restyle_roots(ignored_roots);
        pending_restyle.clear();
        pending_restyle_all = true;

        update_title();
        extensions.set_tab(current, page_title);
        chrome.set_url(current.to_string());
        chrome.set_can_go_back(!history.empty());
        chrome.set_can_go_forward(!forward_history.empty());
        chrome.set_zoom(zoom, settings.default_zoom);
        chrome.set_bookmarked(settings.is_bookmarked(current.to_string()));
        scroll = 0;
        styled_width = styled_height = -1;
        css_cache.clear();
        injected_css.clear();
        load_stylesheets();
        find_meta_refresh();
        autofilled = false;
        autofill_login();
        relayout();
        layout_settled = true;
        scroll_reported = scroll;
        offer_save_login();
    }

    void update_title() {
        const Node* title = find_first(document.get(), "title");
        page_title = title ? collapse_whitespace(text_content(title)) : "";
        std::string shown = page_title.empty() ? current.to_string() : page_title;
        renderer.set_title(shown.empty() ? std::string(app_title()) : shown + " - " + app_title());
    }

    void navigate(const std::string& typed) {
        std::string text = trim(typed);
        if (!looks_like_address(text)) {
            std::string query = (!text.empty() && text[0] == '?') ? trim(text.substr(1)) : text;
            Url search;
            std::string search_err;
            if (!query.empty() && parse_url(settings.search_url(query), search, search_err)) {
                load(search, true);
                return;
            }
        }

        Url url;
        std::string err;
        if (parse_url(typed, url, err)) {
            if (typed.find("://") == std::string::npos && url.scheme == "http" && url.port == 80) {
                url.scheme = "https";
                url.port = 443;
                https_fallback = true;
            }
            load(url, true);
            return;
        }
        std::printf("bad address %s: %s\n", typed.c_str(), err.c_str());
        Url about;
        about.scheme = "about";
        about.host.clear();
        about.port = 0;
        about.path = "error";
        show(error_page(err, typed), about, true);
    }

    bool after_js(bool needs_layout = false) {
        if (pump_extensions()) needs_layout = true;
        Url target;
        bool navigate_now = js.take_navigation(target);
        if (!navigate_now && has_extension_navigation) {
            target = extension_navigation;
            navigate_now = true;
        }
        has_extension_navigation = false;
        if (navigate_now && navigation_depth < 3) {
            navigation_depth++;
            load(target, true);
            navigation_depth--;
            return true;
        }
        bool sheets_changed = false;
        if (js.take_dirty(sheets_changed)) {
            if (sheets_changed) load_stylesheets();
            if (focused_control && !is_connected(focused_control, document.get())) {
                focused_control = nullptr;
                SDL_StopTextInput();
            }
            update_title();
            queue_dom_restyle(sheets_changed);
            needs_layout = true;
        }
        if (needs_layout && !autofilled) autofill_login();
        if (needs_layout) relayout();
        upload_canvases();
        return false;
    }

    void run_timers() {
        poll_navigation();
        poll_fonts();
        if (!notice.empty() && SDL_GetTicks() >= notice_until) {
            notice.clear();
            needs_paint = true;
        }
        if (nav.job) needs_paint = true;
        if (document && layout_settled && scroll != scroll_reported) {
            scroll_reported = scroll;
            js.fire(document.get(), "scroll", true, false);
        }
        js.run_timers();
        extensions.run_timers();
        after_js();
        poll_loose_images();
        if (poll_frames()) relayout();
        tick_animations();
        deliver_motion_events();
        tick_media();
    }

    void tick_media() {
        if (media.tick()) needs_paint = true;
        sync_pip();
        if (media.take_layout_dirty()) relayout();
        if (!media.has_events()) return;
        for (const MediaManager::Event& e : media.take_events()) js.fire(e.node, e.type, false, false);
        after_js();
    }

    // Opens or closes the picture-in-picture window to match what the page or the user asked for.
    void sync_pip() {
        if (media.take_pip_changed()) {
            if (media.pip_id() > 0) {
                if (!pip.open(&media, media.pip_id(), page_title)) media.exit_pip();
            } else {
                pip.close();
            }
        }
        if (pip.is_open() && (!media.alive(pip.video()) || media.pip_id() != pip.video())) {
            pip.close();
            media.exit_pip();
        }
        pip.draw();
    }

    void pip_event(const SDL_Event& e) {
        int id = pip.video();
        switch (pip.handle(e)) {
            case PipWindow::Action::Close:
                media.exit_pip();
                pip.close();
                break;
            case PipWindow::Action::Toggle:
                media.user_activated();
                media.toggle(id);
                break;
            case PipWindow::Action::Seek:
                media.seek(id, pip.seek_target());
                break;
            case PipWindow::Action::None:
                break;
        }
        needs_paint = true;
    }

    int video_at(int x, int doc_y) const {
        const std::vector<RectCmd>& rects = display_list.rects;
        for (auto it = rects.rbegin(); it != rects.rend(); ++it) {
            const RectCmd& r = *it;
            if (r.video < 0) continue;
            int y = r.fixed ? doc_y - scroll : doc_y;
            if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) return r.video;
        }
        return -1;
    }

    bool media_click(int x, int doc_y) {
        media.user_activated();
        const std::vector<RectCmd>& rects = display_list.rects;
        for (auto it = rects.rbegin(); it != rects.rend(); ++it) {
            const RectCmd& r = *it;
            if (r.video < 0) continue;
            int y = r.fixed ? doc_y - scroll : doc_y;
            if (x < r.x || x >= r.x + r.w || y < r.y || y >= r.y + r.h) continue;
            MediaInfo info = media.info(r.video);
            if (!info.controls && !info.audio) return false;
            MediaControls c = media_controls(r.x, r.y, r.w, r.h, info.audio);
            if (c.play.contains(x, y)) {
                media.toggle(r.video);
            } else if (c.mute.contains(x, y)) {
                media.set_muted(r.video, !info.muted);
            } else if (c.bar.contains(x, y)) {
                if (c.track.w > 0 && info.duration > 0 && x >= c.track.x - 6 && x <= c.track.x + c.track.w + 6) {
                    double f = std::clamp((x - c.track.x) / (double)c.track.w, 0.0, 1.0);
                    media.seek(r.video, f * info.duration);
                }
            } else if (!info.audio) {
                media.toggle(r.video);
            }
            tick_media();
            needs_paint = true;
            return true;
        }
        return false;
    }
 
    // Animation and transition events, and "finish" for element.animate(), go to the page's scripts.
    void deliver_motion_events() {
        std::vector<Animator::MotionEvent> events = animator.take_events();
        if (events.empty()) return;
        for (const Animator::MotionEvent& e : events) {
            if (e.animation > 0) {
                js.animation_event(e.animation, e.type);
            } else if (e.node && e.node->tag.compare(0, 2, "::") != 0 && in_document(e.node)) {
                js.fire_motion(e.node, e.type, e.name, e.elapsed);
            }
        }
        after_js();
    }

    void tick_animations() {
        if (animator.due(animation_clock_ms())) relayout();
        if (images.frames_advanced()) needs_paint = true;
    }

    int next_timer_delay() {
        auto merge = [](int a, int b) { return a < 0 ? b : (b < 0 ? a : std::min(a, b)); };
        int delay = merge(js.next_timer_delay(), extensions.next_timer_delay());
        delay = merge(delay, animator.next_frame_delay(animation_clock_ms()));
        if (animator.has_events()) delay = 0;
        delay = merge(delay, images.next_frame_delay());
        delay = merge(delay, media.next_delay());
        if (media.has_events()) delay = 0;
        if (nav.job) delay = merge(delay, 150);
        if (!notice.empty()) delay = merge(delay, (int)std::max<Sint64>(0, (Sint64)notice_until - (Sint64)SDL_GetTicks()) + 1);
        return delay;
    }

    void start_images() {
        ExtensionManager* ext = &extensions;
        images.start([ext](const Url& url, HttpResponse& out, Url& final_url, std::string& err) {
            if (is_extension_url(url)) return ext->fetch(url, out, final_url, err);
            return http_get(url, out, final_url, err);
        });
        renderer.set_images(&images);
        canvas::TextBackend text;
        text.render = [this](const std::string& s, const FontKey& k) { return renderer.text_surface(s, k, 0xFFFFFF); };
        text.measure = [this](const std::string& s, const FontKey& k) { return renderer.measure(s, k); };
        text.ascent = [this](const FontKey& k) { return renderer.ascent(k); };
        text.descent = [this](const FontKey& k) { return renderer.descent(k); };
        canvas::set_text_backend(text);
        canvas::set_image_source([this](const Node* n) -> SDL_Surface* {
            int id = -1;
            auto loose = loose_images.find(n);
            if (loose != loose_images.end()) {
                id = loose->second;
            } else {
                auto it = image_map.find(n);
                if (it != image_map.end()) id = it->second.content.id;
            }
            if (id < 0 && n->tag == "img") id = request_image(pick_image_source(n));
            if (id < 0 || !images.info(id).ready) return nullptr;
            return images.frame(id, 0, 0).surface;
        });
        canvas::set_image_loader([this](const Node* n) {
            if (n->tag != "img") return;
            loose_images[n] = request_image(pick_image_source(n));
        });
    }


    // ---- iframes.

    void update_frames(const std::vector<const Node*>& seen) {
        for (auto it = frames.begin(); it != frames.end();) {
            if (std::find(seen.begin(), seen.end(), it->first) == seen.end()) it = frames.erase(it);
            else ++it;
        }
        int started = 0;
        for (const Node* node : seen) {
            bool has_srcdoc = node->attrs.count("srcdoc") > 0;
            std::string src = trim(node->attr("src"));
            Url url;
            std::string err;
            std::string key;
            if (has_srcdoc) {
                key = "srcdoc:" + node->attr("srcdoc");
            } else if (!src.empty() && lower(src.substr(0, 11)) != "javascript:" && lower(src) != "about:blank" &&
                       resolve_url(current, src, url, err) && (url.scheme == "http" || url.scheme == "https")) {
                key = url.to_string();
            }
            Frame& f = frames[node];
            if (f.key == key) continue;
            f = Frame{};
            f.key = key;
            if (key.empty() || frames.size() > 16 || started >= 8) continue;
            started++;
            f.job = std::make_shared<FrameJob>();
            start_frame_job(f.job, url, node->attr("srcdoc"), has_srcdoc, current);
        }
    }

    bool poll_frames() {
        bool changed = false;
        for (auto& kv : frames) {
            Frame& f = kv.second;
            if (!f.job) continue;
            std::lock_guard<std::mutex> lock(f.job->m);
            if (!f.job->done) continue;
            if (f.job->ok) {
                f.url = f.job->url;
                f.doc = std::move(f.job->doc);
                f.sheets = std::move(f.job->sheets);
                f.styled_w = f.styled_h = -1;
                std::printf("iframe: %s\n", f.url.to_string().c_str());
            } else {
                std::printf("iframe: %s not shown: %s\n", f.key.substr(0, 200).c_str(), f.job->error.c_str());
            }
            f.job.reset();
            changed = true;
        }
        return changed;
    }

    int request_image_from(const Url& base, const std::string& raw) {
        std::string src = trim(raw);
        if (src.empty()) return -1;
        if (lower(src.substr(0, 5)) == "data:") return images.request_data_url(src);
        Url url;
        std::string err;
        if (!resolve_url(base, src, url, err)) return -1;
        return images.request(url);
    }

    void frame_images(Frame& f) {
        f.images.clear();
        std::vector<const Node*> stack{f.doc.get()};
        while (!stack.empty()) {
            const Node* node = stack.back();
            stack.pop_back();
            if (node->type == NodeType::Element) {
                auto found = f.styles.find(node);
                if (found == f.styles.end()) continue;
                NodeImages entry;
                bool any = false;
                if (node->tag == "img") {
                    entry.content = image_ref(request_image_from(f.url, pick_image_source(node)));
                    any = true;
                } else if (node->tag == "svg") {
                    std::string markup;
                    svg_markup(node, hex_color(found->second.color), markup, 0);
                    entry.content = image_ref(images.request_svg(markup));
                    any = true;
                }
                if (!found->second.background_image.url.empty()) {
                    entry.background = image_ref(request_image_from(f.url, found->second.background_image.url));
                    any = true;
                }
                if (any) f.images[node] = entry;
                if (node->tag == "svg") continue;
            }
            for (auto it = node->children.rbegin(); it != node->children.rend(); ++it) stack.push_back(it->get());
        }
    }

    // Lays out each loaded frame inside its box and adds what it draws to the page's display list.
    void layout_frames() {
        for (auto& kv : frames) {
            Frame& f = kv.second;
            f.shown = false;
            if (!f.doc) continue;
            const RectCmd* box = nullptr;
            for (const RectCmd& r : display_list.rects) {
                if (r.node == kv.first && r.image >= 0) {
                    box = &r;
                    break;
                }
            }
            if (!box || box->w <= 0 || box->h <= 0) continue;
            RectCmd frame_box = *box;
            int cx = frame_box.x, cy = frame_box.y, cw = frame_box.w, ch = frame_box.h;
            if (frame_box.clip_w >= 0) {
                int ax = frame_box.x + frame_box.clip_x, ay = frame_box.y + frame_box.clip_y;
                int x1 = std::max(cx, ax), y1 = std::max(cy, ay);
                int x2 = std::min(cx + cw, ax + frame_box.clip_w);
                int y2 = std::min(cy + ch, ay + frame_box.clip_h);
                cx = x1;
                cy = y1;
                cw = std::max(0, x2 - x1);
                ch = std::max(0, y2 - y1);
            }
            if (f.styled_w != frame_box.w || f.styled_h != frame_box.h) {
                f.styles = compute_styles(f.doc.get(), f.sheets, frame_box.w, frame_box.h);
                f.styled_w = frame_box.w;
                f.styled_h = frame_box.h;
                frame_images(f);
            } else {
                for (auto& entry : f.images) {
                    if (entry.second.content.id >= 0) entry.second.content = image_ref(entry.second.content.id);
                    if (entry.second.background.id >= 0) entry.second.background = image_ref(entry.second.background.id);
                }
            }
            f.dl = layout_document(f.doc.get(), f.styles, frame_box.w, renderer, nullptr, &f.images, frame_box.h, nullptr);
            if (settings.force_dark_pages) darken_page(f.dl);
            f.scroll = std::clamp(f.scroll, 0, std::max(0, f.dl.height - frame_box.h));
            f.x = frame_box.x;
            f.y = frame_box.y;
            f.w = frame_box.w;
            f.h = frame_box.h;
            f.fixed = frame_box.fixed;
            f.shown = true;

            // Clips are relative to the command's own position.
            auto clip_to_frame = [&](int px, int py, int& x, int& y, int& w, int& h) {
                int ax = cx, ay = cy, aw = cw, ah = ch;
                if (w >= 0) {
                    int x1 = std::max(px + x, cx), y1 = std::max(py + y, cy);
                    int x2 = std::min(px + x + w, cx + cw), y2 = std::min(py + y + h, cy + ch);
                    ax = x1;
                    ay = y1;
                    aw = std::max(0, x2 - x1);
                    ah = std::max(0, y2 - y1);
                }
                x = ax - px;
                y = ay - py;
                w = aw;
                h = ah;
            };
            RectCmd bg;
            bg.x = frame_box.x;
            bg.y = frame_box.y;
            bg.w = frame_box.w;
            bg.h = frame_box.h;
            bg.color = f.dl.background;
            bg.layer = frame_box.layer;
            bg.fixed = frame_box.fixed;
            bg.clip_x = cx - bg.x;
            bg.clip_y = cy - bg.y;
            bg.clip_w = cw;
            bg.clip_h = ch;
            display_list.rects.push_back(bg);
            for (RectCmd r : f.dl.rects) {
                int dx = frame_box.x, dy = frame_box.y - (r.fixed ? 0 : f.scroll);
                r.x += dx;
                r.y += dy;
                r.tile_x += dx;
                r.tile_y += dy;
                clip_to_frame(r.x, r.y, r.clip_x, r.clip_y, r.clip_w, r.clip_h);
                r.fixed = frame_box.fixed;
                r.layer += frame_box.layer;
                r.node = nullptr;
                display_list.rects.push_back(r);
            }
            for (TextRun t : f.dl.texts) {
                int dx = frame_box.x, dy = frame_box.y - (t.fixed ? 0 : f.scroll);
                t.x += dx;
                t.y += dy;
                clip_to_frame(t.x, t.y, t.clip_x, t.clip_y, t.clip_w, t.clip_h);
                t.fixed = frame_box.fixed;
                t.layer += frame_box.layer;
                t.node = nullptr;
                if (!t.href.empty()) {
                    Url target;
                    std::string err;
                    t.href = resolve_url(f.url, t.href, target, err) && (target.scheme == "http" || target.scheme == "https")
                                 ? target.to_string()
                                 : std::string();
                }
                display_list.texts.push_back(t);
            }
        }
    }

    // For --screenshot: lets the iframes finish loading.
    void wait_for_frames(int timeout_ms) {
        Uint32 until = SDL_GetTicks() + (Uint32)timeout_ms;
        while (SDL_GetTicks() < until) {
            bool pending = false;
            for (auto& kv : frames) pending = pending || kv.second.job;
            if (poll_frames()) relayout();
            if (!pending) break;
            SDL_Delay(20);
        }
    }

    bool scroll_frame_at(int x, int view_y, int doc_y, int delta) {
        for (auto& kv : frames) {
            Frame& f = kv.second;
            if (!f.shown) continue;
            int y = f.fixed ? view_y : doc_y;
            if (x < f.x || x >= f.x + f.w || y < f.y || y >= f.y + f.h) continue;
            int next = std::clamp(f.scroll + delta, 0, std::max(0, f.dl.height - f.h));
            if (next == f.scroll) return false;
            f.scroll = next;
            relayout();
            return true;
        }
        return false;
    }


    // ---- Passwords: offered for saving after a login form is sent, filled in on the next visit.

    static std::string origin_of(const Url& url) {
        bool usual = (url.scheme == "https" && url.port == 443) || (url.scheme == "http" && url.port == 80);
        return url.scheme + "://" + url.host + (usual ? "" : ":" + std::to_string(url.port));
    }

    static bool is_username_field(const Node* n) {
        if (n->type != NodeType::Element || n->tag != "input") return false;
        std::string type = lower(n->attr("type"));
        return type.empty() || type == "text" || type == "email" || type == "tel";
    }

    static bool is_password_field(const Node* n) {
        return n->type == NodeType::Element && n->tag == "input" && lower(n->attr("type")) == "password";
    }

    static void inputs_in(const Node* n, std::vector<const Node*>& out) {
        if (n->type == NodeType::Element && n->tag == "input") out.push_back(n);
        for (const auto& c : n->children) inputs_in(c.get(), out);
    }

    // The username and password a form is about to send, if it is a login form.
    void capture_login(const Node* form) {
        if (current.scheme != "http" && current.scheme != "https") return;
        std::vector<const Node*> inputs;
        inputs_in(form, inputs);
        for (size_t i = 0; i < inputs.size(); i++) {
            if (!is_password_field(inputs[i]) || control_value(inputs[i]).empty()) continue;
            std::string user;
            for (size_t j = i; j-- > 0;) {
                if (is_username_field(inputs[j]) && !control_value(inputs[j]).empty()) {
                    user = control_value(inputs[j]);
                    break;
                }
            }
            pending_login = SavedLogin{origin_of(current), user, control_value(inputs[i]), false};
            has_pending_login = true;
            return;
        }
    }

    void offer_save_login() {
        if (!has_pending_login) return;
        has_pending_login = false;
        SavedLogin login = pending_login;
        pending_login = SavedLogin{};
        if (!PasswordStore::supported() || private_mode() || !settings.offer_passwords) return;
        if (passwords.is_never(login.origin) || passwords.has(login.origin, login.username, login.password)) return;
        login_offer = login;
        int win_w = 0, win_h = 0;
        renderer.window_size(win_w, win_h);
        std::string who = login.username.empty() ? login.origin : login.username + " on " + login.origin;
        std::vector<PopupItem> items;
        PopupItem title{"Save the password for " + cut_utf8(who, 48) + "?", PopupAction::None, ""};
        title.enabled = false;
        items.push_back(title);
        items.push_back(PopupItem{"Save password", PopupAction::SavePassword, ""});
        items.push_back(PopupItem{"Never for this site", PopupAction::NeverPassword, ""});
        items.push_back(PopupItem{"Not now", PopupAction::None, ""});
        open_popup(std::max(0, win_w - 380), kToolbarHeight + 2, std::move(items), nullptr, false, 360, kToolbarHeight + 2);
        needs_paint = true;
    }

    // Fills a saved login into the page's login form. Waits for the form if scripts add it later.
    void autofill_login() {
        if (autofilled || !document || (current.scheme != "http" && current.scheme != "https")) return;
        std::vector<const SavedLogin*> saved = passwords.for_origin(origin_of(current));
        if (saved.empty()) {
            autofilled = true;
            return;
        }
        std::vector<const Node*> inputs;
        inputs_in(document.get(), inputs);
        bool filled = false;
        for (size_t i = 0; i < inputs.size(); i++) {
            const Node* pw = inputs[i];
            if (!is_password_field(pw) || lower(pw->attr("autocomplete")) == "new-password") continue;
            if (!control_value(pw).empty()) continue;
            const Node* user = nullptr;
            for (size_t j = i; j-- > 0;) {
                if (is_username_field(inputs[j])) {
                    user = inputs[j];
                    break;
                }
            }
            const SavedLogin* login = saved[0];
            if (user && !control_value(user).empty()) {
                for (const SavedLogin* s : saved) {
                    if (s->username == control_value(user)) login = s;
                }
            }
            if (user && control_value(user).empty() && !login->username.empty()) {
                editable(user)->attrs["value"] = login->username;
                js.fire(user, "input", true, false);
                js.fire(user, "change", true, false);
            }
            editable(pw)->attrs["value"] = login->password;
            js.fire(pw, "input", true, false);
            js.fire(pw, "change", true, false);
            filled = true;
        }
        if (filled) {
            autofilled = true;
            std::printf("passwords: filled in the saved login for %s\n", origin_of(current).c_str());
            styled_width = -1;
        }
    }

    std::string passwords_page() const {
        std::string html = std::string("<html><head><title>Passwords</title>") + kPageStyle +
                           "</head><body><h1>Saved passwords</h1>";
        if (!PasswordStore::supported()) {
            return html + "<p class=\"muted\">Saving passwords needs Windows, where Vasco encrypts them with your "
                          "Windows account.</p></body></html>";
        }
        html += "<p class=\"muted\">Encrypted with your Windows account (DPAPI) in " +
                escape_html(profile_path("passwords.dat")) + ".</p>";
        bool any = false, any_never = false;
        const auto& all = passwords.all();
        for (size_t i = 0; i < all.size(); i++) {
            if (all[i].never) {
                any_never = true;
                continue;
            }
            any = true;
            html += "<div class=\"row\"><b>" + escape_html(all[i].origin) + "</b>" + kDot +
                    escape_html(all[i].username.empty() ? std::string("(no username)") : all[i].username) + kDot +
                    std::string(all[i].password.size() > 12 ? 12 : all[i].password.size(), '*') + kDot +
                    "<a class=\"muted\" href=\"about:passwords?remove=" + std::to_string(i) + "\">remove</a></div>";
        }
        if (!any) html += "<p class=\"muted\">No passwords are saved yet. Vasco offers to save one when you sign in to a site.</p>";
        if (any_never) {
            html += "<h2>Never saved</h2>";
            for (size_t i = 0; i < all.size(); i++) {
                if (!all[i].never) continue;
                html += "<div class=\"row\">" + escape_html(all[i].origin) + kDot +
                        "<a class=\"muted\" href=\"about:passwords?remove=" + std::to_string(i) + "\">remove</a></div>";
            }
        }
        if (!all.empty()) html += "<p><a href=\"about:passwords?clear=1\">Remove all</a></p>";
        return html + "</body></html>";
    }

    // Hands a canvas's pixels to the image store when they changed since the last time.
    int push_canvas(const Node* node, CanvasSurface* c) {
        auto it = canvas_uploads.find(node);
        if (it != canvas_uploads.end() && it->second.second == c->version()) return it->second.first;
        char key[48];
        std::snprintf(key, sizeof(key), "canvas:%p", (const void*)node);
        int id = images.put_pixels(key, c->pixels().data(), c->width(), c->height());
        canvas_uploads[node] = {id, c->version()};
        return id;
    }

    void upload_canvases() {
        for (const Node* n : canvas::take_dirty()) {
            auto it = image_map.find(n);
            CanvasSurface* c = canvas::get(n, false);
            if (it == image_map.end() || !c) continue;
            it->second.content = image_ref(push_canvas(n, c));
            needs_paint = true;
        }
    }

    // load / error for images made with new Image() that are not in the document.
    void poll_loose_images() {
        if (loose_images.empty()) return;
        std::vector<std::pair<const Node*, bool>> events;
        for (auto it = loose_images.begin(); it != loose_images.end();) {
            ImageStore::Info info = images.info(it->second);
            if (it->second >= 0 && !info.ready && !info.failed) {
                ++it;
                continue;
            }
            events.emplace_back(it->first, it->second >= 0 && info.ready);
            it = loose_images.erase(it);
        }
        for (const auto& e : events) js.fire(e.first, e.second ? "load" : "error", false, false);
        if (!events.empty()) after_js();
    }

    int request_image(const std::string& raw) {
        std::string src = trim(raw);
        if (src.empty()) return -1;
        if (lower(src.substr(0, 5)) == "data:") return images.request_data_url(src);
        Url url;
        std::string err;
        if (!resolve_url(current, src, url, err)) return -1;
        return images.request(url);
    }

    ImageRef image_ref(int id) const {
        ImageRef ref;
        ref.id = id;
        ImageStore::Info info = images.info(id);
        ref.ready = info.ready;
        ref.failed = info.failed;
        ref.width = info.width;
        ref.height = info.height;
        return ref;
    }

    std::string pick_image_source(const Node* img) const {
        int w = 0, h = 0;
        renderer.window_size(w, h);
        const Node* picture = img->parent;
        if (picture && picture->type == NodeType::Element && picture->tag == "picture") {
            for (const auto& child : picture->children) {
                if (child.get() == img) break;
                const Node* source = child.get();
                if (source->type != NodeType::Element || source->tag != "source") continue;
                if (!supported_image_type(source->attr("type"))) continue;
                std::string media = trim(source->attr("media"));
                if (!media.empty() && !media_matches(media, w, h)) continue;
                std::string srcset = source->attr("srcset");
                if (srcset.empty()) srcset = source->attr("data-srcset");
                std::string picked = pick_srcset(srcset, w);
                if (!picked.empty()) return picked;
            }
        }

        std::string src = trim(img->attr("src"));
        bool placeholder = src.empty() || lower(src.substr(0, 5)) == "data:";
        std::string picked = pick_srcset(img->attr("srcset"), w);
        if (!picked.empty()) return picked;
        if (!placeholder) return src;
        picked = pick_srcset(img->attr("data-srcset"), w);
        if (!picked.empty()) return picked;
        for (const char* lazy : {"data-src", "data-lazy-src", "data-original", "data-lazy"}) {
            std::string value = trim(img->attr(lazy));
            if (!value.empty()) return value;
        }
        return src;
    }

    void svg_markup(const Node* node, const std::string& color, std::string& out, int depth) const {
        if (depth > 64 || out.size() > 512 * 1024) return;
        if (node->type == NodeType::Text) {
            out += escape_xml(node->text);
            return;
        }
        if (node->type != NodeType::Element || node->tag == "script" || node->tag == "style") return;

        if (node->tag == "use") {
            std::string href = node->attr("href");
            if (href.empty()) href = node->attr("xlink:href");
            const Node* target = href.size() > 1 && href[0] == '#' ? find_by_id(document.get(), href.substr(1))
                                                                     : nullptr;
            if (!target || is_connected(node, target)) return;
            std::string x = node->attr("x");
            std::string y = node->attr("y");
            out += "<g";
            if (!x.empty() || !y.empty()) {
                out += " transform=\"translate(" + escape_xml(x.empty() ? "0" : x) + " " +
                       escape_xml(y.empty() ? "0" : y) + ")\"";
            }
            for (const auto& kv : node->attrs) {
                if (kv.first == "fill" || kv.first == "stroke" || kv.first == "style" || kv.first == "opacity") {
                    out += " " + kv.first + "=\"" + escape_xml(replace_current_color(kv.second, color)) + "\"";
                }
            }
            out += ">";
            if (target->tag == "symbol") {
                for (const auto& child : target->children) svg_markup(child.get(), color, out, depth + 1);
            } else {
                svg_markup(target, color, out, depth + 1);
            }
            out += "</g>";
            return;
        }

        std::string tag = svg_name(node->tag);
        bool root = depth == 0;
        out += "<" + tag;
        bool has_ns = false;
        for (const auto& kv : node->attrs) {
            if (kv.first == "xmlns") has_ns = true;
            if (root && (kv.first == "width" || kv.first == "height") &&
                kv.second.find('%') != std::string::npos) {
                continue;
            }
            out += " " + svg_name(kv.first) + "=\"" + escape_xml(replace_current_color(kv.second, color)) + "\"";
        }
        if (root && !has_ns) out += " xmlns=\"http://www.w3.org/2000/svg\"";
        if (root && !node->attrs.count("fill")) out += " fill=\"" + color + "\"";
        out += ">";
        for (const auto& child : node->children) svg_markup(child.get(), color, out, depth + 1);
        out += "</" + tag + ">";
    }

    void request_favicon() {
        favicon = -1;
        std::string href;
        std::vector<const Node*> stack{document.get()};
        while (!stack.empty() && href.empty()) {
            const Node* n = stack.back();
            stack.pop_back();
            if (n->type == NodeType::Element && n->tag == "link" && has_token(n->attr("rel"), "icon")) {
                href = n->attr("href");
            }
            for (auto it = n->children.rbegin(); it != n->children.rend(); ++it) stack.push_back(it->get());
        }
        if (!href.empty()) {
            favicon = request_image(href);
        } else if (current.scheme == "http" || current.scheme == "https") {
            favicon = request_image("/favicon.ico");
        }
    }

    void show_favicon() {
        if (favicon_shown || favicon < 0 || !images.info(favicon).ready) return;
        renderer.set_window_icon(favicon);
        favicon_shown = true;
    }

    // Finds every <img>, inline <svg>, background-image and url() cursor and asks for it.
    void gather_images() {
        images_dirty = false;
        image_map.clear();
        if (!document) return;
        if (favicon == -2) request_favicon();
        std::unordered_set<const Node*> media_nodes;
        std::vector<const Node*> frame_nodes;
        std::vector<const Node*> stack{document.get()};
        while (!stack.empty()) {
            const Node* node = stack.back();
            stack.pop_back();
            bool descend = true;
            if (node->type == NodeType::Element) {
                auto found = styles.find(node);
                if (found == styles.end() || node->tag == "template" || node->tag == "noscript") continue;
                const ComputedStyle& s = found->second;
                NodeImages entry;
                bool any = false;
                if (node->tag == "img") {
                    entry.content = image_ref(request_image(pick_image_source(node)));
                    any = true;
                } else if (node->tag == "svg") {
                    std::string markup;
                    svg_markup(node, hex_color(s.color), markup, 0);
                    entry.content = image_ref(images.request_svg(markup));
                    any = true;
                    descend = false;
                } else if (node->tag == "iframe") {
                    if (iframe_placeholder < 0 || !images.info(iframe_placeholder).ready) {
                        iframe_placeholder = images.put_pixels("iframe:placeholder", nullptr, 300, 150);
                    }
                    entry.content = image_ref(iframe_placeholder);
                    frame_nodes.push_back(node);
                    any = true;
                    descend = false;
                } else if (node->tag == "canvas") {
                    CanvasSurface* c = canvas::get(node, true);
                    auto attr = [&](const char* name, int fallback) {
                        const std::string& v = node->attr(name);
                        int n = v.empty() ? fallback : std::atoi(v.c_str());
                        return n >= 0 ? n : fallback;
                    };
                    int aw = attr("width", 300), ah = attr("height", 150);
                    if (c->width() != aw || c->height() != ah) c->resize(aw, ah);
                    entry.content = image_ref(push_canvas(node, c));
                    any = true;
                    descend = false;
                } else if (node->tag == "video" || node->tag == "audio") {
                    entry.media = media.ensure(node, current);
                    MediaInfo info = media.info(entry.media);
                    entry.media_w = info.width;
                    entry.media_h = info.height;
                    if (node->tag == "video" && !trim(node->attr("poster")).empty()) {
                        entry.content = image_ref(request_image(node->attr("poster")));
                    }
                    media_nodes.insert(node);
                    any = true;
                    descend = false;
                }
                if (!s.background_image.url.empty()) {
                    entry.background = image_ref(request_image(s.background_image.url));
                    any = true;
                }
                if (!s.cursor_url.empty()) request_image(s.cursor_url);
                if (any) image_map[node] = entry;
            } else if (node->type != NodeType::Document) {
                continue;
            }
            if (!descend) continue;
            if (node->type == NodeType::Element) {
                auto found = styles.find(node);
                if (found != styles.end()) {
                    if (found->second.after_node) stack.push_back(found->second.after_node.get());
                    if (found->second.before_node) stack.push_back(found->second.before_node.get());
                }
            }
            for (auto it = node->children.rbegin(); it != node->children.rend(); ++it) stack.push_back(it->get());
        }
        media.sweep(media_nodes);
        update_frames(frame_nodes);
        show_favicon();
    }

    void refresh_image_refs() {
        invalidate_page_cache();
        for (auto& entry : image_map) {
            if (entry.second.content.id >= 0) entry.second.content = image_ref(entry.second.content.id);
            if (entry.second.background.id >= 0) entry.second.background = image_ref(entry.second.background.id);
            if (entry.second.media >= 0) {
                MediaInfo info = media.info(entry.second.media);
                entry.second.media_w = info.width;
                entry.second.media_h = info.height;
            }
        }
    }

    bool in_document(const Node* target) const {
        if (!document) return false;
        std::vector<const Node*> stack{document.get()};
        while (!stack.empty()) {
            const Node* n = stack.back();
            stack.pop_back();
            if (n == target) return true;
            for (const auto& child : n->children) stack.push_back(child.get());
        }
        return false;
    }

    // Decodes finished: fire load / error on <img>, then lay out with the real sizes.
    void images_arrived() {
        images.collect();
        poll_loose_images();
        std::vector<int> done = images.take_finished();
        if (done.empty()) return;
        std::vector<std::pair<const Node*, bool>> events;
        for (const auto& entry : image_map) {
            const Node* node = entry.first;
            int id = entry.second.content.id;
            if (node->tag != "img" || id < 0 || std::find(done.begin(), done.end(), id) == done.end()) continue;
            events.emplace_back(node, images.info(id).ready);
        }
        for (const auto& event : events) {
            if (in_document(event.first)) js.fire(event.first, event.second ? "load" : "error", false, false);
        }
        show_favicon();
        after_js(true);
    }

    void start_media() {
        media.start([](const Url& url, const Url& referer, long long first, long long last, HttpResponse& out,
                       Url& final_url, std::string& err) {
            return http_get_range(url, first, last, &referer, out, final_url, err);
        }, g_wake_event);
        renderer.set_media(&media);
        js.set_media(&media);
        js.set_layout(this);
        js.set_console([this](const std::string& level, const std::string& text) {
            console_entries.emplace_back(level, text);
            if (console_entries.size() > 1000) {
                console_entries.pop_front();
                console_dropped++;
            }
        });
    }

    void start_extensions() {
        js.set_extensions(&extensions);
        js.set_animator(&animator);
        int w = 0, h = 0;
        viewport(w, h);
        extensions.start_backgrounds(w, h);
        pump_extensions();
    }

    // Routes messages between content scripts, extension pages, background pages and the browser.
    bool pump_extensions() {
        bool css_changed = false;
        ExtMessage message;
        for (int i = 0; i < 1000 && extensions.next_message(message); i++) {
            if (message.target == "browser") {
                if (message.kind == "navigate") {
                    Url target;
                    std::string err;
                    if (parse_url(message.json, target, err)) {
                        extension_navigation = target;
                        has_extension_navigation = true;
                    } else {
                        std::printf("extension navigation to %s failed: %s\n", message.json.c_str(), err.c_str());
                    }
                } else if (message.kind == "css") {
                    injected_css.push_back(message.json);
                    css_changed = true;
                } else if (message.kind == "css-remove") {
                    auto it = std::find(injected_css.begin(), injected_css.end(), message.json);
                    if (it != injected_css.end()) {
                        injected_css.erase(it);
                        css_changed = true;
                    }
                }
                continue;
            }
            bool delivered = message.target == "background" ? extensions.deliver_background(message)
                                                             : js.deliver(message);
            if (!delivered) extensions.undeliverable(message);
        }
        if (css_changed) {
            load_stylesheets();
            styled_width = styled_height = -1;
        }
        return css_changed;
    }

    // Layout for the page's JavaScript. A script that changes the page and then measures it gets a
    // fresh layout. Those layouts may take up to 50 ms of every 200 ms, so a script that measures in
    // a loop on a big page cannot freeze the window; past that it sees the last layout.
    void flush_for_js() {
        if (!layout_settled || flushing_for_js || !document) return;
        uint32_t now = SDL_GetTicks();
        if (now - js_flush_window >= 200) {
            js_flush_window = now;
            js_flush_spent = 0;
        }
        if (js_flush_spent >= 50) return;
        bool sheets_changed = false;
        if (!js.take_dirty(sheets_changed)) return;
        uint64_t started = SDL_GetPerformanceCounter();
        flushing_for_js = true;
        if (sheets_changed) load_stylesheets();
        if (focused_control && !is_connected(focused_control, document.get())) {
            focused_control = nullptr;
            SDL_StopTextInput();
        }
        update_title();
        queue_dom_restyle(sheets_changed);
        relayout();
        flushing_for_js = false;
        js_flush_spent += (double)(SDL_GetPerformanceCounter() - started) * 1000.0 / (double)SDL_GetPerformanceFrequency();
    }

    // Each element's border box, read back from the display list: blocks and atomic boxes leave an
    // exact marker; inline elements get the union of their text, and wrappers without a box of their
    // own the union of their content.
    void build_js_boxes() {
        if (js_boxes_generation == layout_generation) return;
        js_boxes_generation = layout_generation;
        js_boxes.clear();
        std::unordered_set<const Node*> exact;
        auto add = [&](const Node* node, int x, int y, int w, int h, bool fixed, bool is_exact) {
            if (!node || node->type != NodeType::Element) return;
            LayoutBox fresh;
            fresh.x = x;
            fresh.y = y;
            fresh.w = std::max(0, w);
            fresh.h = std::max(0, h);
            fresh.fixed = fixed;
            auto it = js_boxes.find(node);
            if (it == js_boxes.end()) {
                js_boxes.emplace(node, fresh);
                if (is_exact) exact.insert(node);
                return;
            }
            bool had = exact.count(node) > 0;
            if (is_exact && !had) {
                it->second = fresh;
                exact.insert(node);
                return;
            }
            if (!is_exact && had) return;
            LayoutBox& b = it->second;
            int right = std::max(b.x + b.w, fresh.x + fresh.w);
            int bottom = std::max(b.y + b.h, fresh.y + fresh.h);
            b.x = std::min(b.x, fresh.x);
            b.y = std::min(b.y, fresh.y);
            b.w = right - b.x;
            b.h = bottom - b.y;
        };
        // A turned box reports the upright rectangle around it, as getBoundingClientRect does.
        auto turned = [](int& x, int& y, int& w, int& h, float angle) {
            if (angle == 0) return;
            double rad = angle * 3.14159265358979323846 / 180.0;
            double c = std::fabs(std::cos(rad)), sn = std::fabs(std::sin(rad));
            int nw = (int)std::lround(w * c + h * sn);
            int nh = (int)std::lround(w * sn + h * c);
            x += (w - nw) / 2;
            y += (h - nh) / 2;
            w = nw;
            h = nh;
        };
        for (const RectCmd& r : display_list.rects) {
            if (!r.node) continue;
            bool pseudo = r.node->type == NodeType::Element && r.node->tag.compare(0, 2, "::") == 0;
            int x = r.x, y = r.y, w = r.w, h = r.h;
            turned(x, y, w, h, r.angle);
            add(real_node(r.node), x, y, w, h, r.fixed, r.marker && !pseudo);
        }
        for (const TextRun& t : display_list.texts) {
            const Node* node = real_node(t.node);
            if (node && node->type != NodeType::Element) node = node->parent;
            int x = t.x, y = t.y, w = t.w, h = t.h;
            turned(x, y, w, h, t.angle);
            add(node, x, y, w, h, t.fixed, false);
        }
        for (const WidgetBox& wb : display_list.widgets) add(real_node(wb.node), wb.x, wb.y, wb.w, wb.h, wb.fixed, false);
        std::vector<std::pair<const Node*, LayoutBox>> loose;
        for (const auto& e : js_boxes) {
            if (!exact.count(e.first)) loose.push_back(e);
        }
        for (const auto& e : loose) {
            for (const Node* p = e.first->parent; p && p->type == NodeType::Element && !exact.count(p); p = p->parent) {
                add(p, e.second.x, e.second.y, e.second.w, e.second.h, e.second.fixed, false);
            }
        }
    }

    bool layout_box(const Node* node, bool flush, LayoutBox& out) override {
        if (flush) flush_for_js();
        build_js_boxes();
        auto it = js_boxes.find(node);
        if (it == js_boxes.end()) return false;
        out = it->second;
        auto st = styles.find(node);
        if (st != styles.end()) {
            int cw = 0;
            for (const Node* p = node->parent; p && cw <= 0; p = p->parent) {
                auto pb = js_boxes.find(p);
                if (pb != js_boxes.end()) cw = pb->second.w;
            }
            for (int i = 0; i < 4; i++) {
                out.border[i] = std::max(0, st->second.border_width[i]);
                out.padding[i] = std::max(0, st->second.padding[i].resolve(cw));
            }
        }
        return true;
    }

    int layout_scroll() override { return scroll; }

    void layout_scroll_to(int y) override {
        flush_for_js();
        int before = scroll;
        scroll = y;
        clamp_scroll();
        if (scroll != before) needs_paint = true;
    }

    int layout_height() override {
        flush_for_js();
        return display_list.height;
    }

    bool layout_box_scroll(const Node* node, int& offset, int& extent) override {
        flush_for_js();
        for (const ScrollBox& sb : display_list.scrollers) {
            if (sb.node != node) continue;
            offset = sb.offset;
            extent = sb.extent;
            return true;
        }
        return false;
    }

    void layout_set_box_scroll(const Node* node, int offset) override {
        int& slot = box_scroll[node];
        int value = std::max(0, offset);
        if (slot == value) return;
        slot = value;
        if (layout_settled && !flushing_for_js) relayout();
    }

    const Node* layout_element_at(int x, int y) override {
        flush_for_js();
        int w = 0, h = 0;
        viewport(w, h);
        if (x < 0 || y < 0 || x >= w || y >= h) return nullptr;
        const Node* node = hit_test(x, y + scroll).node;
        while (node && node->type != NodeType::Element) node = node->parent;
        if (!node && document) node = find_first(document.get(), "body");
        return node;
    }

    static std::string css_color(uint32_t c) {
        char buf[48];
        std::snprintf(buf, sizeof(buf), "rgb(%u, %u, %u)", (unsigned)((c >> 16) & 255), (unsigned)((c >> 8) & 255),
                      (unsigned)(c & 255));
        return buf;
    }

    static std::string css_px(double v) {
        char buf[48];
        std::snprintf(buf, sizeof(buf), "%gpx", std::round(v * 100) / 100);
        return buf;
    }

    static const char* css_align(FlexAlign a) {
        switch (a) {
            case FlexAlign::Start: return "flex-start";
            case FlexAlign::End: return "flex-end";
            case FlexAlign::Center: return "center";
            case FlexAlign::Stretch: return "stretch";
            case FlexAlign::Baseline: return "baseline";
            case FlexAlign::SpaceBetween: return "space-between";
            case FlexAlign::SpaceAround: return "space-around";
            case FlexAlign::SpaceEvenly: return "space-evenly";
            case FlexAlign::Auto: return "auto";
            default: return "normal";
        }
    }

    // The computed value of transform, as the matrix() browsers report.
    static std::string transform_matrix(const ComputedStyle& s, int bw, int bh) {
        const Transform& t = s.transform;
        const Transform& u = s.individual;
        if (t.none && u.none) return "none";
        double sx = t.scale_x * u.scale_x, sy = t.scale_y * u.scale_y;
        double rad = (t.rotate_deg + u.rotate_deg) * 3.14159265358979323846 / 180.0;
        double tx = t.translate_x.resolve(bw) + u.translate_x.resolve(bw) + t.translate_x_of_h * bh / 100.0;
        double ty = t.translate_y.resolve(bh) + u.translate_y.resolve(bh) + t.translate_y_of_w * bw / 100.0;
        double m[6] = {sx * std::cos(rad), sx * std::sin(rad), -sy * std::sin(rad), sy * std::cos(rad), tx, ty};
        std::string out = "matrix(";
        for (int i = 0; i < 6; i++) {
            double v = std::fabs(m[i]) < 1e-9 ? 0.0 : m[i];
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%.6g", v);
            if (i) out += ", ";
            out += buf;
        }
        return out + ")";
    }

    bool layout_style(const Node* node, std::vector<std::pair<std::string, std::string>>& out) override {
        flush_for_js();
        auto it = styles.find(node);
        if (it == styles.end()) return false;
        const ComputedStyle& s = it->second;
        build_js_boxes();
        auto own = js_boxes.find(node);
        int cw = 0;
        for (const Node* p = node->parent; p && cw <= 0; p = p->parent) {
            auto pb = js_boxes.find(p);
            if (pb != js_boxes.end()) cw = pb->second.w;
        }
        if (cw <= 0) {
            int vh = 0;
            viewport(cw, vh);
        }
        auto add = [&](const char* k, const std::string& v) { out.emplace_back(k, v); };
        auto len = [&](const Length& l, const char* automatic) {
            return l.is_auto() ? std::string(automatic) : css_px(l.px + l.percent * cw / 100.0);
        };

        std::string display;
        if (s.display == DisplayKind::None) display = "none";
        else if (s.flex_container) display = s.display == DisplayKind::Inline ? "inline-flex" : "flex";
        else if (s.grid_container) display = s.display == DisplayKind::Inline ? "inline-grid" : "grid";
        else if (s.table_cell) display = "table-cell";
        else if (s.display == DisplayKind::ListItem) display = "list-item";
        else if (s.display == DisplayKind::Block) display = "block";
        else display = s.atomic ? "inline-block" : "inline";
        add("display", display);
        static const char* const positions[] = {"static", "relative", "absolute", "fixed", "sticky"};
        add("position", positions[(int)s.position]);
        add("visibility", s.visible ? "visible" : "hidden");
        char num[32];
        std::snprintf(num, sizeof(num), "%g", s.opacity);
        add("opacity", num);
        add("color", css_color(s.color));
        add("background-color", s.has_background ? css_color(s.background) : "rgba(0, 0, 0, 0)");
        add("background-image", s.background_image.url.empty() ? (s.gradient ? "linear-gradient()" : "none")
                                                                : "url(\"" + s.background_image.url + "\")");
        add("font-size", css_px(s.font_px));
        add("font-weight", std::to_string(s.bold && s.font_weight < 600 ? 700 : s.font_weight));
        add("font-style", s.italic ? "italic" : "normal");
        add("font-family", s.mono ? "monospace" : "sans-serif");
        add("line-height", s.line_height_mode == 0 ? std::string("normal") : css_px(std::round(s.font_px * 1.2)));
        static const char* const aligns[] = {"left", "center", "right"};
        add("text-align", aligns[(int)s.text_align]);
        static const char* const transforms[] = {"none", "uppercase", "lowercase", "capitalize"};
        add("text-transform", transforms[(int)s.text_transform]);
        add("white-space", s.pre ? "pre" : s.nowrap ? "nowrap" : "normal");
        add("text-overflow", s.text_ellipsis ? "ellipsis" : "clip");
        const char* overflow = s.overflow_scroll ? "auto" : s.overflow_hidden ? "hidden" : "visible";
        add("overflow", overflow);
        add("overflow-x", overflow);
        add("overflow-y", overflow);
        add("box-sizing", s.border_box ? "border-box" : "content-box");
        add("z-index", s.position == Position::Static ? std::string("auto") : std::to_string(s.z_index));
        add("float", s.floating ? (s.float_right ? "right" : "left") : "none");
        add("flex-direction", s.flex_column ? (s.flex_reverse ? "column-reverse" : "column")
                                            : (s.flex_reverse ? "row-reverse" : "row"));
        add("flex-wrap", s.flex_wrap ? "wrap" : "nowrap");
        add("justify-content", css_align(s.justify_content));
        add("align-items", css_align(s.align_items));
        add("align-self", css_align(s.align_self));
        std::snprintf(num, sizeof(num), "%g", s.flex_grow);
        add("flex-grow", num);
        std::snprintf(num, sizeof(num), "%g", s.flex_shrink);
        add("flex-shrink", num);
        add("flex-basis", len(s.flex_basis, "auto"));
        add("order", std::to_string(s.order));
        add("row-gap", css_px(s.row_gap.resolve(cw)));
        add("column-gap", css_px(s.column_gap.resolve(cw)));
        static const char* const fits[] = {"fill", "contain", "cover", "none", "scale-down"};
        add("object-fit", fits[(int)s.object_fit]);
        static const char* const sides[] = {"top", "right", "bottom", "left"};
        int pad[4], border[4];
        for (int i = 0; i < 4; i++) {
            pad[i] = std::max(0, s.padding[i].resolve(cw));
            border[i] = std::max(0, s.border_width[i]);
            std::string side = sides[i];
            out.emplace_back("margin-" + side, css_px(s.margin[i].resolve(cw)));
            out.emplace_back("padding-" + side, css_px(pad[i]));
            out.emplace_back("border-" + side + "-width", css_px(border[i]));
            out.emplace_back("border-" + side + "-style", border[i] > 0 ? "solid" : "none");
            out.emplace_back("border-" + side + "-color", css_color(s.border_color_set[i] ? s.border_color[i] : s.color));
        }
        const Length* offsets[] = {&s.top_len, &s.right_len, &s.bottom_len, &s.left_len};
        for (int i = 0; i < 4; i++) {
            out.emplace_back(sides[i], s.position == Position::Static ? std::string("auto") : len(*offsets[i], "auto"));
        }
        bool sized = own != js_boxes.end() && s.display != DisplayKind::None &&
                     (s.display != DisplayKind::Inline || s.atomic || s.flex_container || s.grid_container);
        if (sized) {
            int w = own->second.w, h = own->second.h;
            if (!s.border_box) {
                w -= pad[1] + pad[3] + border[1] + border[3];
                h -= pad[0] + pad[2] + border[0] + border[2];
            }
            add("width", css_px(std::max(0, w)));
            add("height", css_px(std::max(0, h)));
        } else {
            add("width", "auto");
            add("height", "auto");
        }
        add("max-width", len(s.max_width, "none"));
        add("max-height", len(s.max_height, "none"));
        add("min-width", "0px");
        add("min-height", "0px");
        add("transform", transform_matrix(s, own != js_boxes.end() ? own->second.w : 0,
                                          own != js_boxes.end() ? own->second.h : 0));
        add("pointer-events", "auto");
        add("direction", "ltr");
        add("writing-mode", "horizontal-tb");
        add("animation-name", "none");
        add("animation-duration", "0s");
        add("transition-duration", "0s");
        add("transition-property", "all");
        add("filter", "none");
        add("clip-path", "none");
        add("content", "normal");
        add("cursor", "auto");
        return true;
    }

    std::string layout_variable(const Node* node, const std::string& name) override {
        auto it = styles.find(node);
        if (it == styles.end() || !it->second.variables) return "";
        const std::string* v = it->second.variables->find(name);
        if (!v) return "";
        size_t start = v->find_first_not_of(" \t\n\r");
        return start == std::string::npos ? "" : v->substr(start);
    }

    int layout_generation_id() override { return layout_generation; }

    // Remembers what script changed, so relayout restyles those subtrees instead of the page.
    void queue_dom_restyle(bool sheets_changed) {
        std::vector<const Node*> roots;
        bool partial = js.take_restyle_roots(roots) && !sheets_changed;
        if (pending_restyle_all) return;
        if (!partial) {
            pending_restyle_all = true;
            pending_restyle.clear();
            return;
        }
        for (const Node* root : roots) {
            if (root->type != NodeType::Element) {
                pending_restyle_all = true;
                pending_restyle.clear();
                return;
            }
            if (std::find(pending_restyle.begin(), pending_restyle.end(), root) == pending_restyle.end()) {
                pending_restyle.push_back(root);
            }
        }
        if (pending_restyle.size() > 64) {
            pending_restyle_all = true;
            pending_restyle.clear();
        }
    }

    void relayout() {
        int w = 0, h = 0;
        viewport(w, h);
        js.set_viewport(w, h);
        double now = animation_clock_ms();
        std::vector<const Node*> roots;
        bool rebuild = w != styled_width || h != styled_height || !style_resolver.ready();
        bool full = rebuild || pending_restyle_all;
        bool partial = !full && dynamic_state_matters(&roots);
        if (partial && roots.empty()) {
            full = true;
            partial = false;
        }
        bool dom_partial = false;
        if (!full && !pending_restyle.empty()) {
            for (const Node* root : pending_restyle) {
                if (is_connected(root, document.get())) roots.push_back(root);
            }
            dom_partial = true;
            partial = true;
        }
        pending_restyle.clear();
        pending_restyle_all = false;
        if (full || partial) {
            if (hover_node && !in_document(hover_node)) hover_node = nullptr;
            if (active_node && !in_document(active_node)) active_node = nullptr;
            set_dynamic_state(hover_node, active_node, focused_control);
            StyleMap previous;
            if (full) {
                previous = std::move(styles);
                if (rebuild) {
                    style_resolver.build(stylesheets, w, h);
                    dynamic_selectors.build(stylesheets);
                    dynamic_rules = !dynamic_selectors.empty();
                }
                styles = style_resolver.compute(document.get());
                request_fonts();
            } else {
                previous = styles;
                if (!roots.empty()) style_resolver.restyle(roots, styles);
                if (dom_partial) request_fonts();
            }
            set_dynamic_state(nullptr, nullptr, nullptr);
            animator.restyled(previous, styles, now);
            styled_hover = hover_node;
            styled_active = active_node;
            styled_focus = focused_control;
            styled_width = w;
            styled_height = h;
            images_dirty = true;
        }
        animator.apply(styles, document.get(), w, h, now);
        if (images_dirty) {
            gather_images();
        } else {
            refresh_image_refs();
        }
        display_list = layout_document(document.get(), styles, w, renderer, focused_control, &image_map, h,
                                       &box_scroll);
        if (settings.force_dark_pages && current.scheme != "about") darken_page(display_list);
        layout_frames();
        layout_generation++;
        if (find_bar.is_open()) refresh_find(false);
        clamp_scroll();
        needs_paint = true;
    }

    struct Hit {
        const Node* node = nullptr;
        bool widget = false;
        WidgetBox box;
        bool text = false;
        std::string href;
    };

    template <typename T>
    static bool inside_clip(const T& item, int x, int y) {
        if (item.clip_w < 0) return true;
        int cx = item.x + item.clip_x;
        int cy = item.y + item.clip_y;
        return x >= cx && x < cx + item.clip_w && y >= cy && y < cy + item.clip_h;
    }

    static const Node* real_node(const Node* node) {
        while (node && node->type == NodeType::Element && node->tag.compare(0, 2, "::") == 0) node = node->parent;
        return node;
    }

    Hit hit_test(int x, int doc_y) const {
        Hit hit;
        int view_y = doc_y - scroll;
        auto over = [&](const auto& item, int w, int h) {
            int y = item.fixed ? view_y : doc_y;
            return x >= item.x && x < item.x + w && y >= item.y && y < item.y + h && inside_clip(item, x, y);
        };
        for (int pass = 0; pass < 2; pass++) {
            bool fixed = pass == 0;
            for (const WidgetBox& box : display_list.widgets) {
                if (box.fixed == fixed && over(box, box.w, box.h)) {
                    hit.node = box.node;
                    hit.widget = true;
                    hit.box = box;
                    return hit;
                }
            }
            for (auto it = display_list.texts.rbegin(); it != display_list.texts.rend(); ++it) {
                const TextRun& run = *it;
                if (run.fixed == fixed && !run.hidden && over(run, run.w, run.h)) {
                    hit.node = real_node(run.node);
                    hit.text = true;
                    hit.href = run.href;
                    return hit;
                }
            }
            for (auto it = display_list.rects.rbegin(); it != display_list.rects.rend(); ++it) {
                const RectCmd& r = *it;
                if (!r.marker && r.fixed == fixed && r.node && over(r, r.w, r.h)) {
                    hit.node = real_node(r.node);
                    return hit;
                }
            }
        }
        return hit;
    }

    static std::string link_href(const Node* node) {
        for (const Node* n = node; n; n = n->parent) {
            if (n->type == NodeType::Element && n->tag == "a" && n->attrs.count("href")) return n->attr("href");
        }
        return "";
    }

    static std::string link_target(const Node* node) {
        for (const Node* n = node; n; n = n->parent) {
            if (n->type == NodeType::Element && n->tag == "a" && n->attrs.count("href")) return n->attr("target");
        }
        return "";
    }

    static WidgetKind control_kind(const Node* control) {
        if (control->tag == "textarea") return WidgetKind::TextArea;
        if (control->tag == "select") return WidgetKind::Select;
        if (control->tag == "button") return WidgetKind::Button;
        std::string type = lower(control->attr("type"));
        if (type == "checkbox") return WidgetKind::Checkbox;
        if (type == "radio") return WidgetKind::Radio;
        if (type == "submit" || type == "reset" || type == "button" || type == "image" || type == "file") {
            return WidgetKind::Button;
        }
        return WidgetKind::TextField;
    }

    static bool is_form_control(const Node* node) {
        if (!node || node->type != NodeType::Element) return false;
        const std::string& tag = node->tag;
        if (tag == "input") return lower(node->attr("type")) != "hidden";
        return tag == "select" || tag == "textarea" || tag == "button";
    }

    static const Node* first_control(const Node* node) {
        for (const auto& child : node->children) {
            if (is_form_control(child.get())) return child.get();
            if (const Node* found = first_control(child.get())) return found;
        }
        return nullptr;
    }

    // The control a <label> stands for: its for="id" target, or the first control inside it.
    const Node* label_control(const Node* node) const {
        for (const Node* n = node; n; n = n->parent) {
            if (n->type != NodeType::Element || n->tag != "label") continue;
            const std::string& id = n->attr("for");
            const Node* control = id.empty() ? first_control(n) : find_by_id(document.get(), id);
            return is_form_control(control) ? control : nullptr;
        }
        return nullptr;
    }

    void activate_control(const Node* control) {
        for (const WidgetBox& box : display_list.widgets) {
            if (box.node == control) {
                if (box.kind != WidgetKind::Select) activate(box);
                return;
            }
        }
        WidgetBox box;
        box.node = control;
        box.kind = control_kind(control);
        if (box.kind != WidgetKind::Select) activate(box);
    }

    void update_cursor() {
        if (mouse_x < 0 || mouse_y < 0) return;
        if (in_popup(mouse_x, mouse_y)) {
            renderer.set_cursor(Cursor::Default);
            set_hovered_link("");
            return;
        }
        if (mouse_y < kToolbarHeight || chrome.in_menu(mouse_x, mouse_y) || chrome.in_suggestions(mouse_x, mouse_y)) {
            int part = chrome.cursor_at(mouse_x, mouse_y);
            renderer.set_cursor(part == 1 ? Cursor::Text : part == 2 ? Cursor::Pointer : Cursor::Default);
            set_hovered_link("");
            set_hover(nullptr);
            return;
        }
        if (find_bar.contains(mouse_x, mouse_y)) {
            renderer.set_cursor(find_bar.over_field(mouse_x, mouse_y) ? Cursor::Text : Cursor::Pointer);
            set_hovered_link("");
            set_hover(nullptr);
            return;
        }
        Hit hit = hit_test(to_css(mouse_x), to_css(mouse_y - kToolbarHeight) + scroll);
        auto found = hit.node ? styles.find(hit.node) : styles.end();
        const ComputedStyle* s = found == styles.end() ? nullptr : &found->second;
        Cursor cursor = s ? s->cursor : Cursor::Auto;
        int custom = -1;
        if (s && !s->cursor_url.empty()) {
            custom = request_image(s->cursor_url);
            if (custom >= 0 && !images.info(custom).ready) custom = -1;
        }
        if (cursor == Cursor::Auto) {
            if (hit.widget) {
                bool typing = hit.box.kind == WidgetKind::TextField || hit.box.kind == WidgetKind::TextArea;
                cursor = typing ? Cursor::Text : Cursor::Default;
            } else if (!hit.href.empty() || !link_href(hit.node).empty()) {
                cursor = Cursor::Pointer;
            } else {
                cursor = hit.text ? Cursor::Text : Cursor::Default;
            }
        }
        renderer.set_cursor(cursor, custom, s ? s->cursor_hot_x : 0, s ? s->cursor_hot_y : 0);
        set_hovered_link(hit.widget ? "" : hit.href.empty() ? link_href(hit.node) : hit.href);
        set_hover(hit.node);
    }

    void set_hover(const Node* node) {
        if (node == hover_node) return;
        hover_node = node;
        if (dynamic_state_matters()) relayout();
    }

    void press(const Node* node) {
        active_node = node;
        if (dynamic_state_matters()) relayout();
    }

    void release_active() {
        if (!active_node) return;
        active_node = nullptr;
        if (dynamic_state_matters()) relayout();
    }

    bool state_nodes_changed(const Node* before, const Node* after, std::vector<const Node*>& changed) const {
        if (before == after) return true;
        if ((before && !in_document(before)) || (after && !in_document(after))) return false;
        std::unordered_set<const Node*> old_chain, new_chain;
        for (const Node* n = before; n; n = n->parent) old_chain.insert(n);
        for (const Node* n = after; n; n = n->parent) new_chain.insert(n);
        for (const Node* n = before; n; n = n->parent) {
            if (n == before || !new_chain.count(n)) changed.push_back(n);
        }
        for (const Node* n = after; n; n = n->parent) {
            if (n == after || !old_chain.count(n)) changed.push_back(n);
        }
        return true;
    }

    bool dynamic_state_matters(std::vector<const Node*>* roots_out = nullptr) {
        if (!dynamic_rules) return false;
        if (hover_node == styled_hover && active_node == styled_active && focused_control == styled_focus) {
            return false;
        }
        std::vector<const Node*> hovered, activated, focused, roots;
        if (!state_nodes_changed(styled_hover, hover_node, hovered) ||
            !state_nodes_changed(styled_active, active_node, activated) ||
            !state_nodes_changed(styled_focus, focused_control, focused)) {
            if (roots_out) roots_out->clear();
            return true;
        }
        dynamic_selectors.affected(hovered, DynamicSelectors::kHover, roots);
        dynamic_selectors.affected(activated, DynamicSelectors::kActive, roots);
        dynamic_selectors.affected(focused, DynamicSelectors::kFocus, roots);
        if (!roots.empty()) {
            if (roots_out) *roots_out = std::move(roots);
            return true;
        }
        styled_hover = hover_node;
        styled_active = active_node;
        styled_focus = focused_control;
        return false;
    }

    bool scroll_box_at(int mx, int my, int delta) {
        if (mx < 0 || my < kToolbarHeight || delta == 0) return false;
        int x = to_css(mx);
        int view_y = to_css(my - kToolbarHeight);
        int doc_y = view_y + scroll;
        if (scroll_frame_at(x, view_y, doc_y, delta)) return true;
        const ScrollBox* best = nullptr;
        for (const ScrollBox& b : display_list.scrollers) {
            int y = b.fixed ? view_y : doc_y;
            if (x < b.x || x >= b.x + b.w || y < b.y || y >= b.y + b.h) continue;
            int room = delta > 0 ? b.extent - b.offset : b.offset;
            if (room <= 0) continue;
            if (!best || (long long)b.w * b.h < (long long)best->w * best->h) best = &b;
        }
        if (!best) return false;
        box_scroll[best->node] = std::clamp(best->offset + delta, 0, best->extent);
        relayout();
        return true;
    }

    void mouse_moved(int x, int y) {
        mouse_x = x;
        mouse_y = y;
        if (chrome.hover(x, y)) needs_paint = true;
        if (popup.open) {
            int over = popup_item_at(x, y);
            if (over >= 0 && over != popup.hover) {
                popup.hover = over;
                needs_paint = true;
            }
        }
        drag_selection(x, y);
        update_cursor();
    }

    void clamp_scroll() {
        int w = 0, h = 0;
        viewport(w, h);
        int max_scroll = display_list.height - h;
        if (max_scroll < 0) max_scroll = 0;
        if (scroll > max_scroll) scroll = max_scroll;
        if (scroll < 0) scroll = 0;
    }

    void scroll_by(int delta) {
        close_popup();
        int before = scroll;
        scroll += delta;
        clamp_scroll();
        if (scroll != before) needs_paint = true;
    }

    void handle(ChromeAction action) {
        switch (action) {
            case ChromeAction::Navigate: {
                std::string typed = chrome.text();
                if (typed.empty()) {
                    chrome.set_url(current.to_string());
                } else {
                    navigate(typed);
                }
                break;
            }
            case ChromeAction::Back: back(); break;
            case ChromeAction::Forward: forward(); break;
            case ChromeAction::Reload:
                if (nav.job) {
                    stop();
                } else {
                    reload();
                }
                break;
            case ChromeAction::Home: go_home(); break;
            case ChromeAction::ZoomIn: zoom_step(1); break;
            case ChromeAction::ZoomOut: zoom_step(-1); break;
            case ChromeAction::ZoomReset: set_zoom(settings.default_zoom); break;
            case ChromeAction::Bookmark: toggle_bookmark(); break;
            case ChromeAction::Find: open_find(); break;
            case ChromeAction::Bookmarks: open_internal("bookmarks"); break;
            case ChromeAction::History: open_internal("history"); break;
            case ChromeAction::Settings: open_internal("settings"); break;
            case ChromeAction::About: open_internal("vasco"); break;
            case ChromeAction::ViewSource: view_source(); break;
            case ChromeAction::FullScreen: renderer.toggle_fullscreen(); break;
            case ChromeAction::Exit: {
                SDL_Event quit{};
                quit.type = SDL_QUIT;
                SDL_PushEvent(&quit);
                break;
            }
            case ChromeAction::NewTab: new_tab(); break;
            case ChromeAction::NewIncognito: launch_incognito_window(); break;
            case ChromeAction::SelectTab: switch_to(chrome.clicked_tab()); break;
            case ChromeAction::CloseTab: close_tab(chrome.clicked_tab()); break;
            case ChromeAction::None: break;
        }
        needs_paint = true;
    }

    void focus_control(const Node* node) {
        if (chrome.focused()) chrome.blur();
        find_bar.blur();
        focused_control = node;
        SDL_StartTextInput();
        relayout();
    }

    void blur_control() {
        if (!focused_control) return;
        focused_control = nullptr;
        SDL_StopTextInput();
        relayout();
    }

    void focus_next_field() {
        std::vector<const Node*> fields;
        for (const WidgetBox& box : display_list.widgets) {
            if (box.kind == WidgetKind::TextField || box.kind == WidgetKind::TextArea) {
                fields.push_back(box.node);
            }
        }
        if (fields.empty()) return;
        size_t next = 0;
        for (size_t i = 0; i < fields.size(); i++) {
            if (fields[i] == focused_control) next = (i + 1) % fields.size();
        }
        focus_control(fields[next]);
    }

    void submit(const Node* control) {
        const Node* form = form_owner(control);
        if (!form) {
            std::printf("this field is not inside a form\n");
            return;
        }
        bool prevented = js.fire(form, "submit");
        if (after_js() || prevented) return;
        capture_login(form);
        const Node* submitter = is_submit_button(control) ? control : default_button(form);
        FormSubmission submission;
        std::string err;
        if (!build_submission(form, submitter, current, submission, err)) {
            std::printf("could not submit form: %s\n", err.c_str());
            return;
        }
        std::printf("%s %s\n", submission.post ? "POST" : "GET",
                    submission.url.to_string().c_str());
        load(submission.url, true, submission.post ? &submission : nullptr);
    }

    void activate(const WidgetBox& box) {
        bool prevented = js.fire(box.node, "click");
        if (after_js() || prevented) return;
        if (box.kind == WidgetKind::TextField || box.kind == WidgetKind::TextArea) {
            focus_control(box.node);
            return;
        }
        if (focused_control) {
            focused_control = nullptr;
            SDL_StopTextInput();
        }

        Node* node = editable(box.node);
        switch (box.kind) {
            case WidgetKind::Checkbox: toggle_checkbox(node); break;
            case WidgetKind::Radio: check_radio(node); break;
            case WidgetKind::Select: open_select_popup(box); return;
            case WidgetKind::Button:
                if (is_submit_button(node)) {
                    submit(node);
                    return;
                }
                break;
            default: break;
        }
        if (box.kind != WidgetKind::Button) {
            js.fire(node, "input", true, false);
            js.fire(node, "change", true, false);
        }
        after_js(true);
    }

    void control_key(SDL_Keycode key, bool ctrl) {
        Node* node = editable(focused_control);
        switch (key) {
            case SDLK_ESCAPE:
                blur_control();
                return;
            case SDLK_TAB:
                focus_next_field();
                return;
            case SDLK_RETURN:
            case SDLK_KP_ENTER:
                if (node->tag == "textarea") {
                    insert_text(node, "\n");
                    break;
                }
                submit(node);
                return;
            case SDLK_BACKSPACE:
                delete_last_char(node);
                break;
            case SDLK_v:
                if (!ctrl) return;
                if (char* clip = SDL_GetClipboardText()) {
                    insert_text(node, clip);
                    SDL_free(clip);
                }
                break;
            default:
                return;
        }
        js.fire(node, "input", true, false);
        after_js(true);
    }

    void type_text(const char* text) {
        if (!focused_control) return;
        insert_text(editable(focused_control), text);
        js.fire(focused_control, "input", true, false);
        after_js(true);
    }

    void click(int mouse_x, int mouse_y, int clicks = 1) {
        if (popup.open) {
            int index = popup_item_at(mouse_x, mouse_y);
            if (index >= 0) {
                choose_popup(index);
            } else if (!in_popup(mouse_x, mouse_y)) {
                close_popup();
            }
            return;
        }
        if (chrome.in_suggestions(mouse_x, mouse_y)) {
            handle(chrome.click(mouse_x, mouse_y, renderer));
            return;
        }
        if (chrome.menu_open()) {
            handle(chrome.click(mouse_x, mouse_y, renderer));
            return;
        }
        if (find_bar.contains(mouse_x, mouse_y)) {
            if (chrome.focused()) chrome.blur();
            blur_control();
            find_action(find_bar.click(mouse_x, mouse_y));
            return;
        }
        find_bar.blur();
        if (mouse_y < kToolbarHeight) {
            if (focused_control) {
                focused_control = nullptr;
                SDL_StopTextInput();
                relayout();
            }
            handle(chrome.click(mouse_x, mouse_y, renderer));
            return;
        }
        if (chrome.focused()) {
            chrome.blur();
            needs_paint = true;
        }

        int doc_y = to_css(mouse_y - kToolbarHeight) + scroll;
        if (media_click(to_css(mouse_x), doc_y)) return;
        Hit hit = hit_test(to_css(mouse_x), doc_y);
        press(hit.node);
        clear_selection();
        if (hit.widget) {
            activate(hit.box);
            return;
        }
        blur_control();
        if (hit.href.empty() && link_href(hit.node).empty()) begin_selection(to_css(mouse_x), doc_y, clicks);

        const Node* target = hit.node;
        std::string href = hit.href.empty() ? link_href(target) : hit.href;
        if (!target && href.empty()) return;
        bool ctrl_click = (SDL_GetModState() & KMOD_CTRL) != 0;
        bool in_new_tab = !href.empty() && (ctrl_click || lower(link_target(target)) == "_blank");
        bool prevented = target && js.fire(target, "click");
        if (after_js() || prevented) return;
        if (href.empty()) {
            const Node* control = target && in_document(target) ? label_control(target) : nullptr;
            if (control) activate_control(control);
            return;
        }
        if (in_new_tab) {
            open_link_in_tab(href, ctrl_click);
            return;
        }
        follow_link(href);
    }

    static std::string cut_utf8(const std::string& s, size_t n) {
        if (s.size() <= n) return s;
        while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) n--;
        return s.substr(0, n);
    }

    std::string fit_label(std::string text, int max_w, const FontKey& font) {
        text = cut_utf8(text, 200);
        if (renderer.measure(text, font) <= max_w) return text;
        while (!text.empty() && renderer.measure(text + "...", font) > max_w) {
            while (!text.empty() && ((unsigned char)text.back() & 0xC0) == 0x80) text.pop_back();
            if (!text.empty()) text.pop_back();
        }
        return text + "...";
    }

    // ---- Text selection. Points are kept in page coordinates, so a relayout keeps the selection.

    static bool selectable(const TextRun& run) {
        return !run.hidden && !run.fixed && run.alpha > 0 && !run.text.empty();
    }

    size_t offset_in_run(const TextRun& run, int x) {
        size_t i = 0;
        int left = 0;
        while (i < run.text.size()) {
            size_t next = i + 1;
            while (next < run.text.size() && ((unsigned char)run.text[next] & 0xC0) == 0x80) next++;
            int right = renderer.measure(run.text.substr(0, next), run.font);
            if (x < (left + right) / 2) return i;
            left = right;
            i = next;
        }
        return run.text.size();
    }

    // The character under a point, or the end of the last run before it in reading order.
    TextPos text_pos_at(int x, int y) {
        TextPos after;
        const std::vector<TextRun>& texts = display_list.texts;
        for (int i = 0; i < (int)texts.size(); i++) {
            const TextRun& r = texts[i];
            if (!selectable(r)) continue;
            if (y >= r.y && y < r.y + r.h && x >= r.x && x < r.x + r.w) {
                return TextPos{i, offset_in_run(r, x - r.x), true};
            }
            if (y >= r.y + r.h || (y >= r.y && x >= r.x + r.w)) after = TextPos{i, r.text.size(), false};
        }
        return after;
    }

    void begin_selection(int x, int y, int clicks) {
        sel_anchor = PagePoint{x, y};
        sel_focus = sel_anchor;
        has_selection = false;
        select_everything = false;
        selecting = clicks < 2;
        if (selecting) {
            SDL_CaptureMouse(SDL_TRUE);
            return;
        }
        TextPos at = text_pos_at(x, y);
        if (at.run < 0 || !at.inside) return;
        const TextRun& r = display_list.texts[at.run];
        int left = r.x, right = r.x + r.w;
        if (clicks >= 3) {
            for (const TextRun& t : display_list.texts) {
                if (!selectable(t) || t.y >= r.y + r.h || t.y + t.h <= r.y) continue;
                left = std::min(left, t.x);
                right = std::max(right, t.x + t.w);
            }
        }
        sel_anchor = PagePoint{left, r.y + 1};
        sel_focus = PagePoint{right, r.y + 1};
        has_selection = true;
        needs_paint = true;
    }

    void drag_selection(int mx, int my) {
        if (!selecting) return;
        if (!(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK)) {
            end_selection();
            return;
        }
        int win_w = 0, win_h = 0;
        renderer.window_size(win_w, win_h);
        if (my < kToolbarHeight) {
            scroll_by(-to_css(kToolbarHeight - my));
        } else if (my > win_h - 4) {
            scroll_by(to_css(my - win_h + 4));
        }
        int y = std::clamp(my, kToolbarHeight, std::max(kToolbarHeight, win_h - 1));
        sel_focus = PagePoint{to_css(mx), to_css(y - kToolbarHeight) + scroll};
        has_selection = std::abs(sel_focus.x - sel_anchor.x) > 2 || std::abs(sel_focus.y - sel_anchor.y) > 2;
        needs_paint = true;
    }

    void end_selection() {
        if (selecting) SDL_CaptureMouse(SDL_FALSE);
        selecting = false;
    }

    void clear_selection() {
        if (has_selection) needs_paint = true;
        end_selection();
        has_selection = false;
        select_everything = false;
    }

    void select_all_text() {
        clear_selection();
        has_selection = !display_list.texts.empty();
        select_everything = has_selection;
        needs_paint = true;
    }

    bool selection_range(TextPos& from, TextPos& to) {
        if (!has_selection || display_list.texts.empty()) return false;
        if (select_everything) {
            from = TextPos{0, 0, false};
            to = TextPos{(int)display_list.texts.size() - 1, std::string::npos, false};
            return true;
        }
        from = text_pos_at(sel_anchor.x, sel_anchor.y);
        to = text_pos_at(sel_focus.x, sel_focus.y);
        if (to.run < from.run || (to.run == from.run && to.offset < from.offset)) std::swap(from, to);
        if (from.run < 0) from = TextPos{0, 0, false};
        return to.run >= 0 && (from.run != to.run || from.offset != to.offset);
    }

    template <typename Visit>
    void for_each_selected(Visit visit) {
        TextPos from, to;
        if (!selection_range(from, to)) return;
        for (int i = from.run; i <= to.run && i < (int)display_list.texts.size(); i++) {
            const TextRun& r = display_list.texts[i];
            if (!selectable(r)) continue;
            size_t a = i == from.run ? std::min(from.offset, r.text.size()) : 0;
            size_t b = i == to.run ? std::min(to.offset, r.text.size()) : r.text.size();
            if (a < b) visit(r, a, b);
        }
    }

    std::string selected_text() {
        std::string out;
        const TextRun* prev = nullptr;
        for_each_selected([&](const TextRun& r, size_t a, size_t b) {
            if (prev) {
                bool same_line = r.y < prev->y + prev->h && r.y + r.h > prev->y;
                if (!same_line) {
                    out += '\n';
                } else if (r.x > prev->x + prev->w + 1) {
                    out += ' ';
                }
            }
            out.append(r.text, a, b - a);
            prev = &r;
        });
        return out;
    }

    void copy_selection() {
        std::string text = selected_text();
        if (!text.empty()) SDL_SetClipboardText(text.c_str());
    }

    DisplayList selection_highlights() {
        DisplayList dl;
        const TextRun* prev = nullptr;
        for_each_selected([&](const TextRun& r, size_t a, size_t b) {
            int left = a == 0 ? 0 : renderer.measure(r.text.substr(0, a), r.font);
            int right = b >= r.text.size() ? r.w : renderer.measure(r.text.substr(0, b), r.font);
            if (prev && a == 0 && !dl.rects.empty() && r.y < prev->y + prev->h && r.y + r.h > prev->y) {
                RectCmd& last = dl.rects.back();
                int gap = r.x - (last.x + last.w);
                if (gap > 0 && gap < 40) last.w += gap;
            }
            RectCmd box;
            box.x = r.x + left;
            box.y = r.y;
            box.w = std::max(1, right - left);
            box.h = r.h;
            box.color = 0xB3D7FF;
            box.layer = r.layer;
            if (r.clip_w >= 0) {
                box.clip_x = r.clip_x - left;
                box.clip_y = r.clip_y;
                box.clip_w = r.clip_w;
                box.clip_h = r.clip_h;
            }
            dl.rects.push_back(box);
            prev = &r;
        });
        return zoom == 100 ? dl : scale_list(dl, zoom);
    }

    // ---- Popups: the right-click menu and <select> lists.

    static int popup_row_height(const PopupItem& item) { return item.label.empty() ? 9 : kPopupRow; }

    int popup_total_height() const {
        int h = 8;
        int end = std::min((int)popup.items.size(), popup.first + popup.visible);
        for (int i = popup.first; i < end; i++) h += popup_row_height(popup.items[i]);
        return h;
    }

    bool in_popup(int mx, int my) const {
        return popup.open && mx >= popup.x && mx < popup.x + popup.w && my >= popup.y &&
               my < popup.y + popup_total_height();
    }

    int popup_item_at(int mx, int my) const {
        if (!popup.open || mx < popup.x || mx >= popup.x + popup.w) return -1;
        int y = popup.y + 4;
        int end = std::min((int)popup.items.size(), popup.first + popup.visible);
        for (int i = popup.first; i < end; i++) {
            const PopupItem& item = popup.items[i];
            int h = popup_row_height(item);
            if (my >= y && my < y + h) return item.label.empty() || !item.enabled ? -1 : i;
            y += h;
        }
        return -1;
    }

    void open_popup(int x, int y, std::vector<PopupItem> items, const Node* node, bool is_select, int min_w,
                    int flip_y) {
        int win_w = 0, win_h = 0;
        renderer.window_size(win_w, win_h);
        FontKey font;
        font.px = 14;
        font.bold = true;
        int w = std::max(min_w, 160);
        for (const PopupItem& item : items) w = std::max(w, renderer.measure(cut_utf8(item.label, 200), font) + 44);
        w = std::min(w, std::max(160, win_w - 16));
        popup = Popup{};
        popup.open = true;
        popup.is_select = is_select;
        popup.node = node;
        popup.items = std::move(items);
        int room = std::max(kPopupRow + 8, win_h - kToolbarHeight - 8);
        int used = 8;
        for (const PopupItem& item : popup.items) {
            if (popup.visible > 0 && used + popup_row_height(item) > room) break;
            used += popup_row_height(item);
            popup.visible++;
        }
        if (is_select) {
            for (int i = 0; i < (int)popup.items.size(); i++) {
                if (popup.items[i].checked) popup.hover = i;
            }
            if (popup.hover >= popup.visible) popup.first = popup.hover - popup.visible + 1;
        }
        int h = popup_total_height();
        popup.w = w;
        popup.x = std::max(4, std::min(x, win_w - w - 4));
        popup.y = y + h <= win_h ? y : std::max(kToolbarHeight, flip_y - h);
        needs_paint = true;
    }

    void close_popup() {
        if (popup.open) needs_paint = true;
        popup = Popup{};
    }

    void move_popup_hover(int step) {
        int n = (int)popup.items.size();
        if (n == 0) return;
        int i = popup.hover;
        for (int tries = 0; tries < n; tries++) {
            i = i < 0 ? (step > 0 ? 0 : n - 1) : (i + step + n) % n;
            if (!popup.items[i].label.empty() && popup.items[i].enabled) break;
        }
        popup.hover = i;
        if (i < popup.first) popup.first = i;
        if (i >= popup.first + popup.visible) popup.first = i - popup.visible + 1;
        needs_paint = true;
    }

    bool popup_wheel(int wheel_y) {
        if (!popup.open) return false;
        if (!in_popup(mouse_x, mouse_y)) {
            close_popup();
            return false;
        }
        int max_first = std::max(0, (int)popup.items.size() - popup.visible);
        popup.first = std::clamp(popup.first - wheel_y, 0, max_first);
        needs_paint = true;
        return true;
    }

    void choose_option(const Node* select, int index) {
        if (!select || !in_document(select)) return;
        std::vector<const Node*> options = select_options(select);
        if (index < 0 || index >= (int)options.size()) return;
        for (const Node* option : options) editable(option)->attrs.erase("selected");
        editable(options[index])->attrs["selected"] = "";
        Node* node = editable(select);
        js.fire(node, "input", true, false);
        js.fire(node, "change", true, false);
        after_js(true);
    }

    void open_select_popup(const WidgetBox& box) {
        std::vector<const Node*> options = select_options(box.node);
        if (options.empty()) return;
        const Node* chosen = selected_option(box.node);
        std::vector<PopupItem> items;
        for (size_t i = 0; i < options.size(); i++) {
            PopupItem item;
            item.label = collapse_whitespace(text_content(options[i]));
            if (item.label.empty()) item.label = options[i]->attr("label");
            if (item.label.empty()) item.label = " ";
            item.action = PopupAction::ChooseOption;
            item.arg = std::to_string(i);
            item.enabled = !options[i]->attrs.count("disabled");
            item.checked = options[i] == chosen;
            items.push_back(item);
        }
        int left = box.x * zoom / 100;
        int top = kToolbarHeight + (box.fixed ? box.y : box.y - scroll) * zoom / 100;
        int bottom = top + box.h * zoom / 100;
        open_popup(left, bottom, std::move(items), box.node, true, box.w * zoom / 100, top);
    }

    void right_click(int mx, int my) {
        close_popup();
        if (chrome.menu_open()) {
            chrome.close_menu();
            needs_paint = true;
            return;
        }
        if (my < kToolbarHeight || find_bar.contains(mx, my)) return;
        Hit hit = hit_test(to_css(mx), to_css(my - kToolbarHeight) + scroll);
        std::vector<PopupItem> items;
        std::string href = hit.widget ? "" : hit.href.empty() ? link_href(hit.node) : hit.href;
        if (!href.empty() && lower(href.substr(0, 11)) != "javascript:") {
            items.push_back(PopupItem{"Open link in new tab", PopupAction::OpenLinkTab, href});
            items.push_back(PopupItem{"Copy link address", PopupAction::CopyLink, href});
        }
        if (hit.node && hit.node->type == NodeType::Element && hit.node->tag == "img") {
            std::string src = pick_image_source(hit.node);
            if (!src.empty()) {
                items.push_back(PopupItem{"Open image in new tab", PopupAction::OpenImageTab, src});
                items.push_back(PopupItem{"Copy image address", PopupAction::CopyImage, src});
            }
        }
        int video = video_at(to_css(mx), to_css(my - kToolbarHeight) + scroll);
        if (video >= 0 && media.info(video).has_video) {
            PopupItem pip_item{"Picture in picture", PopupAction::PictureInPicture, std::to_string(video)};
            pip_item.checked = media.pip_id() == video;
            items.push_back(pip_item);
        }
        std::string chosen = has_selection ? collapse_whitespace(selected_text()) : "";
        if (!chosen.empty()) {
            std::string shown = cut_utf8(chosen, 24);
            if (shown.size() < chosen.size()) shown += "...";
            items.push_back(PopupItem{"Copy", PopupAction::Copy, ""});
            items.push_back(PopupItem{"Search for \"" + shown + "\"", PopupAction::SearchSelection, chosen});
        }
        const Node* field = nullptr;
        if (hit.widget && (hit.box.kind == WidgetKind::TextField || hit.box.kind == WidgetKind::TextArea)) {
            field = hit.box.node;
            items.push_back(PopupItem{"Paste", PopupAction::Paste, ""});
        }
        if (!items.empty()) items.push_back(PopupItem{});
        PopupItem back_item{"Back", PopupAction::Back, ""};
        back_item.enabled = !history.empty();
        PopupItem forward_item{"Forward", PopupAction::Forward, ""};
        forward_item.enabled = !forward_history.empty();
        items.push_back(back_item);
        items.push_back(forward_item);
        items.push_back(PopupItem{"Reload", PopupAction::Reload, ""});
        items.push_back(PopupItem{});
        items.push_back(PopupItem{"Select all", PopupAction::SelectAll, ""});
        PopupItem source{"View page source", PopupAction::ViewSource, ""};
        source.enabled = has_page;
        items.push_back(source);
        open_popup(mx, my, std::move(items), field, false, 0, my);
    }

    void choose_popup(int index) {
        PopupItem item = popup.items[index];
        const Node* node = popup.node;
        close_popup();
        Url target;
        std::string err;
        switch (item.action) {
            case PopupAction::PictureInPicture: {
                int id = std::atoi(item.arg.c_str());
                if (media.pip_id() == id) {
                    media.exit_pip();
                } else {
                    media.user_activated();
                    media.enter_pip(id);
                }
                sync_pip();
                tick_media();
                break;
            }
            case PopupAction::OpenLinkTab:
            case PopupAction::OpenImageTab:
                open_link_in_tab(item.arg, false);
                break;
            case PopupAction::CopyLink:
            case PopupAction::CopyImage: {
                std::string address = resolve_url(current, item.arg, target, err) ? target.to_string() : item.arg;
                SDL_SetClipboardText(address.c_str());
                break;
            }
            case PopupAction::Copy: copy_selection(); break;
            case PopupAction::SearchSelection: {
                std::string query = trim(cut_utf8(item.arg, 200));
                if (!query.empty()) open_link_in_tab(settings.search_url(query), false);
                break;
            }
            case PopupAction::Back: back(); break;
            case PopupAction::Forward: forward(); break;
            case PopupAction::Reload: reload(); break;
            case PopupAction::SelectAll: select_all_text(); break;
            case PopupAction::ViewSource: view_source(); break;
            case PopupAction::Paste:
                if (node && in_document(node)) {
                    focus_control(node);
                    if (char* clip = SDL_GetClipboardText()) {
                        insert_text(editable(node), clip);
                        SDL_free(clip);
                        js.fire(node, "input", true, false);
                        after_js(true);
                    }
                }
                break;
            case PopupAction::ChooseOption: choose_option(node, std::atoi(item.arg.c_str())); break;
            case PopupAction::SavePassword:
                passwords.remember(login_offer.origin, login_offer.username, login_offer.password);
                notice = "Password saved. about:passwords lists your saved passwords.";
                notice_until = SDL_GetTicks() + 5000;
                login_offer = SavedLogin{};
                break;
            case PopupAction::NeverPassword:
                passwords.never(login_offer.origin);
                login_offer = SavedLogin{};
                break;
            case PopupAction::None: break;
        }
        needs_paint = true;
    }

    DisplayList popup_list() {
        DisplayList dl;
        if (!popup.open) return dl;
        FontKey font;
        font.px = 14;
        int h = popup_total_height();
        auto fill = [&](int x, int y, int w, int rh, uint32_t color) {
            RectCmd r;
            r.x = x;
            r.y = y;
            r.w = w;
            r.h = rh;
            r.color = color;
            dl.rects.push_back(r);
        };
        fill(popup.x + 2, popup.y + 3, popup.w, h, ui_color(0xCFCFCF));
        fill(popup.x, popup.y, popup.w, h, ui_color(0xFFFFFF));
        fill(popup.x, popup.y, popup.w, 1, ui_color(0xB4B4B4));
        fill(popup.x, popup.y + h - 1, popup.w, 1, ui_color(0xB4B4B4));
        fill(popup.x, popup.y, 1, h, ui_color(0xB4B4B4));
        fill(popup.x + popup.w - 1, popup.y, 1, h, ui_color(0xB4B4B4));
        int line_h = renderer.line_height(font);
        int y = popup.y + 4;
        int end = std::min((int)popup.items.size(), popup.first + popup.visible);
        for (int i = popup.first; i < end; i++) {
            const PopupItem& item = popup.items[i];
            int rh = popup_row_height(item);
            if (item.label.empty()) {
                fill(popup.x + 8, y + rh / 2, popup.w - 16, 1, ui_color(0xE0E0E0));
                y += rh;
                continue;
            }
            if (i == popup.hover && item.enabled) {
                fill(popup.x + 1, y, popup.w - 2, rh, ui_color(popup.is_select ? 0xD2E3FC : 0xEDEDED));
            } else if (item.checked) {
                fill(popup.x + 1, y, popup.w - 2, rh, ui_color(0xE8F0FE));
            }
            TextRun run;
            run.font = font;
            run.font.bold = item.checked;
            run.text = fit_label(item.label, popup.w - 32, run.font);
            run.color = ui_color(item.enabled ? 0x1A1A1A : 0xA8A8A8);
            run.x = popup.x + 14;
            run.y = y + (rh - line_h) / 2;
            run.w = renderer.measure(run.text, run.font);
            run.h = line_h;
            dl.texts.push_back(run);
            y += rh;
        }
        int n = (int)popup.items.size();
        if (n > popup.visible && popup.visible > 0) {
            int track = h - 8;
            int thumb = std::max(16, track * popup.visible / n);
            int top = popup.y + 4 + (track - thumb) * popup.first / std::max(1, n - popup.visible);
            fill(popup.x + popup.w - 7, top, 4, thumb, ui_color(0xB0B0B0));
        }
        return dl;
    }

    // ---- Address-bar suggestions from bookmarks and history.

    void update_suggestions() {
        auto bare = [](std::string address) {
            address = lower(address);
            for (const std::string prefix : {"https://", "http://", "www."}) {
                if (address.compare(0, prefix.size(), prefix) == 0) address.erase(0, prefix.size());
            }
            return address;
        };
        std::vector<Suggestion> found;
        std::string query = bare(trim(chrome.text()));
        if (chrome.focused() && !query.empty()) {
            struct Scored {
                int score;
                Suggestion item;
            };
            std::vector<Scored> scored;
            std::unordered_set<std::string> seen;
            auto consider = [&](const std::string& address, const std::string& title, int bonus) {
                if (address.empty() || !seen.insert(address).second) return;
                std::string plain = bare(address);
                int score = -1;
                if (plain.compare(0, query.size(), query) == 0) {
                    score = 100;
                } else if (plain.find(query) != std::string::npos) {
                    score = 60;
                } else if (lower(title).find(query) != std::string::npos) {
                    score = 40;
                }
                if (score >= 0) scored.push_back(Scored{score + bonus, Suggestion{title, address}});
            };
            for (const Bookmark& b : settings.bookmarks) consider(b.url, b.title, 20);
            int checked = 0;
            for (auto it = settings.history.rbegin(); it != settings.history.rend() && checked < 5000; ++it, ++checked) {
                consider(it->url, it->title, 0);
            }
            std::stable_sort(scored.begin(), scored.end(),
                             [](const Scored& a, const Scored& b) { return a.score > b.score; });
            for (size_t i = 0; i < scored.size() && i < 6; i++) found.push_back(scored[i].item);
        }
        chrome.set_suggestions(std::move(found));
        needs_paint = true;
    }

    void follow_link(const std::string& href) {
        if (lower(href.substr(0, 11)) == "vasco-open:") {
            Url outside;
            std::string err;
            if (trusted_page && parse_url(href.substr(11), outside, err) &&
                (outside.scheme == "http" || outside.scheme == "https")) {
                SDL_OpenURL(outside.to_string().c_str());
            }
            return;
        }
        if (lower(href.substr(0, 11)) == "javascript:") {
            js.run_code(href.substr(11), "javascript: link");
            after_js();
            return;
        }
        Url target;
        std::string err;
        if (resolve_url(current, href, target, err)) {
            std::printf("-> %s\n", target.to_string().c_str());
            load(target, true);
        } else {
            std::printf("bad link %s: %s\n", href.c_str(), err.c_str());
        }
    }

    void back() {
        if (history.empty()) return;
        Url previous = history.back();
        history.pop_back();
        if (has_page) forward_history.push_back(current);
        load(previous, false);
    }

    void forward() {
        if (forward_history.empty()) return;
        Url next = forward_history.back();
        forward_history.pop_back();
        if (has_page) history.push_back(current);
        load(next, false);
    }

    void go_home() {
        navigate(settings.home_page.empty() ? "about:vasco" : settings.home_page);
    }

    void open_internal(const std::string& name) {
        chrome.close_menu();
        load(about_url(name), true);
    }

    void focus_address() {
        blur_control();
        find_bar.blur();
        chrome.close_menu();
        chrome.focus();
        needs_paint = true;
    }

    void save_tab() {
        TabState& t = tabs[active_tab];
        t.current = current;
        t.history = history;
        t.forward_history = forward_history;
        t.page_source = page_source;
        t.title = page_title;
        t.scroll = scroll;
        t.has_page = has_page;
        t.trusted = trusted_page;
        t.has_pending = nav.job && !nav.job->post;
        if (t.has_pending) {
            t.pending = nav.url;
            t.pending_push = nav.push_history;
        }
    }

    void blank_page() {
        stop_loading();
        if (focused_control) {
            focused_control = nullptr;
            SDL_StopTextInput();
        }
        media.clear();
        js.reset();
        canvas::clear();
        canvas_uploads.clear();
        loose_images.clear();
        frames.clear();
        animator.reset();
        document.reset();
        styles.clear();
        display_list = DisplayList{};
        invalidate_page_cache();
        image_map.clear();
        hover_node = active_node = nullptr;
        styled_hover = styled_active = styled_focus = nullptr;
        dynamic_rules = false;
        style_resolver.reset();
        box_scroll.clear();
        page_source.clear();
        page_title.clear();
        hovered_link.clear();
        trusted_page = false;
        has_refresh = false;
        scroll = 0;
        styled_width = styled_height = -1;
        layout_generation++;
        needs_paint = true;
    }

    void restore_tab() {
        TabState t = tabs[active_tab];
        if (find_bar.is_open()) close_find();
        chrome.close_menu();
        if (chrome.focused()) chrome.blur();
        blank_page();
        history = t.history;
        forward_history = t.forward_history;
        current = t.current;
        has_page = false;
        if (t.has_pending) {
            has_page = t.has_page;
            chrome.set_url(t.pending.to_string());
            load(t.pending, t.pending_push);
        } else if (t.has_page) {
            show(t.page_source, t.current, false);
            trusted_page = t.trusted;
            scroll = t.scroll;
            clamp_scroll();
        } else {
            go_home();
            focus_address();
        }
        chrome.set_can_go_back(!history.empty());
        chrome.set_can_go_forward(!forward_history.empty());
        renderer.set_title(page_title.empty() ? std::string(app_title()) : page_title + " - " + app_title());
        needs_paint = true;
    }

    void switch_to(int index) {
        if (index < 0 || index >= (int)tabs.size() || index == active_tab) return;
        save_tab();
        active_tab = index;
        restore_tab();
    }

    void new_tab() {
        save_tab();
        tabs.push_back(TabState{});
        active_tab = (int)tabs.size() - 1;
        restore_tab();
    }

    void close_tab(int index) {
        if (index < 0 || index >= (int)tabs.size()) return;
        if (index == active_tab) save_tab();
        closed_tabs.push_back(tabs[index]);
        if (closed_tabs.size() > 25) closed_tabs.erase(closed_tabs.begin());
        if (tabs.size() == 1) {
            tabs[0] = TabState{};
            active_tab = 0;
            restore_tab();
            return;
        }
        bool was_active = index == active_tab;
        tabs.erase(tabs.begin() + index);
        if (index < active_tab) {
            active_tab--;
        } else if (was_active) {
            active_tab = std::min(index, (int)tabs.size() - 1);
            restore_tab();
        }
        needs_paint = true;
    }

    void reopen_closed_tab() {
        if (closed_tabs.empty()) return;
        TabState t = closed_tabs.back();
        closed_tabs.pop_back();
        save_tab();
        tabs.insert(tabs.begin() + active_tab + 1, t);
        active_tab++;
        restore_tab();
    }

    void open_link_in_tab(const std::string& href, bool background) {
        std::string scheme = lower(href.substr(0, 11));
        if (scheme == "javascript:" || scheme == "vasco-open:") {
            follow_link(href);
            return;
        }
        Url target;
        std::string err;
        if (!resolve_url(current, href, target, err)) {
            std::printf("bad link %s: %s\n", href.c_str(), err.c_str());
            return;
        }
        TabState tab;
        tab.pending = target;
        tab.has_pending = true;
        tab.title = target.host;
        tabs.insert(tabs.begin() + active_tab + 1, tab);
        if (background) {
            needs_paint = true;
            return;
        }
        save_tab();
        active_tab++;
        restore_tab();
    }

    void middle_click(int mx, int my) {
        if (my < kTabStripHeight) {
            int index = chrome.tab_at(mx, my);
            if (index >= 0) close_tab(index);
            return;
        }
        if (my < kToolbarHeight || chrome.menu_open() || find_bar.contains(mx, my)) return;
        Hit hit = hit_test(to_css(mx), to_css(my - kToolbarHeight) + scroll);
        if (hit.widget) return;
        std::string href = hit.href.empty() ? link_href(hit.node) : hit.href;
        if (!href.empty()) open_link_in_tab(href, true);
    }

    std::vector<std::string> tab_titles() const {
        std::vector<std::string> out;
        for (size_t i = 0; i < tabs.size(); i++) {
            if ((int)i == active_tab) {
                if (!page_title.empty()) {
                    out.push_back(page_title);
                } else if (nav.job) {
                    out.push_back("Loading...");
                } else if (has_page) {
                    out.push_back(current.to_string());
                } else {
                    out.push_back("New tab");
                }
                continue;
            }
            const TabState& t = tabs[i];
            if (!t.title.empty()) {
                out.push_back(t.title);
            } else if (t.has_pending) {
                out.push_back(t.pending.to_string());
            } else if (t.has_page) {
                out.push_back(t.current.to_string());
            } else {
                out.push_back("New tab");
            }
        }
        return out;
    }

    int to_css(int device) const { return device * 100 / zoom; }
    void set_zoom(int percent) {
        percent = std::max(25, std::min(500, percent));
        if (percent == zoom) return;
        double anchor = display_list.height > 0 ? (double)scroll / display_list.height : 0;
        zoom = percent;
        if (current.scheme == "http" || current.scheme == "https") settings.set_site_zoom(current.host, zoom);
        chrome.set_zoom(zoom, settings.default_zoom);
        relayout();
        scroll = (int)std::lround(anchor * display_list.height);
        clamp_scroll();
        update_cursor();
        needs_paint = true;
    }

    void zoom_step(int direction) { set_zoom(next_zoom(zoom, direction)); }

    const DisplayList& page_list() {
        if (zoom == 100) return display_list;
        if (zoomed_generation != layout_generation || zoomed_zoom != zoom) {
            zoomed_list = scale_list(display_list, zoom);
            zoomed_generation = layout_generation;
            zoomed_zoom = zoom;
        }
        return zoomed_list;
    }

    void toggle_bookmark() {
        if (!has_page || current.scheme == "about") return;
        settings.toggle_bookmark(current.to_string(), page_title);
        chrome.set_bookmarked(settings.is_bookmarked(current.to_string()));
        needs_paint = true;
    }

    // One line per node for the DevTools element tree: elements with their attributes, text
    // trimmed, and script or style bodies replaced by their length.
    static void dom_outline(const Node* n, int depth, std::string& out, size_t& count) {
        if (count >= 20000) return;
        std::string pad((size_t)depth * 2, ' ');
        auto clip = [](std::string s, size_t max) {
            if (s.size() > max) s = s.substr(0, max) + "...";
            return s;
        };
        if (n->type == NodeType::Text) {
            std::string t = collapse_whitespace(n->text);
            if (t.empty() || t == " ") return;
            count++;
            out += pad + "<span class=\"text\">\"" + escape_html(clip(t, 120)) + "\"</span>\n";
            return;
        }
        if (n->type == NodeType::Element) {
            count++;
            if (n->tag == "vasco-shadow-root") {
                out += pad + "<span class=\"muted\">#shadow-root</span>\n";
            } else {
                out += pad + "<span class=\"tag\">&lt;" + escape_html(n->tag) + "</span>";
                for (const auto& a : n->attrs) {
                    out += " <span class=\"attr\">" + escape_html(a.first) + "</span>";
                    if (!a.second.empty()) out += "=\"<span class=\"val\">" + escape_html(clip(a.second, 80)) + "</span>\"";
                }
                out += "<span class=\"tag\">&gt;</span>";
                if (n->tag == "script" || n->tag == "style") {
                    size_t size = 0;
                    for (const auto& c : n->children) size += c->text.size();
                    if (size > 0) out += " <span class=\"muted\">(" + std::to_string(size) + " characters)</span>";
                    out += "\n";
                    return;
                }
                out += "\n";
            }
        }
        for (const auto& c : n->children) dom_outline(c.get(), n->type == NodeType::Document ? depth : depth + 1, out, count);
    }

    // F12: a snapshot of this page for debugging, opened in a new tab: what its scripts logged,
    // their errors, and the element tree as it is now (after the scripts changed it).
    void open_devtools() {
        if (!has_page || !document) return;
        chrome.close_menu();
        std::string address = current.to_string();
        int errors = 0, warnings = 0;
        for (const auto& e : console_entries) {
            if (e.first == "error") errors++;
            else if (e.first == "warn") warnings++;
        }
        size_t nodes = 0;
        std::string tree;
        dom_outline(document.get(), 0, tree, nodes);
        std::string html = std::string("<html><head><title>DevTools: ") +
                           escape_html(page_title.empty() ? address : page_title) + "</title>" + kPageStyle +
                           "<style>body{max-width:1100px}pre{font-size:13px;line-height:1.45;overflow:auto}"
                           ".tag{color:#881280}.attr{color:#994500}.val{color:#1a1aa6}.text{color:#333}"
                           ".error td{color:#c5221f}.warn td{color:#b06000}td{vertical-align:top;font-size:13px}"
                           "table{border-collapse:collapse;width:100%}tr{border-bottom:1px solid #eee}</style></head><body>";
        html += "<h1>DevTools</h1><p class=\"muted\">" + escape_html(address) + "</p>";
        html += "<p>" + std::to_string(nodes) + " nodes" + kDot + std::to_string(stylesheets.size()) + " stylesheets" + kDot +
                format_bytes((long long)page_source.size()) + " of HTML" + kDot + std::to_string(errors) + " errors" + kDot +
                std::to_string(warnings) + " warnings</p>";
        html += "<h2>Console</h2>";
        if (console_entries.empty()) {
            html += "<p class=\"muted\">Nothing was logged.</p>";
        } else {
            if (console_dropped > 0) {
                html += "<p class=\"muted\">" + std::to_string(console_dropped) + " older messages were dropped.</p>";
            }
            html += "<table>";
            for (const auto& e : console_entries) {
                html += "<tr class=\"" + escape_html(e.first) + "\"><td><b>" + escape_html(e.first) + "</b></td><td><pre>" +
                        escape_html(e.second) + "</pre></td></tr>";
            }
            html += "</table>";
        }
        html += "<h2>Elements</h2><pre>" + tree + "</pre></body></html>";
        devtools_html = html;
        save_tab();
        tabs.push_back(TabState{});
        active_tab = (int)tabs.size() - 1;
        if (find_bar.is_open()) close_find();
        stop_loading();
        blank_page();
        history.clear();
        forward_history.clear();
        has_page = false;
        show(html, about_url("devtools"), false);
        chrome.set_can_go_back(false);
        chrome.set_can_go_forward(false);
        after_js();
        needs_paint = true;
    }

    // ---- Dark theme.

    void apply_theme() {
        g_dark_ui = settings.dark_ui;
        set_chrome_dark(settings.dark_ui);
        set_findbar_dark(settings.dark_ui);
        set_prefers_dark_scheme(settings.dark_ui);
        styled_width = -1;
        needs_paint = true;
    }

    // ---- Downloads: kept in downloads.tsv in the profile, one "time, size, url, path" line each.

    void load_downloads() {
        std::ifstream in(profile_path("downloads.tsv"), std::ios::binary);
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            size_t a = line.find('\t');
            size_t b = a == std::string::npos ? a : line.find('\t', a + 1);
            size_t c = b == std::string::npos ? b : line.find('\t', b + 1);
            if (c == std::string::npos) continue;
            DownloadEntry e;
            e.time = std::atoll(line.substr(0, a).c_str());
            e.size = std::atoll(line.substr(a + 1, b - a - 1).c_str());
            e.url = line.substr(b + 1, c - b - 1);
            e.path = line.substr(c + 1);
            downloads.push_back(e);
        }
        if (downloads.size() > 500) downloads.erase(downloads.begin(), downloads.end() - 500);
    }

    void save_downloads() {
        if (private_mode()) return;
        std::string path = profile_path("downloads.tsv");
        if (path.empty()) return;
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        for (const DownloadEntry& e : downloads) {
            out << e.time << '\t' << e.size << '\t' << e.url << '\t' << e.path << '\n';
        }
    }

    void save_download(const HttpResponse& response, const Url& url, bool push_history) {
        std::string path = unique_path(downloads_dir(), download_name(response, url));
        bool saved = false;
        {
            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            if (out) {
                out.write(response.body.data(), (std::streamsize)response.body.size());
                saved = (bool)out;
            }
        }
        if (!saved) {
            std::printf("could not save the download to %s\n", path.c_str());
            show(error_page("Could not save the download to " + path, url.to_string()), url, push_history);
            return;
        }
        DownloadEntry entry;
        entry.path = path;
        entry.url = url.to_string();
        entry.size = (long long)response.body.size();
        entry.time = (long long)std::time(nullptr);
        downloads.push_back(entry);
        save_downloads();
        std::printf("downloaded %s (%s)\n", path.c_str(), format_bytes(entry.size).c_str());
        std::string name = path.substr(path.find_last_of("\\/") + 1);
        notice = "Downloaded " + name + " (" + format_bytes(entry.size) + ").  Ctrl+J shows your downloads.";
        notice_until = SDL_GetTicks() + 8000;
        if (has_page) {
            chrome.set_url(current.to_string());
            needs_paint = true;
        } else {
            show(downloads_page(), about_url("downloads"), push_history);
            trusted_page = true;
        }
    }

    std::string downloads_page() const {
        std::string html = std::string("<html><head><title>Downloads</title>") + kPageStyle +
                           "</head><body><h1>Downloads</h1>";
        if (downloads.empty()) {
            html += "<p class=\"muted\">Files you download will show up here. They are saved in " +
                    escape_html(downloads_dir()) + ".</p></body></html>";
            return html;
        }
        html += "<p><a href=\"about:downloads?clear=1\">Clear the list</a> <span class=\"muted\">(the files stay)</span></p>";
        for (int i = (int)downloads.size() - 1; i >= 0; i--) {
            const DownloadEntry& e = downloads[i];
            std::string name = e.path.substr(e.path.find_last_of("\\/") + 1);
            std::time_t when = (std::time_t)e.time;
            char date[64];
            std::strftime(date, sizeof(date), "%d %b %Y, %H:%M", std::localtime(&when));
            Url from;
            std::string err;
            std::string host = parse_url(e.url, from, err) ? from.host : e.url;
            std::string n = std::to_string(i);
            html += "<div class=\"row\"><b>" + escape_html(name) + "</b><br><span class=\"muted\">" +
                    format_bytes(e.size) + kDot + date + kDot + escape_html(host) + "</span><br>";
            if (file_exists(e.path)) {
                html += "<a href=\"about:downloads?open=" + n + "\">Open</a>" + kDot +
                        "<a href=\"about:downloads?reveal=" + n + "\">Show in folder</a>";
            } else {
                html += "<span class=\"muted\">Deleted</span>";
            }
            html += kDot + std::string("<a class=\"muted\" href=\"about:downloads?remove=") + n + "\">remove</a></div>";
        }
        return html + "</body></html>";
    }

    void download_action(const std::string& path) {
        if (query_param(path, "clear") == "1") {
            downloads.clear();
            save_downloads();
            return;
        }
        for (const char* action : {"open", "reveal", "remove"}) {
            std::string value = query_param(path, action);
            if (value.empty()) continue;
            int i = std::atoi(value.c_str());
            if (i < 0 || i >= (int)downloads.size()) return;
            if (std::string(action) == "remove") {
                downloads.erase(downloads.begin() + i);
                save_downloads();
            } else if (file_exists(downloads[i].path)) {
                open_path(downloads[i].path, std::string(action) == "reveal");
            }
            return;
        }
    }

    // ---- Session restore: the open tabs go to session.txt whenever they change, and are read
    // back at the next start.

    std::string session_text() {
        std::string text = "active\t" + std::to_string(active_tab) + "\n";
        for (int i = 0; i < (int)tabs.size(); i++) {
            std::string address;
            if (i == active_tab) {
                if (nav.job && !nav.job->post) address = nav.url.to_string();
                else if (has_page) address = current.to_string();
            } else if (tabs[i].has_pending) {
                address = tabs[i].pending.to_string();
            } else if (tabs[i].has_page) {
                address = tabs[i].current.to_string();
            }
            if (address.rfind("data:", 0) == 0 || address.size() > 4096) address.clear();
            text += "tab\t" + address + "\n";
        }
        return text;
    }

    void save_session_if_changed() {
        if (private_mode()) return;
        std::string text = session_text();
        if (text == session_written) return;
        std::string path = profile_path("session.txt");
        if (path.empty()) return;
        SessionJournal journal(profile_path("session.wal"));
        if (journal.append(text)) session_written = text;
        else std::fprintf(stderr, "Could not persist session journal\n");
    }

    bool restore_session() {
        std::string snapshot;
        SessionJournal journal(profile_path("session.wal"));
        if (!journal.recover(snapshot)) {
            // Read sessions created before the journal was introduced.
            std::ifstream legacy(profile_path("session.txt"), std::ios::binary);
            if (!legacy) return false;
            std::ostringstream contents;
            contents << legacy.rdbuf();
            snapshot = contents.str();
        }
        std::istringstream in(snapshot);
        std::vector<TabState> restored;
        int active = 0, chosen = 0, index = 0;
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.rfind("active\t", 0) == 0) {
                active = std::atoi(line.c_str() + 7);
            } else if (line.rfind("tab\t", 0) == 0) {
                Url url;
                std::string err;
                if (line.size() > 4 && parse_url(line.substr(4), url, err)) {
                    if (index == active) chosen = (int)restored.size();
                    TabState tab;
                    tab.pending = url;
                    tab.has_pending = true;
                    restored.push_back(tab);
                }
                index++;
            }
        }
        if (restored.empty()) return false;
        tabs = restored;
        active_tab = chosen;
        restore_tab();
        std::printf("restored %zu tabs from the last session\n", restored.size());
        return true;
    }

    // ---- Reader view: the page's main text, images and headings on a plain page.

    static bool reader_skip(const Node* n) {
        static const char* const tags[] = {"script", "style", "noscript", "nav", "aside", "footer", "form",
                                           "button", "input", "select", "textarea", "iframe", "svg", "canvas",
                                           "template", "dialog", "menu", "object", "embed", "video", "audio"};
        for (const char* t : tags) {
            if (n->tag == t) return true;
        }
        if (n->attr("aria-hidden") == "true" || n->attrs.count("hidden")) return true;
        std::string hint = lower(n->attr("class") + " " + n->attr("id") + " " + n->attr("role"));
        for (const char* word : {"comment", "share", "social", "related", "sidebar", "promo", "newsletter",
                                 "advert", "cookie", "breadcrumb", "subscribe", "navigation"}) {
            if (hint.find(word) != std::string::npos) return true;
        }
        return false;
    }

    static size_t reader_text_length(const Node* n) {
        if (n->type == NodeType::Text) return collapse_whitespace(n->text).size();
        if (n->type == NodeType::Element && reader_skip(n)) return 0;
        size_t total = 0;
        for (const auto& c : n->children) total += reader_text_length(c.get());
        return total;
    }

    // Readability's idea in short: the element whose own paragraphs hold the most text.
    static void reader_best(const Node* n, const Node*& best, double& best_score) {
        if (n->type != NodeType::Element && n->type != NodeType::Document) return;
        if (n->type == NodeType::Element && reader_skip(n)) return;
        double score = 0;
        for (const auto& c : n->children) {
            if (c->type != NodeType::Element) continue;
            if (c->tag == "p" || c->tag == "pre" || c->tag == "blockquote") {
                size_t length = reader_text_length(c.get());
                if (length >= 25) score += (double)length;
            }
        }
        if (n->tag == "article" || n->tag == "main" || n->attr("itemprop") == "articleBody") score *= 1.3;
        if (score > best_score) {
            best_score = score;
            best = n;
        }
        for (const auto& c : n->children) reader_best(c.get(), best, best_score);
    }

    // Only http and https links survive, so nothing in an article can reach about: pages.
    std::string reader_link(const std::string& href) const {
        Url target;
        std::string err;
        if (href.empty() || !resolve_url(current, href, target, err)) return "";
        if (target.scheme != "http" && target.scheme != "https") return "";
        return target.to_string();
    }

    void reader_emit(const Node* n, std::string& out, bool pre, int depth) const {
        if (depth > 80) return;
        if (n->type == NodeType::Text) {
            out += escape_html(pre ? n->text : collapse_whitespace(n->text));
            return;
        }
        if (n->type != NodeType::Element) return;
        if (reader_skip(n)) return;
        const std::string& t = n->tag;
        if (t == "img") {
            std::string src = reader_link(pick_image_source(n));
            if (!src.empty()) {
                out += "<img src=\"" + escape_html(src) + "\" alt=\"" + escape_html(n->attr("alt")) + "\">";
            }
            return;
        }
        if (t == "br" || t == "hr") {
            out += "<" + t + ">";
            return;
        }
        static const char* const kept[] = {"p", "h2", "h3", "h4", "h5", "h6", "ul", "ol", "li", "blockquote",
                                           "pre", "code", "em", "i", "strong", "b", "figure", "figcaption",
                                           "table", "thead", "tbody", "tr", "td", "th", "dl", "dt", "dd", "sub",
                                           "sup", "small", "mark", "s", "del", "ins", "q", "cite", "abbr"};
        std::string open, close;
        if (t == "h1") {
            open = "<h2>";
            close = "</h2>";
        } else if (t == "a") {
            std::string href = reader_link(n->attr("href"));
            if (!href.empty()) {
                open = "<a href=\"" + escape_html(href) + "\">";
                close = "</a>";
            }
        } else {
            for (const char* k : kept) {
                if (t == k) {
                    open = "<" + t + ">";
                    close = "</" + t + ">";
                    break;
                }
            }
        }
        if (open.empty() && (t == "div" || t == "section")) {
            for (const auto& c : n->children) {
                if (c->type == NodeType::Text && collapse_whitespace(c->text).size() > 1) {
                    open = "<p>";
                    close = "</p>";
                    break;
                }
            }
        }
        out += open;
        for (const auto& c : n->children) reader_emit(c.get(), out, pre || t == "pre", depth + 1);
        out += close;
    }

    // F9: the article on this page, on a clean page of its own. Back returns to the page.
    void open_reader() {
        if (!has_page || !document || current.scheme == "about") return;
        const Node* best = nullptr;
        double score = 0;
        reader_best(document.get(), best, score);
        if (!best || score < 200) {
            const Node* fallback = find_first(document.get(), "article");
            if (!fallback) fallback = find_first(document.get(), "main");
            if (fallback) best = fallback;
        }
        if (!best || score <= 0) {
            notice = "Reader view found no article on this page.";
            notice_until = SDL_GetTicks() + 4000;
            needs_paint = true;
            return;
        }
        std::string body;
        reader_emit(best, body, false, 0);
        std::string address = current.to_string();
        std::string title = page_title.empty() ? current.host : page_title;
        std::string repeated = "<h2>" + escape_html(title) + "</h2>";
        size_t at = body.find(repeated);
        if (at != std::string::npos && at < 300) body.erase(at, repeated.size());
        reader_html =
            "<html><head><title>" + escape_html(title) + "</title><style>"
            "body{max-width:680px;margin:40px auto;padding:0 20px;font-family:Georgia,serif;font-size:20px;"
            "line-height:1.6;color:#1f1f1f;background:#fbfaf7}h1{font-size:34px;line-height:1.2;margin-bottom:8px}"
            "h2{font-size:26px;line-height:1.3}h3{font-size:22px}img{max-width:100%;height:auto;display:block;margin:16px auto}"
            "pre{white-space:pre-wrap;font-size:15px;background:#f1efe9;padding:12px}code{font-size:16px}"
            "blockquote{border-left:3px solid #ccc;margin-left:0;padding-left:16px;color:#555}"
            "a{color:#1a5fb4}.meta{font-family:arial,sans-serif;font-size:14px;color:#6b6b6b;margin-bottom:28px}"
            "figcaption{font-size:15px;color:#666;text-align:center}"
            "@media (prefers-color-scheme: dark){body{background:#1c1c1e;color:#e2e2e2}a{color:#8ab4f8}"
            "pre{background:#2a2a2d}blockquote{color:#bbb;border-color:#555}.meta,figcaption{color:#9a9a9a}}"
            "</style></head><body><h1>" + escape_html(title) + "</h1><div class=\"meta\">" + escape_html(current.host) +
            kDot + "<a href=\"" + escape_html(address) + "\">Original page</a></div>" + body + "</body></html>";
        show(reader_html, about_url("reader"), true);
        needs_paint = true;
    }

    void view_source() {
        if (!has_page) return;
        std::string address = current.to_string();
        std::string html = "<html><head><title>Source of " + escape_html(address) +
                           "</title></head><body><pre>" + escape_html(page_source) + "</pre></body></html>";
        show(html, about_url("source"), true);
        after_js();
        needs_paint = true;
    }

    void open_find() {
        if (chrome.focused()) chrome.blur();
        blur_control();
        chrome.close_menu();
        find_bar.open();
        refresh_find(true);
        needs_paint = true;
    }

    void close_find() {
        find_bar.close();
        find_matches.clear();
        find_current = -1;
        needs_paint = true;
    }

    // Words are separate runs, so each line is joined back into one string before it is searched.
    void refresh_find(bool reveal) {
        find_matches.clear();
        std::string needle = lower(find_bar.text());
        if (!needle.empty()) {
            struct Piece {
                const TextRun* run;
                size_t start;
            };
            std::string line;
            std::vector<Piece> pieces;
            auto search_line = [&]() {
                std::string hay = lower(line);
                for (size_t at = hay.find(needle); at != std::string::npos; at = hay.find(needle, at + needle.size())) {
                    size_t end = at + needle.size();
                    FindMatch match;
                    for (const Piece& piece : pieces) {
                        const TextRun& r = *piece.run;
                        size_t from = std::max(at, piece.start);
                        size_t to = std::min(end, piece.start + r.text.size());
                        if (from >= to) continue;
                        int left = from == piece.start ? 0 : renderer.measure(r.text.substr(0, from - piece.start), r.font);
                        int right = renderer.measure(r.text.substr(0, to - piece.start), r.font);
                        match.boxes.push_back(Rect{r.x + left, r.y, std::max(1, right - left), r.h});
                    }
                    if (!match.boxes.empty()) find_matches.push_back(std::move(match));
                }
                line.clear();
                pieces.clear();
            };
            const TextRun* prev = nullptr;
            for (const TextRun& run : display_list.texts) {
                if (run.hidden || run.alpha == 0 || run.text.empty()) continue;
                bool same_line = prev && run.y < prev->y + prev->h && run.y + run.h > prev->y &&
                                 run.x >= prev->x + prev->w - 2;
                if (!same_line) {
                    search_line();
                } else if (run.x > prev->x + prev->w + 1) {
                    line += ' ';
                }
                pieces.push_back(Piece{&run, line.size()});
                line += run.text;
                prev = &run;
            }
            search_line();
            std::stable_sort(find_matches.begin(), find_matches.end(), [](const FindMatch& a, const FindMatch& b) {
                const Rect& p = a.boxes[0];
                const Rect& q = b.boxes[0];
                return p.y != q.y ? p.y < q.y : p.x < q.x;
            });
        }

        int count = (int)find_matches.size();
        if (count == 0) {
            find_current = -1;
        } else if (reveal || find_current < 0 || find_current >= count) {
            find_current = 0;
            if (reveal) {
                for (int i = 0; i < count; i++) {
                    if (find_matches[i].boxes[0].y >= scroll) {
                        find_current = i;
                        break;
                    }
                }
            }
        }
        if (reveal) reveal_match();
        needs_paint = true;
    }

    void reveal_match() {
        if (find_current < 0 || find_current >= (int)find_matches.size()) return;
        const Rect& box = find_matches[find_current].boxes[0];
        int w = 0, h = 0;
        viewport(w, h);
        if (box.y < scroll || box.y + box.h > scroll + h) {
            scroll = box.y - h / 3;
            clamp_scroll();
        }
        needs_paint = true;
    }

    void find_step(int direction) {
        int count = (int)find_matches.size();
        if (count == 0) return;
        find_current = find_current < 0 ? 0 : ((find_current + direction) % count + count) % count;
        reveal_match();
    }

    void find_action(FindAction action) {
        switch (action) {
            case FindAction::Changed:
                find_current = -1;
                refresh_find(true);
                break;
            case FindAction::Next: find_step(1); break;
            case FindAction::Previous: find_step(-1); break;
            case FindAction::Close: close_find(); break;
            case FindAction::None: break;
        }
        needs_paint = true;
    }

    DisplayList find_highlights() const {
        DisplayList dl;
        for (size_t i = 0; i < find_matches.size(); i++) {
            bool active = (int)i == find_current;
            for (const Rect& b : find_matches[i].boxes) {
                RectCmd r;
                r.x = b.x;
                r.y = b.y;
                r.w = b.w;
                r.h = b.h;
                r.color = active ? 0xFF9632 : 0xFFFF00;
                dl.rects.push_back(r);
            }
        }
        return zoom == 100 ? dl : scale_list(dl, zoom);
    }

    void set_hovered_link(const std::string& href) {
        std::string shown;
        if (!href.empty()) {
            Url target;
            std::string err;
            if (lower(href.substr(0, 11)) != "javascript:" && resolve_url(current, href, target, err)) {
                shown = target.to_string();
            } else {
                shown = href;
            }
        }
        if (shown.size() > 300) shown = shown.substr(0, 300);
        if (shown != hovered_link) {
            hovered_link = shown;
            needs_paint = true;
        }
    }

    DisplayList status_bubble(const std::string& message, int w, int h) {
        DisplayList dl;
        FontKey font;
        font.px = 13;
        std::string text = message;
        int max_w = std::max(120, w / 2);
        if (renderer.measure(text, font) > max_w) {
            while (!text.empty() && renderer.measure(text + "...", font) > max_w) {
                while (!text.empty() && ((unsigned char)text.back() & 0xC0) == 0x80) text.pop_back();
                if (!text.empty()) text.pop_back();
            }
            text += "...";
        }
        int tw = renderer.measure(text, font);
        int th = renderer.line_height(font);
        Rect box{0, h - th - 8, tw + 16, th + 8};
        auto fill = [&](int x, int y, int rw, int rh, uint32_t color) {
            RectCmd r;
            r.x = x;
            r.y = y;
            r.w = rw;
            r.h = rh;
            r.color = color;
            dl.rects.push_back(r);
        };
        fill(box.x, box.y, box.w, box.h, ui_color(0xF1F3F4));
        fill(box.x, box.y, box.w, 1, ui_color(0xC8C8C8));
        fill(box.x + box.w - 1, box.y, 1, box.h, ui_color(0xC8C8C8));
        TextRun run;
        run.text = text;
        run.font = font;
        run.color = ui_color(0x3C4043);
        run.x = box.x + 8;
        run.y = box.y + 4;
        run.w = tw;
        run.h = th;
        dl.texts.push_back(run);
        return dl;
    }

    // about:settings, about:history, about:bookmarks and about:vasco. Their ?actions run only when they
    // come from one of these pages, so a web page cannot link to about:settings?clear_cookies=1.
    bool internal_page(const Url& url, bool allow_actions, std::string& html, Url& shown) {
        std::string name = lower(url.path.substr(0, url.path.find('?')));
        bool has_query = url.path.find('?') != std::string::npos;
        shown = about_url(name);
        if (name == "settings" || name == "preferences") {
            std::string notice = allow_actions && has_query ? apply_settings(url.path) : "";
            shown = about_url("settings");
            html = settings_page(settings, notice);
            return true;
        }
        if (name == "history") {
            if (allow_actions && query_param(url.path, "clear") == "1") {
                settings.history.clear();
                settings.save();
            }
            std::string remove = query_param(url.path, "remove");
            if (allow_actions && !remove.empty()) settings.remove_history(remove);
            html = history_page(settings);
            return true;
        }
        if (name == "bookmarks") {
            std::string remove = query_param(url.path, "remove");
            if (allow_actions && !remove.empty()) settings.remove_bookmark(remove);
            html = bookmarks_page(settings);
            return true;
        }
        if (name == "vasco" || name == "help") {
            html = about_page();
            return true;
        }
        if (name == "passwords") {
            if (allow_actions && query_param(url.path, "clear") == "1") passwords.clear();
            std::string remove = query_param(url.path, "remove");
            if (allow_actions && !remove.empty()) passwords.remove((size_t)std::atoi(remove.c_str()));
            html = passwords_page();
            return true;
        }
        if (name == "downloads") {
            if (allow_actions && has_query) download_action(url.path);
            html = downloads_page();
            return true;
        }
        if (name == "reader") {
            html = reader_html.empty() ? std::string("<html><head><title>Reader view</title>") + kPageStyle +
                                             "</head><body><h1>Reader view</h1><p>Press F9 on an article to read it here.</p></body></html>"
                                       : reader_html;
            return true;
        }
        if (name == "devtools") {
            html = devtools_html.empty() ? std::string("<html><head><title>DevTools</title>") + kPageStyle +
                                               "</head><body><h1>DevTools</h1><p>Press F12 on a page to inspect it.</p></body></html>"
                                         : devtools_html;
            return true;
        }
        return false;
    }

    std::string apply_settings(const std::string& path) {
        std::string notice;
        if (query_param(path, "save") == "1") {
            std::string home = trim(query_param(path, "home"));
            Url check;
            std::string err;
            if (home.empty() || parse_url(home, check, err)) {
                settings.home_page = home;
                notice = "Settings saved.";
            } else {
                notice = "Settings saved, but the home page is not a valid address: " + err;
            }
            std::string engine = query_param(path, "search");
            for (const SearchEngine& e : search_engines()) {
                if (e.id == engine) settings.search_engine = engine;
            }
            int level = std::atoi(query_param(path, "zoom").c_str());
            for (int z : zoom_levels()) {
                if (z == level) settings.default_zoom = level;
            }
            settings.show_home_button = query_param(path, "home_button") == "1";
            settings.show_link_preview = query_param(path, "link_preview") == "1";
            settings.redirect_google = query_param(path, "redirect_google") == "1";
            settings.redirect_youtube = query_param(path, "redirect_youtube") == "1";
            std::string frontend = trim(query_param(path, "youtube_frontend"));
            if (frontend.rfind("https://", 0) == 0) frontend = frontend.substr(8);
            if (frontend.rfind("http://", 0) == 0) frontend = frontend.substr(7);
            while (!frontend.empty() && frontend.back() == '/') frontend.pop_back();
            if (!frontend.empty() &&
                frontend.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-:") ==
                    std::string::npos) {
                settings.youtube_frontend = frontend;
            }
            settings.block_ads = query_param(path, "block_ads") == "1";
            adblock_set_enabled(settings.block_ads);
            chrome.set_show_home(settings.show_home_button);
            settings.dark_ui = query_param(path, "dark_ui") == "1";
            settings.force_dark_pages = query_param(path, "force_dark_pages") == "1";
            settings.restore_session = query_param(path, "restore_session") == "1";
            settings.offer_passwords = query_param(path, "offer_passwords") == "1";
            apply_theme();
        }
        if (query_param(path, "clear_history") == "1") {
            settings.history.clear();
            notice = "Browsing history cleared.";
        }
        if (query_param(path, "clear_cookies") == "1") {
            clear_cookies();
            local_storage_clear();
            notice = "Cookies and site data cleared.";
        }
        if (query_param(path, "clear_zoom") == "1") {
            settings.site_zoom.clear();
            notice = "Zoom reset on all sites.";
        }
        if (private_mode() && !notice.empty()) notice += " (Incognito: kept only until this window closes.)";
        settings.save();
        return notice;
    }

    bool shortcut(SDL_Keycode key, bool ctrl, bool shift, bool alt) {
        if (popup.open) {
            switch (key) {
                case SDLK_ESCAPE:
                    close_popup();
                    return true;
                case SDLK_UP:
                case SDLK_DOWN:
                    move_popup_hover(key == SDLK_DOWN ? 1 : -1);
                    return true;
                case SDLK_RETURN:
                case SDLK_KP_ENTER:
                    if (popup.hover >= 0 && popup.items[popup.hover].enabled) {
                        choose_popup(popup.hover);
                    } else {
                        close_popup();
                    }
                    return true;
                default:
                    close_popup();
                    break;
            }
        }
        if (key == SDLK_ESCAPE && chrome.menu_open()) {
            chrome.close_menu();
            needs_paint = true;
            return true;
        }
        if (ctrl && !alt) {
            switch (key) {
                case SDLK_EQUALS: case SDLK_PLUS: case SDLK_KP_PLUS: zoom_step(1); return true;
                case SDLK_MINUS: case SDLK_KP_MINUS: zoom_step(-1); return true;
                case SDLK_0: case SDLK_KP_0: set_zoom(settings.default_zoom); return true;
                case SDLK_f: open_find(); return true;
                case SDLK_g:
                    if (find_bar.is_open()) {
                        find_step(shift ? -1 : 1);
                    } else {
                        open_find();
                    }
                    return true;
                case SDLK_c:
                    if (chrome.focused() || find_bar.focused() || focused_control) return false;
                    copy_selection();
                    return true;
                case SDLK_a:
                    if (chrome.focused() || find_bar.focused() || focused_control) return false;
                    select_all_text();
                    return true;
                case SDLK_d: toggle_bookmark(); return true;
                case SDLK_h: open_internal("history"); return true;
                case SDLK_o:
                    if (!shift) return false;
                    open_internal("bookmarks");
                    return true;
                case SDLK_DELETE:
                    if (!shift) return false;
                    open_internal("settings");
                    return true;
                case SDLK_u: view_source(); return true;
                case SDLK_j: open_internal("downloads"); return true;
                case SDLK_i:
                    if (!shift) return false;
                    open_devtools();
                    return true;
                case SDLK_n:
                    if (!shift) return false;
                    launch_incognito_window();
                    return true;
                case SDLK_r: reload(); return true;
                case SDLK_l: focus_address(); return true;
                case SDLK_t:
                    if (shift) {
                        reopen_closed_tab();
                    } else {
                        new_tab();
                    }
                    return true;
                case SDLK_w:
                case SDLK_F4:
                    close_tab(active_tab);
                    return true;
                case SDLK_TAB:
                    switch_to((active_tab + (shift ? -1 : 1) + (int)tabs.size()) % (int)tabs.size());
                    return true;
                case SDLK_PAGEDOWN:
                    switch_to((active_tab + 1) % (int)tabs.size());
                    return true;
                case SDLK_PAGEUP:
                    switch_to((active_tab - 1 + (int)tabs.size()) % (int)tabs.size());
                    return true;
                case SDLK_1: case SDLK_2: case SDLK_3: case SDLK_4:
                case SDLK_5: case SDLK_6: case SDLK_7: case SDLK_8:
                    switch_to((int)(key - SDLK_1));
                    return true;
                case SDLK_9:
                    switch_to((int)tabs.size() - 1);
                    return true;
                default: break;
            }
        }
        if (alt && !ctrl) {
            switch (key) {
                case SDLK_LEFT: back(); return true;
                case SDLK_RIGHT: forward(); return true;
                case SDLK_HOME: go_home(); return true;
                case SDLK_d: focus_address(); return true;
                case SDLK_f:
                case SDLK_e:
                    chrome.open_menu();
                    needs_paint = true;
                    return true;
                default: break;
            }
        }
        switch (key) {
            case SDLK_F3:
                if (find_bar.is_open()) {
                    find_step(shift ? -1 : 1);
                } else {
                    open_find();
                }
                return true;
            case SDLK_F5: reload(); return true;
            case SDLK_F6: focus_address(); return true;
            case SDLK_F11: renderer.toggle_fullscreen(); return true;
            case SDLK_F12: open_devtools(); return true;
            case SDLK_F9: open_reader(); return true;
            case SDLK_ESCAPE:
                if (nav.job && !chrome.focused()) {
                    stop();
                    return true;
                }
                if (find_bar.is_open() && !chrome.focused() && !focused_control) {
                    close_find();
                    return true;
                }
                return false;
            default: return false;
        }
    }

    // What the cached picture of the page was drawn from; any difference means drawing it again.
    struct PageKey {
        uint64_t layout = 0;
        uint64_t images = 0;
        int scroll = 0;
        int zoom = 0;
        int w = 0;
        int h = 0;
        bool operator==(const PageKey& o) const {
            return layout == o.layout && images == o.images && scroll == o.scroll && zoom == o.zoom && w == o.w &&
                   h == o.h;
        }
    };
    PageKey page_key;
    bool page_cached = false;
    uint64_t page_epoch = 0;

    void invalidate_page_cache() {
        page_epoch++;
        page_cached = false;
    }

    // Video and animated images change without the display list changing, so those pages are
    // drawn in full every frame.
    bool page_is_still() {
        if (images.next_frame_delay() >= 0) return false;
        for (const RectCmd& r : display_list.rects) {
            if (r.video >= 0) return false;
        }
        return true;
    }

    void draw_page(const Rect& page, int dy, const DisplayList* marks) {
        renderer.fill_rect(page, display_list.background);
        if (!marks || marks->rects.empty()) {
            renderer.draw_list(page_list(), 0, dy, page, kToolbarHeight);
        } else {
            DisplayList marked = page_list();
            marked.rects.insert(marked.rects.end(), marks->rects.begin(), marks->rects.end());
            renderer.draw_list(marked, 0, dy, page, kToolbarHeight);
        }
    }

    void paint(const char* screenshot = nullptr) {
        int w = 0, h = 0;
        renderer.window_size(w, h);
        renderer.begin_frame();
        Rect page{0, kToolbarHeight, w, h - kToolbarHeight};
        int dy = kToolbarHeight - (int)std::lround(scroll * zoom / 100.0);
        DisplayList marks = find_matches.empty() ? DisplayList{} : find_highlights();
        if (has_selection) {
            DisplayList chosen = selection_highlights();
            marks.rects.insert(marks.rects.end(), chosen.rects.begin(), chosen.rects.end());
        }
        PageKey key{(uint64_t)layout_generation + (page_epoch << 32), images.content_version(), scroll, zoom, w, h};
        bool cacheable = marks.rects.empty() && page.h > 0 && page_is_still();
        if (!cacheable) {
            page_cached = false;
            draw_page(page, dy, &marks);
        } else if (page_cached && key == page_key) {
            renderer.draw_layer(page);
        } else if (renderer.begin_layer()) {
            draw_page(page, dy, nullptr);
            renderer.end_layer();
            renderer.draw_layer(page);
            page_key = key;
            page_cached = true;
        } else {
            renderer.end_layer();
            page_cached = false;
            draw_page(page, dy, nullptr);
        }
        std::string status = loading_status();
        if (status.empty() && settings.show_link_preview) status = hovered_link;
        if (status.empty() && !notice.empty()) status = notice;
        if (!status.empty()) renderer.draw_list(status_bubble(status, w, h), 0, 0, page);
        if (find_bar.is_open()) {
            renderer.draw_list(find_bar.build(w, find_current, (int)find_matches.size(), renderer), 0, 0, page);
        }
        chrome.set_tabs(tab_titles(), active_tab);
        renderer.draw_list(chrome.build(w, renderer), 0, 0, Rect{0, 0, w, kToolbarHeight});
        renderer.draw_list(chrome.build_suggestions(renderer), 0, 0, Rect{0, 0, w, h});
        if (chrome.menu_open()) renderer.draw_list(chrome.build_menu(renderer), 0, 0, Rect{0, 0, w, h});
        if (popup.open) renderer.draw_list(popup_list(), 0, 0, Rect{0, 0, w, h});
        if (screenshot) {
            if (renderer.save_screenshot(screenshot)) {
                std::printf("saved %s\n", screenshot);
            } else {
                std::printf("could not save %s: %s\n", screenshot, SDL_GetError());
            }
        }
        renderer.end_frame();
        needs_paint = false;
    }
};

void dump_page(const Url& url) {
    HttpResponse response;
    Url final_url;
    std::string err;
    if (!http_get(url, response, final_url, err)) {
        std::printf("fetch failed: %s\n", err.c_str());
        return;
    }
    std::printf("%s -> %d, %zu bytes\n\n", final_url.to_string().c_str(), response.status,
                response.body.size());
    auto document = parse_html(response.body);
    dump_tree(document.get());
}

}  // namespace

int main(int argc, char* argv[]) {
    if (argc > 0 && argv[0]) {
        std::string self = argv[0];
        size_t slash = self.find_last_of("/\\");
        g_self_name = slash == std::string::npos ? self : self.substr(slash + 1);
    }
    Settings startup;
    startup.load();
    std::string url_text = startup.home_page.empty() ? kDefaultUrl : startup.home_page;
    bool dump_only = false;
    std::string screenshot;
    std::vector<std::string> load_extensions;
    std::vector<std::string> install_extensions;
    bool use_extensions = true;
    bool incognito = false;
    bool url_given = false;
    bool recovered = false;

    for (int i = 1; i < argc; i++) {
        std::string arg = argv[i];
        if (arg == "--dump") {
            dump_only = true;
        } else if (arg == "--screenshot" && i + 1 < argc) {
            screenshot = argv[++i];
        } else if (arg.rfind("--load-extension=", 0) == 0) {
            std::string list = arg.substr(17);
            size_t start = 0;
            while (start <= list.size()) {
                size_t comma = list.find(',', start);
                if (comma == std::string::npos) comma = list.size();
                if (comma > start) load_extensions.push_back(list.substr(start, comma - start));
                start = comma + 1;
            }
        } else if (arg == "--load-extension" && i + 1 < argc) {
            load_extensions.push_back(argv[++i]);
        } else if (arg.rfind("--install-extension=", 0) == 0) {
            install_extensions.push_back(arg.substr(20));
        } else if (arg == "--install-extension" && i + 1 < argc) {
            install_extensions.push_back(argv[++i]);
        } else if (arg == "--disable-extensions") {
            use_extensions = false;
        } else if (arg == "--incognito" || arg == "--private" || arg == "--inprivate") {
            incognito = true;
        } else if (arg == "--recovered") {
            recovered = true;
        } else if (!arg.empty() && arg[0] != '-') {
            url_text = arg;
            url_given = true;
        }
    }

    if (incognito) {
        set_private_mode(true);
        startup.history.clear();
        use_extensions = false;
        std::printf("incognito window: history, cookies, cache and site data will not be saved\n");
    }

    Url url;
    std::string err;
    if (!parse_url(url_text, url, err)) {
        std::printf("%s\n", err.c_str());
        return 1;
    }

    if (dump_only) {
        dump_page(url);
        return 0;
    }

    adblock_load();
    adblock_set_enabled(startup.block_ads);
    std::string running_marker;
    if (screenshot.empty() && !incognito) {
        char* base = SDL_GetBasePath();
        install_crash_handler(std::string(base ? base : "") + g_self_name, recovered);
        SDL_free(base);
        running_marker = profile_path("running.lock");
    }
    bool crashed = recovered || (!running_marker.empty() && file_exists(running_marker));
    if (!running_marker.empty()) std::ofstream(running_marker, std::ios::binary | std::ios::trunc) << "running\n";

    Browser browser;
    browser.settings = startup;
    browser.apply_theme();
    browser.load_downloads();
    browser.passwords.load(profile_path("passwords.dat"));
    browser.chrome.set_show_home(startup.show_home_button);
    browser.chrome.set_incognito(incognito);
    std::string init_err;
    if (!browser.renderer.init(1024, 768, init_err)) {
        std::printf("renderer unavailable: %s\n", init_err.c_str());
        std::printf("falling back to --dump.\n\n");
        dump_page(url);
        return 0;
    }
    SDL_StopTextInput();
    g_wake_event = SDL_RegisterEvents(1);
    browser.start_images();
    browser.start_media();

    if (use_extensions) {
        char* base = SDL_GetBasePath();
        browser.extensions.set_profile_dir(base ? base : ".");
        SDL_free(base);
        for (const std::string& source : install_extensions) {
            std::string ext_err;
            if (!browser.extensions.install(source, ext_err)) {
                std::printf("could not install %s: %s\n", source.c_str(), ext_err.c_str());
            }
        }
        browser.extensions.load_installed();
        for (const std::string& path : load_extensions) {
            std::string ext_err;
            if (!browser.extensions.load(path, ext_err)) {
                std::printf("could not load extension %s: %s\n", path.c_str(), ext_err.c_str());
            }
        }
        browser.extensions.print_summary();
    }
    browser.start_extensions();

    bool restored = false;
    if (screenshot.empty() && !incognito && !url_given && (startup.restore_session || crashed)) {
        if (crashed) std::printf("Vasco did not close properly last time, reopening its tabs\n");
        restored = browser.restore_session();
    }
    if (!restored) browser.load(url, false);
    if (!screenshot.empty()) {
        browser.wait_for_navigation(30000);
        browser.wait_for_frames(15000);
        for (int round = 0; round < 3 && browser.images.pending() > 0; round++) {
            browser.images.wait(8000);
            browser.images_arrived();
        }
        browser.wait_for_fonts(8000);
        for (int i = 0; i < 50; i++) {
            int wait = browser.next_timer_delay();
            if (wait < 0 || wait > 100) break;
            SDL_Delay((Uint32)wait);
            browser.run_timers();
        }
        browser.paint();
        browser.paint(screenshot.c_str());
        browser.media.clear();
        browser.renderer.shutdown();
        return 0;
    }

    bool running = true;
    while (running) {
        SDL_Event event;
        int wait = browser.next_timer_delay();
        bool have_event = wait < 0 ? SDL_WaitEvent(&event) == 1 : SDL_WaitEventTimeout(&event, wait) == 1;

        while (have_event) {
            if (browser.pip.owns(event)) {
                browser.pip_event(event);
                have_event = SDL_PollEvent(&event) == 1;
                continue;
            }
            switch (event.type) {
                case SDL_QUIT:
                    running = false;
                    break;

                case SDL_WINDOWEVENT:
                    if (event.window.event == SDL_WINDOWEVENT_CLOSE) {
                        running = false;
                    } else if (event.window.event == SDL_WINDOWEVENT_SIZE_CHANGED) {
                        browser.relayout();
                    } else if (event.window.event == SDL_WINDOWEVENT_EXPOSED) {
                        browser.needs_paint = true;
                    } else if (event.window.event == SDL_WINDOWEVENT_LEAVE) {
                        if (browser.chrome.hover(-1, -1)) browser.needs_paint = true;
                        browser.mouse_x = browser.mouse_y = -1;
                        browser.set_hover(nullptr);
                    }
                    break;

                case SDL_MOUSEMOTION:
                    browser.mouse_moved(event.motion.x, event.motion.y);
                    break;

                case SDL_MOUSEWHEEL:
                    if (browser.popup_wheel(event.wheel.y)) break;
                    if (SDL_GetModState() & KMOD_CTRL) {
                        if (event.wheel.y != 0) browser.zoom_step(event.wheel.y > 0 ? 1 : -1);
                    } else {
                        int delta = -event.wheel.y * kLineScroll;
                        if (!browser.scroll_box_at(browser.mouse_x, browser.mouse_y, delta)) browser.scroll_by(delta);
                    }
                    browser.update_cursor();
                    break;

                case SDL_MOUSEBUTTONDOWN:
                    if (event.button.button == SDL_BUTTON_LEFT) {
                        browser.click(event.button.x, event.button.y, event.button.clicks);
                        browser.update_cursor();
                    } else if (event.button.button == SDL_BUTTON_MIDDLE) {
                        browser.middle_click(event.button.x, event.button.y);
                        browser.update_cursor();
                    } else if (event.button.button == SDL_BUTTON_RIGHT) {
                        browser.right_click(event.button.x, event.button.y);
                        browser.update_cursor();
                    }
                    break;

                case SDL_MOUSEBUTTONUP:
                    if (event.button.button == SDL_BUTTON_LEFT) {
                        browser.release_active();
                        browser.end_selection();
                    }
                    break;

                case SDL_TEXTINPUT:
                    if (browser.chrome.focused()) {
                        browser.chrome.text_input(event.text.text);
                        if (browser.chrome.take_edited()) browser.update_suggestions();
                        browser.needs_paint = true;
                    } else if (browser.find_bar.focused()) {
                        browser.find_action(browser.find_bar.text_input(event.text.text));
                    } else {
                        browser.type_text(event.text.text);
                    }
                    break;

                case SDL_KEYDOWN: {
                    SDL_Keycode key = event.key.keysym.sym;
                    bool ctrl = (event.key.keysym.mod & KMOD_CTRL) != 0;
                    bool alt = (event.key.keysym.mod & KMOD_ALT) != 0;
                    bool shift = (event.key.keysym.mod & KMOD_SHIFT) != 0;

                    if (browser.shortcut(key, ctrl, shift, alt)) break;
                    if (browser.find_bar.focused()) {
                        browser.find_action(browser.find_bar.key_down(key, ctrl, shift));
                        break;
                    }
                    if (browser.chrome.focused()) {
                        browser.handle(browser.chrome.key_down(key, ctrl));
                        if (browser.chrome.take_edited()) browser.update_suggestions();
                        break;
                    }
                    if (browser.focused_control) {
                        browser.control_key(key, ctrl);
                        break;
                    }

                    int w = 0, h = 0;
                    browser.viewport(w, h);
                    int page = h > 100 ? h - kLineScroll : 400;

                    switch (key) {
                        case SDLK_DOWN: browser.scroll_by(kLineScroll); break;
                        case SDLK_UP: browser.scroll_by(-kLineScroll); break;
                        case SDLK_PAGEDOWN: case SDLK_SPACE: browser.scroll_by(page); break;
                        case SDLK_PAGEUP: browser.scroll_by(-page); break;
                        case SDLK_HOME: browser.scroll_by(-browser.display_list.height); break;
                        case SDLK_END: browser.scroll_by(browser.display_list.height); break;
                        case SDLK_BACKSPACE: browser.back(); break;
                        case SDLK_LEFT: if (alt) browser.back(); break;
                        case SDLK_r: case SDLK_F5: browser.reload(); break;  
                        case SDLK_q: running = false; break;
                        default: break;
                    }
                    break;
                }

                case SDL_RENDER_TARGETS_RESET:
                case SDL_RENDER_DEVICE_RESET:
                    browser.invalidate_page_cache();
                    browser.needs_paint = true;
                    break;

                default:
                    if (event.type != 0 && event.type == browser.images.event_type()) {
                        browser.images_arrived();
                    } else if (event.type == g_wake_event) {
                        browser.poll_navigation();
                        browser.poll_fonts();
                    }                    break;
            }
            have_event = SDL_PollEvent(&event) == 1;
        }

        if (running) browser.run_timers();
        if (running && browser.needs_paint) browser.paint();
        if (running) browser.save_session_if_changed();
    }

    browser.save_session_if_changed();
    if (!running_marker.empty()) std::remove(running_marker.c_str());
    browser.pip.close();
    browser.media.clear();
    browser.renderer.shutdown();
    return 0;
}