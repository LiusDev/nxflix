#pragma once
#include <string>
#include <vector>

#include "url.hpp"

namespace pp {

// Which JSON API the server speaks. See "Server API" in README.md.
enum class ServerApi { Personal, Backend };

struct Config {
    ServerApi api = ServerApi::Personal;
    Url server; // path always ends with '/'
    std::string apiKey;
    std::string preferredAudioLanguage;
    std::string preferredSubtitleLanguage;
    int maxHeightHandheld = 720;
    int maxHeightDocked = 1080;
    bool autoUpdate = true;
};

struct ConfigResult {
    Config config;
    std::vector<std::string> errors; // each one says what to change; empty = valid
    bool ok() const { return errors.empty(); }
};

ConfigResult parseConfig(const std::string &json);
ConfigResult loadConfig(const std::string &path);

} // namespace pp
