#include "net/http.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <wincrypt.h>
#else
#include <netdb.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>

#include <cctype>
#include <cstdlib>
#include <string>

#include <ctime>
#include <mutex>
#include <vector>

namespace {

const char* kBuiltInPage = R"HTML(<!DOCTYPE html>
<html>
<head><title>minibrowser test page</title></head>
<body>
  <h1>It renders.</h1>
  <p>This page is compiled into the binary, so layout and painting can be
     debugged without a network. Here is <b>bold</b> text,
     some <i>italic</i> text, and an entity: &copy; 2026 &amp; counting.</p>
  <h2>A list</h2>
  <ul>
    <li>Block layout stacks boxes vertically.</li>
    <li>Inline layout fills lines and wraps at the right edge.</li>
    <li>A long item so you can watch the line breaking actually work when you
        drag the window narrower and the text reflows to fit the new width.</li>
  </ul>
  <h2>Preformatted</h2>
  <pre>  whitespace   is preserved here
  and newlines are too</pre>
  <p>A <a href="http://info.cern.ch/hypertext/WWW/TheProject.html">link to the first web page</a>.</p>
</body>
</html>
)HTML";

constexpr int kTimeoutSeconds = 10;
constexpr size_t kMaxResponseBytes = 20 * 1024 * 1024;

#ifdef _WIN32
using socket_t = SOCKET;
const socket_t kBadSocket = INVALID_SOCKET;
void close_socket(socket_t s) { closesocket(s); }
#else
using socket_t = int;
const socket_t kBadSocket = -1;
void close_socket(socket_t s) { close(s); }
#endif

struct Connection {
    socket_t sock = kBadSocket;
    SSL* ssl = nullptr;

    Connection() = default;
    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;
    ~Connection() {
        if (ssl) SSL_free(ssl);
        if (sock != kBadSocket) close_socket(sock);
    }
};

bool init_sockets(std::string& err) {
#ifdef _WIN32
    static const bool ok = [] {
        WSADATA data;
        return WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }();
    if (!ok) err = "WSAStartup failed";
    return ok;
#else
    (void)err;
    return true;
#endif
}

#ifdef _WIN32
void load_windows_roots(SSL_CTX* ctx) {
    HCERTSTORE store = CertOpenSystemStoreW(0, L"ROOT");
    if (!store) return;
    X509_STORE* x509_store = SSL_CTX_get_cert_store(ctx);
    PCCERT_CONTEXT cert = nullptr;
    while ((cert = CertEnumCertificatesInStore(store, cert)) != nullptr) {
        const unsigned char* data = cert->pbCertEncoded;
        X509* x509 = d2i_X509(nullptr, &data, (long)cert->cbCertEncoded);
        if (x509) {
            X509_STORE_add_cert(x509_store, x509);
            X509_free(x509);
        }
    }
    CertCloseStore(store, 0);
}
#endif

SSL_CTX* tls_context(std::string& err) {
    static SSL_CTX* const ctx = [] {
        SSL_CTX* c = SSL_CTX_new(TLS_client_method());
        if (c) {
            SSL_CTX_set_min_proto_version(c, TLS1_2_VERSION);
            SSL_CTX_set_verify(c, SSL_VERIFY_PEER, nullptr);
#ifdef SSL_OP_IGNORE_UNEXPECTED_EOF
            SSL_CTX_set_options(c, SSL_OP_IGNORE_UNEXPECTED_EOF);
#endif
            SSL_CTX_set_default_verify_paths(c);
#ifdef _WIN32
            load_windows_roots(c);
#endif
        }
        return c;
    }();
    if (!ctx) err = "could not set up secure connections";
    return ctx;
}

std::string tls_error() {
    unsigned long code = ERR_get_error();
    if (code == 0) return "handshake failed";
    char buf[256];
    ERR_error_string_n(code, buf, sizeof(buf));
    return buf;
}

bool start_tls(Connection& conn, const std::string& host, std::string& err) {
    SSL_CTX* ctx = tls_context(err);
    if (!ctx) return false;

    ERR_clear_error();
    conn.ssl = SSL_new(ctx);
    if (!conn.ssl) {
        err = "could not set up a secure connection";
        return false;
    }
    SSL_set_fd(conn.ssl, (int)conn.sock);
    SSL_set_tlsext_host_name(conn.ssl, host.c_str());
    SSL_set1_host(conn.ssl, host.c_str());

    if (SSL_connect(conn.ssl) != 1) {
        long verify = SSL_get_verify_result(conn.ssl);
        if (verify != X509_V_OK) {
            err = "the certificate for " + host + " is not trusted: " +
                  X509_verify_cert_error_string(verify);
        } else {
            err = "secure connection to " + host + " failed: " + tls_error();
        }
        return false;
    }
    return true;
}

void set_timeouts(socket_t s) {
#ifdef _WIN32
    DWORD ms = kTimeoutSeconds * 1000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&ms, sizeof(ms));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char*)&ms, sizeof(ms));
#else
    timeval tv{kTimeoutSeconds, 0};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
#endif
}

socket_t connect_to(const std::string& host, int port, std::string& err) {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;

    addrinfo* results = nullptr;
    std::string port_text = std::to_string(port);
    if (getaddrinfo(host.c_str(), port_text.c_str(), &hints, &results) != 0) {
        err = "could not find the server " + host;
        return kBadSocket;
    }

    socket_t s = kBadSocket;
    for (addrinfo* a = results; a; a = a->ai_next) {
        s = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (s == kBadSocket) continue;
        if (connect(s, a->ai_addr, (int)a->ai_addrlen) == 0) break;
        close_socket(s);
        s = kBadSocket;
    }
    freeaddrinfo(results);

    if (s == kBadSocket) err = "could not connect to " + host + ":" + port_text;
    return s;
}

bool send_all(Connection& conn, const std::string& data) {
    size_t sent = 0;
    while (sent < data.size()) {
        int chunk = (int)(data.size() - sent);
        int n = conn.ssl ? SSL_write(conn.ssl, data.data() + sent, chunk)
                         : send(conn.sock, data.data() + sent, chunk, 0);
        if (n <= 0) return false;
        sent += (size_t)n;
    }
    return true;
}

bool receive_all(Connection& conn, std::string& out, std::string& err) {
    char buffer[16384];
    while (true) {
        int n = conn.ssl ? SSL_read(conn.ssl, buffer, (int)sizeof(buffer))
                         : recv(conn.sock, buffer, (int)sizeof(buffer), 0);
        if (n > 0) {
            out.append(buffer, (size_t)n);
            if (out.size() > kMaxResponseBytes) {
                err = "response too large";
                return false;
            }
            continue;
        }
        if (n == 0 && !conn.ssl) return true;
        if (conn.ssl && SSL_get_error(conn.ssl, n) == SSL_ERROR_ZERO_RETURN) return true;
        if (!out.empty()) return true;
        err = "no response from the server";
        return false;
    }
}

std::string to_lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

std::string trim(const std::string& s) {
    size_t start = s.find_first_not_of(" \t\r");
    if (start == std::string::npos) return "";
    size_t end = s.find_last_not_of(" \t\r");
    return s.substr(start, end - start + 1);
}

std::string decode_chunked(const std::string& in) {
    std::string out;
    size_t pos = 0;
    while (pos < in.size()) {
        size_t line_end = in.find("\r\n", pos);
        if (line_end == std::string::npos) break;
        size_t size = std::strtoul(in.substr(pos, line_end - pos).c_str(), nullptr, 16);
        pos = line_end + 2;
        if (size == 0 || pos >= in.size()) break;
        out.append(in, pos, size);
        pos += size + 2;
    }
    return out;
}

bool parse_response(const std::string& raw, HttpResponse& out, std::string& err) {
    size_t header_end = raw.find("\r\n\r\n");
    size_t separator = 4;
    if (header_end == std::string::npos) {
        header_end = raw.find("\n\n");
        separator = 2;
    }
    if (header_end == std::string::npos) {
        err = "malformed response from the server";
        return false;
    }

    std::string head = raw.substr(0, header_end);
    size_t line_end = head.find('\n');
    std::string status_line = trim(head.substr(0, line_end));
    size_t space = status_line.find(' ');
    if (status_line.compare(0, 5, "HTTP/") != 0 || space == std::string::npos) {
        err = "malformed status line: " + status_line;
        return false;
    }
    out.status = std::atoi(status_line.c_str() + space + 1);

    size_t pos = (line_end == std::string::npos) ? head.size() : line_end + 1;
    while (pos < head.size()) {
        size_t end = head.find('\n', pos);
        if (end == std::string::npos) end = head.size();
        std::string line = head.substr(pos, end - pos);
        size_t colon = line.find(':');
        if (colon != std::string::npos) {
            std::string key = to_lower(trim(line.substr(0, colon)));
            std::string value = trim(line.substr(colon + 1));
            if (key == "set-cookie") out.set_cookies.push_back(value);
            out.headers[key] = value;
        }
        pos = end + 1;
    }

    out.body = raw.substr(header_end + separator);
    auto te = out.headers.find("transfer-encoding");
    if (te != out.headers.end() && to_lower(te->second).find("chunked") != std::string::npos) {
        out.body = decode_chunked(out.body);
    } else {
        auto cl = out.headers.find("content-length");
        if (cl != out.headers.end()) {
            size_t length = std::strtoul(cl->second.c_str(), nullptr, 10);
            if (out.body.size() > length) out.body.resize(length);
        }
    }
    return true;
}

struct Cookie {
    std::string name;
    std::string value;
    std::string domain;
    std::string path;
    bool host_only = true;
    bool secure = false;
};

std::vector<Cookie>& cookie_jar() {
    static std::vector<Cookie> jar;
    return jar;
}

std::mutex& cookie_mutex() {
    static std::mutex m;
    return m;
}

bool domain_matches(const std::string& host, const std::string& domain) {
    if (host == domain) return true;
    if (host.size() <= domain.size()) return false;
    return host.compare(host.size() - domain.size(), domain.size(), domain) == 0 &&
           host[host.size() - domain.size() - 1] == '.';
}

bool path_matches(const std::string& path, const std::string& cookie_path) {
    if (path.compare(0, cookie_path.size(), cookie_path) != 0) return false;
    return path.size() == cookie_path.size() || cookie_path.back() == '/' ||
           path[cookie_path.size()] == '/';
}

bool date_in_past(const std::string& date) {
    for (size_t i = 0; i + 4 <= date.size(); i++) {
        bool four_digits = true;
        for (size_t k = i; k < i + 4; k++) {
            if (!std::isdigit((unsigned char)date[k])) four_digits = false;
        }
        bool starts_number = i == 0 || !std::isdigit((unsigned char)date[i - 1]);
        bool ends_number = i + 4 == date.size() || !std::isdigit((unsigned char)date[i + 4]);
        if (four_digits && starts_number && ends_number) {
            std::time_t now = std::time(nullptr);
            std::tm* utc = std::gmtime(&now);
            int this_year = utc ? utc->tm_year + 1900 : 1970;
            return std::atoi(date.substr(i, 4).c_str()) < this_year;
        }
    }
    return false;
}

void store_cookie(const Url& url, const std::string& header) {
    std::lock_guard<std::mutex> lock(cookie_mutex());
    size_t semi = header.find(';');
    std::string pair = header.substr(0, semi);
    size_t eq = pair.find('=');
    if (eq == std::string::npos) return;

    Cookie cookie;
    cookie.name = trim(pair.substr(0, eq));
    cookie.value = trim(pair.substr(eq + 1));
    if (cookie.name.empty()) return;
    cookie.domain = url.host;
    std::string request_path = url.path.substr(0, url.path.find('?'));
    size_t last_slash = request_path.rfind('/');
    cookie.path = (last_slash == std::string::npos || last_slash == 0)
                      ? "/"
                      : request_path.substr(0, last_slash);

    bool has_max_age = false;
    bool max_age_expired = false;
    bool expires_passed = false;
    size_t pos = semi;
    while (pos != std::string::npos) {
        size_t next = header.find(';', pos + 1);
        std::string attr = trim(header.substr(
            pos + 1, next == std::string::npos ? std::string::npos : next - pos - 1));
        pos = next;

        size_t attr_eq = attr.find('=');
        std::string key = to_lower(trim(attr.substr(0, attr_eq)));
        std::string value = attr_eq == std::string::npos ? "" : trim(attr.substr(attr_eq + 1));
        if (key == "domain" && !value.empty()) {
            if (value[0] == '.') value.erase(0, 1);
            value = to_lower(value);
            if (!domain_matches(url.host, value)) return;
            cookie.domain = value;
            cookie.host_only = false;
        } else if (key == "path" && !value.empty() && value[0] == '/') {
            cookie.path = value;
        } else if (key == "max-age") {
            has_max_age = true;
            max_age_expired = std::atoi(value.c_str()) <= 0;
        } else if (key == "expires") {
            expires_passed = date_in_past(value);
        } else if (key == "secure") {
            cookie.secure = true;
        }
    }

    std::vector<Cookie>& jar = cookie_jar();
    for (size_t i = 0; i < jar.size();) {
        if (jar[i].name == cookie.name && jar[i].domain == cookie.domain &&
            jar[i].path == cookie.path) {
            jar.erase(jar.begin() + i);
        } else {
            i++;
        }
    }
    bool expired = has_max_age ? max_age_expired : expires_passed;
    if (!expired) jar.push_back(cookie);
}

std::string cookie_header(const Url& url) {
    std::lock_guard<std::mutex> lock(cookie_mutex());
    std::string path = url.path.substr(0, url.path.find('?'));
    std::string out;
    for (const Cookie& cookie : cookie_jar()) {
        bool host_ok = cookie.host_only ? url.host == cookie.domain
                                        : domain_matches(url.host, cookie.domain);
        if (!host_ok || !path_matches(path, cookie.path)) continue;
        if (cookie.secure && url.scheme != "https") continue;
        if (!out.empty()) out += "; ";
        out += cookie.name + "=" + cookie.value;
    }
    return out;
}

std::string origin_of(const Url& url) {
    std::string origin = url.scheme + "://" + url.host;
    if (url.port != (url.scheme == "https" ? 443 : 80)) origin += ":" + std::to_string(url.port);
    return origin;
}

bool fetch_once(const std::string& method, const Url& url, const std::string& body,
                const std::string& content_type, const Url* referer, HttpResponse& out,
                std::string& err) {
    if (!init_sockets(err)) return false;

    Connection conn;
    conn.sock = connect_to(url.host, url.port, err);
    if (conn.sock == kBadSocket) return false;
    set_timeouts(conn.sock);

    bool secure = url.scheme == "https";
    if (secure && !start_tls(conn, url.host, err)) return false;

    std::string host = url.host;
    if (url.port != (secure ? 443 : 80)) host += ":" + std::to_string(url.port);
    std::string request = method + " " + url.path + " HTTP/1.1\r\n"
                          "Host: " + host + "\r\n"
                          "User-Agent: minibrowser/0.1\r\n"
                          "Accept: text/html, text/plain;q=0.9, */*;q=0.1\r\n"
                          "Accept-Encoding: identity\r\n";
    std::string cookies = cookie_header(url);
    if (!cookies.empty()) request += "Cookie: " + cookies + "\r\n";
    if (referer && referer->scheme != "about") {
        request += "Referer: " + referer->to_string() + "\r\n";
        if (method == "POST") request += "Origin: " + origin_of(*referer) + "\r\n";
    }
    if (method == "POST") {
        request += "Content-Type: " + content_type + "\r\n";
        request += "Content-Length: " + std::to_string(body.size()) + "\r\n";
    }
    request += "Connection: close\r\n\r\n";
    request += body;

    std::string raw;
    if (!send_all(conn, request) || !receive_all(conn, raw, err)) {
        if (err.empty()) err = "connection to " + url.host + " failed";
        return false;
    }

    out = HttpResponse{};
    if (!parse_response(raw, out, err)) return false;
    for (const std::string& set_cookie : out.set_cookies) store_cookie(url, set_cookie);
    return true;
}

bool http_request(std::string method, const Url& url, std::string body,
                  const std::string& content_type, const Url* referer, HttpResponse& out,
                  Url& final_url, std::string& err, int max_redirects) {
    err.clear();
    Url current = url;

    for (int hop = 0; hop <= max_redirects; hop++) {
        final_url = current;

        if (current.scheme == "about") {
            out = HttpResponse{};
            out.status = 200;
            out.headers["content-type"] = "text/html";
            out.body = (current.path == "blank") ? "" : kBuiltInPage;
            return true;
        }
        if (current.scheme != "http" && current.scheme != "https") {
            err = "unsupported scheme: " + current.scheme;
            return false;
        }

        if (!fetch_once(method, current, body, content_type, referer, out, err)) return false;

        auto location = out.headers.find("location");
        if (out.status >= 300 && out.status < 400 && location != out.headers.end()) {
            Url next;
            if (!resolve_url(current, location->second, next, err)) return false;
            if (out.status != 307 && out.status != 308) {
                method = "GET";
                body.clear();
            }
            current = next;
            continue;
        }
        return true;
    }

    err = "too many redirects";
    return false;
}

}

bool http_get(const Url& url, HttpResponse& out, Url& final_url, std::string& err,
              int max_redirects) {
    return http_request("GET", url, "", "", nullptr, out, final_url, err, max_redirects);
}

bool http_post(const Url& url, const std::string& body, const std::string& content_type,
               const Url& referer, HttpResponse& out, Url& final_url, std::string& err,
               int max_redirects) {
    return http_request("POST", url, body, content_type, &referer, out, final_url, err,
                        max_redirects);
}
