#pragma once
#include <map>
#include <string>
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