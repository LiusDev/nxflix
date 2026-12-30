// The titles the user keeps for later.
#pragma once
#include <string>
#include <vector>

#include "models.hpp"

namespace pp {

class MyList {
public:
    static constexpr size_t maxTitles = 200;

    bool has(const std::string &id) const;
    void toggle(const MediaSummary &title); // adds in front, or removes
    // Takes over what the server says now. False if that is nothing new.
    bool update(const MediaSummary &title);
    const std::vector<MediaSummary> &titles() const { return titles_; }

    static MyList load(const std::string &path); // empty if missing or damaged
    bool save(const std::string &path) const;

private:
    std::vector<MediaSummary> titles_; // latest first
};

} // namespace pp
