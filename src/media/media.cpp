#include "media/media.h"

#include <SDL.h>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/frame.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <limits>
#include <map>
#include <mutex>
#include <thread>

namespace {

constexpr int kAudioRate = 48000;
constexpr int kIoBuffer = 64 * 1024;
constexpr long long kChunk = 1024 * 1024;
constexpr size_t kLowFrames = 8;
constexpr size_t kMaxFrames = 48;
constexpr size_t kFrameMemory = 96u * 1024 * 1024;
constexpr double kLowAudio = 1.0;
constexpr double kMaxAudio = 20.0;
constexpr size_t kBufferQuota = 200u * 1024 * 1024;
constexpr double kKeepBehind = 30.0;
constexpr double kInf = std::numeric_limits<double>::infinity();

double now_s() {
    return (double)SDL_GetPerformanceCounter() / (double)SDL_GetPerformanceFrequency();
}

std::string lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

std::string trim(const std::string& s) {
    size_t start = s.find_first_not_of(" \t\r\n\f");
    if (start == std::string::npos) return "";
    return s.substr(start, s.find_last_not_of(" \t\r\n\f") - start + 1);
}

bool starts_with(const std::string& s, const char* prefix) { return s.rfind(prefix, 0) == 0; }

struct AudioChunk {
    std::vector<float> samples;
    size_t offset = 0;
    double pts = 0;
    uint64_t serial = 0;
};

struct VideoItem {
    AVFrame* frame = nullptr;
    double pts = 0;
    uint64_t serial = 0;
};

TimeRanges intersect(const TimeRanges& a, const TimeRanges& b) {
    TimeRanges out;
    size_t i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        double lo = std::max(a[i].first, b[j].first);
        double hi = std::min(a[i].second, b[j].second);
        if (lo < hi) out.push_back({lo, hi});
        if (a[i].second < b[j].second) i++;
        else j++;
    }
    return out;
}

}  // namespace

// One codec setup from an init segment; every sample points at the one it was demuxed with.
struct CodecConfig {
    AVCodecParameters* par = nullptr;
    CodecConfig() : par(avcodec_parameters_alloc()) {}
    ~CodecConfig() { avcodec_parameters_free(&par); }
    CodecConfig(const CodecConfig&) = delete;
    CodecConfig& operator=(const CodecConfig&) = delete;
};

// A demuxed frame. Its packet's timestamps are in microseconds with timestampOffset applied.
struct Sample {
    AVPacket* pkt = nullptr;
    double pts = 0;
    double dts = 0;
    double dur = 0;
    bool key = false;
    uint64_t group = 0;
    std::shared_ptr<CodecConfig> config;
};

struct Track {
    bool video = false;
    std::map<double, Sample> samples;
    size_t bytes = 0;
    uint64_t group = ~0ull;
    double group_last = 0;
    bool dirty = true;
    TimeRanges ranges;
    std::shared_ptr<CodecConfig> config;

    explicit Track(bool is_video) : video(is_video) {}
    ~Track() {
        for (auto& kv : samples) av_packet_free(&kv.second.pkt);
    }
    Track(const Track&) = delete;
    Track& operator=(const Track&) = delete;

    std::map<double, Sample>::iterator erase(std::map<double, Sample>::iterator it) {
        bytes -= (size_t)it->second.pkt->size;
        av_packet_free(&it->second.pkt);
        dirty = true;
        return samples.erase(it);
    }

    void insert(Sample s) {
        double lo = s.dts;
        if (s.group == group && s.dts > group_last) lo = group_last + 1e-7;
        group = s.group;
        group_last = s.dts;
        double hi = s.dts + std::max(s.dur, 1e-6);
        for (auto it = samples.lower_bound(lo); it != samples.end() && it->first < hi;) {
            if (it->second.group != s.group) it = erase(it);
            else ++it;
        }
        auto found = samples.find(s.dts);
        if (found != samples.end()) erase(found);
        bytes += (size_t)s.pkt->size;
        samples.emplace(s.dts, std::move(s));
        dirty = true;
    }

    void drop_dependents(std::map<double, Sample>::iterator it) {
        if (!video) return;
        while (it != samples.end() && !it->second.key) it = erase(it);
    }

    void remove(double start, double end) {
        double last = -kInf;
        for (auto it = samples.begin(); it != samples.end();) {
            if (it->second.pts >= start && it->second.pts < end) {
                last = it->first;
                it = erase(it);
            } else {
                ++it;
            }
        }
        if (last > -kInf) drop_dependents(samples.upper_bound(last));
    }

    void evict_before(double cutoff) {
        auto it = samples.begin();
        while (it != samples.end() && it->second.pts + it->second.dur < cutoff) it = erase(it);
        drop_dependents(it);
    }

    const TimeRanges& buffered() {
        if (!dirty) return ranges;
        dirty = false;
        ranges.clear();
        double tol = video ? 0.15 : 0.1;
        TimeRanges raw;
        bool open = false;
        double s = 0, e = 0;
        for (const auto& kv : samples) {
            double a = kv.second.pts, b = a + kv.second.dur;
            if (open && a <= e + tol && b >= s - tol) {
                s = std::min(s, a);
                e = std::max(e, b);
            } else {
                if (open) raw.push_back({s, e});
                s = a;
                e = b;
                open = true;
            }
        }
        if (open) raw.push_back({s, e});
        std::sort(raw.begin(), raw.end());
        for (const auto& r : raw) {
            if (!ranges.empty() && r.first <= ranges.back().second + tol) {
                ranges.back().second = std::max(ranges.back().second, r.second);
            } else {
                ranges.push_back(r);
            }
        }
        return ranges;
    }
};

// Media Source Extensions state. Everything below is guarded by MseSource::m.
struct SourceBuffer {
    int id = 0;
    MseSource* ms = nullptr;
    std::string mime;
    std::string format;
    std::deque<std::string> queue;
    size_t front_offset = 0;
    size_t queued = 0;
    bool busy = false;
    bool error = false;
    bool reset = false;
    bool stop = false;
    bool initialized = false;
    std::string init;
    double offset = 0;
    double window_start = 0;
    double window_end = kInf;
    uint64_t group = 0;
    std::unique_ptr<Track> video;
    std::unique_ptr<Track> audio;

    size_t bytes() const { return queued + (video ? video->bytes : 0) + (audio ? audio->bytes : 0); }

    TimeRanges buffered() {
        if (video && audio) return intersect(video->buffered(), audio->buffered());
        if (video) return video->buffered();
        if (audio) return audio->buffered();
        return {};
    }
};

struct MseSource {
    int id = 0;
    std::mutex m;
    std::condition_variable cv;
    std::vector<std::shared_ptr<SourceBuffer>> buffers;
    double duration = std::nan("");
    double playhead = 0;
    bool ended = false;

    TimeRanges buffered() {
        TimeRanges out;
        bool first = true;
        for (auto& sb : buffers) {
            TimeRanges r = sb->buffered();
            out = first ? r : intersect(out, r);
            first = false;
        }
        return out;
    }
};

struct Player {
    int id = 0;
    const Node* node = nullptr;
    std::string key;
    Url src;
    Url referer;
    bool audio_element = false;
    MediaManager::Fetcher fetch;
    std::shared_ptr<MseSource> mse;
    std::shared_ptr<std::string> blob;
    uint32_t wake_event = 0;

    std::mutex m;
    std::condition_variable cv;
    bool stop = false;
    bool seek_pending = false;
    double seek_to = 0;
    uint64_t serial = 0;
    std::deque<VideoItem> frames;
    std::deque<AudioChunk> audio;
    double audio_buffered = 0;
    size_t max_frames = kMaxFrames;
    bool opened = false;
    bool failed = false;
    int error_code = 0;
    std::string error_text;
    bool eof = false;
    bool has_video = false;
    bool has_audio = false;
    int width = 0;
    int height = 0;
    double duration = -1;
    double buffered_end = 0;
    HttpProgress progress;

    std::mutex clock_m;
    bool running = false;
    double base_pts = 0;
    double base_wall = 0;
    double frozen = 0;
    double rate = 1;
    float volume = 1;
    bool muted = false;

    SDL_AudioDeviceID device = 0;
    AVFrame* current = nullptr;
    double current_pts = -1;
    uint64_t current_serial = ~0ull;
    uint64_t version = 0;
    bool paused = true;
    bool ended = false;
    bool seeking = false;
    bool waiting = false;
    bool loop = false;
    bool controls = false;
    bool autoplay = false;
    bool was_in_document = false;
    bool reported_meta = false;
    bool reported_data = false;
    bool reported_error = false;
    bool reported_end = false;
    int laid_width = 0;
    int laid_height = 0;
    int ready_state = 0;
    double last_timeupdate = 0;

    ~Player() {
        for (VideoItem& v : frames) av_frame_free(&v.frame);
        if (current) av_frame_free(&current);
    }

    double clock() {
        std::lock_guard<std::mutex> lock(clock_m);
        return running ? base_pts + (now_s() - base_wall) * rate : frozen;
    }

    void set_clock(double t, bool run) {
        std::lock_guard<std::mutex> lock(clock_m);
        frozen = t;
        base_pts = t;
        base_wall = now_s();
        running = run;
    }

    void set_size(int w, int h) {
        width = w;
        height = h;
        size_t frame = (size_t)std::max(1, w) * (size_t)std::max(1, h) * 3 / 2;
        max_frames = std::clamp(kFrameMemory / frame, kLowFrames + 4, kMaxFrames);
    }

    void fail(int code, const std::string& text) {
        std::printf("media: %s: %s\n", key.c_str(), text.c_str());
        std::lock_guard<std::mutex> lock(m);
        failed = true;
        error_code = code;
        error_text = text;
    }

    void wake() {
        if (wake_event == 0) return;
        SDL_Event e{};
        e.type = wake_event;
        SDL_PushEvent(&e);
    }
};

namespace {

struct RangeReader {
    Player* p = nullptr;
    long long size = -1;
    long long pos = 0;
    long long chunk_start = 0;
    std::string chunk;
    bool whole = false;
    std::string error;

    bool holds(long long at) const { return at >= chunk_start && at < chunk_start + (long long)chunk.size(); }

    bool load(long long at) {
        long long last = at + kChunk - 1;
        if (size >= 0) last = std::min(last, size - 1);
        HttpResponse response;
        Url final_url;
        std::string err;
        if (!p->fetch(p->src, p->referer, at, last, response, final_url, err)) {
            error = err;
            return false;
        }
        if (response.status == 206) {
            chunk_start = at;
            auto range = response.headers.find("content-range");
            if (range != response.headers.end()) {
                const std::string& v = range->second;
                size_t space = v.find(' ');
                if (space != std::string::npos) chunk_start = std::atoll(v.c_str() + space + 1);
                size_t slash = v.rfind('/');
                if (slash != std::string::npos && slash + 1 < v.size() && v[slash + 1] != '*') {
                    size = std::atoll(v.c_str() + slash + 1);
                }
            }
            chunk = std::move(response.body);
            return !chunk.empty();
        }
        if (response.status == 200) {
            whole = true;
            size = (long long)response.body.size();
            chunk_start = 0;
            chunk = std::move(response.body);
            return true;
        }
        if (response.status == 416) {
            if (size < 0) size = at;
            return false;
        }
        error = "the server answered " + std::to_string(response.status);
        return false;
    }

    static int read(void* opaque, uint8_t* buf, int n) {
        RangeReader* r = static_cast<RangeReader*>(opaque);
        if (r->p->blob) {
            const std::string& data = *r->p->blob;
            if (r->pos >= (long long)data.size()) return AVERROR_EOF;
            int count = (int)std::min<long long>(n, (long long)data.size() - r->pos);
            std::memcpy(buf, data.data() + r->pos, (size_t)count);
            r->pos += count;
            return count;
        }
        if (r->size >= 0 && r->pos >= r->size) return AVERROR_EOF;
        if (!r->holds(r->pos)) {
            if (r->whole) return AVERROR_EOF;
            if (!r->load(r->pos)) {
                if (r->p->progress.cancel.load()) return AVERROR_EXIT;
                return r->size >= 0 && r->pos >= r->size ? AVERROR_EOF : AVERROR(EIO);
            }
            if (!r->holds(r->pos)) return AVERROR_EOF;
        }
        long long offset = r->pos - r->chunk_start;
        int count = (int)std::min<long long>(n, (long long)r->chunk.size() - offset);
        std::memcpy(buf, r->chunk.data() + offset, (size_t)count);
        r->pos += count;
        return count;
    }

    static int64_t seek(void* opaque, int64_t offset, int whence) {
        RangeReader* r = static_cast<RangeReader*>(opaque);
        long long size = r->p->blob ? (long long)r->p->blob->size() : r->size;
        whence &= ~AVSEEK_FORCE;
        if (whence == AVSEEK_SIZE) return size;
        long long target = -1;
        if (whence == SEEK_SET) target = offset;
        else if (whence == SEEK_CUR) target = r->pos + offset;
        else if (whence == SEEK_END && size >= 0) target = size + offset;
        if (target < 0) return AVERROR(EINVAL);
        r->pos = target;
        return target;
    }
};

int interrupted(void* opaque) {
    return static_cast<Player*>(opaque)->progress.cancel.load() ? 1 : 0;
}

// A whole resource held in memory, for the playlists, keys and segments an HLS stream opens.
struct MemoryFile {
    std::string data;
    long long pos = 0;

    static int read(void* opaque, uint8_t* buf, int n) {
        MemoryFile* f = static_cast<MemoryFile*>(opaque);
        if (f->pos >= (long long)f->data.size()) return AVERROR_EOF;
        int count = (int)std::min<long long>(n, (long long)f->data.size() - f->pos);
        std::memcpy(buf, f->data.data() + f->pos, (size_t)count);
        f->pos += count;
        return count;
    }

    static int64_t seek(void* opaque, int64_t offset, int whence) {
        MemoryFile* f = static_cast<MemoryFile*>(opaque);
        long long size = (long long)f->data.size();
        whence &= ~AVSEEK_FORCE;
        if (whence == AVSEEK_SIZE) return size;
        long long target = -1;
        if (whence == SEEK_SET) target = offset;
        else if (whence == SEEK_CUR) target = f->pos + offset;
        else if (whence == SEEK_END) target = size + offset;
        if (target < 0) return AVERROR(EINVAL);
        f->pos = target;
        return target;
    }
};

// Lets FFmpeg's HLS demuxer read its variant playlists, keys and segments through Vasco's own
// HTTP stack (cookies, proxy, blocking), and refuses anything that is not http or https.
struct NestedIo {
    Player* p = nullptr;
    std::map<AVIOContext*, std::unique_ptr<MemoryFile>> open;

    static void free_context(AVIOContext* pb) {
        av_freep(&pb->buffer);
        avio_context_free(&pb);
    }

    ~NestedIo() {
        for (auto& kv : open) free_context(kv.first);
    }

    static int io_open(AVFormatContext* s, AVIOContext** pb, const char* url, int flags, AVDictionary** options) {
        NestedIo* io = static_cast<NestedIo*>(s->opaque);
        *pb = nullptr;
        if (!io || (flags & AVIO_FLAG_WRITE)) return AVERROR(EPERM);
        Url target;
        std::string err;
        if (!parse_url(url, target, err) || (target.scheme != "http" && target.scheme != "https")) {
            std::printf("media: refused to open %s\n", url);
            return AVERROR(EPERM);
        }
        long long first = 0;
        long long last = -1;
        if (options && *options) {
            AVDictionaryEntry* offset = av_dict_get(*options, "offset", nullptr, 0);
            AVDictionaryEntry* end = av_dict_get(*options, "end_offset", nullptr, 0);
            if (offset) first = std::max(0LL, std::atoll(offset->value));
            if (end && std::atoll(end->value) > first) last = std::atoll(end->value) - 1;
        }
        HttpResponse response;
        Url final_url;
        if (!io->p->fetch(target, io->p->src, first, last, response, final_url, err)) {
            if (io->p->progress.cancel.load()) return AVERROR_EXIT;
            std::printf("media: could not fetch %s: %s\n", url, err.c_str());
            return AVERROR(EIO);
        }
        auto file = std::make_unique<MemoryFile>();
        if (response.status == 206) {
            file->data = std::move(response.body);
        } else if (response.status == 200) {
            if (first > 0 || last >= 0) {
                if (first >= (long long)response.body.size()) return AVERROR_EOF;
                size_t count = last >= 0 ? (size_t)(last - first + 1) : std::string::npos;
                file->data = response.body.substr((size_t)first, count);
            } else {
                file->data = std::move(response.body);
            }
        } else {
            std::printf("media: %s answered %d\n", url, response.status);
            return AVERROR_HTTP_NOT_FOUND;
        }
        uint8_t* buffer = static_cast<uint8_t*>(av_malloc(kIoBuffer));
        if (!buffer) return AVERROR(ENOMEM);
        AVIOContext* ctx = avio_alloc_context(buffer, kIoBuffer, 0, file.get(), &MemoryFile::read, nullptr,
                                              &MemoryFile::seek);
        if (!ctx) {
            av_free(buffer);
            return AVERROR(ENOMEM);
        }
        io->open[ctx] = std::move(file);
        *pb = ctx;
        return 0;
    }

    static int io_close(AVFormatContext* s, AVIOContext* pb) {
        NestedIo* io = static_cast<NestedIo*>(s->opaque);
        if (!pb) return 0;
        if (io) {
            auto it = io->open.find(pb);
            if (it != io->open.end()) {
                free_context(pb);
                io->open.erase(it);
                return 0;
            }
        }
        return 0;
    }
};

bool is_playlist_url(const Url& url) {
    std::string path = lower(url.path.substr(0, url.path.find('?')));
    return path.size() >= 5 && path.compare(path.size() - 5, 5, ".m3u8") == 0;
}

struct Decoder {
    AVCodecContext* ctx = nullptr;
    int stream = -1;
    double tb = 0;
    std::shared_ptr<CodecConfig> config;
};

bool open_codec(const AVCodecParameters* par, AVRational time_base, Decoder& d) {
    const AVCodec* codec = avcodec_find_decoder(par->codec_id);
    if (!codec) return false;
    d.ctx = avcodec_alloc_context3(codec);
    if (!d.ctx || avcodec_parameters_to_context(d.ctx, par) < 0) return false;
    d.ctx->pkt_timebase = time_base;
    d.ctx->thread_count = 0;
    if (avcodec_open2(d.ctx, codec, nullptr) < 0) return false;
    d.tb = av_q2d(time_base);
    return true;
}

bool open_decoder(AVFormatContext* fmt, int index, Decoder& d) {
    AVStream* st = fmt->streams[index];
    d.stream = index;
    return open_codec(st->codecpar, st->time_base, d);
}

void close_decoder(Decoder& d) {
    avcodec_free_context(&d.ctx);
    d.stream = -1;
    d.config.reset();
}

// Turns decoded frames into the player's video and audio queues.
struct Sink {
    Player* p = nullptr;
    AVFrame* frame = av_frame_alloc();
    SwsContext* sws = nullptr;
    SwrContext* swr = nullptr;
    uint64_t serial = 0;
    double video_skip = -1;
    double audio_skip = -1;
    double last_video_pts = 0;
    double next_audio_pts = 0;

    explicit Sink(Player* player) : p(player) {}
    ~Sink() {
        av_frame_free(&frame);
        sws_freeContext(sws);
        swr_free(&swr);
    }
    Sink(const Sink&) = delete;
    Sink& operator=(const Sink&) = delete;

    bool make_swr(AVCodecContext* ctx) {
        swr_free(&swr);
        AVChannelLayout in_layout;
        std::memset(&in_layout, 0, sizeof(in_layout));
        if (ctx->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC || ctx->ch_layout.nb_channels == 0) {
            av_channel_layout_default(&in_layout, std::max(1, ctx->ch_layout.nb_channels));
        } else {
            av_channel_layout_copy(&in_layout, &ctx->ch_layout);
        }
        AVChannelLayout out_layout;
        std::memset(&out_layout, 0, sizeof(out_layout));
        av_channel_layout_default(&out_layout, 2);
        bool ok = swr_alloc_set_opts2(&swr, &out_layout, AV_SAMPLE_FMT_FLT, kAudioRate, &in_layout, ctx->sample_fmt,
                                      ctx->sample_rate > 0 ? ctx->sample_rate : kAudioRate, 0, nullptr) >= 0 &&
                  swr_init(swr) >= 0;
        if (!ok) swr_free(&swr);
        av_channel_layout_uninit(&in_layout);
        av_channel_layout_uninit(&out_layout);
        return ok;
    }

    void seek(double target, uint64_t new_serial) {
        serial = new_serial;
        video_skip = audio_skip = target;
        last_video_pts = next_audio_pts = target;
        if (swr) {
            swr_close(swr);
            swr_init(swr);
        }
    }

    void video(AVCodecContext* ctx, AVPacket* packet, double tb, double start) {
        if (avcodec_send_packet(ctx, packet) < 0 && packet) return;
        while (avcodec_receive_frame(ctx, frame) == 0) {
            int64_t ts = frame->best_effort_timestamp;
            double pts = ts == AV_NOPTS_VALUE ? last_video_pts + 1.0 / 30 : ts * tb - start;
            last_video_pts = pts;
            if (video_skip >= 0 && pts < video_skip - 0.001) {
                av_frame_unref(frame);
                continue;
            }
            video_skip = -1;
            AVFrame* out = av_frame_alloc();
            if (!out) {
                av_frame_unref(frame);
                continue;
            }
            if (frame->format == AV_PIX_FMT_YUV420P || frame->format == AV_PIX_FMT_YUVJ420P) {
                av_frame_move_ref(out, frame);
            } else {
                out->format = AV_PIX_FMT_YUV420P;
                out->width = frame->width;
                out->height = frame->height;
                sws = sws_getCachedContext(sws, frame->width, frame->height, (AVPixelFormat)frame->format,
                                           frame->width, frame->height, AV_PIX_FMT_YUV420P, SWS_BILINEAR,
                                           nullptr, nullptr, nullptr);
                if (!sws || av_frame_get_buffer(out, 32) < 0) {
                    av_frame_free(&out);
                    av_frame_unref(frame);
                    continue;
                }
                sws_scale(sws, frame->data, frame->linesize, 0, frame->height, out->data, out->linesize);
                av_frame_unref(frame);
            }
            bool was_empty = false;
            {
                std::lock_guard<std::mutex> lock(p->m);
                if (serial != p->serial) {
                    av_frame_free(&out);
                    continue;
                }
                was_empty = p->frames.empty();
                p->frames.push_back(VideoItem{out, pts, serial});
                p->buffered_end = std::max(p->buffered_end, pts);
            }
            if (was_empty) p->wake();
        }
    }

    void audio(AVCodecContext* ctx, AVPacket* packet, double tb, double start) {
        if (avcodec_send_packet(ctx, packet) < 0 && packet) return;
        while (avcodec_receive_frame(ctx, frame) == 0) {
            int64_t ts = frame->best_effort_timestamp;
            double pts = ts == AV_NOPTS_VALUE ? next_audio_pts : ts * tb - start;
            int capacity = swr ? swr_get_out_samples(swr, frame->nb_samples) : 0;
            if (capacity <= 0) {
                av_frame_unref(frame);
                continue;
            }
            AudioChunk chunk;
            chunk.samples.resize((size_t)capacity * 2);
            uint8_t* dst = reinterpret_cast<uint8_t*>(chunk.samples.data());
            int got = swr_convert(swr, &dst, capacity, (const uint8_t* const*)frame->extended_data, frame->nb_samples);
            av_frame_unref(frame);
            if (got <= 0) continue;
            chunk.samples.resize((size_t)got * 2);
            double length = got / (double)kAudioRate;
            next_audio_pts = pts + length;
            if (audio_skip >= 0) {
                if (pts + length < audio_skip) continue;
                if (pts < audio_skip) chunk.offset = std::min((size_t)got, (size_t)((audio_skip - pts) * kAudioRate));
                audio_skip = -1;
            }
            chunk.pts = pts;
            chunk.serial = serial;
            std::lock_guard<std::mutex> lock(p->m);
            if (serial != p->serial) continue;
            p->audio_buffered += (got - (double)chunk.offset) / kAudioRate;
            if (!p->has_video) p->buffered_end = std::max(p->buffered_end, pts + length);
            p->audio.push_back(std::move(chunk));
        }
    }
};

void audio_callback(void* userdata, Uint8* stream, int len) {
    Player* p = static_cast<Player*>(userdata);
    float* out = reinterpret_cast<float*>(stream);
    int frames = len / (int)(sizeof(float) * 2);
    std::fill(out, out + frames * 2, 0.0f);
    bool running;
    double clock;
    double rate;
    float gain;
    {
        std::lock_guard<std::mutex> lock(p->clock_m);
        running = p->running;
        clock = running ? p->base_pts + (now_s() - p->base_wall) * p->rate : p->frozen;
        rate = p->rate;
        gain = p->muted ? 0.0f : p->volume;
    }
    if (!running) return;
    std::lock_guard<std::mutex> lock(p->m);
    int written = 0;
    while (written < frames && !p->audio.empty()) {
        AudioChunk& c = p->audio.front();
        size_t total = c.samples.size() / 2;
        if (c.offset >= total) {
            p->audio.pop_front();
            continue;
        }
        double at = c.pts + c.offset / (double)kAudioRate;
        double want = clock + written / (double)kAudioRate * rate;
        double gap = at - want;
        if (gap < -0.15) {
            size_t drop = std::min(total - c.offset, (size_t)std::max(1.0, -gap * kAudioRate));
            c.offset += drop;
            p->audio_buffered -= drop / (double)kAudioRate;
            if (c.offset >= total) p->audio.pop_front();
            continue;
        }
        if (gap > 0.15) break;
        size_t n = std::min(total - c.offset, (size_t)(frames - written));
        if (rate == 1.0) {
            const float* in = c.samples.data() + c.offset * 2;
            float* dst = out + written * 2;
            for (size_t i = 0; i < n * 2; i++) dst[i] = in[i] * gain;
        }
        c.offset += n;
        written += (int)n;
        p->audio_buffered -= n / (double)kAudioRate;
        if (c.offset >= total) p->audio.pop_front();
    }
    if (p->audio_buffered < 0) p->audio_buffered = 0;
    p->cv.notify_one();
}

// Plays a file read over HTTP with Range requests, or a blob: URL held in memory.
void decode_thread(std::shared_ptr<Player> p) {
    http_set_thread_progress(&p->progress);
    RangeReader reader;
    reader.p = p.get();
    NestedIo nested;
    nested.p = p.get();
    AVFormatContext* fmt = avformat_alloc_context();
    uint8_t* iobuf = static_cast<uint8_t*>(av_malloc(kIoBuffer));
    AVIOContext* pb = nullptr;
    if (fmt && iobuf) {
        pb = avio_alloc_context(iobuf, kIoBuffer, 0, &reader, &RangeReader::read, nullptr, &RangeReader::seek);
    }
    Decoder video;
    Decoder audio;
    Sink sink(p.get());
    AVPacket* pkt = av_packet_alloc();
    double start = 0;
    std::string error;
    int error_code = 4;
    bool opened = false;

    if (!fmt || !pb || !pkt || !sink.frame) {
        error = "out of memory";
    } else {
        fmt->pb = pb;
        fmt->flags |= AVFMT_FLAG_CUSTOM_IO;
        fmt->interrupt_callback.callback = &interrupted;
        fmt->interrupt_callback.opaque = p.get();
        std::string name = p->blob ? std::string("blob") : p->src.to_string();
        AVDictionary* options = nullptr;
        if (!p->blob && (p->src.scheme == "http" || p->src.scheme == "https")) {
            fmt->opaque = &nested;
            fmt->io_open = &NestedIo::io_open;
            fmt->io_close2 = &NestedIo::io_close;
            av_dict_set(&options, "http_persistent", "0", 0);
            av_dict_set(&options, "http_multiple", "0", 0);
            av_dict_set(&options, "allowed_extensions", "ALL", 0);
            av_dict_set(&options, "extension_picky", "0", 0);
        }
        const AVInputFormat* forced = nullptr;
        if (!p->blob && is_playlist_url(p->src)) forced = av_find_input_format("hls");
        int open_result = avformat_open_input(&fmt, name.c_str(), forced, &options);
        av_dict_free(&options);
        if (open_result < 0) {
            fmt = nullptr;
            if (!reader.error.empty()) {
                error = reader.error;
                error_code = 2;
            } else {
                error = "this media format is not supported";
            }
        } else if (avformat_find_stream_info(fmt, nullptr) < 0) {
            error = "the media could not be read";
            error_code = 3;
        } else {
            opened = true;
        }
    }

    if (opened) {
        int vi = p->audio_element ? -1 : av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
        if (vi >= 0 && (fmt->streams[vi]->disposition & AV_DISPOSITION_ATTACHED_PIC)) vi = -1;
        int ai = av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, vi >= 0 ? vi : -1, nullptr, 0);
        if (vi >= 0 && !open_decoder(fmt, vi, video)) close_decoder(video);
        if (ai >= 0 && !open_decoder(fmt, ai, audio)) close_decoder(audio);
        if (audio.ctx && !sink.make_swr(audio.ctx)) close_decoder(audio);
        for (unsigned i = 0; i < fmt->nb_streams; i++) {
            if ((int)i != video.stream && (int)i != audio.stream) fmt->streams[i]->discard = AVDISCARD_ALL;
        }
        if (!video.ctx && !audio.ctx) {
            error = "there is no playable audio or video in this file";
            error_code = 4;
            opened = false;
        } else {
            start = fmt->start_time != AV_NOPTS_VALUE ? fmt->start_time / (double)AV_TIME_BASE : 0;
            std::lock_guard<std::mutex> lock(p->m);
            p->opened = true;
            p->has_video = video.ctx != nullptr;
            p->has_audio = audio.ctx != nullptr;
            if (video.ctx) {
                int w = video.ctx->width;
                AVRational sar = av_guess_sample_aspect_ratio(fmt, fmt->streams[video.stream], nullptr);
                if (sar.num > 0 && sar.den > 0) w = (int)std::lround(w * av_q2d(sar));
                p->set_size(w, video.ctx->height);
            }
            if (fmt->duration != AV_NOPTS_VALUE && fmt->duration > 0) {
                p->duration = fmt->duration / (double)AV_TIME_BASE;
            }
        }
    }
    if (!error.empty()) p->fail(error_code, error);
    p->wake();

    bool eof = false;
    while (opened) {
        bool do_seek = false;
        double target = 0;
        {
            std::unique_lock<std::mutex> lock(p->m);
            auto wanted = [&] {
                if (p->stop || p->seek_pending) return true;
                if (eof) return false;
                bool video_low = p->has_video && p->frames.size() < kLowFrames;
                bool audio_low = p->has_audio && p->audio_buffered < kLowAudio;
                bool video_full = p->has_video && p->frames.size() >= p->max_frames;
                bool audio_full = p->has_audio && p->audio_buffered >= kMaxAudio;
                return (video_low && !audio_full) || (audio_low && !video_full);
            };
            while (!wanted()) p->cv.wait_for(lock, std::chrono::milliseconds(100));
            if (p->stop) break;
            if (p->seek_pending) {
                p->seek_pending = false;
                p->eof = false;
                do_seek = true;
                target = p->seek_to;
                sink.serial = p->serial;
            }
        }
        if (do_seek) {
            int64_t ts = (int64_t)((target + start) * AV_TIME_BASE);
            avformat_seek_file(fmt, -1, INT64_MIN, ts, ts, 0);
            if (video.ctx) avcodec_flush_buffers(video.ctx);
            if (audio.ctx) avcodec_flush_buffers(audio.ctx);
            sink.seek(target, sink.serial);
            eof = false;
            continue;
        }
        int r = av_read_frame(fmt, pkt);
        if (r < 0) {
            if (r == AVERROR_EXIT || p->progress.cancel.load()) break;
            if (r != AVERROR_EOF) std::printf("media: read error in %s\n", p->key.c_str());
            if (video.ctx) sink.video(video.ctx, nullptr, video.tb, start);
            if (audio.ctx) sink.audio(audio.ctx, nullptr, audio.tb, start);
            eof = true;
            {
                std::lock_guard<std::mutex> lock(p->m);
                p->eof = true;
            }
            p->wake();
            continue;
        }
        if (video.ctx && pkt->stream_index == video.stream) {
            sink.video(video.ctx, pkt, video.tb, start);
        } else if (audio.ctx && pkt->stream_index == audio.stream) {
            sink.audio(audio.ctx, pkt, audio.tb, start);
        }
        av_packet_unref(pkt);
    }

    av_packet_free(&pkt);
    close_decoder(video);
    close_decoder(audio);
    if (fmt) avformat_close_input(&fmt);
    if (pb) {
        av_freep(&pb->buffer);
        avio_context_free(&pb);
    } else {
        av_free(iobuf);
    }
    http_set_thread_progress(nullptr);
}

std::string mse_format(const std::string& mime) {
    std::string type = lower(trim(mime.substr(0, mime.find(';'))));
    if (type == "video/mp4" || type == "audio/mp4" || type == "audio/x-m4a") return "mp4";
    if (type == "video/webm" || type == "audio/webm") return "matroska";
    if (type == "audio/mpeg" || type == "audio/mp3") return "mp3";
    if (type == "audio/aac") return "aac";
    return "";
}

AVCodecID codec_of(std::string name) {
    name = lower(trim(name));
    std::string base = name.substr(0, name.find('.'));
    if (base == "avc1" || base == "avc3") return AV_CODEC_ID_H264;
    if (base == "hev1" || base == "hvc1") return AV_CODEC_ID_HEVC;
    if (base == "vp8") return AV_CODEC_ID_VP8;
    if (base == "vp9" || base == "vp09") return AV_CODEC_ID_VP9;
    if (base == "opus") return AV_CODEC_ID_OPUS;
    if (base == "vorbis") return AV_CODEC_ID_VORBIS;
    if (base == "flac") return AV_CODEC_ID_FLAC;
    if (base == "mp3") return AV_CODEC_ID_MP3;
    if (base == "ac-3") return AV_CODEC_ID_AC3;
    if (base == "ec-3") return AV_CODEC_ID_EAC3;
    if (base == "mp4a") {
        if (name == "mp4a.69" || name == "mp4a.6b") return AV_CODEC_ID_MP3;
        return AV_CODEC_ID_AAC;
    }
    return AV_CODEC_ID_NONE;
}

bool is_init_segment(const std::string& format, const std::string& data) {
    if (format == "mp4") return data.size() >= 8 && data.compare(4, 4, "ftyp") == 0;
    if (format == "matroska") return data.size() >= 4 && data.compare(0, 4, "\x1A\x45\xDF\xA3") == 0;
    return false;
}

// The part of an append before its first media segment: replayed to the demuxer after abort().
std::string init_part(const std::string& format, const std::string& data) {
    if (format == "matroska") {
        size_t cluster = data.find("\x1F\x43\xB6\x75");
        return cluster == std::string::npos ? data : data.substr(0, cluster);
    }
    size_t pos = 0;
    while (pos + 8 <= data.size()) {
        const unsigned char* b = reinterpret_cast<const unsigned char*>(data.data()) + pos;
        uint64_t size = ((uint64_t)b[0] << 24) | ((uint64_t)b[1] << 16) | ((uint64_t)b[2] << 8) | b[3];
        std::string type = data.substr(pos + 4, 4);
        if (type == "moof" || type == "mdat") return data.substr(0, pos);
        if (size == 1 && pos + 16 <= data.size()) {
            size = 0;
            for (int i = 8; i < 16; i++) size = (size << 8) | b[i];
        }
        if (size < 8) break;
        pos += (size_t)size;
    }
    return data;
}

int sb_read(void* opaque, uint8_t* buf, int n) {
    SourceBuffer* sb = static_cast<SourceBuffer*>(opaque);
    MseSource* ms = sb->ms;
    std::unique_lock<std::mutex> lock(ms->m);
    while (sb->queue.empty() && !sb->stop && !sb->reset) {
        if (sb->busy) {
            sb->busy = false;
            ms->cv.notify_all();
        }
        ms->cv.wait(lock);
    }
    if (sb->stop || sb->reset) return AVERROR_EOF;
    std::string& front = sb->queue.front();
    size_t count = std::min((size_t)n, front.size() - sb->front_offset);
    std::memcpy(buf, front.data() + sb->front_offset, count);
    sb->front_offset += count;
    sb->queued -= count;
    if (sb->front_offset >= front.size()) {
        sb->queue.pop_front();
        sb->front_offset = 0;
    }
    return (int)count;
}

int sb_interrupted(void* opaque) {
    SourceBuffer* sb = static_cast<SourceBuffer*>(opaque);
    std::lock_guard<std::mutex> lock(sb->ms->m);
    return sb->stop || sb->reset ? 1 : 0;
}

// Demuxes what the page appends to one SourceBuffer into that buffer's sample store.
void parse_thread(std::shared_ptr<MseSource> ms, std::shared_ptr<SourceBuffer> sb) {
    AVPacket* pkt = av_packet_alloc();
    while (pkt) {
        std::string format;
        {
            std::lock_guard<std::mutex> lock(ms->m);
            if (sb->stop) break;
            format = sb->format;
        }
        AVFormatContext* fmt = avformat_alloc_context();
        uint8_t* iobuf = static_cast<uint8_t*>(av_malloc(kIoBuffer));
        AVIOContext* pb = fmt && iobuf ? avio_alloc_context(iobuf, kIoBuffer, 0, sb.get(), &sb_read, nullptr, nullptr)
                                       : nullptr;
        bool ok = false;
        std::vector<Track*> tracks;
        std::vector<std::shared_ptr<CodecConfig>> configs;
        std::vector<double> bases;
        if (pb) {
            pb->seekable = 0;
            fmt->pb = pb;
            fmt->flags |= AVFMT_FLAG_CUSTOM_IO;
            fmt->interrupt_callback.callback = &sb_interrupted;
            fmt->interrupt_callback.opaque = sb.get();
            const AVInputFormat* input = av_find_input_format(format.c_str());
            if (avformat_open_input(&fmt, "", input, nullptr) >= 0) {
                ok = true;
            } else {
                fmt = nullptr;
            }
        }
        if (ok) {
            std::lock_guard<std::mutex> lock(ms->m);
            for (unsigned i = 0; i < fmt->nb_streams; i++) {
                AVStream* st = fmt->streams[i];
                AVMediaType type = st->codecpar->codec_type;
                std::unique_ptr<Track>* slot = nullptr;
                if (type == AVMEDIA_TYPE_VIDEO && !(st->disposition & AV_DISPOSITION_ATTACHED_PIC)) slot = &sb->video;
                if (type == AVMEDIA_TYPE_AUDIO) slot = &sb->audio;
                bool taken = false;
                for (Track* t : tracks) taken = taken || (slot && t == slot->get());
                if (!slot || taken) {
                    tracks.push_back(nullptr);
                    configs.push_back(nullptr);
                    bases.push_back(0);
                    continue;
                }
                if (!*slot) *slot = std::make_unique<Track>(type == AVMEDIA_TYPE_VIDEO);
                auto config = std::make_shared<CodecConfig>();
                avcodec_parameters_copy(config->par, st->codecpar);
                (*slot)->config = config;
                tracks.push_back(slot->get());
                configs.push_back(config);
                bases.push_back(av_q2d(st->time_base));
            }
            sb->initialized = true;
            ms->cv.notify_all();
        }
        while (ok) {
            int r = av_read_frame(fmt, pkt);
            if (r < 0) break;
            unsigned index = (unsigned)pkt->stream_index;
            Track* track = index < tracks.size() ? tracks[index] : nullptr;
            int64_t pts = pkt->pts != AV_NOPTS_VALUE ? pkt->pts : pkt->dts;
            int64_t dts = pkt->dts != AV_NOPTS_VALUE ? pkt->dts : pts;
            if (!track || pts == AV_NOPTS_VALUE) {
                av_packet_unref(pkt);
                continue;
            }
            double tb = bases[index];
            double dur = pkt->duration > 0 ? pkt->duration * tb : (track->video ? 1.0 / 30 : 0.02);
            std::lock_guard<std::mutex> lock(ms->m);
            double ps = pts * tb + sb->offset;
            double ds = dts * tb + sb->offset;
            if (sb->stop || ps < sb->window_start - 1e-6 || ps + dur > sb->window_end + 1e-6) {
                av_packet_unref(pkt);
                continue;
            }
            Sample s;
            s.pkt = av_packet_alloc();
            av_packet_move_ref(s.pkt, pkt);
            s.pkt->pts = std::llround(ps * 1e6);
            s.pkt->dts = std::llround(ds * 1e6);
            s.pkt->duration = std::llround(dur * 1e6);
            s.pkt->stream_index = 0;
            s.pts = ps;
            s.dts = ds;
            s.dur = dur;
            s.key = (s.pkt->flags & AV_PKT_FLAG_KEY) != 0;
            s.group = sb->group;
            s.config = configs[index];
            track->insert(std::move(s));
            ms->cv.notify_all();
        }
        if (fmt) avformat_close_input(&fmt);
        if (pb) {
            av_freep(&pb->buffer);
            avio_context_free(&pb);
        } else {
            av_free(iobuf);
            avformat_free_context(fmt);
        }
        std::unique_lock<std::mutex> lock(ms->m);
        if (sb->stop) break;
        if (!sb->reset) {
            std::printf("media: could not read the media appended to a %s SourceBuffer\n", sb->mime.c_str());
            sb->error = true;
            sb->busy = false;
            ms->cv.notify_all();
            while (!sb->stop && !sb->reset) ms->cv.wait(lock);
            if (sb->stop) break;
        }
        sb->reset = false;
        sb->error = false;
    }
    av_packet_free(&pkt);
}

// Finds where decoding must start for a seek to target: the last keyframe at or before it.
bool locate(Track& t, double target, double& cursor) {
    bool inside = false;
    for (const auto& r : t.buffered()) inside = inside || (target >= r.first - 0.1 && target < r.second);
    if (!inside) return false;
    auto it = t.samples.upper_bound(target + 0.5);
    while (it != t.samples.begin()) {
        --it;
        if (it->second.pts <= target + 1e-3 && (!t.video || it->second.key)) {
            cursor = std::nextafter(it->first, -kInf);
            return true;
        }
    }
    if (t.samples.empty()) return false;
    cursor = std::nextafter(t.samples.begin()->first, -kInf);
    return true;
}

struct Feed {
    Track* track = nullptr;
    std::shared_ptr<SourceBuffer> owner;
    Decoder dec;
    double cursor = -kInf;
    bool drained = false;
};

// Plays a MediaSource: reads samples in decode order from the SourceBuffers' stores.
void mse_decode_thread(std::shared_ptr<Player> p) {
    std::shared_ptr<MseSource> ms = p->mse;
    Sink sink(p.get());
    Feed video, audio;
    bool opened = false;
    bool reported_eof = false;
    double seek_target = -1;
    const AVRational micro{1, 1000000};

    while (sink.frame) {
        bool stop = false;
        bool seek_now = false;
        double seek_to = 0;
        uint64_t serial = 0;
        size_t frames = 0;
        size_t max_frames = kMaxFrames;
        double audio_buffered = 0;
        {
            std::lock_guard<std::mutex> lock(p->m);
            stop = p->stop;
            if (p->seek_pending) {
                p->seek_pending = false;
                p->eof = false;
                seek_now = true;
                seek_to = p->seek_to;
                serial = p->serial;
            }
            frames = p->frames.size();
            max_frames = p->max_frames;
            audio_buffered = p->audio_buffered;
        }
        if (stop) break;
        if (seek_now) {
            seek_target = seek_to;
            sink.seek(seek_to, serial);
            for (Feed* f : {&video, &audio}) {
                if (f->dec.ctx) avcodec_flush_buffers(f->dec.ctx);
                f->drained = false;
            }
            reported_eof = false;
        }

        std::unique_lock<std::mutex> lock(ms->m);
        if (!opened) {
            bool ready = !ms->buffers.empty();
            for (auto& sb : ms->buffers) ready = ready && sb->initialized;
            if (ready) {
                for (auto& sb : ms->buffers) {
                    if (!video.track && sb->video && !p->audio_element) {
                        video.track = sb->video.get();
                        video.owner = sb;
                    }
                    if (!audio.track && sb->audio) {
                        audio.track = sb->audio.get();
                        audio.owner = sb;
                    }
                }
            }
            if (!video.track && !audio.track) {
                ms->cv.wait_for(lock, std::chrono::milliseconds(30));
                continue;
            }
            opened = true;
            int w = 0, h = 0;
            if (video.track && video.track->config) {
                const AVCodecParameters* par = video.track->config->par;
                w = par->width;
                h = par->height;
                if (par->sample_aspect_ratio.num > 0 && par->sample_aspect_ratio.den > 0) {
                    w = (int)std::lround(w * av_q2d(par->sample_aspect_ratio));
                }
            }
            double duration = ms->duration;
            lock.unlock();
            {
                std::lock_guard<std::mutex> plock(p->m);
                p->opened = true;
                p->has_video = video.track != nullptr;
                p->has_audio = audio.track != nullptr;
                if (video.track) p->set_size(w, h);
                if (duration > 0 && std::isfinite(duration)) p->duration = duration;
            }
            p->wake();
            continue;
        }
        for (Feed* f : {&video, &audio}) {
            if (f->owner && f->owner->stop) {
                f->track = nullptr;
                f->owner.reset();
            }
        }
        if (seek_target >= 0) {
            double vc = video.cursor, ac = audio.cursor;
            bool vok = !video.track || locate(*video.track, seek_target, vc);
            bool aok = !audio.track || locate(*audio.track, seek_target, ac);
            if (!vok || !aok) {
                ms->cv.wait_for(lock, std::chrono::milliseconds(30));
                continue;
            }
            video.cursor = vc;
            audio.cursor = ac;
            seek_target = -1;
        }
        auto next_of = [](Feed& f) -> Sample* {
            if (!f.track) return nullptr;
            auto it = f.track->samples.upper_bound(f.cursor);
            return it == f.track->samples.end() ? nullptr : &it->second;
        };
        bool video_low = video.track && frames < kLowFrames;
        bool audio_low = audio.track && audio_buffered < kLowAudio;
        bool video_full = video.track && frames >= max_frames;
        bool audio_full = audio.track && audio_buffered >= kMaxAudio;
        Sample* nv = video_low && !audio_full ? next_of(video) : nullptr;
        Sample* na = audio_low && !video_full ? next_of(audio) : nullptr;
        Feed* feed = nullptr;
        Sample* sample = nullptr;
        if (nv && (!na || nv->dts <= na->dts)) {
            feed = &video;
            sample = nv;
        } else if (na) {
            feed = &audio;
            sample = na;
        }
        if (!feed) {
            if (ms->ended) {
                Feed* drain = nullptr;
                bool done = true;
                for (Feed* f : {&video, &audio}) {
                    if (!f->track) continue;
                    if (next_of(*f)) done = false;
                    else if (!f->drained && !drain) drain = f;
                }
                if (drain) {
                    drain->drained = true;
                    lock.unlock();
                    if (drain->dec.ctx) {
                        if (drain == &video) sink.video(drain->dec.ctx, nullptr, 1e-6, 0);
                        else sink.audio(drain->dec.ctx, nullptr, 1e-6, 0);
                    }
                    continue;
                }
                if (done && !reported_eof) {
                    reported_eof = true;
                    lock.unlock();
                    {
                        std::lock_guard<std::mutex> plock(p->m);
                        p->eof = true;
                    }
                    p->wake();
                    continue;
                }
            }
            ms->cv.wait_for(lock, std::chrono::milliseconds(20));
            continue;
        }
        feed->cursor = sample->dts;
        AVPacket* pkt = av_packet_clone(sample->pkt);
        std::shared_ptr<CodecConfig> config = sample->config;
        lock.unlock();
        if (!pkt) continue;
        if (feed->drained) {
            if (feed->dec.ctx) avcodec_flush_buffers(feed->dec.ctx);
            feed->drained = false;
            reported_eof = false;
            std::lock_guard<std::mutex> plock(p->m);
            p->eof = false;
        }
        if (config != feed->dec.config) {
            close_decoder(feed->dec);
            bool ok = config && open_codec(config->par, micro, feed->dec);
            if (ok && feed == &audio) ok = sink.make_swr(feed->dec.ctx);
            if (!ok) {
                close_decoder(feed->dec);
                av_packet_free(&pkt);
                p->fail(4, "this media codec is not supported");
                p->wake();
                break;
            }
            feed->dec.config = config;
            if (feed == &video) {
                int w = config->par->width;
                if (config->par->sample_aspect_ratio.num > 0 && config->par->sample_aspect_ratio.den > 0) {
                    w = (int)std::lround(w * av_q2d(config->par->sample_aspect_ratio));
                }
                std::lock_guard<std::mutex> plock(p->m);
                p->set_size(w, config->par->height);
            }
        }
        if (feed == &video) sink.video(feed->dec.ctx, pkt, 1e-6, 0);
        else sink.audio(feed->dec.ctx, pkt, 1e-6, 0);
        av_packet_free(&pkt);
    }
    close_decoder(video.dec);
    close_decoder(audio.dec);
}

}  // namespace

MediaControls media_controls(int x, int y, int w, int h, bool audio) {
    MediaControls c;
    int bar_h = std::min(h, 36);
    int bar_y = audio ? y + std::max(0, (h - bar_h) / 2) : y + h - bar_h;
    c.bar = MediaRect{x, bar_y, w, bar_h};
    c.play = MediaRect{x + 4, bar_y + (bar_h - 28) / 2, 28, 28};
    c.mute = MediaRect{x + w - 32, bar_y + (bar_h - 28) / 2, 28, 28};
    int time_w = w >= 220 ? 92 : 0;
    c.time = MediaRect{c.play.x + c.play.w + 6, bar_y, time_w, bar_h};
    int track_x = c.time.x + c.time.w + 6;
    c.track = MediaRect{track_x, bar_y + bar_h / 2 - 2, std::max(0, c.mute.x - 8 - track_x), 4};
    return c;
}

std::string media_time(double seconds) {
    if (!(seconds >= 0) || std::isinf(seconds)) seconds = 0;
    long total = (long)seconds;
    char buf[32];
    if (total >= 3600) {
        std::snprintf(buf, sizeof(buf), "%ld:%02ld:%02ld", total / 3600, total / 60 % 60, total % 60);
    } else {
        std::snprintf(buf, sizeof(buf), "%ld:%02ld", total / 60, total % 60);
    }
    return buf;
}

bool media_type_supported(const std::string& raw) {
    std::string mime = lower(trim(raw.substr(0, raw.find(';'))));
    if (mime.empty()) return true;
    static const char* const types[] = {
        "video/mp4",  "video/webm", "video/ogg",   "video/quicktime", "video/x-matroska", "video/mpeg",
        "audio/mp4",  "audio/mpeg", "audio/mp3",   "audio/ogg",       "audio/webm",       "audio/wav",
        "audio/wave", "audio/x-wav", "audio/flac", "audio/x-flac",    "audio/aac",        "audio/x-m4a",
        "audio/opus", "application/ogg", "application/vnd.apple.mpegurl", "application/x-mpegurl",
        "audio/mpegurl", "audio/x-mpegurl", "video/mp2t"};
    for (const char* t : types) {
        if (mime == t) return true;
    }
    return false;
}

MediaManager::MediaManager() = default;

MediaManager::~MediaManager() { clear(); }

void MediaManager::start(Fetcher fetch, uint32_t wake_event) {
    fetch_ = std::move(fetch);
    wake_event_ = wake_event;
    av_log_set_level(AV_LOG_ERROR);
    if (SDL_WasInit(SDL_INIT_AUDIO) == 0 && SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
        std::printf("media: no audio output: %s\n", SDL_GetError());
        return;
    }
    audio_ready_ = true;
}

std::shared_ptr<Player> MediaManager::find(int id) const {
    auto it = players_.find(id);
    return it == players_.end() ? nullptr : it->second;
}

int MediaManager::id_of(const Node* node) const {
    auto it = by_node_.find(node);
    return it == by_node_.end() ? -1 : it->second;
}

bool MediaManager::alive(int id) const { return players_.count(id) > 0; }

void MediaManager::drop(const Node* node) {
    std::shared_ptr<Player> old = find(id_of(node));
    if (!old) return;
    stop(old);
    emit(old, "emptied");
    players_.erase(old->id);
    by_node_.erase(node);
    layout_dirty_ = true;
}

int MediaManager::ensure(const Node* node, const Url& base) {
    if (!node || !fetch_) return -1;
    std::string src = trim(node->attr("src"));
    if (src.empty()) {
        for (const auto& child : node->children) {
            const Node* c = child.get();
            if (c->type != NodeType::Element || c->tag != "source") continue;
            std::string s = trim(c->attr("src"));
            if (s.empty() || !media_type_supported(c->attr("type"))) continue;
            src = s;
            break;
        }
    }
    std::string key;
    Url url;
    std::string err;
    bool ok = false;
    if (starts_with(src, "blob:")) {
        key = src;
        ok = true;
    } else if (!src.empty() && resolve_url(base, src, url, err) && (url.scheme == "http" || url.scheme == "https")) {
        key = url.to_string();
        ok = true;
    }
    std::shared_ptr<Player> existing = find(id_of(node));
    if (existing) {
        if (ok && existing->key == key) {
            existing->controls = node->attrs.count("controls") > 0;
            existing->loop = node->attrs.count("loop") > 0;
            return existing->id;
        }
        drop(node);
    }
    if (!ok) return -1;
    if (starts_with(key, "blob:")) {
        auto source = source_urls_.find(key);
        if (source != source_urls_.end() && sources_.count(source->second)) {
            return create(node, key, Url{}, base, sources_[source->second], nullptr)->id;
        }
        auto blob = blobs_.find(key);
        if (blob == blobs_.end()) return -1;
        return create(node, key, Url{}, base, nullptr, blob->second)->id;
    }
    return create(node, key, url, base, nullptr, nullptr)->id;
}

std::shared_ptr<Player> MediaManager::create(const Node* node, const std::string& key, const Url& src,
                                             const Url& referer, std::shared_ptr<MseSource> mse,
                                             std::shared_ptr<std::string> blob) {
    auto p = std::make_shared<Player>();
    p->id = next_id_++;
    p->node = node;
    p->key = key;
    p->src = src;
    p->referer = referer;
    p->mse = std::move(mse);
    p->blob = std::move(blob);
    p->audio_element = node->tag == "audio";
    p->fetch = fetch_;
    p->wake_event = wake_event_;
    p->loop = node->attrs.count("loop") > 0;
    p->controls = node->attrs.count("controls") > 0;
    p->autoplay = node->attrs.count("autoplay") > 0;
    p->muted = node->attrs.count("muted") > 0;
    auto pref = prefs_.find(node);
    if (pref != prefs_.end()) {
        if (pref->second.has_muted) p->muted = pref->second.muted;
        p->volume = (float)pref->second.volume;
        p->rate = pref->second.rate;
    }
    players_[p->id] = p;
    by_node_[node] = p->id;
    emit(p, "loadstart");
    if (p->mse) {
        std::thread(mse_decode_thread, p).detach();
    } else {
        std::thread(decode_thread, p).detach();
    }
    return p;
}

void MediaManager::stop(const std::shared_ptr<Player>& p) {
    if (p->device) {
        SDL_CloseAudioDevice(p->device);
        p->device = 0;
    }
    {
        std::lock_guard<std::mutex> lock(p->m);
        p->stop = true;
    }
    p->progress.cancel = true;
    p->cv.notify_all();
}

void MediaManager::emit(const std::shared_ptr<Player>& p, const char* type) {
    events_.push_back(Event{p->node, type});
}

void MediaManager::open_audio(const std::shared_ptr<Player>& p) {
    if (!audio_ready_ || p->device) return;
    SDL_AudioSpec want{};
    want.freq = kAudioRate;
    want.format = AUDIO_F32SYS;
    want.channels = 2;
    want.samples = 1024;
    want.callback = audio_callback;
    want.userdata = p.get();
    p->device = SDL_OpenAudioDevice(nullptr, 0, &want, nullptr, 0);
    if (p->device == 0) {
        std::printf("media: could not open audio output: %s\n", SDL_GetError());
        return;
    }
    SDL_PauseAudioDevice(p->device, 0);
}

void MediaManager::begin_playing(const std::shared_ptr<Player>& p) {
    p->waiting = false;
    p->set_clock(p->clock(), true);
    emit(p, "playing");
}

void MediaManager::sweep(const std::unordered_set<const Node*>& in_document) {
    for (auto& entry : players_) {
        std::shared_ptr<Player> p = entry.second;
        if (in_document.count(p->node)) {
            p->was_in_document = true;
        } else if (p->was_in_document) {
            p->was_in_document = false;
            pause(p->id);
        }
    }
}

bool MediaManager::control(const Node* node, const Url& base, const std::string& action, double value) {
    if (!node) return false;
    if (action == "load") {
        drop(node);
        return ensure(node, base) >= 0;
    }
    if (action == "muted" || action == "volume" || action == "rate") {
        Prefs& pref = prefs_[node];
        if (action == "muted") {
            pref.has_muted = true;
            pref.muted = value != 0;
        } else if (action == "volume") {
            pref.volume = std::clamp(value, 0.0, 1.0);
        } else {
            pref.rate = value;
        }
        int id = id_of(node);
        if (id < 0) return true;
        if (action == "muted") set_muted(id, value != 0);
        else if (action == "volume") set_volume(id, value);
        else set_rate(id, value);
        return true;
    }
    if (action == "pip_state") {
        int id = id_of(node);
        return id > 0 && id == pip_id_;
    }
    if (action == "pip") {
        int id = id_of(node);
        if (value == 0) {
            if (id > 0 && id == pip_id_) exit_pip();
            return true;
        }
        return enter_pip(id);
    }
    int id = ensure(node, base);
    if (id < 0) return false;
    if (action == "play") play(id);
    else if (action == "pause") pause(id);
    else if (action == "seek") seek(id, value);
    else if (action == "loop") find(id)->loop = value != 0;
    return true;
}

bool MediaManager::take_pip_changed() {
    bool changed = pip_changed_;
    pip_changed_ = false;
    return changed;
}

bool MediaManager::enter_pip(int id) {
    std::shared_ptr<Player> p = find(id);
    if (!p || p->audio_element || !p->has_video) return false;
    if (pip_id_ == id) return true;
    if (pip_id_ > 0) exit_pip();
    pip_id_ = id;
    pip_changed_ = true;
    emit(p, "enterpictureinpicture");
    return true;
}

// Leaves picture-in-picture, telling the page if its video is still there.
void MediaManager::exit_pip() {
    if (pip_id_ <= 0) return;
    std::shared_ptr<Player> p = find(pip_id_);
    pip_id_ = 0;
    pip_changed_ = true;
    if (p) emit(p, "leavepictureinpicture");
}

void MediaManager::play(int id) {
    std::shared_ptr<Player> p = find(id);
    if (!p) return;
    if (p->ended) seek(id, 0);
    if (!p->paused) return;
    p->paused = false;
    emit(p, "play");
    if (p->ready_state >= 3 && !p->seeking) {
        begin_playing(p);
    } else {
        p->waiting = true;
        emit(p, "waiting");
    }
}

void MediaManager::pause(int id) {
    std::shared_ptr<Player> p = find(id);
    if (!p || p->paused) return;
    p->paused = true;
    p->waiting = false;
    p->set_clock(p->clock(), false);
    emit(p, "timeupdate");
    emit(p, "pause");
}

void MediaManager::toggle(int id) {
    std::shared_ptr<Player> p = find(id);
    if (!p) return;
    if (p->paused) {
        play(id);
    } else {
        pause(id);
    }
}

void MediaManager::seek(int id, double seconds) {
    std::shared_ptr<Player> p = find(id);
    if (!p) return;
    if (!(seconds >= 0)) seconds = 0;
    {
        std::lock_guard<std::mutex> lock(p->m);
        if (p->duration > 0) seconds = std::min(seconds, p->duration);
        for (VideoItem& v : p->frames) av_frame_free(&v.frame);
        p->frames.clear();
        p->audio.clear();
        p->audio_buffered = 0;
        p->serial++;
        p->seek_pending = true;
        p->seek_to = seconds;
        p->eof = false;
    }
    p->cv.notify_all();
    p->ended = false;
    p->reported_end = false;
    p->seeking = true;
    p->set_clock(seconds, false);
    emit(p, "seeking");
    emit(p, "timeupdate");
}

void MediaManager::set_muted(int id, bool muted) {
    std::shared_ptr<Player> p = find(id);
    if (!p) return;
    {
        std::lock_guard<std::mutex> lock(p->clock_m);
        if (p->muted == muted) return;
        p->muted = muted;
    }
    prefs_[p->node].has_muted = true;
    prefs_[p->node].muted = muted;
    emit(p, "volumechange");
}

void MediaManager::set_volume(int id, double volume) {
    std::shared_ptr<Player> p = find(id);
    if (!p) return;
    {
        std::lock_guard<std::mutex> lock(p->clock_m);
        p->volume = (float)std::clamp(volume, 0.0, 1.0);
    }
    emit(p, "volumechange");
}

void MediaManager::set_rate(int id, double rate) {
    std::shared_ptr<Player> p = find(id);
    if (!p || !(rate > 0)) return;
    {
        std::lock_guard<std::mutex> lock(p->clock_m);
        double t = p->running ? p->base_pts + (now_s() - p->base_wall) * p->rate : p->frozen;
        p->base_pts = t;
        p->frozen = t;
        p->base_wall = now_s();
        p->rate = std::clamp(rate, 0.0625, 16.0);
    }
    emit(p, "ratechange");
}

MediaInfo MediaManager::info(int id) const {
    MediaInfo i;
    std::shared_ptr<Player> p = find(id);
    if (!p) return i;
    i.exists = true;
    i.audio = p->audio_element;
    i.controls = p->controls;
    i.paused = p->paused;
    i.ended = p->ended;
    i.seeking = p->seeking;
    i.waiting = p->waiting;
    i.loop = p->loop;
    i.mse = p->mse != nullptr;
    i.ready_state = p->ready_state;
    i.src = p->key;
    i.current = p->clock();
    {
        std::lock_guard<std::mutex> lock(p->clock_m);
        i.volume = p->volume;
        i.muted = p->muted;
        i.rate = p->rate;
    }
    {
        std::lock_guard<std::mutex> lock(p->m);
        i.has_video = p->has_video;
        i.has_audio = p->has_audio;
        i.width = p->width;
        i.height = p->height;
        i.duration = p->duration;
        i.buffered_end = p->buffered_end;
        i.error = p->failed ? p->error_code : 0;
        i.error_text = p->error_text;
        i.network_state = p->failed ? 3 : (p->eof ? 1 : 2);
    }
    if (p->mse) {
        std::lock_guard<std::mutex> lock(p->mse->m);
        i.buffered = p->mse->buffered();
        i.buffered_end = 0;
        for (const auto& r : i.buffered) {
            if (r.first <= i.current + 0.2) i.buffered_end = r.second;
        }
    } else if (i.buffered_end > 0) {
        i.buffered.push_back({0, i.duration > 0 ? std::min(i.buffered_end, i.duration) : i.buffered_end});
    }
    if (i.duration > 0) i.current = std::min(i.current, i.duration);
    return i;
}

MediaInfo MediaManager::state(const Node* node) const {
    int id = id_of(node);
    if (id >= 0) return info(id);
    MediaInfo i;
    i.muted = node && node->attrs.count("muted") > 0;
    auto pref = prefs_.find(node);
    if (pref != prefs_.end()) {
        if (pref->second.has_muted) i.muted = pref->second.muted;
        i.volume = pref->second.volume;
        i.rate = pref->second.rate;
    }
    return i;
}

bool MediaManager::video_view(int id, VideoView& out) const {
    std::shared_ptr<Player> p = find(id);
    if (!p || !p->current) return false;
    const AVFrame* f = p->current;
    for (int i = 0; i < 3; i++) {
        out.planes[i] = f->data[i];
        out.pitch[i] = f->linesize[i];
    }
    out.width = f->width;
    out.height = f->height;
    out.version = p->version;
    return true;
}

bool MediaManager::tick() {
    bool repaint = false;
    double wall = now_s();
    for (auto& entry : players_) {
        std::shared_ptr<Player> p = entry.second;
        double clock = p->clock();
        if (p->mse) {
            std::lock_guard<std::mutex> lock(p->mse->m);
            p->mse->playhead = clock;
        }
        bool opened, failed, eof, has_video, has_audio;
        double audio_buffered, duration;
        int width, height;
        size_t queued;
        VideoItem show;
        bool duration_found = false;
        {
            std::lock_guard<std::mutex> lock(p->m);
            opened = p->opened;
            failed = p->failed;
            eof = p->eof;
            has_video = p->has_video;
            has_audio = p->has_audio;
            width = p->width;
            height = p->height;
            audio_buffered = p->audio_buffered;
            if (!p->frames.empty()) {
                if (p->current_serial != p->serial) {
                    show = p->frames.front();
                    p->frames.pop_front();
                } else {
                    while (p->frames.size() >= 2 && p->frames[1].pts <= clock) {
                        av_frame_free(&p->frames.front().frame);
                        p->frames.pop_front();
                    }
                    if (p->frames.front().pts <= clock + 0.004) {
                        show = p->frames.front();
                        p->frames.pop_front();
                    }
                }
            }
            queued = p->frames.size();
            if (!p->mse && eof && queued == 0 && p->duration < 0 && !show.frame) {
                p->duration = std::max(p->buffered_end, p->current_pts);
                duration_found = true;
            }
            duration = p->duration;
        }
        if (show.frame) {
            if (p->current) av_frame_free(&p->current);
            p->current = show.frame;
            p->current_pts = show.pts;
            p->current_serial = show.serial;
            p->version++;
            repaint = true;
        }
        if (duration_found) emit(p, "durationchange");

        if (failed) {
            if (!p->reported_error) {
                p->reported_error = true;
                p->paused = true;
                p->set_clock(clock, false);
                emit(p, "error");
                repaint = true;
            }
            continue;
        }
        if (opened && !p->reported_meta) {
            p->reported_meta = true;
            p->ready_state = 1;
            p->laid_width = width;
            p->laid_height = height;
            if (has_video) layout_dirty_ = true;
            if (has_audio) open_audio(p);
            emit(p, "durationchange");
            emit(p, "loadedmetadata");
        } else if (p->reported_meta && has_video && (width != p->laid_width || height != p->laid_height)) {
            p->laid_width = width;
            p->laid_height = height;
            layout_dirty_ = true;
            emit(p, "resize");
        }
        bool have_frame = p->current_serial == p->serial;
        bool have_data = has_video ? (have_frame || queued > 0 || eof) : (audio_buffered > 0.2 || eof);
        if (p->reported_meta && !p->reported_data && have_data) {
            p->reported_data = true;
            p->ready_state = 4;
            emit(p, "loadeddata");
            emit(p, "canplay");
            emit(p, "canplaythrough");
            if (p->autoplay && p->paused && (p->muted || activated_)) play(p->id);
        }
        if (p->seeking && (has_video ? (have_frame || eof) : (audio_buffered > 0 || eof))) {
            p->seeking = false;
            emit(p, "seeked");
            if (!p->paused) {
                if (p->waiting) {
                    begin_playing(p);
                } else {
                    p->set_clock(p->clock(), true);
                }
            }
        }
        if (p->paused || p->seeking || !p->reported_data) continue;

        clock = p->clock();
        if (p->waiting) {
            bool enough = eof || (has_video ? queued >= 2 : audio_buffered > 0.5);
            if (enough) begin_playing(p);
            continue;
        }
        bool starved = !eof && (has_video ? (queued == 0 && clock > p->current_pts + 0.25)
                                          : (has_audio && audio_buffered <= 0));
        if (starved) {
            p->waiting = true;
            p->set_clock(clock, false);
            emit(p, "waiting");
            continue;
        }
        bool finished = eof && queued == 0 && (!has_audio || audio_buffered <= 0.02) &&
                        (!has_video || clock >= p->current_pts);
        if (finished && !p->reported_end) {
            if (p->loop) {
                seek(p->id, 0);
            } else {
                p->reported_end = true;
                p->ended = true;
                p->paused = true;
                p->set_clock(duration > 0 ? duration : clock, false);
                emit(p, "timeupdate");
                emit(p, "pause");
                emit(p, "ended");
                repaint = true;
            }
        } else if (wall - p->last_timeupdate >= 0.25) {
            p->last_timeupdate = wall;
            emit(p, "timeupdate");
            if (p->controls || p->audio_element) repaint = true;
        }
    }
    return repaint;
}

int MediaManager::next_delay() const {
    int best = -1;
    auto merge = [&](int d) {
        if (d >= 0 && (best < 0 || d < best)) best = d;
    };
    for (const auto& entry : players_) {
        std::shared_ptr<Player> p = entry.second;
        if (p->reported_error) continue;
        if (p->seeking || p->waiting || !p->reported_data) {
            merge(30);
            continue;
        }
        if (p->paused) continue;
        double clock = p->clock();
        double rate = 1;
        {
            std::lock_guard<std::mutex> lock(p->clock_m);
            rate = p->rate;
        }
        std::lock_guard<std::mutex> lock(p->m);
        if (p->has_video && !p->frames.empty()) {
            double ms = (p->frames.front().pts - clock) * 1000.0 / rate;
            merge(std::clamp((int)ms, 1, 250));
        } else {
            merge(p->has_video ? 20 : 100);
        }
    }
    return best;
}

bool MediaManager::take_layout_dirty() {
    bool dirty = layout_dirty_;
    layout_dirty_ = false;
    return dirty;
}

std::vector<MediaManager::Event> MediaManager::take_events() {
    std::vector<Event> out;
    out.swap(events_);
    return out;
}

void MediaManager::blob_register(const std::string& url, std::string bytes) {
    blobs_[url] = std::make_shared<std::string>(std::move(bytes));
}

void MediaManager::blob_revoke(const std::string& url) {
    blobs_.erase(url);
    source_urls_.erase(url);
}

int MediaManager::mse_create() {
    auto ms = std::make_shared<MseSource>();
    ms->id = next_id_++;
    sources_[ms->id] = ms;
    return ms->id;
}

void MediaManager::mse_register_url(int ms, const std::string& url) {
    if (sources_.count(ms)) source_urls_[url] = ms;
}

bool MediaManager::mse_attach(const Node* node, int ms, const std::string& url) {
    auto it = sources_.find(ms);
    if (!node || it == sources_.end()) return false;
    drop(node);
    source_urls_[url] = ms;
    create(node, url, Url{}, Url{}, it->second, nullptr);
    return true;
}

void MediaManager::mse_detach(int ms) {
    std::vector<const Node*> nodes;
    for (auto& entry : players_) {
        if (entry.second->mse && entry.second->mse->id == ms) nodes.push_back(entry.second->node);
    }
    for (const Node* node : nodes) drop(node);
}

std::shared_ptr<SourceBuffer> MediaManager::buffer(int sb) const {
    auto it = buffers_.find(sb);
    return it == buffers_.end() ? nullptr : it->second;
}

int MediaManager::mse_add(int ms, const std::string& mime) {
    auto it = sources_.find(ms);
    std::string format = mse_format(mime);
    if (it == sources_.end() || format.empty() || !mse_supported(mime)) return -1;
    auto sb = std::make_shared<SourceBuffer>();
    sb->id = next_id_++;
    sb->ms = it->second.get();
    sb->mime = mime;
    sb->format = format;
    {
        std::lock_guard<std::mutex> lock(it->second->m);
        it->second->buffers.push_back(sb);
    }
    buffers_[sb->id] = sb;
    std::thread(parse_thread, it->second, sb).detach();
    return sb->id;
}

bool MediaManager::mse_append(int id, const uint8_t* data, size_t size) {
    std::shared_ptr<SourceBuffer> sb = buffer(id);
    if (!sb) return false;
    MseSource* ms = sb->ms;
    std::lock_guard<std::mutex> lock(ms->m);
    if (sb->bytes() + size > kBufferQuota) {
        for (Track* t : {sb->video.get(), sb->audio.get()}) {
            if (t) t->evict_before(ms->playhead - kKeepBehind);
        }
        if (sb->bytes() + size > kBufferQuota) return false;
    }
    std::string chunk(reinterpret_cast<const char*>(data), size);
    if (is_init_segment(sb->format, chunk)) {
        sb->init = init_part(sb->format, chunk);
        if (sb->initialized) sb->reset = true;
    }
    sb->group++;
    sb->queued += chunk.size();
    sb->queue.push_back(std::move(chunk));
    sb->busy = true;
    sb->error = false;
    ms->ended = false;
    ms->cv.notify_all();
    return true;
}

int MediaManager::mse_pending(int id) const {
    std::shared_ptr<SourceBuffer> sb = buffer(id);
    if (!sb) return -1;
    std::lock_guard<std::mutex> lock(sb->ms->m);
    if (sb->error) return -1;
    return sb->busy ? 1 : 0;
}

TimeRanges MediaManager::mse_buffered(int id) const {
    std::shared_ptr<SourceBuffer> sb = buffer(id);
    if (!sb) return {};
    std::lock_guard<std::mutex> lock(sb->ms->m);
    return sb->buffered();
}

void MediaManager::mse_remove(int id, double start, double end) {
    std::shared_ptr<SourceBuffer> sb = buffer(id);
    if (!sb) return;
    std::lock_guard<std::mutex> lock(sb->ms->m);
    for (Track* t : {sb->video.get(), sb->audio.get()}) {
        if (t) t->remove(start, end);
    }
    sb->ms->cv.notify_all();
}

void MediaManager::mse_abort(int id) {
    std::shared_ptr<SourceBuffer> sb = buffer(id);
    if (!sb) return;
    std::lock_guard<std::mutex> lock(sb->ms->m);
    sb->queue.clear();
    sb->front_offset = 0;
    sb->queued = 0;
    sb->busy = false;
    if (sb->initialized) {
        sb->reset = true;
        if (!sb->init.empty()) {
            sb->queue.push_back(sb->init);
            sb->queued = sb->init.size();
        }
    }
    sb->ms->cv.notify_all();
}

void MediaManager::mse_set(int id, const std::string& key, double value) {
    std::shared_ptr<SourceBuffer> sb = buffer(id);
    if (!sb) return;
    std::lock_guard<std::mutex> lock(sb->ms->m);
    if (key == "offset") sb->offset = value;
    else if (key == "window_start") sb->window_start = value;
    else if (key == "window_end") sb->window_end = value;
}

bool MediaManager::mse_change_type(int id, const std::string& mime) {
    std::shared_ptr<SourceBuffer> sb = buffer(id);
    std::string format = mse_format(mime);
    if (!sb || format.empty() || !mse_supported(mime)) return false;
    std::lock_guard<std::mutex> lock(sb->ms->m);
    sb->mime = mime;
    sb->format = format;
    sb->init.clear();
    if (sb->initialized) sb->reset = true;
    sb->ms->cv.notify_all();
    return true;
}

void MediaManager::mse_remove_buffer(int id) {
    std::shared_ptr<SourceBuffer> sb = buffer(id);
    if (!sb) return;
    {
        std::lock_guard<std::mutex> lock(sb->ms->m);
        sb->stop = true;
        auto& list = sb->ms->buffers;
        list.erase(std::remove(list.begin(), list.end(), sb), list.end());
        sb->ms->cv.notify_all();
    }
    buffers_.erase(id);
}

void MediaManager::mse_duration(int ms, double seconds) {
    auto it = sources_.find(ms);
    if (it == sources_.end()) return;
    {
        std::lock_guard<std::mutex> lock(it->second->m);
        it->second->duration = seconds;
    }
    for (auto& entry : players_) {
        std::shared_ptr<Player> p = entry.second;
        if (p->mse != it->second) continue;
        {
            std::lock_guard<std::mutex> lock(p->m);
            p->duration = seconds > 0 && std::isfinite(seconds) ? seconds : -1;
        }
        emit(p, "durationchange");
    }
}

void MediaManager::mse_end(int ms) {
    auto it = sources_.find(ms);
    if (it == sources_.end()) return;
    std::lock_guard<std::mutex> lock(it->second->m);
    it->second->ended = true;
    it->second->cv.notify_all();
}

bool MediaManager::mse_supported(const std::string& mime) {
    std::string format = mse_format(mime);
    if (format.empty()) return false;
    std::string rest = lower(mime);
    size_t at = rest.find("codecs");
    if (at == std::string::npos) return true;
    size_t eq = rest.find('=', at);
    if (eq == std::string::npos) return false;
    std::string list = rest.substr(eq + 1);
    list.erase(std::remove(list.begin(), list.end(), '"'), list.end());
    list.erase(std::remove(list.begin(), list.end(), '\''), list.end());
    size_t semi = list.find(';');
    if (semi != std::string::npos) list = list.substr(0, semi);
    size_t pos = 0;
    while (pos <= list.size()) {
        size_t comma = list.find(',', pos);
        std::string codec = trim(list.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos));
        if (!codec.empty()) {
            AVCodecID id = codec_of(codec);
            if (id == AV_CODEC_ID_NONE || !avcodec_find_decoder(id)) return false;
        }
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
    return true;
}

void MediaManager::clear() {
    if (pip_id_ > 0) pip_changed_ = true;
    pip_id_ = 0;
    for (auto& entry : players_) stop(entry.second);
    for (auto& entry : buffers_) {
        std::lock_guard<std::mutex> lock(entry.second->ms->m);
        entry.second->stop = true;
        entry.second->ms->cv.notify_all();
    }
    players_.clear();
    by_node_.clear();
    prefs_.clear();
    events_.clear();
    blobs_.clear();
    sources_.clear();
    source_urls_.clear();
    buffers_.clear();
    layout_dirty_ = false;
}