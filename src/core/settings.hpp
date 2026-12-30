// Choices made in the app, kept apart from config.json, which the user edits.
#pragma once
#include <string>

namespace pp {

struct Settings {
    int subtitlePercent = 100; // 50-200
    int dockedHeight = 1080;   // or 720: the quality to play on the TV
};

Settings loadSettings(const std::string &path); // defaults if missing or damaged
bool saveSettings(const std::string &path, const Settings &settings);

} // namespace pp
