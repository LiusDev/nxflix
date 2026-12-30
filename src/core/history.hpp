// Where the user stopped in the titles watched last.
#pragma once
#include <string>
#include <vector>

#include "models.hpp"

namespace pp {

class History {
public:
    static constexpr size_t maxTitles = 30, maxPlaces = 20; // places are episodes of one title

    struct Place {
        std::string episode; // empty for a movie
        double position = 0, duration = 0; // seconds
        // The credits count as the end: the last 4 %, but at most five minutes.
        bool finished() const;
    };
    // A title to go on with.
    struct Going {
        MediaSummary title;
        std::string episode;        // empty for a movie
        int season = 0, number = 0; // of that episode; 0, 0 = unknown
        double position = 0, duration = 0; // 0 = not begun
    };

    // Null when there is nothing to go back to.
    const Place *find(const std::string &title, const std::string &episode) const;
    // The episode to go on with, or "".
    std::string episodeOf(const std::string &title) const;
    // Call when playback stops, and now and then before. Near the end the place
    // is dropped, and `next` ("" = none) becomes the episode to go on with.
    void watched(const std::string &title, const Place &place, const std::string &next);

    // Latest first, without the hidden ones and those that nothing is known of.
    std::vector<Going> going() const;
    // Hides a title from going() until it is watched again. Its places stay.
    void hide(const std::string &title);
    // Takes over what the server says now. False if that is nothing new.
    bool describe(const MediaDetails &details);
    std::vector<std::string> undescribed() const; // for example, saved by version 1.0

    static History load(const std::string &path); // empty if missing or damaged
    bool save(const std::string &path) const;

private:
    struct Title {
        std::string id, episode; // the episode to go on with
        std::vector<Place> places; // latest first
        MediaSummary about = {};   // no title = unknown
        std::string numbered = {}; // the episode that has these numbers
        int season = 0, number = 0;
        bool hidden = false;
    };
    std::vector<Title> titles_; // latest first
};

} // namespace pp
