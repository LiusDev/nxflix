#include "history.hpp"

#include <algorithm>
#include <cmath>

#include "catalog.hpp"
#include "saved.hpp"

namespace pp {

bool History::Place::finished() const { return duration > 0 && duration - position < std::min(duration * 0.04, 300.0); }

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
    const bool finished = place.finished();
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
    entry.hidden = false;
    if (places.empty() && entry.episode.empty()) return; // nothing left to remember
    titles_.insert(titles_.begin(), std::move(entry));
    if (titles_.size() > maxTitles) titles_.resize(maxTitles);
}

std::vector<History::Going> History::going() const {
    std::vector<Going> out;
    for (const auto &t : titles_) {
        const auto *place = find(t.id, t.episode);
        // A series without an episode to go on with has been seen to its end.
        if (t.hidden || t.about.title.empty() || (t.episode.empty() && !place)) continue;
        Going going{t.about, t.episode, 0, 0, 0, 0};
        if (t.numbered == t.episode) {
            going.season = t.season;
            going.number = t.number;
        }
        if (place) {
            going.position = place->position;
            going.duration = place->duration;
        }
        out.push_back(std::move(going));
    }
    return out;
}

void History::hide(const std::string &title) {
    for (auto &t : titles_)
        if (t.id == title) t.hidden = true;
}

bool History::describe(const MediaDetails &details) {
    for (auto &t : titles_) {
        if (t.id != details.summary.id) continue;
        const auto *episode = findEpisode(details, t.episode);
        const bool numbers = episode && (t.numbered != t.episode || t.season != episode->season || t.number != episode->number);
        if (!numbers && saved::toJson(t.about) == saved::toJson(details.summary)) return false;
        t.about = details.summary;
        if (episode) {
            t.numbered = episode->id;
            t.season = episode->season;
            t.number = episode->number;
        }
        return true;
    }
    return false;
}

std::vector<std::string> History::undescribed() const {
    std::vector<std::string> out;
    for (const auto &t : titles_)
        if (t.about.title.empty()) out.push_back(t.id);
    return out;
}

History History::load(const std::string &path) {
    History out;
    const auto json = saved::read(path);
    if (!json.is_object()) return out;
    const auto titles = json.find("titles");
    if (titles == json.end() || !titles->is_array()) return out;
    for (const auto &item : *titles) {
        if (!item.is_object() || out.titles_.size() == maxTitles) continue;
        Title title{saved::text(item, "id"), saved::text(item, "episode"), {}};
        if (title.id.empty()) continue;
        if (const auto places = item.find("places"); places != item.end() && places->is_array())
            for (const auto &p : *places) {
                if (!p.is_object() || title.places.size() == maxPlaces) continue;
                Place place{saved::text(p, "episode"), saved::number(p, "position", 1e6), saved::number(p, "duration", 1e6)};
                if (place.position > 0 && place.position < place.duration) title.places.push_back(std::move(place));
            }
        if (const auto about = item.find("about"); about != item.end())
            if (auto summary = saved::summary(*about); summary && summary->id == title.id) title.about = std::move(*summary);
        title.numbered = saved::text(item, "numbered");
        title.season = int(saved::number(item, "season", 1e5));
        title.number = int(saved::number(item, "number", 1e5));
        title.hidden = item.contains("hidden") && item["hidden"] == true;
        out.titles_.push_back(std::move(title));
    }
    return out;
}

bool History::save(const std::string &path) const {
    auto titles = saved::Json::array();
    for (const auto &t : titles_) {
        auto places = saved::Json::array();
        for (const auto &p : t.places)
            places.push_back({{"episode", p.episode}, {"position", std::floor(p.position)}, {"duration", std::ceil(p.duration)}});
        saved::Json item{{"id", t.id}, {"episode", t.episode}, {"places", std::move(places)}};
        if (!t.about.title.empty()) item["about"] = saved::toJson(t.about);
        if (!t.numbered.empty()) {
            item["numbered"] = t.numbered;
            item["season"] = t.season;
            item["number"] = t.number;
        }
        if (t.hidden) item["hidden"] = true;
        titles.push_back(std::move(item));
    }
    return saved::write(path, {{"titles", std::move(titles)}});
}

} // namespace pp
