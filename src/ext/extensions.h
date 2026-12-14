#pragma once
#include <deque>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "ext/json.h"
#include "ext/package.h"
#include "net/http.h"
#include "net/url.h"

enum class RunAt { Start, End, Idle };

struct ContentScript {
    std::vector<std::string> matches;
    std::vector<std::string> exclude_matches;
    std::vector<std::string> include_globs;
    std::vector<std::string> exclude_globs;
    std::vector<std::string> js;
    std::vector<std::string> css;
    RunAt run_at = RunAt::Idle;
    bool main_world = false;
};

struct Extension {
    std::string id;
    std::string host;
    std::string scheme = "chrome-extension";
    std::string name;
    std::string version;
    std::string description;
    int manifest_version = 2;
    std::string source;
    std::string folder;
    FileMap files;
    Json manifest;
    Json messages;
    std::vector<ContentScript> content_scripts;
    std::vector<std::string> background_scripts;
    std::string background_page;
    bool background_module = false;
    std::string popup;
    std::string options_page;
    std::string info_json;

    bool read(const std::string& path, std::string& out) const;
    std::string url(const std::string& path) const;
};


struct ExtMessage
{
    std::string extension;
    std::string source;
    std::string target;
    std::string kind;
    int id = 0;
    std::string json;
    std::string extra;
};

struct InjectedScript
{
      std::string extension;
    RunAt run_at = RunAt::Idle;
    bool main_world = false;
    std::string code;
    std::string name;
};

struct ExtensionStylesheet {
    Url base;
    std::string css;
};

struct BackgroundPage;

class ExtensionManager {
public:
    ExtensionManager();
    ~ExtensionManager();
    ExtensionManager(const ExtensionManager&) = delete;
    ExtensionManager& operator=(const ExtensionManager&) = delete;

    void set_profile_dir(const std::string& dir);
    bool load(const std::string& path, std::string& err);
    void load_installed();
    bool install(const std::string& source, std::string& err);
    void print_summary() const;
    bool empty() const { return extensions_.empty(); }
    const Extension* find(const std::string& host) const;
    std::string info_json(const std::string& host) const;

    std::vector<InjectedScript> scripts_for(const Url& page) const;
    std::vector<ExtensionStylesheet> stylesheets_for(const Url& page) const;
    bool fetch(const Url& url, HttpResponse& out, Url& final_url, std::string& err) const;


    void start_backgrounds(int viewport_width, int viewport_height);
    void run_timers();
    int next_timer_delay();
    bool deliver_background(const ExtMessage& message);

    void post(ExtMessage message);
    bool next_message(ExtMessage& out);
    void undeliverable(const ExtMessage& message);
    void broadcast_event(const std::string& name, const std::string& args_json);

    std::string storage_get(const std::string& host, const std::string& area);
    bool storage_set(const std::string& host, const std::string& area, const std::string& json,
                     const std::string& changes);

    void set_tab(const Url& url, const std::string& title);
    std::string tab_json() const;

private:
    void post_event(const std::string& host, const std::string& target, const std::string& name,
                    const std::string& args_json);
    std::string data_path(const std::string& host, const std::string& file) const;

    std::string profile_dir_ = ".";
    std::vector<std::unique_ptr<Extension>> extensions_;
    std::map<std::string, std::unique_ptr<BackgroundPage>> backgrounds_;
    std::deque<ExtMessage> queue_;
    std::map<std::string, std::string> storage_;
    Url tab_url_;
    std::string tab_title_;
};