#include "ext/extensions.h"

#include <openssl/evp.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "dom/html.h"
#include "js/js.h"

namespace fs = std::filesystem;

struct BackgroundPage {
    std::unique_ptr<Node> document;
    JsEngine engine;
};

namespace {

constexpr size_t kMaxStorageBytes = 10u * 1024 * 1024;
constexpr size_t kMaxQueuedMessages = 10000;

std::string lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

std::string trim(const std::string& s) {
    size_t start = s.find_first_not_of(" \t\r\n");
    if (start == std::string::npos) return "";
    return s.substr(start, s.find_last_not_of(" \t\r\n") - start + 1);
}

bool read_file(const fs::path& path, std::string& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::ostringstream buffer;
    buffer << in.rdbuf();
    out = buffer.str();
    return true;
}

bool write_file(const fs::path& path, const std::string& data) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(data.data(), (std::streamsize)data.size());
    return (bool)out;
}

std::string clean_path(std::string path) {
    for (char& c : path) {
        if (c == '\\') c = '/';
    }
    while (path.compare(0, 2, "./") == 0) path.erase(0, 2);
    while (!path.empty() && path[0] == '/') path.erase(0, 1);
    return path;
}

bool safe_path(const std::string& path) {
    if (path.empty() || path.find(':') != std::string::npos) return false;
    std::stringstream parts(path);
    std::string part;
    while (std::getline(parts, part, '/')) {
        if (part == "..") return false;
    }
    return true;
}

std::string percent_decode(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '%' && i + 2 < s.size() && std::isxdigit((unsigned char)s[i + 1]) &&
            std::isxdigit((unsigned char)s[i + 2])) {
            out += (char)std::stoi(s.substr(i + 1, 2), nullptr, 16);
            i += 2;
        } else {
            out += s[i];
        }
    }
    return out;
}

std::string sha256(const std::string& data) {
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int length = 0;
    if (EVP_Digest(data.data(), data.size(), digest, &length, EVP_sha256(), nullptr) != 1) return "";
    return std::string(reinterpret_cast<const char*>(digest), length);
}

// Chrome IDs: the first 16 bytes of a SHA-256, one hex digit per letter, 0-f written as a-p.
std::string chrome_id(const std::string& data) {
    std::string digest = sha256(data);
    std::string id;
    for (size_t i = 0; i < 16 && i < digest.size(); i++) {
        unsigned char b = (unsigned char)digest[i];
        id += (char)('a' + (b >> 4));
        id += (char)('a' + (b & 15));
    }
    return id;
}

bool is_chrome_id(const std::string& s) {
    if (s.size() != 32) return false;
    for (char c : s) {
        if (c < 'a' || c > 'p') return false;
    }
    return true;
}

std::string base64_decode(const std::string& in) {
    static const std::string chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    unsigned value = 0;
    int bits = 0;
    for (char c : in) {
        size_t v = chars.find(c);
        if (v == std::string::npos) continue;
        value = ((value << 6) | (unsigned)v) & 0xFFFFFF;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out += (char)((value >> bits) & 0xFF);
        }
    }
    return out;
}

// '*' matches any run of characters; '?' matches one character only in globs (match patterns treat it literally).
bool wildcard(const char* pattern, const char* text, bool question_mark) {
    const char* star = nullptr;
    const char* resume = nullptr;
    while (*text) {
        if (*pattern == '*') {
            star = pattern++;
            resume = text;
        } else if (*pattern == *text || (question_mark && *pattern == '?')) {
            pattern++;
            text++;
        } else if (star) {
            pattern = star + 1;
            text = ++resume;
        } else {
            return false;
        }
    }
    while (*pattern == '*') pattern++;
    return *pattern == '\0';
}

bool match_pattern(const std::string& pattern, const Url& url) {
    if (url.scheme != "http" && url.scheme != "https") return false;
    if (pattern == "<all_urls>") return true;
    size_t sep = pattern.find("://");
    if (sep == std::string::npos) return false;
    std::string scheme = pattern.substr(0, sep);
    if (scheme != "*" && scheme != url.scheme) return false;
    std::string rest = pattern.substr(sep + 3);
    size_t slash = rest.find('/');
    std::string host = lower(rest.substr(0, slash));
    std::string path = slash == std::string::npos ? "/*" : rest.substr(slash);
    size_t colon = host.find(':');
    if (colon != std::string::npos) host.erase(colon);
    if (host != "*") {
        if (host.compare(0, 2, "*.") == 0) {
            std::string base = host.substr(2);
            bool sub = url.host.size() > base.size() &&
                       url.host.compare(url.host.size() - base.size() - 1, std::string::npos, "." + base) == 0;
            if (url.host != base && !sub) return false;
        } else if (host != url.host) {
            return false;
        }
    }
    return wildcard(path.c_str(), url.path.c_str(), false);
}

bool script_matches(const ContentScript& script, const Url& url) {
    auto any_pattern = [&](const std::vector<std::string>& patterns) {
        for (const std::string& p : patterns) {
            if (match_pattern(p, url)) return true;
        }
        return false;
    };
    if (!any_pattern(script.matches) || any_pattern(script.exclude_matches)) return false;
    std::string href = url.to_string();
    if (!script.include_globs.empty()) {
        bool included = false;
        for (const std::string& g : script.include_globs) included = included || wildcard(g.c_str(), href.c_str(), true);
        if (!included) return false;
    }
    for (const std::string& g : script.exclude_globs) {
        if (wildcard(g.c_str(), href.c_str(), true)) return false;
    }
    return true;
}

std::string mime_type(const std::string& path) {
    std::string ext = lower(fs::path(path).extension().string());
    if (ext == ".html" || ext == ".htm") return "text/html";
    if (ext == ".js" || ext == ".mjs") return "text/javascript";
    if (ext == ".css") return "text/css";
    if (ext == ".json") return "application/json";
    if (ext == ".svg") return "image/svg+xml";
    if (ext == ".png") return "image/png";
    if (ext == ".txt") return "text/plain";
    return "application/octet-stream";
}

std::string escape_attribute(const std::string& s) {
    std::string out;
    for (char c : s) {
        if (c == '&') {
            out += "&amp;";
        } else if (c == '"') {
            out += "&quot;";
        } else {
            out += c;
        }
    }
    return out;
}

std::string safe_file_name(const std::string& s) {
    std::string out;
    for (char c : s) out += std::isalnum((unsigned char)c) || c == '-' || c == '_' || c == '.' ? c : '_';
    return out.empty() ? "extension" : out;
}

// Zips made from a folder (e.g. GitHub downloads) put everything under one top directory.
void strip_package_root(FileMap& files) {
    if (files.count("manifest.json")) return;
    std::string prefix;
    for (const auto& kv : files) {
        size_t slash = kv.first.find('/');
        if (slash != std::string::npos && kv.first.compare(slash + 1, std::string::npos, "manifest.json") == 0) {
            prefix = kv.first.substr(0, slash + 1);
            break;
        }
    }
    if (prefix.empty()) return;
    FileMap inner;
    for (auto& kv : files) {
        if (kv.first.compare(0, prefix.size(), prefix) == 0) inner.emplace(kv.first.substr(prefix.size()), std::move(kv.second));
    }
    files.swap(inner);
}

void set_member(Json& object, const std::string& key, const Json& value) {
    for (size_t i = 0; i < object.keys.size(); i++) {
        if (object.keys[i] == key) {
            object.items[i] = value;
            return;
        }
    }
    object.keys.push_back(key);
    object.items.push_back(value);
}

// Messages from default_locale, then en, then en_US (the UI locale) - later ones win. Keys are case-insensitive.
void load_messages(Extension& ext) {
    ext.messages = Json{};
    ext.messages.type = Json::Type::Object;
    std::string default_locale = ext.manifest.string_or("default_locale");
    std::vector<std::string> locales;
    if (!default_locale.empty()) locales.push_back(default_locale);
    for (const char* locale : {"en", "en_US"}) {
        if (default_locale != locale) locales.push_back(locale);
    }
    for (const std::string& locale : locales) {
        std::string text;
        std::string err;
        Json parsed;
        if (!ext.read("_locales/" + locale + "/messages.json", text)) continue;
        if (!parse_json(text, parsed, err) || !parsed.is_object()) continue;
        for (size_t i = 0; i < parsed.keys.size(); i++) set_member(ext.messages, lower(parsed.keys[i]), parsed.items[i]);
    }
}

std::string localize(const Extension& ext, const std::string& text) {
    std::string out;
    size_t i = 0;
    while (true) {
        size_t start = text.find("__MSG_", i);
        if (start == std::string::npos) break;
        size_t end = text.find("__", start + 6);
        if (end == std::string::npos) break;
        out += text.substr(i, start - i);
        if (const Json* entry = ext.messages.get(lower(text.substr(start + 6, end - start - 6)))) {
            out += entry->string_or("message");
        }
        i = end + 2;
    }
    return out + text.substr(i);
}

std::string gecko_id(const Json& manifest) {
    for (const char* key : {"browser_specific_settings", "applications"}) {
        const Json* settings = manifest.get(key);
        const Json* gecko = settings ? settings->get("gecko") : nullptr;
        if (gecko && !gecko->string_or("id").empty()) return gecko->string_or("id");
    }
    return "";
}

bool parse_manifest(Extension& ext, std::string& err) {
    std::string text;
    if (!ext.read("manifest.json", text)) {
        err = "manifest.json is missing";
        return false;
    }
    if (!parse_json(text, ext.manifest, err) || !ext.manifest.is_object()) {
        err = "manifest.json: " + (err.empty() ? std::string("not a JSON object") : err);
        return false;
    }
    const Json& m = ext.manifest;
    if (const Json* v = m.get("manifest_version")) ext.manifest_version = (int)v->number;
    load_messages(ext);
    ext.name = localize(ext, m.string_or("name", "Unnamed extension"));
    ext.version = m.string_or("version", "0");
    ext.description = localize(ext, m.string_or("description"));

    if (const Json* list = m.get("content_scripts"); list && list->is_array()) {
        for (const Json& item : list->items) {
            if (!item.is_object()) continue;
            ContentScript script;
            script.matches = item.string_list("matches");
            script.exclude_matches = item.string_list("exclude_matches");
            script.include_globs = item.string_list("include_globs");
            script.exclude_globs = item.string_list("exclude_globs");
            for (const std::string& file : item.string_list("js")) script.js.push_back(clean_path(file));
            for (const std::string& file : item.string_list("css")) script.css.push_back(clean_path(file));
            std::string run_at = item.string_or("run_at", "document_idle");
            script.run_at = run_at == "document_start" ? RunAt::Start
                          : run_at == "document_end"   ? RunAt::End
                                                       : RunAt::Idle;
            script.main_world = item.string_or("world") == "MAIN";
            ext.content_scripts.push_back(std::move(script));
        }
    }

    if (const Json* background = m.get("background"); background && background->is_object()) {
        for (const std::string& file : background->string_list("scripts")) ext.background_scripts.push_back(clean_path(file));
        std::string worker = background->string_or("service_worker");
        if (!worker.empty() && ext.background_scripts.empty()) ext.background_scripts.push_back(clean_path(worker));
        ext.background_page = clean_path(background->string_or("page"));
        ext.background_module = background->string_or("type") == "module";
    }

    for (const char* key : {"action", "browser_action", "page_action"}) {
        const Json* action = m.get(key);
        if (action && ext.popup.empty()) ext.popup = clean_path(action->string_or("default_popup"));
    }
    ext.options_page = clean_path(m.string_or("options_page"));
    if (const Json* options = m.get("options_ui"); options && ext.options_page.empty()) {
        ext.options_page = clean_path(options->string_or("page"));
    }
    return true;
}

void build_info(Extension& ext) {
    ext.info_json = "{\"id\":" + json_quote(ext.id) + ",\"host\":" + json_quote(ext.host) +
                    ",\"scheme\":" + json_quote(ext.scheme) + ",\"name\":" + json_quote(ext.name) +
                    ",\"version\":" + json_quote(ext.version) + ",\"options\":" + json_quote(ext.options_page) +
                    ",\"manifest\":" + to_json(ext.manifest) + ",\"messages\":" + to_json(ext.messages) + "}";
}

std::string segment_after(const std::string& url, const std::string& marker) {
    size_t at = url.find(marker);
    if (at == std::string::npos) return "";
    size_t start = at + marker.size();
    size_t end = url.find_first_of("/?#", start);
    return url.substr(start, end == std::string::npos ? std::string::npos : end - start);
}

std::string find_chrome_id(const std::string& url) {
    size_t i = 0;
    while (i < url.size()) {
        size_t end = url.find_first_of("/?#&=", i);
        if (end == std::string::npos) end = url.size();
        std::string segment = url.substr(i, end - i);
        if (is_chrome_id(segment)) return segment;
        i = end + 1;
    }
    return "";
}

// Turns a store page, an extension ID or a direct package URL into a download URL.
bool store_download(const std::string& raw, std::string& url, std::string& file, std::string& err) {
    std::string input = trim(raw);
    std::string l = lower(input);
    std::string id;
    if (is_chrome_id(input)) {
        id = input;
    } else if (l.find("chromewebstore.google.com") != std::string::npos ||
               l.find("chrome.google.com/webstore") != std::string::npos) {
        id = find_chrome_id(input);
    } else if (l.find("microsoftedge.microsoft.com") != std::string::npos) {
        id = find_chrome_id(input);
        if (id.empty()) {
            err = "no extension ID in " + input;
            return false;
        }
        url = "https://edge.microsoft.com/extensionwebstorebase/v1/crx?response=redirect&prod=chromiumcrx"
              "&prodchannel=&x=id%3D" + id + "%26installsource%3Dondemand%26uc";
        file = id + ".crx";
        return true;
    } else if (l.find("addons.mozilla.org") != std::string::npos) {
        std::string slug = segment_after(input, "/addon/");
        if (slug.empty()) {
            err = "no add-on name in " + input;
            return false;
        }
        url = "https://addons.mozilla.org/firefox/downloads/latest/" + slug + "/latest.xpi";
        file = safe_file_name(slug) + ".xpi";
        return true;
    } else if (l.find("addons.opera.com") != std::string::npos) {
        std::string slug = segment_after(input, "/details/");
        if (slug.empty()) {
            err = "no extension name in " + input;
            return false;
        }
        url = "https://addons.opera.com/extensions/download/" + slug + "/";
        file = safe_file_name(slug) + ".crx";
        return true;
    } else {
        std::string path = l.substr(0, l.find_first_of("?#"));
        for (const char* ext : {".crx", ".xpi", ".zip", ".nex"}) {
            if (path.size() > 4 && path.compare(path.size() - 4, 4, ext) == 0) {
                url = input;
                file = safe_file_name(path.substr(path.rfind('/') + 1));
                return true;
            }
        }
        err = "not a Chrome Web Store, Edge Add-ons, Firefox Add-ons or Opera add-ons address, extension ID or "
              ".crx/.xpi/.zip link: " + input;
        return false;
    }
    if (id.empty()) {
        err = "no extension ID in " + input;
        return false;
    }
    url = "https://clients2.google.com/service/update2/crx?response=redirect&prodversion=131.0"
          "&acceptformat=crx2,crx3&x=id%3D" + id + "%26uc";
    file = id + ".crx";
    return true;
}

}  // namespace

bool Extension::read(const std::string& raw, std::string& out) const {
    std::string path = clean_path(percent_decode(raw));
    if (!safe_path(path)) return false;
    if (!folder.empty()) return read_file(fs::path(folder) / fs::path(path), out);
    auto it = files.find(path);
    if (it == files.end()) return false;
    out = it->second;
    return true;
}

std::string Extension::url(const std::string& path) const { return scheme + "://" + host + "/" + clean_path(path); }

ExtensionManager::ExtensionManager() = default;

ExtensionManager::~ExtensionManager() = default;

void ExtensionManager::set_profile_dir(const std::string& dir) { profile_dir_ = dir.empty() ? "." : dir; }

std::string ExtensionManager::data_path(const std::string& host, const std::string& file) const {
    return (fs::path(profile_dir_) / "extension-data" / host / file).string();
}

bool ExtensionManager::load(const std::string& path, std::string& err) {
    auto ext = std::make_unique<Extension>();
    std::error_code ec;
    fs::path location(path);
    ext->source = path;
    if (fs::is_directory(location, ec)) {
        ext->folder = fs::absolute(location, ec).string();
    } else {
        std::string data;
        if (!read_file(location, data)) {
            err = "cannot read " + path;
            return false;
        }
        if (!unpack_package(data, ext->files, err)) return false;
        strip_package_root(ext->files);
    }
    if (!parse_manifest(*ext, err)) return false;

    // Same IDs as the real browsers where possible: the manifest key, the store ID in the
    // file name (<id>.crx from --install-extension), Firefox's gecko ID, else a hash of the path.
    std::string stem = location.filename().empty() ? location.parent_path().filename().string() : location.stem().string();
    std::string gecko = gecko_id(ext->manifest);
    std::string key = ext->manifest.string_or("key");
    if (!key.empty()) {
        ext->id = chrome_id(base64_decode(key));
    } else if (is_chrome_id(stem)) {
        ext->id = stem;
    } else if (!gecko.empty()) {
        ext->id = gecko;
    } else {
        ext->id = chrome_id(fs::absolute(location, ec).string());
    }
    ext->host = is_chrome_id(ext->id) ? ext->id : chrome_id(ext->id);
    bool firefox = lower(location.extension().string()) == ".xpi" || (key.empty() && !gecko.empty() && !is_chrome_id(stem));
    ext->scheme = firefox ? "moz-extension" : "chrome-extension";
    if (find(ext->host)) {
        err = ext->name + " is already loaded";
        return false;
    }
    build_info(*ext);
    extensions_.push_back(std::move(ext));
    return true;
}

void ExtensionManager::load_installed() {
    fs::path dir = fs::path(profile_dir_) / "extensions";
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return;
    std::vector<fs::path> entries;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) entries.push_back(it->path());
    std::sort(entries.begin(), entries.end());
    for (const fs::path& path : entries) {
        std::string type = lower(path.extension().string());
        bool package = type == ".crx" || type == ".xpi" || type == ".zip" || type == ".nex";
        if (!package && !fs::exists(path / "manifest.json", ec)) continue;
        std::string err;
        if (!load(path.string(), err)) std::printf("extension %s: %s\n", path.string().c_str(), err.c_str());
    }
}

bool ExtensionManager::install(const std::string& source, std::string& err) {
    std::string address;
    std::string file;
    if (!store_download(source, address, file, err)) return false;
    Url target;
    if (!parse_url(address, target, err)) return false;
    std::printf("extensions: downloading %s\n", address.c_str());
    HttpResponse response;
    Url final_url;
    if (!http_get(target, response, final_url, err, 10)) return false;
    if (response.status >= 400) {
        err = "the store answered HTTP " + std::to_string(response.status);
        return false;
    }
    FileMap files;
    if (!unpack_package(response.body, files, err)) {
        err = "the download is not an extension package (" + err + ")";
        return false;
    }
    fs::path destination = fs::path(profile_dir_) / "extensions" / file;
    if (!write_file(destination, response.body)) {
        err = "cannot write " + destination.string();
        return false;
    }
    std::printf("extensions: saved %s (%zu bytes)\n", destination.string().c_str(), response.body.size());
    return true;
}

void ExtensionManager::print_summary() const {
    if (extensions_.empty()) return;
    std::printf("extensions: %zu loaded\n", extensions_.size());
    for (const auto& ext : extensions_) {
        std::printf("  %s %s [%s, manifest v%d] %s://%s/\n", ext->name.c_str(), ext->version.c_str(),
                    ext->scheme == "moz-extension" ? "Firefox" : "Chrome/Edge/Opera", ext->manifest_version,
                    ext->scheme.c_str(), ext->host.c_str());
        if (!ext->popup.empty()) std::printf("    popup:   %s\n", ext->url(ext->popup).c_str());
        if (!ext->options_page.empty()) std::printf("    options: %s\n", ext->url(ext->options_page).c_str());
    }
}

const Extension* ExtensionManager::find(const std::string& host) const {
    for (const auto& ext : extensions_) {
        if (ext->host == host) return ext.get();
    }
    return nullptr;
}

std::string ExtensionManager::info_json(const std::string& host) const {
    const Extension* ext = find(host);
    return ext ? ext->info_json : "{}";
}

std::vector<InjectedScript> ExtensionManager::scripts_for(const Url& page) const {
    std::vector<InjectedScript> out;
    for (const auto& ext : extensions_) {
        for (const ContentScript& script : ext->content_scripts) {
            if (!script_matches(script, page)) continue;
            for (const std::string& file : script.js) {
                InjectedScript injected;
                injected.extension = ext->host;
                injected.run_at = script.run_at;
                injected.main_world = script.main_world;
                injected.name = ext->url(file);
                if (!ext->read(file, injected.code)) {
                    std::printf("extension %s: missing %s\n", ext->name.c_str(), file.c_str());
                    continue;
                }
                out.push_back(std::move(injected));
            }
        }
    }
    return out;
}

std::vector<ExtensionStylesheet> ExtensionManager::stylesheets_for(const Url& page) const {
    std::vector<ExtensionStylesheet> out;
    for (const auto& ext : extensions_) {
        for (const ContentScript& script : ext->content_scripts) {
            if (!script_matches(script, page)) continue;
            for (const std::string& file : script.css) {
                ExtensionStylesheet sheet;
                std::string err;
                if (!ext->read(file, sheet.css) || !parse_url(ext->url(file), sheet.base, err)) continue;
                const std::string marker = "__MSG_@@extension_id__";
                for (size_t at = sheet.css.find(marker); at != std::string::npos; at = sheet.css.find(marker, at)) {
                    sheet.css.replace(at, marker.size(), ext->host);
                }
                out.push_back(std::move(sheet));
            }
        }
    }
    return out;
}

bool ExtensionManager::fetch(const Url& url, HttpResponse& out, Url& final_url, std::string& err) const {
    if (!is_extension_url(url)) return http_get(url, out, final_url, err);
    out = HttpResponse{};
    final_url = url;
    const Extension* ext = find(url.host);
    if (!ext) {
        err = "there is no extension with the ID " + url.host;
        return false;
    }
    std::string path = url.path.substr(0, url.path.find('?'));
    if (!ext->read(path, out.body)) {
        out.status = 404;
        out.body = "<html><body><h1>Not found</h1><p>" + path + " is not part of " + ext->name + ".</p></body></html>";
        out.headers["content-type"] = "text/html";
        return true;
    }
    out.status = 200;
    out.headers["content-type"] = mime_type(path);
    return true;
}

void ExtensionManager::start_backgrounds(int viewport_width, int viewport_height) {
    for (const auto& ext : extensions_) {
        if (backgrounds_.count(ext->host)) continue;
        std::string page = ext->background_page;
        std::string html;
        if (!page.empty()) {
            if (!ext->read(page, html)) {
                std::printf("extension %s: missing background page %s\n", ext->name.c_str(), page.c_str());
                continue;
            }
        } else if (!ext->background_scripts.empty()) {
            if (ext->background_module) {
                std::printf("extension %s: module service workers are not supported, background skipped\n",
                            ext->name.c_str());
                continue;
            }
            page = "_generated_background_page.html";
            html = "<!DOCTYPE html><html><head></head><body>";
            for (const std::string& script : ext->background_scripts) {
                html += "<script src=\"/" + escape_attribute(script) + "\"></script>";
            }
            html += "</body></html>";
        } else {
            continue;
        }
        Url url;
        std::string err;
        if (!parse_url(ext->url(page), url, err)) continue;

        auto background = std::make_unique<BackgroundPage>();
        BackgroundPage* raw = background.get();
        backgrounds_[ext->host] = std::move(background);
        raw->document = parse_html(html);
        raw->engine.set_extensions(this);
        std::printf("extensions: starting background of %s\n", ext->name.c_str());
        raw->engine.start(raw->document.get(), url, viewport_width, viewport_height, ext->host, "background");

        std::string marker = data_path(ext->host, "installed_version");
        std::string previous;
        bool known = read_file(marker, previous);
        if (!known || previous != ext->version) {
            std::string details = known ? "{\"reason\":\"update\",\"previousVersion\":" + json_quote(previous) + "}"
                                        : std::string("{\"reason\":\"install\"}");
            post_event(ext->host, "background", "runtime.onInstalled", "[" + details + "]");
            write_file(marker, ext->version);
        } else {
            post_event(ext->host, "background", "runtime.onStartup", "[]");
        }
    }
}

void ExtensionManager::run_timers() {
    for (auto& kv : backgrounds_) kv.second->engine.run_timers();
}

int ExtensionManager::next_timer_delay() {
    int best = -1;
    for (auto& kv : backgrounds_) {
        int delay = kv.second->engine.next_timer_delay();
        if (delay >= 0 && (best < 0 || delay < best)) best = delay;
    }
    return best;
}

bool ExtensionManager::deliver_background(const ExtMessage& message) {
    auto it = backgrounds_.find(message.extension);
    return it != backgrounds_.end() && it->second->engine.deliver(message);
}

void ExtensionManager::post(ExtMessage message) {
    if (queue_.size() >= kMaxQueuedMessages) {
        std::printf("extensions: message queue is full, dropped a %s message\n", message.kind.c_str());
        return;
    }
    queue_.push_back(std::move(message));
}

bool ExtensionManager::next_message(ExtMessage& out) {
    if (queue_.empty()) return false;
    out = std::move(queue_.front());
    queue_.pop_front();
    return true;
}

void ExtensionManager::undeliverable(const ExtMessage& message) {
    const std::string error = "Could not establish connection. Receiving end does not exist.";
    if (message.kind == "message" || message.kind == "exec") {
        post(ExtMessage{message.extension, message.target, message.source, "reply-error", message.id, error, ""});
    } else if (message.kind == "connect") {
        post(ExtMessage{message.extension, message.target, message.source, "disconnect", -message.id, error, ""});
    }
}

void ExtensionManager::post_event(const std::string& host, const std::string& target, const std::string& name,
                                  const std::string& args_json) {
    post(ExtMessage{host, "browser", target, "event", 0, "{\"name\":" + json_quote(name) + ",\"args\":" + args_json + "}", ""});
}

void ExtensionManager::broadcast_event(const std::string& name, const std::string& args_json) {
    for (const auto& ext : extensions_) {
        post_event(ext->host, "background", name, args_json);
        post_event(ext->host, "page", name, args_json);
    }
}

std::string ExtensionManager::storage_get(const std::string& host, const std::string& area) {
    std::string key = host + "/" + area;
    auto it = storage_.find(key);
    if (it != storage_.end()) return it->second;
    std::string data = "{}";
    std::string text;
    if (area != "session" && read_file(data_path(host, area + ".json"), text) && !text.empty()) data = text;
    storage_[key] = data;
    return data;
}

bool ExtensionManager::storage_set(const std::string& host, const std::string& area, const std::string& json,
                                   const std::string& changes) {
    if (json.size() > kMaxStorageBytes) return false;
    storage_[host + "/" + area] = json;
    if (area != "session") write_file(data_path(host, area + ".json"), json);
    for (const char* target : {"background", "page", "content"}) {
        post(ExtMessage{host, "browser", target, "storage", 0, changes, area});
    }
    return true;
}

std::string ExtensionManager::tab_json() const {
    return "{\"id\":1,\"index\":0,\"windowId\":1,\"active\":true,\"highlighted\":true,\"pinned\":false,"
           "\"incognito\":false,\"status\":\"complete\",\"url\":" + json_quote(tab_url_.to_string()) +
           ",\"title\":" + json_quote(tab_title_) + "}";
}

void ExtensionManager::set_tab(const Url& url, const std::string& title) {
    tab_url_ = url;
    tab_title_ = title;
    std::string href = json_quote(url.to_string());
    broadcast_event("tabs.onUpdated", "[1,{\"status\":\"complete\",\"url\":" + href + ",\"title\":" +
                                          json_quote(title) + "}," + tab_json() + "]");
    broadcast_event("webNavigation.onCompleted", "[{\"tabId\":1,\"frameId\":0,\"url\":" + href + "}]");
}