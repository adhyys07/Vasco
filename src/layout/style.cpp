#include "layout/style.h"

#include <initializer_list>

bool is_void_element(const std::string& tag) {
    static const std::initializer_list<const char*> tags = {
        "area", "base", "br",    "col",   "embed", "hr",    "img",    "input",
        "link", "meta", "param", "source", "track", "wbr", "nextid", "isindex"};
    for (const char* t : tags) {
        if (tag == t) return true;
    }
    return false;
}
