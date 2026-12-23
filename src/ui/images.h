#pragma once
#include <SDL.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "net/http.h"

class ImageStore {
public:
    using Fetcher = std::function<bool(const Url&, HttpResponse&, Url&, std::string&)>;

    struct Info {
        bool ready = false;   
        bool failed = false;
        int width = 0;
        int height = 0;
        bool animated = false;
    };

    struct FrameRef {
        SDL_Surface* surface = nullptr;  
        uint64_t key = 0;                
    };

    ImageStore() = default;
    ~ImageStore();
    ImageStore(const ImageStore&) = delete;
    ImageStore& operator=(const ImageStore&) = delete;

    void start(Fetcher fetch);
    uint32_t event_type() const { return event_type_; }

    int request(const Url& url);  
    int request_data_url(const std::string& data_url);
    int request_svg(const std::string& markup);
    // An image made by the page itself (a <canvas>): replaces the pixels stored under key.
    int put_pixels(const std::string& key, const uint32_t* argb, int width, int height);

    Info info(int id) const;
    bool collect();                    
    std::vector<int> take_finished();  
    int pending() const;              
    bool wait(int timeout_ms);    

     FrameRef frame(int id, int want_width, int want_height);
    int next_frame_delay() const;
    // Goes up whenever any image's pixels change, so a cached picture of the page can tell it is stale.
    uint64_t content_version() const { return version_; }  
    bool frames_advanced();      

    void clear();                          
    std::vector<uint64_t> take_evicted();  

    struct Shared;

private:
    struct Sized {
        int width = 0;
        int height = 0;
        SDL_Surface* surface = nullptr;
        uint64_t key = 0;
        uint64_t used = 0;
    };

    struct Entry
    {
        std::string key;
        bool ready = false;
        bool failed = false;
        int width = 0;
        int height = 0;
        std::vector<SDL_Surface*> frames;
        std::vector<uint64_t> keys;
        std::vector<int> delays;
        int total_ms = 0;
        uint32_t started = 0;
        std::string svg;
        std::vector<Sized> sized;
        size_t shown = 0;
    };

    static size_t frame_index(const Entry& e, uint32_t now, int* left_ms = nullptr);
    int add(const std::string& key, int kind, const Url& url, const std::string& bytes);
    void free_entry(Entry& e);

    std::shared_ptr<Shared> shared_;
    std::vector<std::thread> workers_;
    std::vector<Entry> entries_;
    std::unordered_map<std::string, int> by_key_;
    std::vector<int> finished_;
    std::vector<uint64_t> evicted_;
    uint64_t next_key_ = 1;
    uint64_t version_ = 0;
    uint64_t use_tick_ = 0;
    uint32_t event_type_ = 0;
};