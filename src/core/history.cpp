#include "history.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include <nlohmann/json.hpp>

namespace pp {
namespace {

using Json = nlohmann::json;

std::string textOf(const Json &object, const char *key) {
    const auto it = object.find(key);
    return it != object.end() && it->is_string() ? it->get<std::string>() : "";
}
double secondsOf(const Json &object, const char *key) {
    const auto it = object.find(key);
    return it != object.end() && it->is_number() ? std::clamp(it->get<double>(), 0.0, 1e6) : 0;
}

bool readFile(const std::string &path, std::string &out) {
    std::FILE *file = std::fopen(path.c_str(), "rb");
    if (!file) return false;
    char buffer[4096];
    out.clear();
    for (size_t size; (size = std::fread(buffer, 1, sizeof buffer, file)) > 0 && out.size() < 1024 * 1024;)
        out.append(buffer, size);
    std::fclose(file);
    return true;
}

} // namespace

const History::Place *History::find(const std::string &title, const std::string &episode) const {
    for (const auto &t : titles_)
        if (t.id == title)
            for (const auto &p : t.places)
                if (p.episode == episode) return &p;
    return nullptr;
}

std::string History::episodeOf(const std::string &title) const {
    for (const auto &t : titles_)
        if (t.id == title) return t.episode;
    return {};
}

void History::watched(const std::string &title, const Place &place, const std::string &next) {
    if (title.empty() || place.duration <= 0) return;
    // The credits count as the end: the last 4 %, but at most five minutes.
    const bool finished = place.duration - place.position < std::min(place.duration * 0.04, 300.0);
    const bool begun = place.position >= 10;
    if (!finished && !begun && place.episode.empty()) return; // keeps an earlier place

    Title entry{title, "", {}};
    const auto known = std::find_if(titles_.begin(), titles_.end(), [&](const Title &t) { return t.id == title; });
    if (known != titles_.end()) {
        entry = std::move(*known);
        titles_.erase(known);
    }
    auto &places = entry.places;
    if (finished || begun)
        places.erase(std::remove_if(places.begin(), places.end(), [&](const Place &p) { return p.episode == place.episode; }),
                     places.end());
    if (begun && !finished) places.insert(places.begin(), place);
    if (places.size() > maxPlaces) places.resize(maxPlaces);
    entry.episode = finished ? next : place.episode;
    if (places.empty() && entry.episode.empty()) return; // nothing left to remember
    titles_.insert(titles_.begin(), std::move(entry));
    if (titles_.size() > maxTitles) titles_.resize(maxTitles);
}

History History::load(const std::string &path) {
    History out;
    std::string text;
    Json json;
    // save() may have been cut off between its last two steps.
    for (const auto &name : {path, path + ".new"})
        if (readFile(name, text) && (json = Json::parse(text, nullptr, false)).is_object()) break;
    if (!json.is_object()) return out;
    const auto titles = json.find("titles");
    if (titles == json.end() || !titles->is_array()) return out;
    for (const auto &item : *titles) {
        if (!item.is_object() || out.titles_.size() == maxTitles) continue;
        Title title{textOf(item, "id"), textOf(item, "episode"), {}};
        if (title.id.empty()) continue;
        if (const auto places = item.find("places"); places != item.end() && places->is_array())
            for (const auto &p : *places) {
                if (!p.is_object() || title.places.size() == maxPlaces) continue;
                Place place{textOf(p, "episode"), secondsOf(p, "position"), secondsOf(p, "duration")};
                if (place.position > 0 && place.position < place.duration) title.places.push_back(std::move(place));
            }
        out.titles_.push_back(std::move(title));
    }
    return out;
}

bool History::save(const std::string &path) const {
    Json titles = Json::array();
    for (const auto &t : titles_) {
        Json places = Json::array();
        for (const auto &p : t.places)
            places.push_back({{"episode", p.episode}, {"position", std::floor(p.position)}, {"duration", std::ceil(p.duration)}});
        titles.push_back({{"id", t.id}, {"episode", t.episode}, {"places", std::move(places)}});
    }
    const auto text = Json{{"titles", std::move(titles)}}.dump(-1, ' ', false, Json::error_handler_t::replace);
    // Written beside the old file first, so that a power cut cannot lose both.
    const auto fresh = path + ".new";
    std::FILE *file = std::fopen(fresh.c_str(), "wb");
    if (!file) return false;
    const bool written = std::fwrite(text.data(), 1, text.size(), file) == text.size();
    if (std::fclose(file) != 0 || !written) return false;
    std::remove(path.c_str()); // the SD card's file system does not rename over a file
    return std::rename(fresh.c_str(), path.c_str()) == 0;
}

} // namespace pp
