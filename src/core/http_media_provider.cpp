#include "http_media_provider.hpp"

#include <algorithm>

#include "hls.hpp"
#include "json_fields.hpp"

namespace pp {
namespace {

using namespace fields;

MediaSummary summaryFrom(const Json &item) {
    MediaSummary out;
    out.id = text(item, "id", true);
    out.title = text(item, "title", true);
    out.year = number(item, "year");
    const auto type = text(item, "type", true);
    if (type == "series")
        out.type = MediaType::Series;
    else if (type != "movie")
        malformed("unknown type \"" + type + "\"");
    return out;
}

std::vector<MediaSummary> summariesFrom(const Json &items) {
    std::vector<MediaSummary> out;
    for (const auto &item : items) out.push_back(summaryFrom(item));
    return out;
}

} // namespace

HomePage HttpMediaProvider::getHome(const CancelFlag &cancel) {
    const auto json = parseObject(server_.fetch(server_.api("api/home"), cancel));
    if (!json.contains("sections") && (json.contains("top") || json.contains("newSeries") || json.contains("newMovies")))
        throw ProviderError("This server speaks the other API. Set \"serverApi\": \"backend\" in config.json.");
    HomePage out;
    for (const auto &section : list(json, "sections"))
        out.sections.push_back({text(section, "title", true), summariesFrom(list(section, "items"))});
    return out;
}

std::vector<MediaSummary> HttpMediaProvider::search(const std::string &query, const CancelFlag &cancel) {
    const auto json = parseObject(server_.fetch(server_.api("api/search?q=" + percentEncode(query)), cancel));
    return summariesFrom(list(json, "items"));
}

MediaDetails HttpMediaProvider::getTitle(const std::string &id, const CancelFlag &cancel) {
    const auto json = parseObject(server_.fetch(server_.api("api/titles/" + percentEncode(id)), cancel));
    MediaDetails out;
    out.summary = summaryFrom(json);
    out.description = text(json, "description");
    out.durationSeconds = number(json, "durationSeconds");
    if (out.summary.type != MediaType::Series) return out;

    for (const auto &season : list(json, "seasons")) {
        if (!season.is_object()) malformed("a season is not an object");
        const int seasonNumber = number(season, "number", 1);
        for (const auto &item : list(season, "episodes")) {
            Episode e;
            e.id = text(item, "id", true);
            e.season = seasonNumber;
            e.number = number(item, "number");
            e.title = text(item, "title");
            e.durationSeconds = number(item, "durationSeconds");
            out.episodes.push_back(std::move(e));
        }
    }
    std::stable_sort(out.episodes.begin(), out.episodes.end(), [](const Episode &a, const Episode &b) {
        return a.season != b.season ? a.season < b.season : a.number < b.number;
    });
    return out;
}

PlaybackSource HttpMediaProvider::getPlayback(const std::string &id, const std::string &episodeId,
                                              int maxHeight, const CancelFlag &cancel, const AudioTrackInfo &, int) {
    auto path = "api/titles/" + percentEncode(id) + "/playback";
    if (!episodeId.empty()) path += "?episode=" + percentEncode(episodeId);
    const auto json = parseObject(server_.fetch(server_.api(path), cancel));

    // Relative addresses resolve against serverBaseUrl, not the API path.
    const auto stream = server_.mediaUrl(server_.config().server, text(json, "url", true));
    PlaybackSource out;
    out.url = stream.str();
    out.title = text(json, "title");
    out.headers = server_.headers();
    for (const auto &item : list(json, "subtitles")) {
        SubtitleTrackInfo s;
        s.url = server_.mediaUrl(server_.config().server, text(item, "url", true)).str();
        s.language = text(item, "language");
        s.title = text(item, "title");
        out.subtitles.push_back(std::move(s));
    }

    const auto playlist = parseHls(server_.fetch(stream, cancel));
    if (!playlist.valid) throw ProviderError("This title's stream is not an HLS playlist.");
    for (const auto &uri : playlist.uris) server_.mediaUrl(stream, uri); // throws on a foreign host
    if (const auto *variant = pickVariant(playlist, maxHeight)) {
        out.maxBandwidth = variant->bandwidth;
        out.height = variant->height;
    }
    return out;
}

} // namespace pp
