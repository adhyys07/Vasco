#include "net/storage.h"

#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>

#include "net/profile.h"

namespace {

std::mutex g_mutex;

std::map<std::string, std::string>& memory() {
    static std::map<std::string, std::string> m;
    return m;
}

std::string storage_dir() { return profile_path("Local Storage"); }

std::string file_for(const std::string& origin) {
    std::string name;
    for (char c : origin) name += (std::isalnum((unsigned char)c) || c == '.' || c == '-') ? c : '_';
    return storage_dir() + "/" + name + ".json";
}

}

std::string storage_origin(const Url& url) {
    if (url.host.empty()) return "";
    return url.scheme + "://" + url.host + ":" + std::to_string(url.port);
}

std::string local_storage_load(const std::string& origin) {
    if (origin.empty()) return "";
    std::lock_guard<std::mutex> lock(g_mutex);
    auto it = memory().find(origin);
    if (it != memory().end()) return it->second;
    std::string data;
    if (!private_mode() && !storage_dir().empty()) {
        std::ifstream in(file_for(origin), std::ios::binary);
        if (in) {
            std::ostringstream text;
            text << in.rdbuf();
            data = text.str();
        }
    }
    memory()[origin] = data;
    return data;
}

void local_storage_save(const std::string& origin, const std::string& json) {
    if (origin.empty()) return;
    std::lock_guard<std::mutex> lock(g_mutex);
    memory()[origin] = json;
    if (private_mode() || storage_dir().empty()) return;
    make_dir(storage_dir());
    std::string path = file_for(origin);
    if (json.empty() || json == "{}") {
        std::remove(path.c_str());
        return;
    }
    std::string temp = path + ".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out) return;
        out << json;
        if (!out) return;
    }
    std::remove(path.c_str());
    std::rename(temp.c_str(), path.c_str());
}

void local_storage_clear() {
    std::lock_guard<std::mutex> lock(g_mutex);
    memory().clear();
    if (private_mode() || storage_dir().empty()) return;
    std::error_code ec;
    std::filesystem::remove_all(storage_dir(), ec);
}
