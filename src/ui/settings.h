#pragma once 
#include <map>
#include <string>
#include <vector>

struct Bookmark {
    std::string url;
    std::string title;
};

struct HistoryEntry {
    std::string url;
    std::string title;
    long long time = 0;
};

struct SearchEngine {
    std::string id;
    std::string name;
    std::string query_url;
};

const std::vector<SearchEngine>& search_engines();
const std::vector<int>& zoom_levels();
int next_zoom(int percent, int direction);

struct Settings {
    std::string home_page = "https://html.duckduckgo.com/html/";
    std::string search_engine = "duckduckgo";
    int default_zoom = 100;
    bool show_home_button = true;
    bool show_link_preview = true;
    bool redirect_google = true;
    bool redirect_youtube = true;
    std::string youtube_frontend = "yewtu.be";
    bool block_ads = true;
    bool dark_ui = false;
    bool force_dark_pages = false;
    bool restore_session = true;
    bool offer_passwords = true;
    std::map<std::string, int> site_zoom;
    std::vector<Bookmark> bookmarks;
    std::vector<HistoryEntry> history;

    void load();
    void save() const;

    std::string search_url(const std::string& query) const;
    int zoom_for(const std::string& host) const;
    void set_site_zoom(const std::string& host, int percent);
    bool is_bookmarked(const std::string& url) const;
    void toggle_bookmark(const std::string& url, const std::string& title);
    void remove_bookmark(const std::string& url);
    void add_history(const std::string& url, const std::string& title);
    void remove_history(const std::string& url);
};