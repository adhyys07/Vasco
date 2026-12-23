#include "net/passwords.h"

#include <cstdio>
#include <fstream>
#include <algorithm>
#include <cstdlib>
#include <iterator>

#ifdef _WIN32
#include <windows.h>
#include <wincrypt.h>
#endif

namespace {

const char kMagic[] = "VASCOPW1";

std::string escape(const std::string& s) {
    std::string out;
    for (char c : s) {
        if (c == '%' || c == '\t' || c == '\n' || c == '\r') {
            char buf[4];
            std::snprintf(buf, sizeof(buf), "%%%02X", (unsigned char)c);
            out += buf;
        } else {
            out += c;
        }
    }
    return out;
}

std::string unescape(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '%' && i + 2 < s.size()) {
            out += (char)std::strtol(s.substr(i + 1, 2).c_str(), nullptr, 16);
            i += 2;
        } else {
            out += s[i];
        }
    }
    return out;
}

#ifdef _WIN32
bool protect(const std::string& plain, std::string& out) {
    DATA_BLOB in{(DWORD)plain.size(), (BYTE*)plain.data()};
    DATA_BLOB blob{};
    if (!CryptProtectData(&in, L"Vasco passwords", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &blob)) return false;
    out.assign(reinterpret_cast<const char*>(blob.pbData), blob.cbData);
    LocalFree(blob.pbData);
    return true;
}

bool unprotect(const std::string& sealed, std::string& out) {
    DATA_BLOB in{(DWORD)sealed.size(), (BYTE*)sealed.data()};
    DATA_BLOB blob{};
    if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &blob)) return false;
    out.assign(reinterpret_cast<const char*>(blob.pbData), blob.cbData);
    SecureZeroMemory(blob.pbData, blob.cbData);
    LocalFree(blob.pbData);
    return true;
}
#endif

}  // namespace

bool PasswordStore::supported() {
#ifdef _WIN32
    return true;
#else
    return false;
#endif
}

void PasswordStore::load(const std::string& path) {
    path_ = path;
    logins_.clear();
#ifdef _WIN32
    std::ifstream in(path, std::ios::binary);
    if (!in) return;
    std::string sealed((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::string plain;
    if (!unprotect(sealed, plain) || plain.compare(0, sizeof(kMagic) - 1, kMagic) != 0) {
        std::printf("passwords: %s could not be read\n", path.c_str());
        return;
    }
    size_t at = plain.find('\n');
    while (at != std::string::npos && at + 1 < plain.size()) {
        size_t end = plain.find('\n', at + 1);
        std::string line = plain.substr(at + 1, end == std::string::npos ? std::string::npos : end - at - 1);
        at = end;
        size_t a = line.find('\t');
        size_t b = a == std::string::npos ? a : line.find('\t', a + 1);
        size_t c = b == std::string::npos ? b : line.find('\t', b + 1);
        if (c == std::string::npos) continue;
        SavedLogin login;
        login.origin = unescape(line.substr(0, a));
        login.username = unescape(line.substr(a + 1, b - a - 1));
        login.password = unescape(line.substr(b + 1, c - b - 1));
        login.never = line.substr(c + 1) == "never";
        logins_.push_back(std::move(login));
    }
    std::fill(plain.begin(), plain.end(), '\0');
#endif
}

bool PasswordStore::save() const {
#ifdef _WIN32
    if (path_.empty()) return false;
    std::string plain = std::string(kMagic) + "\n";
    for (const SavedLogin& l : logins_) {
        plain += escape(l.origin) + "\t" + escape(l.username) + "\t" + escape(l.password) + "\t" +
                 (l.never ? "never" : "login") + "\n";
    }
    std::string sealed;
    bool ok = protect(plain, sealed);
    std::fill(plain.begin(), plain.end(), '\0');
    if (!ok) return false;
    std::string tmp = path_ + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out.write(sealed.data(), (std::streamsize)sealed.size());
        if (!out) return false;
    }
    std::remove(path_.c_str());
    return std::rename(tmp.c_str(), path_.c_str()) == 0;
#else
    return false;
#endif
}

std::vector<const SavedLogin*> PasswordStore::for_origin(const std::string& origin) const {
    std::vector<const SavedLogin*> out;
    for (const SavedLogin& l : logins_) {
        if (!l.never && l.origin == origin) out.push_back(&l);
    }
    return out;
}

bool PasswordStore::is_never(const std::string& origin) const {
    for (const SavedLogin& l : logins_) {
        if (l.never && l.origin == origin) return true;
    }
    return false;
}

bool PasswordStore::has(const std::string& origin, const std::string& username, const std::string& password) const {
    for (const SavedLogin& l : logins_) {
        if (!l.never && l.origin == origin && l.username == username && l.password == password) return true;
    }
    return false;
}

void PasswordStore::remember(const std::string& origin, const std::string& username, const std::string& password) {
    for (SavedLogin& l : logins_) {
        if (!l.never && l.origin == origin && l.username == username) {
            l.password = password;
            save();
            return;
        }
    }
    logins_.push_back(SavedLogin{origin, username, password, false});
    save();
}

void PasswordStore::never(const std::string& origin) {
    if (is_never(origin)) return;
    logins_.push_back(SavedLogin{origin, "", "", true});
    save();
}

void PasswordStore::remove(size_t index) {
    if (index >= logins_.size()) return;
    logins_.erase(logins_.begin() + (long)index);
    save();
}

void PasswordStore::clear() {
    logins_.clear();
    save();
}
