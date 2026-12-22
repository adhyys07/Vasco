#include "net/adblock.h"

#include <atomic>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <string>
#include <unordered_set>
#include <vector>

#include "net/profile.h"

namespace {

const char* const kBuiltInDomains[] = {
    "doubleclick.net",     "googlesyndication.com", "googleadservices.com", "google-analytics.com",
    "googletagservices.com", "adservice.google.com", "amazon-adsystem.com", "adnxs.com",
    "taboola.com",         "outbrain.com",          "criteo.com",           "criteo.net",
    "scorecardresearch.com", "quantserve.com",      "pubmatic.com",         "rubiconproject.com",
    "openx.net",           "moatads.com",           "adsrvr.org",           "casalemedia.com",
    "hotjar.com",          "advertising.com",       "yieldmo.com",          "media.net",
    "adform.net",          "bidswitch.net",         "smartadserver.com",    "teads.tv",
};

const char* const kKnownOptions[] = {
    "third-party", "3p", "script", "image", "stylesheet", "css", "subdocument", "frame",
    "xmlhttprequest", "xhr", "media", "font", "object", "other", "ping", "websocket", "important", "all",
};

struct Rules {
    std::unordered_set<std::string> blocked_hosts;
    std::unordered_set<std::string> allowed_hosts;
    std::vector<std::vector<std::string>> blocked_parts;
    std::vector<std::vector<std::string>> allowed_parts;
};

Rules g_rules;
std::atomic<bool> g_enabled{true};
std::atomic<long long> g_blocked{0};

std::string lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

bool known_options(const std::string& options) {
    size_t start = 0;
    while (start <= options.size()) {
        size_t comma = options.find(',', start);
        if (comma == std::string::npos) comma = options.size();
        std::string option = options.substr(start, comma - start);
        bool known = false;
        for (const char* k : kKnownOptions) known = known || option == k;
        if (!known) return false;
        start = comma + 1;
    }
    return true;
}

void add_rule(std::string line) {
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
    if (line.empty() || line[0] == '!' || line[0] == '[' || line.find('#') != std::string::npos) return;
    bool allow = line.compare(0, 2, "@@") == 0;
    if (allow) line.erase(0, 2);
    size_t dollar = line.find('$');
    if (dollar != std::string::npos) {
        if (!known_options(lower(line.substr(dollar + 1)))) return;
        line.erase(dollar);
    }
    line = lower(line);
    if (line.size() > 1 && line.front() == '/' && line.back() == '/') return;
    bool host_anchor = line.compare(0, 2, "||") == 0;
    if (host_anchor) {
        line.erase(0, 2);
    } else if (!line.empty() && line[0] == '|') {
        line.erase(0, 1);
    }
    if (!line.empty() && line.back() == '|') line.pop_back();
    if (host_anchor) {
        std::string host = line;
        if (!host.empty() && host.back() == '^') host.pop_back();
        if (!host.empty() && host.find_first_of("/^*:?=&") == std::string::npos) {
            (allow ? g_rules.allowed_hosts : g_rules.blocked_hosts).insert(host);
            return;
        }
    }
    std::vector<std::string> parts;
    size_t letters = 0;
    std::string piece;
    for (char c : line) {
        if (c == '*' || c == '^') {
            if (!piece.empty()) parts.push_back(piece);
            letters += piece.size();
            piece.clear();
        } else {
            piece += c;
        }
    }
    if (!piece.empty()) parts.push_back(piece);
    letters += piece.size();
    if (letters < 4) return;
    (allow ? g_rules.allowed_parts : g_rules.blocked_parts).push_back(parts);
}

bool host_in(const std::unordered_set<std::string>& hosts, const std::string& host) {
    size_t at = 0;
    for (;;) {
        if (hosts.count(host.substr(at))) return true;
        size_t dot = host.find('.', at);
        if (dot == std::string::npos) return false;
        at = dot + 1;
    }
}

bool parts_match(const std::string& address, const std::vector<std::string>& parts) {
    size_t at = 0;
    for (const std::string& part : parts) {
        size_t found = address.find(part, at);
        if (found == std::string::npos) return false;
        at = found + part.size();
    }
    return true;
}

}  // namespace

void adblock_load() {
    for (const char* host : kBuiltInDomains) g_rules.blocked_hosts.insert(host);
    std::string path = profile_path("adblock.txt");
    if (!path.empty()) {
        std::ifstream in(path, std::ios::binary);
        std::string line;
        while (std::getline(in, line)) add_rule(line);
    }
    std::printf("adblock: %zu rules\n", adblock_rule_count());
}

void adblock_set_enabled(bool on) { g_enabled = on; }

bool adblock_enabled() { return g_enabled.load(); }

long long adblock_blocked_count() { return g_blocked.load(); }

size_t adblock_rule_count() { return g_rules.blocked_hosts.size() + g_rules.blocked_parts.size(); }

bool adblock_blocks(const Url& url) {
    if (!g_enabled.load() || (url.scheme != "http" && url.scheme != "https")) return false;
    std::string host = lower(url.host);
    if (host_in(g_rules.allowed_hosts, host)) return false;
    std::string address = lower(url.to_string());
    for (const auto& parts : g_rules.allowed_parts) {
        if (parts_match(address, parts)) return false;
    }
    bool blocked = host_in(g_rules.blocked_hosts, host);
    for (size_t i = 0; !blocked && i < g_rules.blocked_parts.size(); i++) {
        blocked = parts_match(address, g_rules.blocked_parts[i]);
    }
    if (blocked) {
        g_blocked++;
        std::printf("blocked: %s\n", url.to_string().c_str());
    }
    return blocked;
}