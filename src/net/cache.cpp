#include "net/cache.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <list>
#include <memory>
#include <mutex>
#include <sstream>
#include <unordered_map>
#include <vector>

#include "net/profile.h"

namespace fs = std::filesystem;

namespace {

constexpr size_t kMemoryLimit = 48u * 1024 * 1024;
constexpr size_t kMaxEntryBytes = 32u * 1024 * 1024;
constexpr long long kDiskLimit = 256LL * 1024 * 1024;
constexpr long long kDiskTarget = 200LL * 1024 * 1024;
constexpr long long kMaxHeuristic = 24 * 3600;
const char* const kMagic = "VASCOCACHE1";

long long now_seconds() { return (long long)std::time(nullptr); }

std::string lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

std::string header(const std::map<std::string, std::string>& h, const char* name) {
    auto it = h.find(name);
    return it == h.end() ? "" : it->second;
}

long long days_from_civil(int y, int m, int d) {
    y -= m <= 2;
    const long long era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (unsigned)((153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1);
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (long long)doe - 719468;
}

long long parse_http_date(const std::string& text) {
    static const char* const months[] = {"jan", "feb", "mar", "apr", "may", "jun",
                                         "jul", "aug", "sep", "oct", "nov", "dec"};
    int day = -1, month = -1, year = -1, hh = -1, mm = -1, ss = -1;
    std::string token;
    auto take = [&]() {
        if (token.empty()) return;
        if (token.find(':') != std::string::npos) {
            if (std::sscanf(token.c_str(), "%d:%d:%d", &hh, &mm, &ss) != 3) hh = -1;
        } else if (std::isdigit((unsigned char)token[0])) {
            int n = std::atoi(token.c_str());
            if (token.size() <= 2 && day < 0) {
                day = n;
            } else {
                year = token.size() <= 2 ? (n < 70 ? 2000 + n : 1900 + n) : n;
            }
        } else if (token.size() >= 3) {
            std::string m = lower(token.substr(0, 3));
            for (int i = 0; i < 12; i++) {
                if (m == months[i]) month = i + 1;
            }
        }
        token.clear();
    };
    for (char c : text) {
        if (std::isalnum((unsigned char)c) || c == ':') {
            token += c;
        } else {
            take();
        }
    }
    take();
    if (day < 1 || month < 1 || year < 1970 || hh < 0) return -1;
    return days_from_civil(year, month, day) * 86400 + hh * 3600LL + mm * 60LL + ss;
}

long long freshness(const HttpResponse& r, bool& revalidate_only) {
    revalidate_only = false;
    std::string cc = lower(header(r.headers, "cache-control"));
    std::string pragma = lower(header(r.headers, "pragma"));
    if (cc.find("no-store") != std::string::npos) return -1;
    if (cc.find("no-cache") != std::string::npos || (cc.empty() && pragma.find("no-cache") != std::string::npos)) {
        revalidate_only = true;
        return 0;
    }
    long long age = std::max(0LL, std::atoll(header(r.headers, "age").c_str()));
    size_t at = cc.find("max-age=");
    if (at != std::string::npos) {
        long long max_age = std::atoll(cc.c_str() + at + 8);
        return std::max(0LL, max_age - age);
    }
    std::string expires = header(r.headers, "expires");
    if (!expires.empty()) {
        long long when = parse_http_date(expires);
        long long date = parse_http_date(header(r.headers, "date"));
        if (when < 0) return 0;
        long long base = date > 0 ? date : now_seconds();
        return std::max(0LL, when - base - age);
    }
    long long modified = parse_http_date(header(r.headers, "last-modified"));
    if (modified > 0) {
        long long date = parse_http_date(header(r.headers, "date"));
        long long base = date > 0 ? date : now_seconds();
        return std::clamp((base - modified) / 10, 0LL, kMaxHeuristic);
    }
    return 0;
}

uint64_t fnv1a(const std::string& s) {
    uint64_t h = 1469598103934665603ULL;
    for (unsigned char c : s) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    return h;
}

class Cache {
public:
    bool lookup(const std::string& key, CacheEntry& out) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = memory_.find(key);
        if (it != memory_.end()) {
            lru_.splice(lru_.begin(), lru_, it->second.second);
            out = *it->second.first;
            return true;
        }
        auto entry = std::make_shared<CacheEntry>();
        if (!read_disk(key, *entry)) return false;
        remember(key, entry);
        out = *entry;
        return true;
    }

    void store(const std::string& key, const std::shared_ptr<CacheEntry>& entry) {
        std::lock_guard<std::mutex> lock(mutex_);
        remember(key, entry);
        write_disk(key, *entry);
    }

    bool get_memory(const std::string& key, std::shared_ptr<CacheEntry>& out) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = memory_.find(key);
        if (it == memory_.end()) return false;
        out = it->second.first;
        return true;
    }

    void remove(const std::string& key) {
        std::lock_guard<std::mutex> lock(mutex_);
        forget(key);
        std::string path = file_for(key);
        std::error_code ec;
        if (!path.empty()) fs::remove(path, ec);
    }

    void clear() {
        std::lock_guard<std::mutex> lock(mutex_);
        memory_.clear();
        lru_.clear();
        memory_bytes_ = 0;
        std::string dir = directory();
        std::error_code ec;
        if (!dir.empty()) {
            for (const auto& item : fs::directory_iterator(dir, ec)) fs::remove(item.path(), ec);
        }
        disk_bytes_ = 0;
    }

    long long disk_bytes() {
        std::lock_guard<std::mutex> lock(mutex_);
        scan_disk();
        return disk_bytes_;
    }

private:
    using Item = std::pair<std::shared_ptr<CacheEntry>, std::list<std::string>::iterator>;
    std::mutex mutex_;
    std::unordered_map<std::string, Item> memory_;
    std::list<std::string> lru_;
    size_t memory_bytes_ = 0;
    long long disk_bytes_ = -1;

    static size_t cost(const CacheEntry& e) { return e.body.size() + 512; }

    void forget(const std::string& key) {
        auto it = memory_.find(key);
        if (it == memory_.end()) return;
        memory_bytes_ -= cost(*it->second.first);
        lru_.erase(it->second.second);
        memory_.erase(it);
    }

    void remember(const std::string& key, const std::shared_ptr<CacheEntry>& entry) {
        forget(key);
        lru_.push_front(key);
        memory_[key] = Item{entry, lru_.begin()};
        memory_bytes_ += cost(*entry);
        while (memory_bytes_ > kMemoryLimit && lru_.size() > 1) forget(lru_.back());
    }

    static std::string directory() {
        if (private_mode()) return "";
        std::string dir = profile_path("Cache");
        if (dir.empty()) return "";
        make_dir(dir);
        return dir;
    }

    static std::string file_for(const std::string& key) {
        std::string dir = directory();
        if (dir.empty()) return "";
        char name[32];
        std::snprintf(name, sizeof(name), "%016llx.bin", (unsigned long long)fnv1a(key));
        return (fs::path(dir) / name).string();
    }

    void scan_disk() {
        if (disk_bytes_ >= 0) return;
        disk_bytes_ = 0;
        std::string dir = directory();
        std::error_code ec;
        if (dir.empty()) return;
        for (const auto& item : fs::directory_iterator(dir, ec)) {
            if (item.is_regular_file(ec)) disk_bytes_ += (long long)item.file_size(ec);
        }
    }

    void trim_disk() {
        std::string dir = directory();
        if (dir.empty()) return;
        struct File {
            fs::path path;
            fs::file_time_type time;
            long long size;
        };
        std::vector<File> files;
        std::error_code ec;
        for (const auto& item : fs::directory_iterator(dir, ec)) {
            if (!item.is_regular_file(ec)) continue;
            files.push_back(File{item.path(), item.last_write_time(ec), (long long)item.file_size(ec)});
        }
        std::sort(files.begin(), files.end(), [](const File& a, const File& b) { return a.time < b.time; });
        long long total = 0;
        for (const File& f : files) total += f.size;
        for (const File& f : files) {
            if (total <= kDiskTarget) break;
            fs::remove(f.path, ec);
            total -= f.size;
        }
        disk_bytes_ = total;
    }

    void write_disk(const std::string& key, const CacheEntry& e) {
        std::string path = file_for(key);
        if (path.empty()) return;
        scan_disk();
        std::string tmp = path + ".tmp";
        {
            std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
            if (!out) return;
            out << kMagic << '\n' << key << '\n'
                << e.status << ' ' << e.stored << ' ' << e.expires << ' ' << e.headers.size() << ' '
                << e.body.size() << '\n';
            for (const auto& h : e.headers) out << h.first << '\t' << h.second << '\n';
            out.write(e.body.data(), (std::streamsize)e.body.size());
            if (!out) return;
        }
        std::error_code ec;
        long long before = fs::exists(path, ec) ? (long long)fs::file_size(path, ec) : 0;
        fs::rename(tmp, path, ec);
        if (ec) {
            fs::remove(tmp, ec);
            return;
        }
        disk_bytes_ += (long long)fs::file_size(path, ec) - before;
        if (disk_bytes_ > kDiskLimit) trim_disk();
    }

    bool read_disk(const std::string& key, CacheEntry& e) {
        std::string path = file_for(key);
        if (path.empty()) return false;
        std::ifstream in(path, std::ios::binary);
        if (!in) return false;
        std::string magic, stored_key, sizes;
        if (!std::getline(in, magic) || magic != kMagic) return false;
        if (!std::getline(in, stored_key) || stored_key != key) return false;
        if (!std::getline(in, sizes)) return false;
        size_t count = 0, body_size = 0;
        std::istringstream line(sizes);
        if (!(line >> e.status >> e.stored >> e.expires >> count >> body_size)) return false;
        if (body_size > kMaxEntryBytes || count > 200) return false;
        e.headers.clear();
        for (size_t i = 0; i < count; i++) {
            std::string h;
            if (!std::getline(in, h)) return false;
            size_t tab = h.find('\t');
            if (tab == std::string::npos) return false;
            e.headers[h.substr(0, tab)] = h.substr(tab + 1);
        }
        e.body.resize(body_size);
        if (body_size > 0 && !in.read(&e.body[0], (std::streamsize)body_size)) return false;
        e.etag = header(e.headers, "etag");
        e.last_modified = header(e.headers, "last-modified");
        return true;
    }
};

Cache& cache() {
    static Cache* c = new Cache;
    return *c;
}

}  // namespace

bool CacheEntry::fresh() const { return expires > now_seconds(); }

HttpResponse CacheEntry::response() const {
    HttpResponse r;
    r.status = status;
    r.headers = headers;
    r.body = body;
    r.headers["x-vasco-cache"] = "hit";
    return r;
}

std::string cache_key(const std::string& url) {
    return url.substr(0, url.find('#'));
}

bool cache_lookup(const std::string& key, CacheEntry& out) { return cache().lookup(key, out); }

void cache_store(const std::string& key, const HttpResponse& r) {
    if (r.status != 200 || !r.set_cookies.empty() || r.body.size() > kMaxEntryBytes) return;
    std::string vary = lower(header(r.headers, "vary"));
    vary.erase(std::remove_if(vary.begin(), vary.end(), [](char c) { return std::isspace((unsigned char)c); }),
               vary.end());
    if (!vary.empty() && vary != "accept-encoding") return;
    bool revalidate_only = false;
    long long seconds = freshness(r, revalidate_only);
    if (seconds < 0) return;
    std::string etag = header(r.headers, "etag");
    std::string modified = header(r.headers, "last-modified");
    if (seconds == 0 && etag.empty() && modified.empty()) return;

    auto entry = std::make_shared<CacheEntry>();
    entry->status = r.status;
    for (const auto& h : r.headers) {
        if (h.first == "set-cookie" || h.first == "content-encoding" || h.first == "transfer-encoding" ||
            h.first == "content-length" || h.first == "connection" || h.first == "keep-alive" ||
            h.first == "x-vasco-cache") {
            continue;
        }
        if (h.second.find('\n') != std::string::npos) continue;
        entry->headers[h.first] = h.second;
    }
    entry->body = r.body;
    entry->stored = now_seconds();
    entry->expires = seconds > 0 ? entry->stored + seconds : 0;
    entry->etag = etag;
    entry->last_modified = modified;
    cache().store(key, entry);
}

bool cache_refresh(const std::string& key, const HttpResponse& not_modified, CacheEntry& out) {
    std::shared_ptr<CacheEntry> current;
    if (!cache().get_memory(key, current)) {
        CacheEntry loaded;
        if (!cache().lookup(key, loaded)) return false;
        current = std::make_shared<CacheEntry>(loaded);
    }
    auto entry = std::make_shared<CacheEntry>(*current);
    for (const char* name : {"cache-control", "expires", "date", "etag", "last-modified", "age"}) {
        auto it = not_modified.headers.find(name);
        if (it != not_modified.headers.end()) entry->headers[name] = it->second;
    }
    HttpResponse probe;
    probe.status = 200;
    probe.headers = entry->headers;
    bool revalidate_only = false;
    long long seconds = freshness(probe, revalidate_only);
    entry->stored = now_seconds();
    entry->expires = seconds > 0 ? entry->stored + seconds : 0;
    entry->etag = header(entry->headers, "etag");
    entry->last_modified = header(entry->headers, "last-modified");
    cache().store(key, entry);
    out = *entry;
    return true;
}

void cache_remove(const std::string& key) { cache().remove(key); }

void cache_clear() { cache().clear(); }

long long cache_disk_bytes() { return cache().disk_bytes(); }