#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "dom/dom.h"
#include "net/http.h"

using TimeRanges = std::vector<std::pair<double, double>>;

struct MediaInfo {
    bool exists = false;
    bool audio = false;
    bool controls = false;
    bool has_video = false;
    bool has_audio = false;
    bool paused = true;
    bool ended = false;
    bool seeking = false;
    bool waiting = false;
    bool muted = false;
    bool loop = false;
    bool mse = false;
    int error = 0;
    std::string error_text;
    int ready_state = 0;
    int network_state = 0;
    double current = 0;
    double duration = -1;
    double buffered_end = 0;
    TimeRanges buffered;
    double volume = 1;
    double rate = 1;
    int width = 0;
    int height = 0;
    std::string src;
};

struct MediaRect {
    int x = 0, y = 0, w = 0, h = 0;
    bool contains(int px, int py) const { return w > 0 && px >= x && px < x + w && py >= y && py < y + h; }
};

struct MediaControls {
    MediaRect bar, play, time, track, mute;
};

MediaControls media_controls(int x, int y, int w, int h, bool audio);
std::string media_time(double seconds);
bool media_type_supported(const std::string& mime);

struct Player;
struct MseSource;
struct SourceBuffer;

class MediaManager {
public:
    using Fetcher = std::function<bool(const Url& url, const Url& referer, long long first, long long last,
                                       HttpResponse& out, Url& final_url, std::string& err)>;

    struct Event {
        const Node* node = nullptr;
        std::string type;
    };

    struct VideoView {
        const uint8_t* planes[3] = {nullptr, nullptr, nullptr};
        int pitch[3] = {0, 0, 0};
        int width = 0;
        int height = 0;
        uint64_t version = 0;
    };

    MediaManager();
    ~MediaManager();
    MediaManager(const MediaManager&) = delete;
    MediaManager& operator=(const MediaManager&) = delete;

    void start(Fetcher fetch, uint32_t wake_event);

    int ensure(const Node* node, const Url& base);
    int id_of(const Node* node) const;
    void sweep(const std::unordered_set<const Node*>& in_document);
    void user_activated() { activated_ = true; }

    bool control(const Node* node, const Url& base, const std::string& action, double value);
    void play(int id);
    void pause(int id);
    void toggle(int id);
    void seek(int id, double seconds);
    void set_muted(int id, bool muted);
    void set_volume(int id, double volume);
    void set_rate(int id, double rate);

    MediaInfo info(int id) const;
    MediaInfo state(const Node* node) const;
    bool alive(int id) const;
    bool video_view(int id, VideoView& out) const;

    bool tick();
    int next_delay() const;
    bool take_layout_dirty();
    std::vector<Event> take_events();
    bool has_events() const { return !events_.empty(); }

    // Blob URLs made by URL.createObjectURL(blob), so <video src="blob:..."> can play them.
    void blob_register(const std::string& url, std::string bytes);
    void blob_revoke(const std::string& url);

    // Media Source Extensions: the page's JavaScript appends the media bytes itself.
    int mse_create();
    void mse_register_url(int ms, const std::string& url);
    bool mse_attach(const Node* node, int ms, const std::string& url);
    void mse_detach(int ms);
    int mse_add(int ms, const std::string& mime);
    bool mse_append(int sb, const uint8_t* data, size_t size);
    int mse_pending(int sb) const;
    TimeRanges mse_buffered(int sb) const;
    void mse_remove(int sb, double start, double end);
    void mse_abort(int sb);
    void mse_set(int sb, const std::string& key, double value);
    bool mse_change_type(int sb, const std::string& mime);
    void mse_remove_buffer(int sb);
    void mse_duration(int ms, double seconds);
    void mse_end(int ms);
    static bool mse_supported(const std::string& mime);

    void clear();

private:
    std::shared_ptr<Player> find(int id) const;
    std::shared_ptr<Player> create(const Node* node, const std::string& key, const Url& src, const Url& referer,
                                   std::shared_ptr<MseSource> mse, std::shared_ptr<std::string> blob);
    void stop(const std::shared_ptr<Player>& p);
    void drop(const Node* node);
    void emit(const std::shared_ptr<Player>& p, const char* type);
    void open_audio(const std::shared_ptr<Player>& p);
    void begin_playing(const std::shared_ptr<Player>& p);
    std::shared_ptr<SourceBuffer> buffer(int sb) const;

    struct Prefs {
        bool has_muted = false;
        bool muted = false;
        double volume = 1;
        double rate = 1;
    };

    Fetcher fetch_;
    std::unordered_map<const Node*, Prefs> prefs_;
    uint32_t wake_event_ = 0;
    bool audio_ready_ = false;
    bool activated_ = false;
    int next_id_ = 1;
    std::unordered_map<int, std::shared_ptr<Player>> players_;
    std::unordered_map<const Node*, int> by_node_;
    std::unordered_map<std::string, std::shared_ptr<std::string>> blobs_;
    std::unordered_map<int, std::shared_ptr<MseSource>> sources_;
    std::unordered_map<std::string, int> source_urls_;
    std::unordered_map<int, std::shared_ptr<SourceBuffer>> buffers_;
    std::vector<Event> events_;
    bool layout_dirty_ = false;
};
