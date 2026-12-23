#pragma once
#include <string>

// When Vasco crashes, starts a new copy with --recovered so the last session comes back.
// recovered: this copy was itself started that way. If it crashes again within 30 seconds the
// handler gives up instead of restarting forever.
void install_crash_handler(const std::string& exe, bool recovered);
