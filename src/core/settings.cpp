#include "settings.hpp"

#include <cstdio>

#include <nlohmann/json.hpp>

namespace pp {

Settings loadSettings(const std::string &path) {
    Settings out;
    std::FILE *file = std::fopen(path.c_str(), "rb");
    if (!file) return out;
    char buffer[1024];
    const size_t size = std::fread(buffer, 1, sizeof buffer, file);
    std::fclose(file);
    const auto json = nlohmann::json::parse(buffer, buffer + size, nullptr, false);
    if (!json.is_object()) return out;
    const auto it = json.find("subtitlePercent");
    if (it != json.end() && it->is_number_integer()) {
        const auto value = it->get<double>();
        if (value >= 50 && value <= 200) out.subtitlePercent = int(value);
    }
    if (const auto height = json.find("dockedHeight"); height != json.end() && *height == 720) out.dockedHeight = 720;
    return out;
}

bool saveSettings(const std::string &path, const Settings &settings) {
    std::FILE *file = std::fopen(path.c_str(), "wb");
    if (!file) return false;
    const bool written = std::fprintf(file, "{\"subtitlePercent\": %d, \"dockedHeight\": %d}\n", settings.subtitlePercent,
                                      settings.dockedHeight) > 0;
    return std::fclose(file) == 0 && written;
}

} // namespace pp
