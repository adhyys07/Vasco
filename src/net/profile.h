#pragma once
#include <string>

std::string profile_dir();
std::string profile_path(const std::string& name);
bool make_dir(const std::string& path);

bool private_mode();
void set_private_mode(bool on);