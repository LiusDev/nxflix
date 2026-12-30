#include "backend_media_provider.hpp"

#include <algorithm>
#include <cstdio>

#include "catalog.hpp"
#include "hls.hpp"
#include "json_fields.hpp"

namespace pp {
namespace {

using namespace fields;

// Text is either a string or an object such as {"vi": "...", "en": "..."}.
std::string localized(const Json &object, const char *key, const std::string &language) {
    const auto it = object.find(key);
    if (it == object.end() || !it->is_object()) return text(object, key);
    std::string english, any;
    for (const auto &[code, value] : it->items()) {
        if (!value.is_string() || value.get_ref<const std::string &>().empty()) continue;
        if (sameLanguage(language, code)) return value.get<std::string>();
        if (sameLanguage("eng", code)) english = value.get<std::string>();
        any = value.get<std::string>();
    }
    return english.empty() ? any : english;
}

// What follows is decoration, so a wrong type only leaves it out.
double optionalNumber(const Json &object, const char *key) {
    const auto it = object.find(key);
    return it != object.end() && it->is_number() ? it->get<double>() : 0;
}
bool optionalFlag(const Json &object, const char *key) {
    const auto it = object.find(key);
    return it != object.end() && it->is_boolean() && it->get<bool>();
}
std::string optionalText(const Json &object, const char *key, const std::string &language) {
    const auto it = object.find(key);
    if (it == object.end() || !(it->is_string() || it->is_object())) return {};
    return localized(object, key, language);
}

std::vector<std::string> strings(const Json &items) {
    std::vector<std::string> out;
    if (items.is_array())
        for (const auto &item : items)
            if (item.is_string() && !item.get_ref<const std::string &>().empty() &&
                std::find(out.begin(), out.end(), item.get_ref<const std::string &>()) == out.end())
                out.push_back(item.get<std::string>());
    return out;
}

// A list, or lists by language: {"vi": [...], "en": [...]}.
std::vector<std::string> localizedList(const Json &object, const char *key, const std::string &language) {
    const auto it = object.find(key);
    if (it == object.end()) return {};
    if (!it->is_object()) return strings(*it);
    std::vector<std::string> english, any;
    for (const auto &[code, value] : it->items()) {
        auto list = strings(value);
        if (list.empty()) continue;
        if (sameLanguage(language, code)) return list;
        if (sameLanguage("eng", code)) english = list;
        any = std::move(list);
    }
    return english.empty() ? any : english;
}

int optionalCount(const Json &object, const char *key) {
    return int(std::clamp(optionalNumber(object, key), 0.0, 100000.0));
}
// "2027-10-10", or nothing
std::string optionalDate(const Json &object, const char *key) {
    const auto it = object.find(key);
    if (it == object.end() || !it->is_string()) return {};
    const auto date = it->get<std::string>().substr(0, 10);
    if (date.size() != 10) return {};
    for (size_t i = 0; i < 10; ++i)
        if (i == 4 || i == 7 ? date[i] != '-' : date[i] < '0' || date[i] > '9') return {};
    return date;
}

const Json &movieOf(const Json &reply) {
    const auto it = reply.find("movie");
    if (it == reply.end() || !it->is_object()) malformed("\"movie\" is missing");
    return *it;
}

} // namespace

// The API has no episode ids, so season and number make one: "s1e2".
Episode BackendMediaProvider::episodeFrom(const Json &item) const {
    const auto &language = server_.config().preferredSubtitleLanguage;
    if (!item.is_object()) malformed("an episode is not an object");
    Episode out;
    out.season = number(item, "season", 1);
    out.number = number(item, "episode");
    out.id = "s" + std::to_string(out.season) + "e" + std::to_string(out.number);
    out.title = localized(item, "title", language);
    out.durationSeconds = std::min(number(item, "runtime"), 100000) * 60; // sent in minutes
    out.overview = optionalText(item, "overview", language);
    out.still = imageUrl(optionalText(item, "still", language));
    out.airDate = optionalDate(item, "airDate");
    out.score = std::clamp(optionalNumber(item, "score"), 0.0, 10.0);
    return out;
}

MediaSummary BackendMediaProvider::summaryFrom(const Json &item) const {
    const auto &language = server_.config().preferredSubtitleLanguage;
    MediaSummary out;
    out.id = text(item, "slug", true);
    out.title = localized(item, "title", language);
    if (out.title.empty()) out.title = out.id;
    out.year = number(item, "year");
    const auto type = text(item, "mediaType", true);
    if (type == "tv")
        out.type = MediaType::Series;
    else if (type != "movie")
        malformed("unknown mediaType \"" + type + "\"");
    out.poster = imageUrl(optionalText(item, "poster", language));
    out.backdrop = imageUrl(optionalText(item, "backdrop", language));
    out.overview = optionalText(item, "overview", language);
    out.country = optionalText(item, "country", language);
    out.quality = optionalText(item, "maxRes", language);
    out.genres = localizedList(item, "genres", language);
    out.score = std::clamp(optionalNumber(item, "score"), 0.0, 10.0);
    out.dubbed = optionalFlag(item, "viDub") && sameLanguage(language, "vi");
    out.subtitled = optionalFlag(item, "viSubs") && sameLanguage(language, "vi");
    if (out.type == MediaType::Series) {
        out.episodes = optionalCount(item, "epCount");
        out.episodesPlanned = optionalCount(item, "epTotal");
        out.nextAir = optionalDate(item, "nextAir");
    }
    return out;
}

std::vector<MediaSummary> BackendMediaProvider::summariesFrom(const Json &items) const {
    std::vector<MediaSummary> out;
    for (const auto &item : items) out.push_back(summaryFrom(item));
    return out;
}

// A list the app can do without: damaged, it is left out.
std::vector<MediaSummary> BackendMediaProvider::extrasFrom(const Json &reply, const char *key) const {
    try {
        return summariesFrom(list(reply, key));
    } catch (const ProviderError &e) {
        std::fprintf(stderr, "\"%s\" skipped: %s\n", key, e.what());
        return {};
    }
}

// Relative or absolute, on the server or elsewhere. Without a usable address
// the title has no picture.
std::string BackendMediaProvider::imageUrl(const std::string &reference) const {
    if (reference.empty()) return {};
    try {
        return server_.pictureUrl(reference).str();
    } catch (const ProviderError &) {
        return {};
    }
}

std::string BackendMediaProvider::getImage(const std::string &url, const CancelFlag &cancel) {
    return server_.fetchPicture(server_.pictureUrl(url), cancel);
}

HomePage BackendMediaProvider::getHome(const CancelFlag &cancel) {
    const auto json = parseObject(server_.fetch(server_.api("api/home"), cancel));
    if (json.contains("sections"))
        throw ProviderError("This server speaks the other API. Set \"serverApi\": \"personal\" in config.json.");
    HomePage out;
    static const std::pair<const char *, const char *> sections[] = {
        {"top", "Top"}, {"newSeries", "New series"}, {"newMovies", "New movies"}};
    for (const auto &[key, title] : sections) {
        auto items = summariesFrom(list(json, key));
        const bool ranked = std::string(key) == "top" && items.size() > 1 && items.size() <= 10;
        if (!items.empty()) out.sections.push_back({ranked ? "Top " + std::to_string(items.size()) : title, std::move(items), ranked});
    }
    // The editor's picks, unless they only repeat the first row
    auto hero = extrasFrom(json, "hero");
    const bool news = std::any_of(hero.begin(), hero.end(), [&](const MediaSummary &h) {
        return out.sections.empty() ||
               std::none_of(out.sections[0].items.begin(), out.sections[0].items.end(),
                            [&](const MediaSummary &item) { return item.id == h.id; });
    });
    if (news) out.sections.insert(out.sections.begin(), {"Featured", std::move(hero), false});
    if (const auto genres = json.find("genres"); genres != json.end()) out.genres = strings(*genres);
    // Episode counts, for titles that do not carry their own
    if (const auto meta = json.find("showMeta"); meta != json.end() && meta->is_object())
        for (auto &section : out.sections)
            for (auto &item : section.items)
                if (const auto it = meta->find(item.id); !item.episodes && it != meta->end() && it->is_object())
                    item.episodes = optionalCount(*it, "episodes");
    return out;
}

std::vector<Genre> BackendMediaProvider::getGenres(const CancelFlag &cancel) {
    const auto json = parseObject(server_.fetch(server_.api("api/genres"), cancel));
    const auto &language = server_.config().preferredSubtitleLanguage;
    std::vector<Genre> out;
    for (const auto &item : list(json, "genres")) {
        if (!item.is_object()) continue;
        Genre genre{optionalText(item, "name", language), optionalCount(item, "count"),
                    imageUrl(optionalText(item, "image", language))};
        if (!genre.name.empty()) out.push_back(std::move(genre));
    }
    return out;
}

std::vector<MediaSummary> BackendMediaProvider::genreTitles(const std::string &genre, const CancelFlag &cancel) {
    return summariesFrom(
        list(parseObject(server_.fetch(server_.api("api/home/genre?genre=" + percentEncode(genre)), cancel)), "items"));
}

std::vector<MediaSummary> BackendMediaProvider::suggest(const std::string &text, const CancelFlag &cancel) {
    try {
        return summariesFrom(
            list(parseObject(server_.fetch(server_.api("api/search/suggest?q=" + percentEncode(text)), cancel)), "list"));
    } catch (const StatusError &) { // an older server
        auto found = search(text, cancel);
        if (found.size() > 10) found.resize(10);
        return found;
    }
}

std::vector<MediaSummary> BackendMediaProvider::search(const std::string &query, const CancelFlag &cancel) {
    CatalogQuery wanted;
    wanted.text = query;
    return browse(wanted, cancel).items;
}

CatalogPage BackendMediaProvider::browse(const CatalogQuery &query, const CancelFlag &cancel) {
    std::string parameters;
    auto add = [&](const char *name, const std::string &value) {
        if (!value.empty()) parameters += (parameters.empty() ? "?" : "&") + std::string(name) + "=" + percentEncode(value);
    };
    add("q", query.text);
    add("genre", query.genre);
    if (query.type) add("type", *query.type == MediaType::Series ? "tv" : "movie");
    if (query.page > 1) add("page", std::to_string(query.page));
    const auto json = parseObject(server_.fetch(server_.api("api/home" + parameters), cancel));
    return {summariesFrom(list(json, "list")), optionalFlag(json, "more")};
}

MediaDetails BackendMediaProvider::getTitle(const std::string &id, const CancelFlag &cancel) {
    const auto json = parseObject(server_.fetch(server_.api("api/title/" + percentEncode(id)), cancel));
    const auto &language = server_.config().preferredSubtitleLanguage;
    const auto &movie = movieOf(json);
    MediaDetails out;
    out.summary = summaryFrom(movie);
    out.description = localized(movie, "overview", language);
    out.durationSeconds = std::min(number(movie, "runtime"), 100000) * 60;
    out.related = extrasFrom(json, "related");
    if (out.summary.type != MediaType::Series) return out;
    for (const auto &item : list(json, "episodes")) out.episodes.push_back(episodeFrom(item));
    std::stable_sort(out.episodes.begin(), out.episodes.end(), [](const Episode &a, const Episode &b) {
        return a.season != b.season ? a.season < b.season : a.number < b.number;
    });
    return out;
}

PlaybackSource BackendMediaProvider::getPlayback(const std::string &id, const std::string &episodeId,
                                                 int maxHeight, const CancelFlag &cancel,
                                                 const AudioTrackInfo &audio) {
    const auto json = parseObject(server_.fetch(server_.api("api/watch/" + percentEncode(id)), cancel));
    PlaybackSource out;
    out.title = summaryFrom(movieOf(json)).title;
    const Json *sources = nullptr;
    if (episodeId.empty()) {
        sources = &list(json, "sources");
    } else {
        for (const auto &item : list(json, "episodes")) {
            const auto episode = episodeFrom(item);
            if (episode.id != episodeId) continue;
            sources = &list(item, "sources");
            if (!episode.title.empty()) out.title += " - " + episode.title;
            break;
        }
        if (!sources) throw ProviderError("The server no longer has this episode.");
    }
    if (sources->empty()) throw ProviderError("The server has no stream for this title.");

    // Sources are alternatives, best first.
    std::string firstError;
    for (const auto &source : *sources) {
        try {
            openStream(server_.mediaUrl(server_.config().server, text(source, "url", true)), maxHeight, audio, cancel, out);
            return out;
        } catch (const ProviderError &e) {
            if (cancel) throw;
            std::fprintf(stderr, "source skipped: %s\n", e.what());
            if (firstError.empty()) firstError = e.what();
        }
    }
    throw ProviderError(firstError);
}

// The initialization segment, and for audio the first segment or two. Video
// segments are too large to hold back until they are complete.
void BackendMediaProvider::addOpeningFiles(std::vector<Url> &out, const Url &base, const HlsPlaylist &media,
                                           bool audio) const {
    if (media.byteRanges || out.size() >= 12) return;
    // About 20 seconds of audio
    const size_t segments = !audio || media.targetDuration > 25 ? 0 : media.targetDuration > 12 ? 1 : 2;
    std::vector<std::string> uris;
    if (!media.map.empty()) uris.push_back(media.map);
    for (const auto &uri : media.uris)
        if (uris.size() < segments + size_t(!media.map.empty()) && uri != media.map)
            uris.push_back(uri);
    for (const auto &uri : uris) {
        try {
            out.push_back(server_.mediaUrl(base, uri));
        } catch (const ProviderError &) { // the proxy will refuse it
        }
    }
}

// The audio to open when there is too much to open it all.
static size_t pickAudio(const std::vector<HlsAudio> &audio, const AudioTrackInfo &wanted, const std::string &language) {
    size_t best = 0;
    int bestScore = -1;
    for (size_t i = 0; i < audio.size(); ++i) {
        const auto &a = audio[i];
        const bool chosen = !(wanted.language + wanted.title).empty() && a.language == wanted.language;
        const int score = 8 * (chosen && a.title == wanted.title) + 4 * chosen + 2 * sameLanguage(language, a.language) + a.isDefault;
        if (score > bestScore) {
            best = i;
            bestScore = score;
        }
    }
    return best;
}

// Fills in the stream's part of `out`. Every playlist the player will ask for
// is fetched here at once, since the player would ask for them one by one.
void BackendMediaProvider::openStream(const Url &stream, int maxHeight, const AudioTrackInfo &wantedAudio,
                                      const CancelFlag &cancel, PlaybackSource &out) {
    StreamRequest request{stream, {}};
    const auto master = request.files[stream.path] = server_.fetch(stream, cancel);
    auto playlist = parseHls(master);
    if (!playlist.valid) throw ProviderError("This title's stream is not an HLS playlist.");
    for (const auto &uri : playlist.uris) server_.mediaUrl(stream, uri); // throws on a foreign host

    const auto *variant = pickVariant(playlist, maxHeight, server_.config().preferredAudioLanguage);
    std::vector<Url> urls;
    if (variant) {
        request.files[stream.path] = keepVariant(master, *variant);
        auto &audio = playlist.audio;
        audio.erase(std::remove_if(audio.begin(), audio.end(),
                                   [&](const HlsAudio &a) { return !variant->hasAudio(a.group); }), audio.end());
        // FFmpeg opens every audio track before the first picture, one by one.
        // A few are worth it, since changing between them is then immediate.
        out.audio.clear();
        if (audio.size() > 8) {
            const auto pick = pickAudio(audio, wantedAudio, server_.config().preferredAudioLanguage);
            for (size_t i = 0; i < audio.size(); ++i)
                out.audio.push_back({int(i) + 1, audio[i].language, audio[i].title, i == pick});
            audio = {HlsAudio(audio[pick])};
            request.files[stream.path] = keepVariant(master, *variant, audio[0].uri);
        }
        urls.push_back(server_.mediaUrl(stream, variant->uri));
    } else if (!playlist.ended) {
        request.files.clear(); // a live media playlist must be fetched afresh
    }
    for (const auto &a : playlist.audio) urls.push_back(server_.mediaUrl(stream, a.uri));
    const auto files = server_.fetchAll(urls, cancel);
    if (cancel) throw ProviderError("Cancelled.");
    if (variant && !files[0].error.empty()) throw ProviderError(files[0].error);
    std::vector<Url> small; // files that the player opens one by one before the first picture
    for (size_t i = 0; i < urls.size(); ++i) {
        const auto media = parseHls(files[i].body);
        if (!media.ended) continue; // a live playlist must be fetched afresh
        request.files[urls[i].path] = files[i].body;
        const bool audio = !variant || i > 0;
        addOpeningFiles(small, urls[i], media, audio);
    }
    const auto opening = server_.fetchAll(small, cancel);
    if (cancel) throw ProviderError("Cancelled.");
    for (size_t i = 0; i < small.size(); ++i)
        if (!opening[i].body.empty()) request.files[small[i].path] = opening[i].body;

    out.maxBandwidth = variant ? variant->bandwidth : 0;
    out.height = variant ? variant->height : 0;
    out.separateAudio = !playlist.audio.empty();
    out.url = route_(request);

    // FFmpeg skips subtitle renditions, so the player loads their files
    // separately, each when it is chosen: there can be dozens.
    for (const auto &s : playlist.subtitles)
        out.subtitles.push_back({0, s.language, s.title, route_({server_.mediaUrl(stream, s.uri), {}, true}), false});
}

} // namespace pp
