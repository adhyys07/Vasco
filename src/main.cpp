#include <SDL.h>

#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "dom/dom.h"
#include "dom/html.h"
#include "layout/layout.h"
#include "net/http.h"
#include "net/url.h"
#include "ui/chrome.h"
#include "ui/render.h"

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

    void viewport(int& w, int& h) {
        renderer.window_size(w, h);
        if (w <= 0) w = 1024;
        h -= kToolbarHeight;
        if (h < 0) h = 0;
    }

    void load(const Url& url, bool push_history) {
        chrome.set_url(url.to_string());
        paint();

        HttpResponse response;
        Url final_url;
        std::string err;
        if (http_get(url, response, final_url, err)) {
            show(response.body, final_url, push_history);
        } else {
            std::printf("load failed: %s\n", err.c_str());
            show(error_page(err, url.to_string()), url, push_history);
        }
    }

    void show(const std::string& html, const Url& url, bool push_history) {
        if (push_history && has_page) history.push_back(current);
        current = url;
        has_page = true;

        document = parse_html(html);
        const Node* title = find_first(document.get(), "title");
        std::string title_text = title ? collapse_whitespace(text_content(title)) : "";
        if (title_text.empty()) title_text = current.to_string();
        renderer.set_title(title_text.empty() ? "minibrowser" : title_text + " - minibrowser");

        chrome.set_url(current.to_string());
        chrome.set_can_go_back(!history.empty());
        scroll = 0;
        relayout();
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

    void relayout() {
        int w = 0, h = 0;
        viewport(w, h);
        display_list = layout_document(document.get(), w, renderer);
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

    void click(int mouse_x, int mouse_y) {
        if (mouse_y < kToolbarHeight) {
            handle(chrome.click(mouse_x, mouse_y, renderer));
            return;
        }
        if (chrome.focused()) {
            chrome.blur();
            needs_paint = true;
        }

        int doc_y = mouse_y - kToolbarHeight + scroll;
        for (const TextRun& run : display_list.texts) {
            if (run.href.empty()) continue;
            if (mouse_x >= run.x && mouse_x < run.x + run.w && doc_y >= run.y &&
                doc_y < run.y + run.h) {
                Url target;
                std::string err;
                if (resolve_url(current, run.href, target, err)) {
                    std::printf("-> %s\n", target.to_string().c_str());
                    load(target, true);
                } else {
                    std::printf("bad link %s: %s\n", run.href.c_str(), err.c_str());
                }
                return;
            }
        }
    }

    void back() {
        if (history.empty()) return;
        Url previous = history.back();
        history.pop_back();
        load(previous, false);
    }

    void paint() {
        int w = 0, h = 0;
        renderer.window_size(w, h);
        renderer.begin_frame();
        renderer.draw_list(display_list, 0, kToolbarHeight - scroll,
                           Rect{0, kToolbarHeight, w, h - kToolbarHeight});
        renderer.draw_list(chrome.build(w, renderer), 0, 0, Rect{0, 0, w, kToolbarHeight});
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

    for (int i = 1; i < argc; i++) {
        std::string arg = argv[i];
        if (arg == "--dump") {
            dump_only = true;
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

    browser.load(url, false);

    bool running = true;
    while (running) {
        SDL_Event event;
        if (!SDL_WaitEvent(&event)) break;

        do {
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
                        browser.chrome.focus();
                        browser.needs_paint = true;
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
        } while (SDL_PollEvent(&event));

        if (running && browser.needs_paint) browser.paint();
    }

    browser.renderer.shutdown();
    return 0;
}
