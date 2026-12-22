#pragma once
#include "net/url.h"

std::string storage_origin(const Url& url);
std::string local_storage_load(const std::string& origin);
void local_storage_save(const std::string& origin, const std::string& json);
void local_storage_clear();