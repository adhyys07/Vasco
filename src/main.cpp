#include <SDL.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "css/cascade.h"
#include "css/css.h"
#include "dom/dom.h"
#include "dom/forms.h"
#include "dom/html.h"
#include "layout/layout.h"
#include "net/http.h"
#include "net/url.h"
#include "ui/chrome.h"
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
        for (int hop = 0;; hop++) {
            chrome.set_url(url.to_string());
            paint();

            HttpResponse response;
            Url final_url;
            std::string err;
            bool ok = form ? http_post(url, form->body, "application/x-www-form-urlencoded",
                                       current, response, final_url, err)
                           : extensions.fetch(url, response, final_url, err);
            if (ok) {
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
    }

    void show(const std::string& html, const Url& url, bool push_history) {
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
    }

    int next_timer_delay() {
        int page = js.next_timer_delay();
        int background = extensions.next_timer_delay();
        if (page < 0) return background;
        if (background < 0) return page;
        return std::min(page, background);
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
        if (w != styled_width || h != styled_height) {
            styles = compute_styles(document.get(), stylesheets, w, h);
            styled_width = w;
            styled_height = h;
        }
        display_list = layout_document(document.get(), styles, w, renderer, focused_control);
        clamp_scroll();
        needs_paint = true;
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
        for (const WidgetBox& box : display_list.widgets) {
            if (contains(box, mouse_x, doc_y)) {
                WidgetBox hit = box;
                activate(hit);
                return;
            }
        }
        blur_control();

        const Node* target = nullptr;
        std::string href;
        for (const TextRun& run : display_list.texts) {
            if (mouse_x >= run.x && mouse_x < run.x + run.w && doc_y >= run.y &&
                doc_y < run.y + run.h) {
                target = run.node;
                href = run.href;
                break;
            }
        }
        if (!target && href.empty()) return;
        bool prevented = target && js.fire(target, "click");
        if (after_js() || prevented || href.empty()) return;
        follow_link(href);
    }

    void follow_link(const std::string& href) {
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
                    }
                    break;

                case SDL_MOUSEMOTION:
                    if (browser.chrome.hover(event.motion.x, event.motion.y)) {
                        browser.needs_paint = true;
                    }
                    break;

                case SDL_MOUSEWHEEL:
                    browser.scroll_by(-event.wheel.y * kLineScroll);
                    break;

                case SDL_MOUSEBUTTONDOWN:
                    if (event.button.button == SDL_BUTTON_LEFT) {
                        browser.click(event.button.x, event.button.y);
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