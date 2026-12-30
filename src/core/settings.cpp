#include "settings.hpp"

#include <algorithm>
#include <cstdio>

#include <nlohmann/json.hpp>

namespace pp {

Settings loadSettings(const std::string &path, const Settings &defaults) {
    Settings out = defaults;
    std::FILE *file = std::fopen(path.c_str(), "rb");
    if (!file) return out;
    char buffer[1024];
    const size_t size = std::fread(buffer, 1, sizeof buffer, file);
    std::fclose(file);
    const auto json = nlohmann::json::parse(buffer, buffer + size, nullptr, false);
    if (!json.is_object()) return out;
    auto number = [&](const char *key, int least, int most, int &value) {
        const auto found = json.find(key);
        if (found == json.end() || !found->is_number_integer()) return;
        const auto read = found->get<double>();
        if (read >= least && read <= most) value = int(read);
    };
    number("subtitlePercent", 50, 200, out.subtitlePercent);
    number("boost", 0, 20, out.boost);
    if (const auto height = json.find("dockedHeight"); height != json.end() && *height == 720) out.dockedHeight = 720;
    auto flag = [&](const char *key, bool &value) {
        if (const auto found = json.find(key); found != json.end() && found->is_boolean()) value = found->get<bool>();
    };
    flag("subtitles", out.subtitles);
    flag("autoUpdate", out.autoUpdate);
    flag("autoNext", out.autoNext);
    flag("replaySubtitles", out.replaySubtitles);
    auto language = [&](const char *key, std::string &value) {
        const auto found = json.find(key);
        if (found == json.end() || !found->is_string()) return;
        const auto code = found->get<std::string>();
        const bool letters = std::all_of(code.begin(), code.end(), [](char c) { return c >= 'a' && c <= 'z'; });
        if (letters && (code.empty() || code.size() == 2 || code.size() == 3)) value = code;
    };
    language("audioLanguage", out.audioLanguage);
    language("subtitleLanguage", out.subtitleLanguage);
    return out;
}

bool saveSettings(const std::string &path, const Settings &settings, const Settings &defaults) {
    nlohmann::json json{{"subtitlePercent", settings.subtitlePercent},
                        {"boost", settings.boost},
                        {"dockedHeight", settings.dockedHeight},
                        {"subtitles", settings.subtitles},
                        {"autoNext", settings.autoNext},
                        {"replaySubtitles", settings.replaySubtitles}};
    if (settings.audioLanguage != defaults.audioLanguage) json["audioLanguage"] = settings.audioLanguage;
    if (settings.subtitleLanguage != defaults.subtitleLanguage) json["subtitleLanguage"] = settings.subtitleLanguage;
    if (settings.autoUpdate != defaults.autoUpdate) json["autoUpdate"] = settings.autoUpdate;
    const auto text = json.dump(2) + "\n";
    std::FILE *file = std::fopen(path.c_str(), "wb");
    if (!file) return false;
    const bool written = std::fwrite(text.data(), 1, text.size(), file) == text.size();
    return std::fclose(file) == 0 && written;
}

} // namespace pp
