// Where the user stopped in the titles watched last.
#pragma once
#include <string>
#include <vector>

namespace pp {

class History {
public:
    static constexpr size_t maxTitles = 30, maxPlaces = 20; // places are episodes of one title

    struct Place {
        std::string episode; // empty for a movie
        double position = 0, duration = 0; // seconds
    };

    // Null when there is nothing to go back to.
    const Place *find(const std::string &title, const std::string &episode) const;
    // The episode to go on with, or "".
    std::string episodeOf(const std::string &title) const;
    // Call when playback stops, and now and then before. Near the end the place
    // is dropped, and `next` ("" = none) becomes the episode to go on with.
    void watched(const std::string &title, const Place &place, const std::string &next);

    static History load(const std::string &path); // empty if missing or damaged
    bool save(const std::string &path) const;

private:
    struct Title {
        std::string id, episode; // the episode to go on with
        std::vector<Place> places; // latest first
    };
    std::vector<Title> titles_; // latest first
};

} // namespace pp
