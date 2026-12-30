// Choices made in the app, kept apart from config.json, which the user edits and
// which gives the defaults of some.
#pragma once
#include <string>

namespace pp {

struct Settings {
    int subtitlePercent = 100; // 50-200
    int boost = 8;             // dB added to the sound in the hand: 0-20
    int dockedHeight = 1080;   // or 720: the quality to play on the TV
    bool subtitles = true;     // whether a title starts with them
    std::string audioLanguage, subtitleLanguage; // like those in config.json
    bool autoUpdate = true;
    bool autoNext = true;        // the next episode follows by itself
    bool replaySubtitles = true; // for a moment after going back, when they are off
};

Settings loadSettings(const std::string &path, const Settings &defaults = {}); // the defaults if missing or damaged
// Leaves out languages and autoUpdate where they equal the defaults, so that a
// later change to config.json still counts.
bool saveSettings(const std::string &path, const Settings &settings, const Settings &defaults = {});

} // namespace pp
