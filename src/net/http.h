#pragma once
#include <atomic>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "net/url.h"

struct HttpResponse {
    int status = 0;
    std::map<std::string, std::string> headers;
    std::vector<std::string> set_cookies;
    std::string body;
};

bool http_get(const Url& url, HttpResponse& out, Url& final_url, std::string& err,
              int max_redirects = 5);
 
void clear_cookies();

bool http_post(const Url& url, const std::string& body, const std::string& content_type,
               const Url& referer, HttpResponse& out, Url& final_url, std::string& err,
               int max_redirects = 5);


struct HttpProgress {
    std::atomic<long long> received{0};
    std::atomic<long long> total{-1};
    std::atomic<bool> cancel{false};
};

bool http_get_range(const Url& url, long long first, long long last, const Url* referer, HttpResponse& out,
                    Url& final_url, std::string& err);

using HttpHeaders = std::vector<std::pair<std::string, std::string>>;

bool http_fetch(const std::string& method, const Url& url, const std::string& body, const HttpHeaders& headers,
                const Url* referer, HttpResponse& out, Url& final_url, std::string& err);

void http_set_thread_progress(HttpProgress* progress);
void http_set_thread_revalidate(bool revalidate);
void http_set_thread_navigation(bool navigation);
