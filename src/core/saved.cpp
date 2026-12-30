#include "saved.hpp"

#include <algorithm>
#include <cstdio>

namespace pp::saved {
namespace {

bool readFile(const std::string &path, std::string &out) {
    std::FILE *file = std::fopen(path.c_str(), "rb");
    if (!file) return false;
    char buffer[4096];
    out.clear();
    for (size_t size; (size = std::fread(buffer, 1, sizeof buffer, file)) > 0 && out.size() < 4 * 1024 * 1024;)
        out.append(buffer, size);
    std::fclose(file);
    return true;
}

bool flag(const Json &object, const char *key) {
    const auto it = object.find(key);
    return it != object.end() && it->is_boolean() && it->get<bool>();
}

} // namespace

std::string text(const Json &object, const char *key) {
    const auto it = object.find(key);
    return it != object.end() && it->is_string() ? it->get<std::string>() : "";
}

double number(const Json &object, const char *key, double most) {
    const auto it = object.find(key);
    return it != object.end() && it->is_number() ? std::clamp(it->get<double>(), 0.0, most) : 0;
}

Json toJson(const MediaSummary &t) {
    return {{"id", t.id}, {"series", t.type == MediaType::Series}, {"title", t.title}, {"year", t.year},
            {"poster", t.poster}, {"backdrop", t.backdrop}, {"overview", t.overview}, {"country", t.country},
            {"quality", t.quality}, {"genres", t.genres}, {"score", t.score}, {"dubbed", t.dubbed},
            {"subtitled", t.subtitled}, {"episodes", t.episodes}, {"episodesPlanned", t.episodesPlanned},
            {"nextAir", t.nextAir}};
}

std::optional<MediaSummary> summary(const Json &json) {
    if (!json.is_object()) return std::nullopt;
    MediaSummary t;
    t.id = text(json, "id");
    t.title = text(json, "title");
    if (t.id.empty() || t.title.empty()) return std::nullopt;
    t.type = flag(json, "series") ? MediaType::Series : MediaType::Movie;
    t.year = int(number(json, "year", 9999));
    t.poster = text(json, "poster");
    t.backdrop = text(json, "backdrop");
    t.overview = text(json, "overview");
    t.country = text(json, "country");
    t.quality = text(json, "quality");
    if (const auto genres = json.find("genres"); genres != json.end() && genres->is_array())
        for (const auto &g : *genres)
            if (g.is_string()) t.genres.push_back(g.get<std::string>());
    t.score = number(json, "score", 10);
    t.dubbed = flag(json, "dubbed");
    t.subtitled = flag(json, "subtitled");
    t.episodes = int(number(json, "episodes", 100000));
    t.episodesPlanned = int(number(json, "episodesPlanned", 100000));
    if (const auto date = text(json, "nextAir"); date.size() == 10) t.nextAir = date;
    return t;
}

Json read(const std::string &path) {
    std::string body;
    // write() may have been cut off between its last two steps.
    for (const auto &name : {path, path + ".new"})
        if (readFile(name, body))
            if (auto json = Json::parse(body, nullptr, false); json.is_object()) return json;
    return nullptr;
}

bool write(const std::string &path, const Json &json) {
    const auto body = json.dump(-1, ' ', false, Json::error_handler_t::replace);
    const auto fresh = path + ".new";
    std::FILE *file = std::fopen(fresh.c_str(), "wb");
    if (!file) return false;
    const bool written = std::fwrite(body.data(), 1, body.size(), file) == body.size();
    if (std::fclose(file) != 0 || !written) return false;
    std::remove(path.c_str()); // the SD card's file system does not rename over a file
    return std::rename(fresh.c_str(), path.c_str()) == 0;
}

} // namespace pp::saved
