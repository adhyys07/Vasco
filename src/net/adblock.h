#pragma once
#include <string>
#include <cstddef>

#include "net/url.h"

void adblock_load();
void adblock_set_enabled(bool on);
bool adblock_enabled();
bool adblock_blocks(const Url& url);
long long adblock_blocked_count();
size_t adblock_rule_count();