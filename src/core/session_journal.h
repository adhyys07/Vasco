#pragma once
#include <string>

// Records are length-prefixed and checksummed. Recovery ignores an incomplete tail.
class SessionJournal {
public:
    explicit SessionJournal(std::string path);
    bool append(const std::string& snapshot) const;
    bool recover(std::string& snapshot) const;
private:
    std::string path_;
};
