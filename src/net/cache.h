#pragma once
#include <map>
#include <string>

#include "net/http.h";

struct CacheEntry
{
    int status = 0;
    std::map<std::string, std::string> headers;
    std::string body;
    long long stored = 0;
    long long expires = 0;
    std::string etag;
    std::string last_modified;

    bool fresh() const;
    HttpResponse response() const;
};

std::string cache_key(const std::string& url);
bool cache_lookup(const std::string& key, CacheEntry& out);
void cache_store(const std::string& key, const HttpResponse& response);
bool cache_refresh(const std::string& key, const HttpResponse& not_modified, CacheEntry& out);
void cache_remove(const std::string& key);
void cache_clear();
long long cache_disk_bytes();