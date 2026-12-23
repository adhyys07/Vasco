#include "ui/settings.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>

#include "net/profile.h"

#ifdef _WIN32
#include <direct.h>
#else
#include <sys/stat.h>
#endif

namespace {

constexpr size_t kMaxHistory = 2000;
constexpr int kMinZoom = 25;
constexpr int kMaxZoom = 500;

std::string settings_path() {
#ifdef _WIN32
    const char* base = std::getenv("APPDATA");
    if (!base || !*base) return "";
    std::string dir = std::string(base) + "\\Vasco";
    _mkdir(dir.c_str());
    return dir + "\\settings.txt";
#else
    const char* base = std::getenv("HOME");
    if (!base || !*base) return "";
    std::string dir = std::string(base) + "/.vasco";
    mkdir(dir.c_str(), 0700);
    return dir + "/settings.txt";
#endif
}

std::string clean(const std::string& s) {
    std::string out = s;
    for (char& c : out) {
        if (c == '\t' || c == '\r' || c == '\n') c = ' ';
    }
    return out;
}

std::vector<std::string> split_tabs(const std::string& line) {
    std::vector<std::string> parts;
    size_t start = 0;
    while (true) {
        size_t tab = line.find('\t', start);
        if (tab == std::string::npos) {
            parts.push_back(line.substr(start));
            return parts;
        }
        parts.push_back(line.substr(start, tab - start));
        start = tab + 1;
    }
}

std::string encode_query(const std::string& s) {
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

int clamp_zoom(int percent) {
    return std::max(kMinZoom, std::min(kMaxZoom, percent));
}

int to_int(const std::string& s, int fallback) {
    char* end = nullptr;
    long value = std::strtol(s.c_str(), &end, 10);
    return end == s.c_str() ? fallback : (int)value;
}

}  // namespace

const std::vector<SearchEngine>& search_engines() {
    static const std::vector<SearchEngine> engines = {
        {"duckduckgo", "DuckDuckGo", "https://html.duckduckgo.com/html/?q=%s"},
        {"google", "Google", "https://www.google.com/search?q=%s"},
        {"bing", "Bing", "https://www.bing.com/search?q=%s"},
        {"wikipedia", "Wikipedia", "https://en.wikipedia.org/w/index.php?search=%s"},
        {"startpage", "Startpage (Google results)", "https://www.startpage.com/do/search?q=%s"},
        {"mojeek", "Mojeek", "https://www.mojeek.com/search?q=%s"},
        {"brave", "Brave Search", "https://search.brave.com/search?q=%s"},
    };
    return engines;
}

const std::vector<int>& zoom_levels() {
    static const std::vector<int> levels = {25,  33,  50,  67,  75,  80,  90,  100, 110,
                                            125, 150, 175, 200, 250, 300, 400, 500};
    return levels;
}

int next_zoom(int percent, int direction) {
    const std::vector<int>& levels = zoom_levels();
    if (direction > 0) {
        for (int level : levels) {
            if (level > percent) return level;
        }
        return levels.back();
    }
    for (auto it = levels.rbegin(); it != levels.rend(); ++it) {
        if (*it < percent) return *it;
    }
    return levels.front();
}

void Settings::load() {
    std::string path = settings_path();
    if (path.empty()) return;
    std::ifstream in(path, std::ios::binary);
    if (!in) return;

    site_zoom.clear();
    bookmarks.clear();
    history.clear();
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;

        if (line.find('\t') != std::string::npos) {
            std::vector<std::string> f = split_tabs(line);
            if (f[0] == "zoom" && f.size() >= 3) {
                site_zoom[f[1]] = clamp_zoom(to_int(f[2], 100));
            } else if (f[0] == "bookmark" && f.size() >= 3) {
                bookmarks.push_back(Bookmark{f[1], f[2]});
            } else if (f[0] == "history" && f.size() >= 4) {
                HistoryEntry entry;
                entry.time = std::strtoll(f[1].c_str(), nullptr, 10);
                entry.url = f[2];
                entry.title = f[3];
                history.push_back(entry);
            }
            continue;
        }

        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = line.substr(0, eq);
        std::string value = line.substr(eq + 1);
        if (key == "home_page") {
            home_page = value;
        } else if (key == "search_engine") {
            search_engine = value;
        } else if (key == "default_zoom") {
            default_zoom = clamp_zoom(to_int(value, 100));
        } else if (key == "show_home_button") {
            show_home_button = value == "1";
        } else if (key == "show_link_preview") {
            show_link_preview = value == "1";
        } else if (key == "redirect_google") {
            redirect_google = value == "1";
        } else if (key == "redirect_youtube") {
            redirect_youtube = value == "1";
        } else if (key == "youtube_frontend") {
            youtube_frontend = value;
        } else if (key == "block_ads") {
            block_ads = value == "1";
        } else if (key == "dark_ui") {
            dark_ui = value == "1";
        } else if (key == "force_dark_pages") {
            force_dark_pages = value == "1";
        } else if (key == "restore_session") {
            restore_session = value == "1";
        } else if (key == "offer_passwords") {
            offer_passwords = value == "1";
        }
    }
    if (history.size() > kMaxHistory) {
        history.erase(history.begin(), history.begin() + (long)(history.size() - kMaxHistory));
    }
}

void Settings::save() const {
    if (private_mode()) return;
    std::string path = settings_path();
    if (path.empty()) return;
    std::string tmp = path + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return;
        out << "home_page=" << clean(home_page) << '\n'
            << "search_engine=" << clean(search_engine) << '\n'
            << "default_zoom=" << default_zoom << '\n'
            << "show_home_button=" << (show_home_button ? 1 : 0) << '\n'
            << "show_link_preview=" << (show_link_preview ? 1 : 0) << '\n'
            << "redirect_google=" << (redirect_google ? 1 : 0) << '\n'
            << "redirect_youtube=" << (redirect_youtube ? 1 : 0) << '\n'
            << "youtube_frontend=" << clean(youtube_frontend) << '\n'
            << "block_ads=" << (block_ads ? 1 : 0) << '\n'
            << "dark_ui=" << (dark_ui ? 1 : 0) << '\n'
            << "force_dark_pages=" << (force_dark_pages ? 1 : 0) << '\n'
            << "restore_session=" << (restore_session ? 1 : 0) << '\n'
            << "offer_passwords=" << (offer_passwords ? 1 : 0) << '\n';
        for (const auto& zoom : site_zoom) {
            out << "zoom\t" << clean(zoom.first) << '\t' << zoom.second << '\n';
        }
        for (const Bookmark& b : bookmarks) {
            out << "bookmark\t" << clean(b.url) << '\t' << clean(b.title) << '\n';
        }
        for (const HistoryEntry& h : history) {
            out << "history\t" << h.time << '\t' << clean(h.url) << '\t' << clean(h.title) << '\n';
        }
        if (!out) return;
    }
    std::remove(path.c_str());
    std::rename(tmp.c_str(), path.c_str());
}

std::string Settings::search_url(const std::string& query) const {
    const SearchEngine* engine = &search_engines().front();
    for (const SearchEngine& e : search_engines()) {
        if (e.id == search_engine) engine = &e;
    }
    const std::string& pattern = engine->query_url;
    size_t at = pattern.find("%s");
    return pattern.substr(0, at) + encode_query(query) + pattern.substr(at + 2);
}

int Settings::zoom_for(const std::string& host) const {
    auto it = site_zoom.find(host);
    return it == site_zoom.end() ? default_zoom : it->second;
}

void Settings::set_site_zoom(const std::string& host, int percent) {
    if (host.empty()) return;
    if (percent == default_zoom) {
        site_zoom.erase(host);
    } else {
        site_zoom[host] = clamp_zoom(percent);
    }
    save();
}

bool Settings::is_bookmarked(const std::string& url) const {
    return std::any_of(bookmarks.begin(), bookmarks.end(), [&](const Bookmark& b) { return b.url == url; });
}

void Settings::toggle_bookmark(const std::string& url, const std::string& title) {
    if (is_bookmarked(url)) {
        remove_bookmark(url);
        return;
    }
    bookmarks.push_back(Bookmark{url, title});
    save();
}

void Settings::remove_bookmark(const std::string& url) {
    bookmarks.erase(std::remove_if(bookmarks.begin(), bookmarks.end(),
                                   [&](const Bookmark& b) { return b.url == url; }),
                    bookmarks.end());
    save();
}

void Settings::add_history(const std::string& url, const std::string& title) {
    long long now = (long long)std::time(nullptr);
    if (!history.empty() && history.back().url == url) {
        history.back().title = title;
        history.back().time = now;
    } else {
        HistoryEntry entry;
        entry.url = url;
        entry.title = title;
        entry.time = now;
        history.push_back(entry);
    }
    if (history.size() > kMaxHistory) history.erase(history.begin());
    save();
}

void Settings::remove_history(const std::string& url) {
    history.erase(std::remove_if(history.begin(), history.end(),
                                 [&](const HistoryEntry& h) { return h.url == url; }),
                  history.end());
    save();
}