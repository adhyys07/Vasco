#include "net/http.h"
#include "net/adblock.h"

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

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

#include "net/cache.h"
#include "net/decode.h"
#include "net/profile.h"

#ifdef _WIN32
#include <direct.h>
#else
#include <sys/stat.h>
#endif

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
constexpr size_t kMaxResponseBytes = 256u * 1024 * 1024;
constexpr size_t kMaxHeaderBytes = 256 * 1024;
constexpr size_t kMaxIdleConnections = 12;
constexpr int kIdleSeconds = 30;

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

thread_local HttpProgress* t_progress = nullptr;
thread_local bool t_revalidate = false;
thread_local bool t_navigation = false;

bool cancelled() { return t_progress && t_progress->cancel.load(); }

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

std::string header_of(const HttpResponse& r, const char* name) {
    auto it = r.headers.find(name);
    return it == r.headers.end() ? "" : it->second;
}

// Buffered reads from one connection, so a kept-alive socket can be read up to exactly one response.
class Reader {
public:
    explicit Reader(Connection& conn) : conn_(conn) {}

    bool received_any() const { return received_; }
    size_t buffered() const { return buf_.size() - pos_; }
    const std::string& error() const { return error_; }

    bool line(std::string& out) {
        size_t from = pos_;
        while (true) {
            size_t nl = buf_.find('\n', from);
            if (nl != std::string::npos) {
                out.assign(buf_, pos_, nl - pos_);
                if (!out.empty() && out.back() == '\r') out.pop_back();
                pos_ = nl + 1;
                compact();
                return true;
            }
            from = buf_.size();
            if (buf_.size() - pos_ > kMaxHeaderBytes) {
                error_ = "response header too large";
                return false;
            }
            if (!more()) return false;
        }
    }

    bool read(size_t n, std::string& out) {
        while (n > 0) {
            if (buffered() == 0 && !more()) return false;
            size_t take = std::min(n, buffered());
            out.append(buf_, pos_, take);
            pos_ += take;
            n -= take;
            compact();
        }
        return true;
    }

    bool read_to_end(std::string& out) {
        while (true) {
            out.append(buf_, pos_, std::string::npos);
            buf_.clear();
            pos_ = 0;
            if (out.size() > kMaxResponseBytes) {
                error_ = "response too large";
                return false;
            }
            if (!more()) return !cancelled();
        }
    }

private:
    bool more() {
        if (eof_ || cancelled()) return false;
        char chunk[16384];
        int n = conn_.ssl ? SSL_read(conn_.ssl, chunk, (int)sizeof(chunk))
                          : recv(conn_.sock, chunk, (int)sizeof(chunk), 0);
        if (n > 0) {
            buf_.append(chunk, (size_t)n);
            received_ = true;
            if (t_progress) t_progress->received += n;
            return true;
        }
        eof_ = true;
        return false;
    }

    void compact() {
        if (pos_ > 65536 && pos_ * 2 > buf_.size()) {
            buf_.erase(0, pos_);
            pos_ = 0;
        }
    }

    Connection& conn_;
    std::string buf_;
    size_t pos_ = 0;
    bool received_ = false;
    bool eof_ = false;
    std::string error_;
};

bool read_response(Connection& conn, const std::string& method, HttpResponse& out, bool& reusable,
                   bool& received_any, std::string& err) {
    Reader in(conn);
    reusable = false;
    received_any = false;
    std::string status_line;
    while (true) {
        out = HttpResponse{};
        do {
            if (!in.line(status_line)) {
                received_any = in.received_any();
                if (!in.error().empty()) {
                    err = in.error();
                } else {
                    err = in.received_any() ? "malformed response from the server" : "no response from the server";
                }
                return false;
            }
        } while (trim(status_line).empty());
        received_any = true;
        status_line = trim(status_line);
        size_t space = status_line.find(' ');
        if (status_line.compare(0, 5, "HTTP/") != 0 || space == std::string::npos) {
            err = "malformed status line: " + status_line;
            return false;
        }
        out.status = std::atoi(status_line.c_str() + space + 1);
        std::string line;
        while (true) {
            if (!in.line(line)) {
                err = in.error().empty() ? "malformed response from the server" : in.error();
                return false;
            }
            if (trim(line).empty()) break;
            size_t colon = line.find(':');
            if (colon == std::string::npos) continue;
            std::string key = to_lower(trim(line.substr(0, colon)));
            std::string value = trim(line.substr(colon + 1));
            if (key == "set-cookie") out.set_cookies.push_back(value);
            out.headers[key] = value;
        }
        if (out.status >= 100 && out.status < 200) continue;
        break;
    }

    std::string connection = to_lower(header_of(out, "connection"));
    bool keep_alive = status_line.compare(0, 8, "HTTP/1.0") == 0
                          ? connection.find("keep-alive") != std::string::npos
                          : connection.find("close") == std::string::npos;
    bool complete = true;
    std::string length_text = header_of(out, "content-length");
    if (method == "HEAD" || out.status == 204 || out.status == 304) {
    } else if (to_lower(header_of(out, "transfer-encoding")).find("chunked") != std::string::npos) {
        while (true) {
            std::string size_line;
            if (!in.line(size_line)) {
                complete = false;
                break;
            }
            unsigned long long size = std::strtoull(size_line.c_str(), nullptr, 16);
            if (size == 0) {
                std::string trailer;
                while (in.line(trailer) && !trailer.empty()) {
                }
                break;
            }
            if (out.body.size() + size > kMaxResponseBytes) {
                err = "response too large";
                return false;
            }
            std::string crlf;
            if (!in.read((size_t)size, out.body) || !in.line(crlf)) {
                complete = false;
                break;
            }
        }
    } else if (!length_text.empty()) {
        long long length = std::max(0LL, std::atoll(length_text.c_str()));
        if ((unsigned long long)length > kMaxResponseBytes) {
            err = "response too large";
            return false;
        }
        if (t_progress) t_progress->total = length;
        out.body.reserve((size_t)length);
        if (!in.read((size_t)length, out.body)) complete = false;
    } else {
        if (!in.read_to_end(out.body)) {
            err = in.error().empty() ? "the download was stopped" : in.error();
            return false;
        }
        keep_alive = false;
    }
    if (cancelled()) {
        err = "cancelled";
        return false;
    }
    if (!in.error().empty()) {
        err = in.error();
        return false;
    }
    reusable = keep_alive && complete && in.buffered() == 0;

    std::string encoding = header_of(out, "content-encoding");
    if (!encoding.empty() && !out.body.empty()) {
        std::string decode_err;
        if (decode_content(encoding, out.body, decode_err)) {
            out.headers.erase("content-encoding");
            out.headers.erase("content-length");
        } else {
            std::printf("%s\n", decode_err.c_str());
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
    long long expires = 0;  // Unix time; 0 = session cookie, forgotten when Vasco closes
};

std::string cookie_file_path() {
    if (private_mode()) return "";
    return profile_path("cookies.txt");
}

// One cookie per line: domain, host-only, path, secure, expires, name, value (tab separated).
std::vector<Cookie> load_cookies() {
    std::vector<Cookie> jar;
    std::string path = cookie_file_path();
    if (path.empty()) return jar;
    std::ifstream in(path, std::ios::binary);
    long long now = (long long)std::time(nullptr);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::vector<std::string> f;
        size_t start = 0;
        for (;;) {
            size_t tab = line.find('\t', start);
            f.push_back(line.substr(start, tab == std::string::npos ? std::string::npos : tab - start));
            if (tab == std::string::npos) break;
            start = tab + 1;
        }
        if (f.size() != 7 || f[0].empty() || f[5].empty()) continue;
        Cookie c;
        c.domain = f[0];
        c.host_only = f[1] == "1";
        c.path = f[2].empty() ? "/" : f[2];
        c.secure = f[3] == "1";
        c.expires = std::strtoll(f[4].c_str(), nullptr, 10);
        c.name = f[5];
        c.value = f[6];
        if (c.expires > now) jar.push_back(std::move(c));
    }
    return jar;
}

std::vector<Cookie>& cookie_jar() {
    static std::vector<Cookie> jar = load_cookies();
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

long long days_from_civil(int y, int m, int d) {
    y -= m <= 2;
    const long long era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (unsigned)((153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1);
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (long long)doe - 719468;
}

// Cookie dates in any of the usual shapes ("Wed, 21 Oct 2026 07:28:00 GMT",
// "Wednesday, 21-Oct-26 07:28:00 GMT", ...) as Unix time; -1 when it cannot be read.
long long parse_cookie_date(const std::string& text) {
    static const char* const months[] = {"jan", "feb", "mar", "apr", "may", "jun",
                                         "jul", "aug", "sep", "oct", "nov", "dec"};
    int day = -1, month = -1, year = -1, hh = -1, mm = 0, ss = 0;
    auto take = [&](const std::string& t) {
        if (t.empty()) return;
        if (t.find(':') != std::string::npos) {
            int a = 0, b = 0, c = 0;
            if (hh < 0 && std::sscanf(t.c_str(), "%d:%d:%d", &a, &b, &c) >= 2) {
                hh = a;
                mm = b;
                ss = c;
            }
            return;
        }
        if (std::isdigit((unsigned char)t[0])) {
            size_t digits = t.find_first_not_of("0123456789");
            if (digits == std::string::npos) digits = t.size();
            int n = std::atoi(t.c_str());
            if (day < 0 && digits <= 2) {
                day = n;
            } else if (year < 0 && digits >= 2 && digits <= 4) {
                year = n;
            }
            return;
        }
        if (month < 0 && t.size() >= 3) {
            std::string m = to_lower(t.substr(0, 3));
            for (int i = 0; i < 12; i++) {
                if (m == months[i]) month = i;
            }
        }
    };
    std::string token;
    for (char c : text) {
        if (std::isalnum((unsigned char)c) || c == ':') {
            token += c;
        } else {
            take(token);
            token.clear();
        }
    }
    take(token);
    if (year >= 70 && year <= 99) year += 1900;
    if (year >= 0 && year <= 69) year += 2000;
    if (day < 1 || day > 31 || month < 0 || year < 1601 || hh < 0 || hh > 23 || mm > 59 || ss > 59) return -1;
    return days_from_civil(year, month + 1, day) * 86400 + hh * 3600 + mm * 60 + ss;
}

// Writes the persistent cookies; called with cookie_mutex() held. Session cookies stay in memory only.
void save_cookies() {
    std::string path = cookie_file_path();
    if (path.empty()) return;
    long long now = (long long)std::time(nullptr);
    std::string tmp = path + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return;
        for (const Cookie& c : cookie_jar()) {
            if (c.expires <= now) continue;
            if ((c.name + c.value + c.domain + c.path).find_first_of("\t\r\n") != std::string::npos) continue;
            out << c.domain << '\t' << (c.host_only ? "1" : "0") << '\t' << c.path << '\t'
                << (c.secure ? "1" : "0") << '\t' << c.expires << '\t' << c.name << '\t' << c.value << '\n';
        }
        if (!out) return;
    }
    std::remove(path.c_str());
    std::rename(tmp.c_str(), path.c_str());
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

    long long now = (long long)std::time(nullptr);
    const long long kMaxLifetime = 400LL * 86400;  // browsers cap cookie lifetimes at 400 days
    bool has_max_age = false;
    long long max_age_at = 0;
    long long expires_at = 0;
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
            char* end = nullptr;
            long long seconds = std::strtoll(value.c_str(), &end, 10);
            if (end != value.c_str()) {
                has_max_age = true;
                max_age_at = seconds <= 0 ? -1 : now + std::min(seconds, kMaxLifetime);
            }
        } else if (key == "expires") {
            long long at = parse_cookie_date(value);
            if (at >= 0) expires_at = at <= now ? -1 : std::min(at, now + kMaxLifetime);
        } else if (key == "secure") {
            cookie.secure = true;
        }
    }

    cookie.expires = has_max_age ? max_age_at : expires_at;  // -1: already expired (a delete)
    bool changed_saved = cookie.expires > 0;
    std::vector<Cookie>& jar = cookie_jar();
    for (size_t i = 0; i < jar.size();) {
        if (jar[i].name == cookie.name && jar[i].domain == cookie.domain &&
            jar[i].path == cookie.path) {
            if (jar[i].expires > 0) changed_saved = true;
            jar.erase(jar.begin() + i);
        } else {
            i++;
        }
    }
    if (cookie.expires >= 0) jar.push_back(cookie);
    if (changed_saved) save_cookies();
}

std::string cookie_header(const Url& url) {
    std::lock_guard<std::mutex> lock(cookie_mutex());
    std::string path = url.path.substr(0, url.path.find('?'));
    std::string out;
    long long now = (long long)std::time(nullptr);
    for (const Cookie& cookie : cookie_jar()) {
        if (cookie.expires > 0 && cookie.expires <= now) continue;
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

// The usual "Mozilla/5.0 (platform)" prefix every browser sends, then Vasco's own name.
// Set VASCO_USER_AGENT to send something else.
const std::string& user_agent() {
    static const std::string ua = [] {
        const char* custom = std::getenv("VASCO_USER_AGENT");
        if (custom && *custom) return std::string(custom);
#ifdef _WIN32
        return std::string("Mozilla/5.0 (Windows NT 10.0; Win64; x64) Vasco/0.1");
#else
        return std::string("Mozilla/5.0 (X11; Linux x86_64) Vasco/0.1");
#endif
    }();
    return ua;
}

struct IdleConnection {
    std::string key;
    std::unique_ptr<Connection> conn;
    std::chrono::steady_clock::time_point since;
};

std::mutex& idle_mutex() {
    static auto* m = new std::mutex;
    return *m;
}

std::vector<IdleConnection>& idle_pool() {
    static auto* pool = new std::vector<IdleConnection>;
    return *pool;
}

std::string connection_key(const Url& url) {
    return url.scheme + "://" + url.host + ":" + std::to_string(url.port);
}

std::unique_ptr<Connection> take_idle(const std::string& key) {
    std::lock_guard<std::mutex> lock(idle_mutex());
    auto& pool = idle_pool();
    auto now = std::chrono::steady_clock::now();
    std::unique_ptr<Connection> found;
    for (size_t i = pool.size(); i-- > 0;) {
        bool expired = now - pool[i].since > std::chrono::seconds(kIdleSeconds);
        if (!found && !expired && pool[i].key == key) {
            found = std::move(pool[i].conn);
            pool.erase(pool.begin() + (long)i);
        } else if (expired) {
            pool.erase(pool.begin() + (long)i);
        }
    }
    return found;
}

void keep_idle(const std::string& key, std::unique_ptr<Connection> conn) {
    std::lock_guard<std::mutex> lock(idle_mutex());
    auto& pool = idle_pool();
    pool.push_back(IdleConnection{key, std::move(conn), std::chrono::steady_clock::now()});
    while (pool.size() > kMaxIdleConnections) pool.erase(pool.begin());
}

std::unique_ptr<Connection> open_connection(const Url& url, std::string& err) {
    auto conn = std::make_unique<Connection>();
    conn->sock = connect_to(url.host, url.port, err);
    if (conn->sock == kBadSocket) return nullptr;
    set_timeouts(conn->sock);
    if (url.scheme == "https" && !start_tls(*conn, url.host, err)) return nullptr;
    return conn;
}

using HeaderList = std::vector<std::pair<std::string, std::string>>;

bool fetch_once(const std::string& method, const Url& url, const std::string& body,
                const std::string& content_type, const Url* referer, const HeaderList& extra,
                HttpResponse& out, std::string& err) {
    if (!init_sockets(err)) return false;

    bool secure = url.scheme == "https";
    std::string host = url.host;
    if (url.port != (secure ? 443 : 80)) host += ":" + std::to_string(url.port);
    bool has_body = method != "GET" && method != "HEAD";
    bool custom_accept = false;
    for (const auto& h : extra) custom_accept = custom_accept || to_lower(h.first) == "accept";
    std::string request = method + " " + url.path + " HTTP/1.1\r\n"
                          "Host: " + host + "\r\n"
                          "User-Agent: " + user_agent() + "\r\n";
    if (!custom_accept) request += "Accept: text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8\r\n";
    request += "Accept-Language: en-US,en;q=0.9\r\n"
               "Accept-Encoding: gzip, deflate, br\r\n";
    std::string cookies = cookie_header(url);
    if (!cookies.empty()) request += "Cookie: " + cookies + "\r\n";
    if (referer && referer->scheme != "about") {
        request += "Referer: " + referer->to_string() + "\r\n";
        if (has_body) request += "Origin: " + origin_of(*referer) + "\r\n";
    }
    if (has_body) {
        if (!content_type.empty()) request += "Content-Type: " + content_type + "\r\n";
        request += "Content-Length: " + std::to_string(body.size()) + "\r\n";
    }
    for (const auto& h : extra) request += h.first + ": " + h.second + "\r\n";
    request += "Connection: keep-alive\r\n\r\n";
    request += body;

    std::string key = connection_key(url);
    for (int attempt = 0; attempt < 2; attempt++) {
        std::unique_ptr<Connection> conn;
        if (attempt == 0) conn = take_idle(key);
        bool reused = conn != nullptr;
        if (!conn) {
            conn = open_connection(url, err);
            if (!conn) return false;
        }
        if (t_progress) {
            t_progress->received = 0;
            t_progress->total = -1;
        }
        bool reusable = false;
        bool received_any = false;
        std::string read_err;
        if (send_all(*conn, request) && read_response(*conn, method, out, reusable, received_any, read_err)) {
            for (const std::string& set_cookie : out.set_cookies) store_cookie(url, set_cookie);
            if (reusable) keep_idle(key, std::move(conn));
            return true;
        }
        if (cancelled()) {
            err = "cancelled";
            return false;
        }
        // A kept-alive connection the server already closed: try once more on a new one.
        if (reused && !received_any) continue;
        err = read_err.empty() ? "connection to " + url.host + " failed" : read_err;
        return false;
    }
    err = "connection to " + url.host + " failed";
    return false;
}

bool fetch_cached(const std::string& method, const Url& url, const std::string& body,
                  const std::string& content_type, const Url* referer, HttpResponse& out,
                  std::string& err) {
    std::string key = cache_key(url.to_string());
    if (method != "GET") {
        bool ok = fetch_once(method, url, body, content_type, referer, {}, out, err);
        if (ok && out.status < 400) cache_remove(key);
        return ok;
    }
    CacheEntry entry;
    bool have = cache_lookup(key, entry);
    if (have && entry.fresh() && !t_revalidate) {
        out = entry.response();
        return true;
    }
    HeaderList extra;
    if (have && !entry.etag.empty()) extra.push_back({"If-None-Match", entry.etag});
    if (have && !entry.last_modified.empty()) extra.push_back({"If-Modified-Since", entry.last_modified});
    if (!fetch_once("GET", url, "", "", referer, extra, out, err)) {
        if (have && !cancelled()) {
            std::printf("network error (%s), using the cached copy of %s\n", err.c_str(), key.c_str());
            out = entry.response();
            err.clear();
            return true;
        }
        return false;
    }
    if (out.status == 304 && have) {
        CacheEntry renewed;
        out = cache_refresh(key, out, renewed) ? renewed.response() : entry.response();
        return true;
    }
    if (out.status == 200) {
        cache_store(key, out);
    } else if (have) {
        cache_remove(key);
    }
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

        if (!t_navigation && adblock_blocks(current)) {
            err = "blocked by the ad blocker";
            return false;
        }
        if (!fetch_cached(method, current, body, content_type, referer, out, err)) return false;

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

bool http_get_range(const Url& url, long long first, long long last, const Url* referer, HttpResponse& out,
                    Url& final_url, std::string& err) {
    err.clear();
    Url current = url;
    for (int hop = 0; hop <= 5; hop++) {
        final_url = current;
        if (current.scheme != "http" && current.scheme != "https") {
            err = "unsupported scheme: " + current.scheme;
            return false;
        }
        if (adblock_blocks(current)) {
            err = "blocked by the ad blocker";
            return false;
        }
        std::string range = "bytes=" + std::to_string(first) + "-" + (last >= first ? std::to_string(last) : "");
        HeaderList extra{{"Range", range}};
        if (!fetch_once("GET", current, "", "", referer, extra, out, err)) return false;
        auto location = out.headers.find("location");
        if (out.status >= 300 && out.status < 400 && location != out.headers.end()) {
            Url next;
            if (!resolve_url(current, location->second, next, err)) return false;
            current = next;
            continue;
        }
        return true;
    }
    err = "too many redirects";
    return false;
}

bool http_fetch(const std::string& method_in, const Url& url, const std::string& body_in, const HttpHeaders& headers,
                const Url* referer, HttpResponse& out, Url& final_url, std::string& err) {
    static const char* const kForbidden[] = {
        "host", "connection", "content-length", "cookie", "cookie2", "user-agent", "accept-encoding",
        "accept-language", "accept-charset", "referer", "origin", "transfer-encoding", "te", "trailer",
        "keep-alive", "upgrade", "expect", "via", "date", "dnt", "access-control-request-headers",
        "access-control-request-method"};
    std::string method = method_in;
    std::string body = body_in;
    std::string content_type;
    HeaderList extra;
    for (const auto& h : headers) {
        std::string name = to_lower(trim(h.first));
        if (name.empty() || name.find_first_of("\r\n: ") != std::string::npos ||
            h.second.find_first_of("\r\n") != std::string::npos) {
            continue;
        }
        if (name == "content-type") {
            content_type = h.second;
            continue;
        }
        bool forbidden = name.rfind("proxy-", 0) == 0 || name.rfind("sec-", 0) == 0;
        for (const char* f : kForbidden) forbidden = forbidden || name == f;
        if (!forbidden) extra.push_back({name, h.second});
    }
    if (content_type.empty() && method != "GET" && method != "HEAD" && !body.empty()) {
        content_type = "text/plain;charset=UTF-8";
    }
    err.clear();
    Url current = url;
    for (int hop = 0; hop <= 5; hop++) {
        final_url = current;
        if (current.scheme != "http" && current.scheme != "https") {
            err = "unsupported scheme: " + current.scheme;
            return false;
        }
        if (adblock_blocks(current)) {
            err = "blocked by the ad blocker";
            return false;
        }
        bool ok = method == "GET" && extra.empty()
                      ? fetch_cached("GET", current, "", "", referer, out, err)
                      : fetch_once(method, current, body, content_type, referer, extra, out, err);
        if (!ok) return false;
        auto location = out.headers.find("location");
        if (out.status >= 300 && out.status < 400 && location != out.headers.end()) {
            Url next;
            if (!resolve_url(current, location->second, next, err)) return false;
            if (out.status != 307 && out.status != 308 && method != "GET" && method != "HEAD") {
                method = "GET";
                body.clear();
                content_type.clear();
            }
            current = next;
            continue;
        }
        return true;
    }
    err = "too many redirects";
    return false;
}

void http_set_thread_progress(HttpProgress* progress) { t_progress = progress; }

void http_set_thread_revalidate(bool revalidate) { t_revalidate = revalidate; }

void http_set_thread_navigation(bool navigation) { t_navigation = navigation; }

void clear_cookies() {
    std::lock_guard<std::mutex> lock(cookie_mutex());
    cookie_jar().clear();
    save_cookies();
}
