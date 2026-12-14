#include <SDL.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "css/animation.h"
#include "css/cascade.h"
#include "css/css.h"
#include "dom/dom.h"
#include "dom/forms.h"
#include "dom/html.h"
#include "layout/layout.h"
#include "net/http.h"
#include "net/url.h"
#include "ui/chrome.h"
#include "ui/images.h"
#include "ui/render.h"
#include "js/js.h"
#include "ext/extensions.h"

namespace {

const char* kDefaultUrl = "http://info.cern.ch/hypertext/WWW/TheProject.html";
constexpr int kLineScroll = 60;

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

bool contains(const WidgetBox& box, int x, int y) {
    return x >= box.x && x < box.x + box.w && y >= box.y && y < box.y + box.h;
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

struct Browser {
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
    int styled_height = -1;
    bool has_refresh = false;
    Url refresh_url;
    std::string page_title;
    ExtensionManager extensions;
    std::vector<std::string> injected_css;
    bool has_extension_navigation = false;
    Url extension_navigation;
    int navigation_depth = 0;
    ImageStore images;
    ImageMap image_map;
    bool images_dirty = true;
    Animator animator;
    int mouse_x = -1;
    int mouse_y = -1;
    int favicon = -2;
    bool favicon_shown = false;
    bool https_fallback = false;  // the address had no scheme: https first, http if that fails
    bool trusted_page = false;    // a page Vasco wrote itself (may use vasco-open: links)
    JsEngine js;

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
                   int depth, int& budget) {
        Stylesheet sheet = parse_stylesheet(css);
        for (const CssImport& import : sheet.imports) {
            if (depth >= kMaxImportDepth) break;
            Url url;
            std::string err;
            std::string text;
            if (!resolve_url(base, import.url, url, err) || !fetch_css(url, text, budget)) continue;
            std::vector<std::string> nested = media;
            if (!trim(import.media).empty()) nested.push_back(import.media);
            add_sheet(text, url, nested, depth + 1, budget);
        }
        for (StyleRule& rule : sheet.rules) {
            rule.media.insert(rule.media.begin(), media.begin(), media.end());
        }
        absolutize_sheet(sheet, base);
        stylesheets.push_back(std::move(sheet));
    }

    void collect_stylesheets(const Node* node, int& budget) {
        if (node->type == NodeType::Element) {
            if (node->tag == "template" || node->tag == "noscript") return;
            std::vector<std::string> media;
            std::string media_attr = trim(node->attr("media"));
            if (!media_attr.empty()) media.push_back(media_attr);

            if (node->tag == "style") {
                std::string type = lower(trim(node->attr("type")));
                if (type.empty() || type == "text/css") {
                    add_sheet(text_content(node), current, media, 0, budget);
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
                    add_sheet(css, url, media, 0, budget);
                }
            }
        }
        for (const auto& child : node->children) collect_stylesheets(child.get(), budget);
    }

    void load_stylesheets() {
        stylesheets.clear();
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
    }

    void load(const Url& start, bool push_history, const FormSubmission* form = nullptr) {
        Url url = start;
        renderer.set_cursor(Cursor::Progress);
        for (int hop = 0;; hop++) {
            chrome.set_url(url.to_string());
            paint();

            HttpResponse response;
            Url final_url;
            std::string err;
            bool ok = form ? http_post(url, form->body, "application/x-www-form-urlencoded",
                                       current, response, final_url, err)
                           : extensions.fetch(url, response, final_url, err);
            if (!ok && !form && hop == 0 && https_fallback && url.scheme == "https") {
                Url plain = url;
                plain.scheme = "http";
                plain.port = 80;
                std::printf("https failed (%s), trying %s\n", err.c_str(), plain.to_string().c_str());
                ok = extensions.fetch(plain, response, final_url, err);
            }
            https_fallback = false;
            if (ok && is_google_block(final_url)) {
                std::printf("google block page: %s\n", final_url.to_string().c_str());
                show(blocked_page(final_url), final_url, push_history);
                trusted_page = true;
            } else if (ok) {
                show(response.body, final_url, push_history);
            } else {
                std::printf("load failed: %s\n", err.c_str());
                show(error_page(err, url.to_string()), url, push_history);
            }

            Url next;
            bool redirect = js.take_navigation(next);
            if (!redirect && has_refresh) {
                next = refresh_url;
                redirect = true;
            }
            if (!redirect || hop + 1 >= kMaxRefreshHops) break;
            std::printf("redirect -> %s\n", next.to_string().c_str());
            url = next;
            form = nullptr;
            push_history = false;
        }
        after_js();
        renderer.set_cursor(Cursor::Default);
        update_cursor();
    }

    void show(const std::string& html, const Url& url, bool push_history) {
        trusted_page = false;
        if (focused_control) {
            focused_control = nullptr;
            SDL_StopTextInput();
        }
        if (push_history && has_page) history.push_back(current);
        current = url;
        has_page = true;

        styles.clear();
        display_list = DisplayList{};
        js.reset();
        images.clear();
        image_map.clear();
        images_dirty = true;
        animator.reset();
        favicon = -2;
        favicon_shown = false;
        document = parse_html(html);

        int w = 0, h = 0;
        viewport(w, h);
        js.start(document.get(), current, w, h);
        bool sheets_changed = false;
        js.take_dirty(sheets_changed);

        update_title();
        extensions.set_tab(current, page_title);
        chrome.set_url(current.to_string());
        chrome.set_can_go_back(!history.empty());
        scroll = 0;
        styled_width = styled_height = -1;
        css_cache.clear();
        injected_css.clear();
        load_stylesheets();
        find_meta_refresh();
        relayout();
    }

    void update_title() {
        const Node* title = find_first(document.get(), "title");
        page_title = title ? collapse_whitespace(text_content(title)) : "";
        std::string shown = page_title.empty() ? current.to_string() : page_title;
        renderer.set_title(shown.empty() ? "minibrowser" : shown + " - minibrowser");
    }

    void navigate(const std::string& typed) {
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
            styled_width = styled_height = -1;
            needs_layout = true;
        }
        if (needs_layout) relayout();
        return false;
    }

    void run_timers() {
        js.run_timers();
        extensions.run_timers();
        after_js();
        tick_animations();
    }

    void tick_animations() {
        if (animator.due(animation_clock_ms())) relayout();
        if (images.frames_advanced()) needs_paint = true;
    }

    int next_timer_delay() {
        auto merge = [](int a, int b) { return a < 0 ? b : (b < 0 ? a : std::min(a, b)); };
        int delay = merge(js.next_timer_delay(), extensions.next_timer_delay());
        delay = merge(delay, animator.next_frame_delay(animation_clock_ms()));
        return merge(delay, images.next_frame_delay());
    }

    void start_images() {
        ExtensionManager* ext = &extensions;
        images.start([ext](const Url& url, HttpResponse& out, Url& final_url, std::string& err) {
            if (is_extension_url(url)) return ext->fetch(url, out, final_url, err);
            return http_get(url, out, final_url, err);
        });
        renderer.set_images(&images);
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
            for (auto it = node->children.rbegin(); it != node->children.rend(); ++it) stack.push_back(it->get());
        }
        show_favicon();
    }

    void refresh_image_refs() {
        for (auto& entry : image_map) {
            if (entry.second.content.id >= 0) entry.second.content = image_ref(entry.second.content.id);
            if (entry.second.background.id >= 0) entry.second.background = image_ref(entry.second.background.id);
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

    void start_extensions() {
        js.set_extensions(&extensions);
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

    void relayout() {
        int w = 0, h = 0;
        viewport(w, h);
                js.set_viewport(w, h);
        double now = animation_clock_ms();
        if (w != styled_width || h != styled_height) {
            StyleMap previous = std::move(styles);
            styles = compute_styles(document.get(), stylesheets, w, h);
            animator.restyled(previous, styles, now);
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
        display_list = layout_document(document.get(), styles, w, renderer, focused_control, &image_map);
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

    // What is under a point of the page, topmost first: form controls, text, then boxes and images.
    Hit hit_test(int x, int doc_y) const {
        Hit hit;
        for (const WidgetBox& box : display_list.widgets) {
            if (contains(box, x, doc_y)) {
                hit.node = box.node;
                hit.widget = true;
                hit.box = box;
                return hit;
            }
        }
        for (auto it = display_list.texts.rbegin(); it != display_list.texts.rend(); ++it) {
            const TextRun& run = *it;
            if (!run.hidden && x >= run.x && x < run.x + run.w && doc_y >= run.y && doc_y < run.y + run.h) {
                hit.node = run.node;
                hit.text = true;
                hit.href = run.href;
                return hit;
            }
        }
        for (auto it = display_list.rects.rbegin(); it != display_list.rects.rend(); ++it) {
            const RectCmd& r = *it;
            if (r.node && x >= r.x && x < r.x + r.w && doc_y >= r.y && doc_y < r.y + r.h) {
                hit.node = r.node;
                return hit;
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

    void update_cursor() {
        if (mouse_x < 0 || mouse_y < 0) return;
        if (mouse_y < kToolbarHeight) {
            int part = chrome.cursor_at(mouse_x, mouse_y);
            renderer.set_cursor(part == 1 ? Cursor::Text : part == 2 ? Cursor::Pointer : Cursor::Default);
            return;
        }
        Hit hit = hit_test(mouse_x, mouse_y - kToolbarHeight + scroll);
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
    }

    void mouse_moved(int x, int y) {
        mouse_x = x;
        mouse_y = y;
        if (chrome.hover(x, y)) needs_paint = true;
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
            case ChromeAction::Reload: load(current, false); break;
            case ChromeAction::None: break;
        }
        needs_paint = true;
    }

    void focus_control(const Node* node) {
        if (chrome.focused()) chrome.blur();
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
            case WidgetKind::Select: select_next_option(node); break;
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

    void click(int mouse_x, int mouse_y) {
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

        int doc_y = mouse_y - kToolbarHeight + scroll;
        Hit hit = hit_test(mouse_x, doc_y);
        if (hit.widget) {
            activate(hit.box);
            return;
        }
        blur_control();

        const Node* target = hit.node;
        std::string href = hit.href.empty() ? link_href(target) : hit.href;
        if (!target && href.empty()) return;
        bool prevented = target && js.fire(target, "click");
        if (after_js() || prevented || href.empty()) return;
        follow_link(href);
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
        load(previous, false);
    }

    void paint(const char* screenshot = nullptr) {
        int w = 0, h = 0;
        renderer.window_size(w, h);
        renderer.begin_frame();
        Rect page{0, kToolbarHeight, w, h - kToolbarHeight};
        renderer.fill_rect(page, display_list.background);
        renderer.draw_list(display_list, 0, kToolbarHeight - scroll, page);
        renderer.draw_list(chrome.build(w, renderer), 0, 0, Rect{0, 0, w, kToolbarHeight});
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
    std::string url_text = kDefaultUrl;
    bool dump_only = false;
    std::string screenshot;
    std::vector<std::string> load_extensions;
    std::vector<std::string> install_extensions;
    bool use_extensions = true;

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
        } else if (!arg.empty() && arg[0] != '-') {
            url_text = arg;
        }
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

    Browser browser;
    std::string init_err;
    if (!browser.renderer.init(1024, 768, init_err)) {
        std::printf("renderer unavailable: %s\n", init_err.c_str());
        std::printf("falling back to --dump.\n\n");
        dump_page(url);
        return 0;
    }
    SDL_StopTextInput();
    browser.start_images();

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

    browser.load(url, false);
    if (!screenshot.empty()) {
        for (int round = 0; round < 3 && browser.images.pending() > 0; round++) {
            browser.images.wait(8000);
            browser.images_arrived();  // may lay out and ask for more images
        }
        for (int i = 0; i < 50; i++) {
            int wait = browser.next_timer_delay();
            if (wait < 0 || wait > 100) break;
            SDL_Delay((Uint32)wait);
            browser.run_timers();
        }
        browser.paint(screenshot.c_str());
        browser.renderer.shutdown();
        return 0;
    }

    bool running = true;
    while (running) {
        SDL_Event event;
        int wait = browser.next_timer_delay();
        bool have_event = wait < 0 ? SDL_WaitEvent(&event) == 1 : SDL_WaitEventTimeout(&event, wait) == 1;

        while (have_event) {
            switch (event.type) {
                case SDL_QUIT:
                    running = false;
                    break;

                case SDL_WINDOWEVENT:
                    if (event.window.event == SDL_WINDOWEVENT_SIZE_CHANGED) {
                        browser.relayout();
                    } else if (event.window.event == SDL_WINDOWEVENT_EXPOSED) {
                        browser.needs_paint = true;
                    } else if (event.window.event == SDL_WINDOWEVENT_LEAVE) {
                        if (browser.chrome.hover(-1, -1)) browser.needs_paint = true;
                        browser.mouse_x = browser.mouse_y = -1;
                    }
                    break;

                case SDL_MOUSEMOTION:
                    browser.mouse_moved(event.motion.x, event.motion.y);
                    break;

                case SDL_MOUSEWHEEL:
                    browser.scroll_by(-event.wheel.y * kLineScroll);
                    browser.update_cursor();
                    break;

                case SDL_MOUSEBUTTONDOWN:
                    if (event.button.button == SDL_BUTTON_LEFT) {
                        browser.click(event.button.x, event.button.y);
                        browser.update_cursor();
                    }
                    break;

                case SDL_TEXTINPUT:
                    if (browser.chrome.focused()) {
                        browser.chrome.text_input(event.text.text);
                        browser.needs_paint = true;
                    } else {
                        browser.type_text(event.text.text);
                    }
                    break;

                case SDL_KEYDOWN: {
                    SDL_Keycode key = event.key.keysym.sym;
                    bool ctrl = (event.key.keysym.mod & KMOD_CTRL) != 0;
                    bool alt = (event.key.keysym.mod & KMOD_ALT) != 0;

                    if (browser.chrome.focused()) {
                        browser.handle(browser.chrome.key_down(key, ctrl));
                        break;
                    }
                    if ((ctrl && key == SDLK_l) || key == SDLK_F6) {
                        browser.blur_control();
                        browser.chrome.focus();
                        browser.needs_paint = true;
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
                        case SDLK_r: case SDLK_F5: browser.load(browser.current, false); break;
                        case SDLK_q: case SDLK_ESCAPE: running = false; break;
                        default: break;
                    }
                    break;
                }

                default:
                    if (event.type != 0 && event.type == browser.images.event_type()) browser.images_arrived();
                    break;
            }
            have_event = SDL_PollEvent(&event) == 1;
        }

        if (running) browser.run_timers();
        if (running && browser.needs_paint) browser.paint();
    }

    browser.renderer.shutdown();
    return 0;
}