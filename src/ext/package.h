#pragma once
#include <map>
#include <string>

using FileMap = std::map<std::string, std::string>;
bool unpack_package(const std::string& data, FileMap& files, std::string& err);
