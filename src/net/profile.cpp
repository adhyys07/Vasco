#include "net/profile.h"

#include <atomic>
#include <cstdlib>

#ifdef _WIN32
#include <direct.h>
#else
#include <sys/stat.h>
#endif

namespace {
    std::atomic<bool> g_private{false};
}

bool make_dir(const std::string& path) {
    if (path.empty()) return false;
#ifdef _WIN32
    return _mkdir(path.c_str()) == 0;
#else
    return mkdir(path.c_str(), 0700) == 0;
#endif
}


std::string profile_dir() {
#ifdef _WIN32
    const char* base = std::getenv("APPDATA");
    if (!base || !*base) return "";
    std::string dir = std::string(base) + "\\Vasco";
#else
    const char* base = std::getenv("HOME");
    if (!base || !*base) return "";
    std::string dir = std::string(base) + "/.vasco";
#endif
    make_dir(dir);
    return dir;
}

std::string profile_path(const std::string& name) {
    std::string dir = profile_dir();
    if (dir.empty()) return "";
#ifdef _WIN32
    return dir + "\\" + name;
#else
    return dir + "/" + name;
#endif
}

bool private_mode() { return g_private.load(); }

void set_private_mode(bool on) { g_private.store(on); }