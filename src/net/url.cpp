#include "net/url.h"

#include <cctype>
#include <cstdio>
#include <vector>

namespace {

std::string to_lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

std::string trim(const std::string& s) {
    size_t start = s.find_first_not_of(" \t\r\n");
    if (start == std::string::npos) return "";
    size_t end = s.find_last_not_of(" \t\r\n");
    return s.substr(start, end - start + 1);
}

int default_port(const std::string& scheme) {
    if (scheme == "https") return 443;
    if (scheme == "http") return 80;
    return 0;
}

bool is_extension_scheme(const std::string& scheme) {
    return scheme == "chrome-extension" || scheme == "moz-extension";
}

bool valid_host(const std::string& host) {
    if (host.empty()) return false;
    for (char c : host) {
        if (!std::isalnum((unsigned char)c) && c != '.' && c != '-') return false;
    }
    return true;
}

std::string percent_encode(const std::string& path) {
    std::string out;
    for (char ch : path) {
        unsigned char c = (unsigned char)ch;
        if (c <= 0x20 || c >= 0x7F) {
            char buf[4];
            std::snprintf(buf, sizeof(buf), "%%%02X", c);
            out += buf;
        } else {
            out += ch;
        }
    }
    return out;
}

std::string normalize_path(const std::string& path) {
    size_t q = path.find('?');
    std::string query = (q == std::string::npos) ? "" : path.substr(q);
    std::string p = path.substr(0, q);

    std::vector<std::string> segments;
    bool trailing_slash = !p.empty() && p.back() == '/';
    size_t i = 0;
    while (i <= p.size()) {
        size_t slash = p.find('/', i);
        if (slash == std::string::npos) slash = p.size();
        std::string seg = p.substr(i, slash - i);
        if (seg == "..") {
            if (!segments.empty()) segments.pop_back();
            trailing_slash = slash == p.size() || trailing_slash;
        } else if (seg == ".") {
            trailing_slash = slash == p.size() || trailing_slash;
        } else if (!seg.empty()) {
            segments.push_back(seg);
        }
        i = slash + 1;
    }

    std::string out;
    for (const std::string& seg : segments) out += "/" + seg;
    if (out.empty() || trailing_slash) out += "/";
    return out + query;
}

bool has_scheme(const std::string& s) {
    size_t colon = s.find(':');
    if (colon == std::string::npos || colon == 0) return false;
    for (size_t i = 0; i < colon; i++) {
        char c = s[i];
        if (!std::isalpha((unsigned char)c) && c != '+' && c != '-' && c != '.') return false;
    }
    return true;
}

bool is_other_scheme(const std::string& s) {
    if (!has_scheme(s)) return false;
    size_t colon = s.find(':');
    bool dot_before_colon = s.find('.') < colon;
    bool port_follows = colon + 1 < s.size() && std::isdigit((unsigned char)s[colon + 1]);
    return !dot_before_colon && !port_follows;
}

}  // namespace

std::string Url::to_string() const {
    if (scheme == "about") return "about:" + path;
    if (host.empty()) return "";
    std::string s = scheme + "://" + host;
    if (port != default_port(scheme)) s += ":" + std::to_string(port);
    return s + path;
}

bool parse_url(const std::string& raw, Url& out, std::string& err) {
    std::string text = trim(raw);
    size_t hash = text.find('#');
    if (hash != std::string::npos) text.erase(hash);
    if (text.empty()) {
        err = "empty address";
        return false;
    }

    Url url;
    std::string rest;
    if (to_lower(text.substr(0, 6)) == "about:") {
        url.scheme = "about";
        url.host.clear();
        url.port = 0;
        url.path = text.substr(6);
        out = url;
        return true;
    }

    size_t sep = text.find("://");
    if (sep != std::string::npos) {
        url.scheme = to_lower(text.substr(0, sep));
        rest = text.substr(sep + 3);
    } else if (is_other_scheme(text)) {
        err = "unsupported address: " + text;
        return false;
    } else {
        rest = text;
    }
    if (url.scheme != "http" && url.scheme != "https" && !is_extension_scheme(url.scheme)) {
        err = "unsupported scheme: " + url.scheme;
        return false;
    }

    size_t path_start = rest.find_first_of("/?");
    std::string authority = rest.substr(0, path_start);
    url.path = (path_start == std::string::npos) ? "/" : rest.substr(path_start);
    if (url.path[0] == '?') url.path = "/" + url.path;

    size_t at = authority.rfind('@');
    if (at != std::string::npos) authority = authority.substr(at + 1);

    url.port = default_port(url.scheme);
    size_t colon = authority.rfind(':');
    if (colon != std::string::npos) {
        std::string port = authority.substr(colon + 1);
        authority.erase(colon);
        if (!port.empty()) {
            if (port.size() > 5 || port.find_first_not_of("0123456789") != std::string::npos) {
                err = "bad port: " + port;
                return false;
            }
            url.port = std::stoi(port);
            if (url.port < 1 || url.port > 65535) {
                err = "bad port: " + port;
                return false;
            }
        }
    }

    url.host = to_lower(authority);
    if (!valid_host(url.host)) {
        err = "not a valid address: " + text;
        return false;
    }

    url.path = percent_encode(normalize_path(url.path));
    out = url;
    return true;
}

bool resolve_url(const Url& base, const std::string& href, Url& out, std::string& err) {
    std::string h = trim(href);
    size_t hash = h.find('#');
    if (hash != std::string::npos) h.erase(hash);
    if (h.empty()) {
        out = base;
        return true;
    }

    if (has_scheme(h)) return parse_url(h, out, err);
    if (h.compare(0, 2, "//") == 0) return parse_url(base.scheme + ":" + h, out, err);
    if (base.scheme == "about") {
        err = "relative link on an about: page";
        return false;
    }

    Url url = base;
    std::string base_path = base.path.substr(0, base.path.find('?'));
    if (h[0] == '/') {
        url.path = h;
    } else if (h[0] == '?') {
        url.path = base_path + h;
    } else {
        url.path = base_path.substr(0, base_path.rfind('/') + 1) + h;
    }
    url.path = percent_encode(normalize_path(url.path));
    out = url;
    return true;
}

bool is_extension_url(const Url& url) { return is_extension_scheme(url.scheme); }