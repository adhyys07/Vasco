#pragma once
#include <string>
#include <vector>

// Saved logins, kept in passwords.dat in the profile. On Windows the file is encrypted with DPAPI
// (CryptProtectData), so only this Windows user on this computer can read it. Elsewhere there is
// no safe place to keep them, and nothing is saved.
struct SavedLogin {
    std::string origin;    // scheme://host[:port]
    std::string username;
    std::string password;
    bool never = false;    // "Never for this site"
};

class PasswordStore {
public:
    static bool supported();
    void load(const std::string& path);
    bool save() const;

    std::vector<const SavedLogin*> for_origin(const std::string& origin) const;
    bool is_never(const std::string& origin) const;
    // True if this exact login is already saved.
    bool has(const std::string& origin, const std::string& username, const std::string& password) const;
    void remember(const std::string& origin, const std::string& username, const std::string& password);
    void never(const std::string& origin);
    void remove(size_t index);
    void clear();
    const std::vector<SavedLogin>& all() const { return logins_; }

private:
    std::string path_;
    std::vector<SavedLogin> logins_;
};
