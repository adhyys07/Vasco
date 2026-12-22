#pragma once
#include <memory>
#include <string>
#include <tuple>
#include <vector>

#include "css/css.h"

struct WebFontFace
{
    int family = 0;
    int weight_min = 0;
    int weight_max = 400;
    bool italic = false;
    bool latin = true;
    std::string url;
    std::vector<std::string> fallbacks;
    std::shared_ptr<const std::string> bytes;
};

using FontUse = std::tuple<int, int, bool>;

namespace webfonts {

void reset(const std::vector<Stylesheet>& sheets);
int resolve_family(const std::string& font_family);
std::vector<std::string> urls_for(const std::vector<FontUse>& uses);
bool deliver(const std::string& url, std::shared_ptr<const std::string> bytes);
bool fail(const std::string& url);
const WebFontFace* match(int family, int weight, bool italic);
int generation();

}