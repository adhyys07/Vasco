#include "ui/images.h"

#include <SDL_image.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>

namespace {

const int kWorkers = 4;
const int kMaxSide = 16384;
const uint64_t kMaxBytes = 256ull * 1024 * 1024;  
const int kMaxFrames = 1000;
const size_t kMaxImagesPerPage = 600;
const size_t kMaxSvgSizes = 6;

enum Kind { kUrl, kBytes, kSvg };

}  // namespace

namespace image_jobs {

struct Job {
    int id = 0;
    uint64_t generation = 0;
    int kind = kUrl;
    Url url;
    std::string bytes;
};

struct Decoded {
    int id = 0;
    uint64_t generation = 0;
    bool ok = false;
    int width = 0;
    int height = 0;
    std::vector<SDL_Surface*> frames;
    std::vector<int> delays;
    std::string svg;
};

}  // namespace image_jobs

using image_jobs::Decoded;
using image_jobs::Job;

namespace {

std::string lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

int hex(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::string percent_decode(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size() && hex(s[i + 1]) >= 0 && hex(s[i + 2]) >= 0) {
            out += (char)(hex(s[i + 1]) * 16 + hex(s[i + 2]));
            i += 2;
        } else {
            out += s[i];
        }
    }
    return out;
}

std::string base64_decode(const std::string& s) {
    std::string out;
    int value = 0;
    int bits = 0;
    for (char c : s) {
        int d;
        if (c >= 'A' && c <= 'Z') d = c - 'A';
        else if (c >= 'a' && c <= 'z') d = c - 'a' + 26;
        else if (c >= '0' && c <= '9') d = c - '0' + 52;
        else if (c == '+' || c == '-') d = 62;
        else if (c == '/' || c == '_') d = 63;
        else continue;  // padding, white space
        value = (value << 6) | d;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out += (char)((value >> bits) & 0xFF);
        }
    }
    return out;
}

// data:[<mime>][;param][;base64],<data>
bool decode_data_url(const std::string& url, std::string& mime, std::string& bytes) {
    if (url.size() < 5 || lower(url.substr(0, 5)) != "data:") return false;
    size_t comma = url.find(',');
    if (comma == std::string::npos) return false;
    std::string meta = lower(url.substr(5, comma - 5));
    bool b64 = meta.size() >= 7 && meta.compare(meta.size() - 7, 7, ";base64") == 0;
    mime = meta.substr(0, meta.find(';'));
    std::string data = percent_decode(url.substr(comma + 1));
    bytes = b64 ? base64_decode(data) : data;
    return true;
}

SDL_Surface* to_argb(SDL_Surface* s) {
    if (!s) return nullptr;
    if (s->format->format == SDL_PIXELFORMAT_ARGB8888) return s;
    SDL_Surface* converted = SDL_ConvertSurfaceFormat(s, SDL_PIXELFORMAT_ARGB8888, 0);
    SDL_FreeSurface(s);
    return converted;
}

bool too_big(int w, int h, size_t frames) {
    if (w <= 0 || h <= 0 || w > kMaxSide || h > kMaxSide) return true;
    return (uint64_t)w * (uint64_t)h * 4ull * (uint64_t)frames > kMaxBytes;
}

void free_frames(std::vector<SDL_Surface*>& frames) {
    for (SDL_Surface* s : frames) SDL_FreeSurface(s);
    frames.clear();
}

void remove_svg_elements(std::string& svg, const std::string& tag) {
    std::string open = "<" + tag;
    std::string close = "</" + tag + ">";
    size_t pos = 0;
    while ((pos = svg.find(open, pos)) != std::string::npos) {
        size_t after = pos + open.size();
        if (after < svg.size() && !std::isspace((unsigned char)svg[after]) && svg[after] != '>' && svg[after] != '/') {
            pos = after;
            continue;
        }
        size_t tag_end = svg.find('>', after);
        if (tag_end == std::string::npos) break;
        size_t end = tag_end + 1;
        if (svg[tag_end - 1] != '/') {
            size_t closing = svg.find(close, tag_end);
            if (closing == std::string::npos) break;
            end = closing + close.size();
        }
        svg.erase(pos, end - pos);
    }
}

std::string clean_svg(const std::string& bytes) {
    if (bytes.find("<mask") == std::string::npos && bytes.find("<clipPath") == std::string::npos) return bytes;
    std::string svg = bytes;
    remove_svg_elements(svg, "mask");
    remove_svg_elements(svg, "clipPath");
    return svg;
}

void decode(const std::string& bytes, const std::string& mime, const std::string& path, Decoded& out) {
    if (bytes.empty() || bytes.size() > (size_t)INT32_MAX) return;
    SDL_RWops* rw = SDL_RWFromConstMem(bytes.data(), (int)bytes.size());
    if (!rw) return;
    std::string lpath = lower(path.substr(0, path.find('?')));
    bool svg = mime.find("svg") != std::string::npos || IMG_isSVG(rw);

    if (svg) {
        std::string cleaned = clean_svg(bytes);
        SDL_RWops* svg_rw = SDL_RWFromConstMem(cleaned.data(), (int)cleaned.size());
        SDL_Surface* s = svg_rw ? to_argb(IMG_LoadSVG_RW(svg_rw)) : nullptr;
        if (svg_rw) SDL_RWclose(svg_rw);
        if (s) {
            out.frames.push_back(s);
            out.svg = std::move(cleaned);
        }
    } else if (IMG_isGIF(rw) || IMG_isWEBP(rw)) {
        IMG_Animation* anim = IMG_LoadAnimation_RW(rw, 0);
        if (anim && anim->count > 1 && anim->count <= kMaxFrames && !too_big(anim->w, anim->h, anim->count)) {
            for (int i = 0; i < anim->count; ++i) {
                SDL_Surface* copy = SDL_ConvertSurfaceFormat(anim->frames[i], SDL_PIXELFORMAT_ARGB8888, 0);
                if (!copy) {
                    free_frames(out.frames);
                    out.delays.clear();
                    break;
                }
                out.frames.push_back(copy);
                int delay = anim->delays ? anim->delays[i] : 100;
                out.delays.push_back(delay <= 10 ? 100 : delay);  
            }
        }
        if (anim) IMG_FreeAnimation(anim);
        SDL_RWseek(rw, 0, RW_SEEK_SET);
    }
    if (out.frames.empty()) {
        SDL_RWseek(rw, 0, RW_SEEK_SET);
        SDL_Surface* s = IMG_Load_RW(rw, 0);
        if (!s && (mime.find("tga") != std::string::npos ||
                   (lpath.size() > 4 && lpath.compare(lpath.size() - 4, 4, ".tga") == 0))) {
            SDL_RWseek(rw, 0, RW_SEEK_SET);
            s = IMG_LoadTyped_RW(rw, 0, "TGA"); 
        }
        s = to_argb(s);
        if (s) out.frames.push_back(s);
        out.delays.clear();
    }
    SDL_RWclose(rw);

    if (out.frames.empty()) return;
    out.width = out.frames[0]->w;
    out.height = out.frames[0]->h;
    if (too_big(out.width, out.height, out.frames.size())) {
        free_frames(out.frames);
        out.delays.clear();
        out.svg.clear();
        return;
    }
    out.ok = true;
}

}  // namespace

struct ImageStore::Shared {
    std::mutex mutex;
    std::condition_variable wake;
    std::condition_variable idle;
    std::deque<Job> jobs;
    std::vector<Decoded> done;
    int busy = 0;
    bool stop = false;
    uint64_t generation = 1;
    uint32_t event_type = 0;
    Fetcher fetch;
};

namespace {

void run_worker(std::shared_ptr<ImageStore::Shared> shared) {
    for (;;) {
        Job job;
        {
            std::unique_lock<std::mutex> lock(shared->mutex);
            shared->wake.wait(lock, [&] { return shared->stop || !shared->jobs.empty(); });
            if (shared->stop) return;
            job = std::move(shared->jobs.front());
            shared->jobs.pop_front();
            ++shared->busy;
        }

        Decoded result;
        result.id = job.id;
        result.generation = job.generation;
        if (job.kind == kSvg) {
            decode(job.bytes, "image/svg+xml", "", result);
        } else if (job.kind == kBytes) {
            std::string mime, bytes;
            if (decode_data_url(job.bytes, mime, bytes)) decode(bytes, mime, "", result);
        } else if (shared->fetch) {
            HttpResponse response;
            Url final_url;
            std::string err;
            if (shared->fetch(job.url, response, final_url, err) && response.status < 400) {
                auto type = response.headers.find("content-type");
                std::string mime = type == response.headers.end() ? "" : lower(type->second);
                decode(response.body, mime, final_url.path, result);
            }
        }

        bool notify = false;
        {
            std::lock_guard<std::mutex> lock(shared->mutex);
            if (!shared->stop && result.generation == shared->generation) {
                shared->done.push_back(std::move(result));
                notify = true;
            }
            --shared->busy;
        }
        shared->idle.notify_all();
        if (!notify) {
            free_frames(result.frames); 
            continue;
        }
        SDL_Event event;
        SDL_zero(event);
        event.type = shared->event_type;
        SDL_PushEvent(&event);  
    }
}

}  // namespace

ImageStore::~ImageStore() {
    if (shared_) {
        {
            std::unique_lock<std::mutex> lock(shared_->mutex);
            shared_->stop = true;
            shared_->jobs.clear();
            shared_->wake.notify_all();
            // A worker in the middle of a slow download is left to finish on its own.
            shared_->idle.wait_for(lock, std::chrono::milliseconds(300), [&] { return shared_->busy == 0; });
        }
        bool idle;
        {
            std::lock_guard<std::mutex> lock(shared_->mutex);
            idle = shared_->busy == 0;
            for (Decoded& d : shared_->done) free_frames(d.frames);
            shared_->done.clear();
        }
        for (std::thread& t : workers_) {
            if (idle) t.join(); else t.detach();
        }
    }
    for (Entry& e : entries_) free_entry(e);
}

void ImageStore::start(Fetcher fetch) {
    if (shared_) return;
    IMG_Init(IMG_INIT_JPG | IMG_INIT_PNG | IMG_INIT_TIF | IMG_INIT_WEBP | IMG_INIT_JXL | IMG_INIT_AVIF);
    event_type_ = SDL_RegisterEvents(1);
    if (event_type_ == (uint32_t)-1) event_type_ = 0;
    shared_ = std::make_shared<Shared>();
    shared_->fetch = std::move(fetch);
    shared_->event_type = event_type_;
    for (int i = 0; i < kWorkers; ++i) workers_.emplace_back(run_worker, shared_);
}

int ImageStore::add(const std::string& key, int kind, const Url& url, const std::string& bytes) {
    auto found = by_key_.find(key);
    if (found != by_key_.end()) return found->second;
    if (!shared_ || entries_.size() >= kMaxImagesPerPage) return -1;
    int id = (int)entries_.size();
    Entry e;
    e.key = key;
    entries_.push_back(std::move(e));
    by_key_[key] = id;

    Job job;
    job.id = id;
    job.kind = kind;
    job.url = url;
    job.bytes = bytes;
    {
        std::lock_guard<std::mutex> lock(shared_->mutex);
        job.generation = shared_->generation;
        shared_->jobs.push_back(std::move(job));
    }
    shared_->wake.notify_one();
    return id;
}

int ImageStore::request(const Url& url) {
    Url clean = url;
    size_t hash = clean.path.find('#');
    if (hash != std::string::npos) clean.path.resize(hash);
    return add(clean.to_string(), kUrl, clean, "");
}

int ImageStore::request_data_url(const std::string& data_url) {
    return add(data_url, kBytes, Url{}, data_url);
}

int ImageStore::request_svg(const std::string& markup) {
    return add("svg:" + markup, kSvg, Url{}, markup);
}

int ImageStore::put_pixels(const std::string& key, const uint32_t* argb, int width, int height) {
    int id;
    auto found = by_key_.find(key);
    if (found != by_key_.end()) {
        id = found->second;
    } else {
        if (entries_.size() >= kMaxImagesPerPage) return -1;
        id = (int)entries_.size();
        Entry e;
        e.key = key;
        entries_.push_back(std::move(e));
        by_key_[key] = id;
    }
    Entry& e = entries_[(size_t)id];
    free_entry(e);
    int w = std::max(1, width), h = std::max(1, height);
    SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ARGB8888);
    if (!s) return id;
    for (int y = 0; y < h; y++) {
        uint32_t* row = reinterpret_cast<uint32_t*>(static_cast<uint8_t*>(s->pixels) + (size_t)y * s->pitch);
        if (argb && y < height && width > 0) {
            std::memcpy(row, argb + (size_t)y * width, (size_t)width * 4);
        } else {
            std::memset(row, 0, (size_t)w * 4);
        }
    }
    SDL_SetSurfaceBlendMode(s, SDL_BLENDMODE_BLEND);
    e.frames.push_back(s);
    e.keys.push_back(next_key_++);
    e.delays.assign(1, 0);
    e.total_ms = 0;
    e.ready = true;
    e.failed = false;
    e.width = std::max(0, width);
    e.height = std::max(0, height);
    e.shown = 0;
    version_++;
    return id;
}

ImageStore::Info ImageStore::info(int id) const {
    Info out;
    if (id < 0 || id >= (int)entries_.size()) {
        out.failed = true;  
        return out;
    }
    const Entry& e = entries_[(size_t)id];
    out.ready = e.ready;
    out.failed = e.failed;
    out.width = e.width;
    out.height = e.height;
    out.animated = e.frames.size() > 1;
    return out;
}

bool ImageStore::collect() {
    if (!shared_) return false;
    std::vector<Decoded> done;
    uint64_t generation;
    {
        std::lock_guard<std::mutex> lock(shared_->mutex);
        done.swap(shared_->done);
        generation = shared_->generation;
    }
    if (!done.empty()) version_++;
    bool any = false;
    for (Decoded& d : done) {
        if (d.generation != generation || d.id < 0 || d.id >= (int)entries_.size()) {
            free_frames(d.frames);
            continue;
        }
        Entry& e = entries_[(size_t)d.id];
        if (d.ok) {
            e.ready = true;
            e.width = d.width;
            e.height = d.height;
            e.frames = std::move(d.frames);
            e.delays = std::move(d.delays);
            e.svg = std::move(d.svg);
            e.keys.clear();
            for (size_t i = 0; i < e.frames.size(); ++i) e.keys.push_back(next_key_++);
            e.total_ms = 0;
            for (int delay : e.delays) e.total_ms += delay;
            e.started = SDL_GetTicks();
        } else {
            e.failed = true;
        }
        finished_.push_back(d.id);
        any = true;
    }
    return any;
}

std::vector<int> ImageStore::take_finished() {
    std::vector<int> out;
    out.swap(finished_);
    return out;
}

int ImageStore::pending() const {
    int n = 0;
    for (const Entry& e : entries_) {
        if (!e.ready && !e.failed) ++n;
    }
    return n;
}

bool ImageStore::wait(int timeout_ms) {
    if (!shared_) return true;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    for (;;) {
        collect();
        if (pending() == 0) return true;
        std::unique_lock<std::mutex> lock(shared_->mutex);
        if (!shared_->done.empty()) continue;
        if (shared_->idle.wait_until(lock, deadline, [&] { return !shared_->done.empty(); })) continue;
        lock.unlock();
        collect();
        return pending() == 0;
    }
}

ImageStore::FrameRef ImageStore::frame(int id, int want_width, int want_height) {
    FrameRef out;
    if (id < 0 || id >= (int)entries_.size()) return out;
    Entry& e = entries_[(size_t)id];
    if (!e.ready || e.frames.empty()) return out;

    if (!e.svg.empty() && want_width > 0 && want_height > 0 && want_width <= 4096 && want_height <= 4096 &&
        (want_width != e.width || want_height != e.height)) {
        for (Sized& sized : e.sized) {
            if (sized.width == want_width && sized.height == want_height) {
                sized.used = ++use_tick_;
                out.surface = sized.surface;
                out.key = sized.key;
                return out;
            }
        }
        SDL_RWops* rw = SDL_RWFromConstMem(e.svg.data(), (int)e.svg.size());
        SDL_Surface* s = rw ? to_argb(IMG_LoadSizedSVG_RW(rw, want_width, want_height)) : nullptr;
        if (rw) SDL_RWclose(rw);
        if (s) {
            if (e.sized.size() >= kMaxSvgSizes) {
                auto oldest = std::min_element(e.sized.begin(), e.sized.end(),
                                               [](const Sized& a, const Sized& b) { return a.used < b.used; });
                evicted_.push_back(oldest->key);
                SDL_FreeSurface(oldest->surface);
                e.sized.erase(oldest);
            }
            Sized sized;
            sized.width = want_width;
            sized.height = want_height;
            sized.surface = s;
            sized.key = next_key_++;
            sized.used = ++use_tick_;
            e.sized.push_back(sized);
            out.surface = s;
            out.key = sized.key;
            return out;
        }
    }

    size_t index = frame_index(e, SDL_GetTicks());
    out.surface = e.frames[index];
    out.key = e.keys[index];
    return out;
}

size_t ImageStore::frame_index(const Entry& e, uint32_t now, int* left_ms) {
    if (e.frames.size() < 2 || e.total_ms <= 0 || e.delays.size() != e.frames.size()) return 0;
    uint32_t t = (now - e.started) % (uint32_t)e.total_ms;
    size_t index = 0;
    while (index + 1 < e.delays.size() && t >= (uint32_t)e.delays[index]) {
        t -= (uint32_t)e.delays[index];
        ++index;
    }
    if (left_ms) *left_ms = std::max(1, e.delays[index] - (int)t);
    return index;
}

int ImageStore::next_frame_delay() const {
    int best = -1;
    uint32_t now = SDL_GetTicks();
    for (const Entry& e : entries_) {
        if (!e.ready || e.frames.size() < 2 || e.total_ms <= 0) continue;
        int left = 0;
        frame_index(e, now, &left);
        if (left > 0 && (best < 0 || left < best)) best = left;
    }
    return best;
}

bool ImageStore::frames_advanced() {
    bool changed = false;
    uint32_t now = SDL_GetTicks();
    for (Entry& e : entries_) {
        if (!e.ready || e.frames.size() < 2) continue;
        size_t index = frame_index(e, now);
        if (index != e.shown) {
            e.shown = index;
            changed = true;
        }
    }
    if (changed) version_++;
    return changed;
}

void ImageStore::free_entry(Entry& e) {
    for (uint64_t key : e.keys) evicted_.push_back(key);
    for (Sized& sized : e.sized) {
        evicted_.push_back(sized.key);
        SDL_FreeSurface(sized.surface);
    }
    free_frames(e.frames);
    e.sized.clear();
    e.keys.clear();
}

void ImageStore::clear() {
    if (shared_) {
        std::lock_guard<std::mutex> lock(shared_->mutex);
        ++shared_->generation;
        shared_->jobs.clear();
        for (Decoded& d : shared_->done) free_frames(d.frames);
        shared_->done.clear();
    }
    for (Entry& e : entries_) free_entry(e);
    entries_.clear();
    by_key_.clear();
    version_++;
    finished_.clear();
}

std::vector<uint64_t> ImageStore::take_evicted() {
    std::vector<uint64_t> out;
    out.swap(evicted_);
    return out;
}