#include <algorithm>
#include <map>
#include <mutex>

#include "../src/core/backend_media_provider.hpp"
#include "../src/core/catalog.hpp"
#include "../src/core/hls.hpp"
#include "../src/core/segment.hpp"
#include "check.hpp"

using namespace pp;

struct FakeHttp : IHttpClient {
    std::mutex mutex; // the provider fetches in parallel
    std::map<std::string, std::string> replies;
    std::vector<std::string> requested;
    HttpHeaders lastHeaders;
    std::vector<int> troubles; // for the next requests: 0 = no connection, or a status
    HttpResponse get(const std::string &url, const HttpHeaders &headers, const CancelFlag &) override {
        std::lock_guard<std::mutex> lock(mutex);
        requested.push_back(url);
        lastHeaders = headers;
        if (!troubles.empty()) {
            const int trouble = troubles.front();
            troubles.erase(troubles.begin());
            if (!trouble) throw ConnectionError("no connection");
            return HttpResponse{trouble, ""};
        }
        const auto it = replies.find(url);
        return it == replies.end() ? HttpResponse{404, ""} : HttpResponse{200, it->second};
    }
};

template <typename F>
static std::string errorOf(F f) {
    try {
        f();
    } catch (const ProviderError &e) {
        return e.what();
    }
    return "(no error)";
}
static bool has(const std::string &s, const char *part) { return s.find(part) != std::string::npos; }

static std::string chunk(const std::string &type, const std::string &payload) {
    const auto n = payload.size();
    return std::string{char(n >> 24), char(n >> 16), char(n >> 8), char(n)} + type + payload + "CRC!";
}

int main() {
    // Segments
    const std::string png("\x89PNG\r\n\x1a\n", 8), media("\0\0\0\x18" "ftypIEND raWa", 17);
    CHECK(unwrapSegment(media) == media);
    CHECK(unwrapSegment("") == "");
    CHECK(unwrapSegment(png + chunk("IHDR", "x") + chunk("raWa", media)) == media);
    CHECK(unwrapSegment(png + chunk("raWa", "ab") + chunk("raWa", "cd") + chunk("IEND", "")) == "abcd");
    CHECK(unwrapSegment(png + chunk("IHDR", "x") + chunk("IEND", "") + media) == media);
    const auto picture = png + chunk("IHDR", "x") + chunk("IEND", "");
    CHECK(unwrapSegment(picture) == picture);
    const auto truncated = png + std::string("\xff\xff\xff\xff", 4) + "raWa1234567";
    CHECK(unwrapSegment(truncated) == truncated);
    CHECK(unwrapSegment(png) == png);
    // A picture in place of a segment, as opposed to a segment or half a file
    const std::string webp = std::string("RIFF\x40\0\0\0WEBPVP8X", 16) + std::string(56, 0);
    CHECK(webp.size() == 72 && isPicture(webp) && isPicture(picture));
    for (const auto &file : {std::string(), media, png, truncated, picture.substr(0, picture.size() - 1), picture + media,
                             png + chunk("raWa", media) + chunk("IEND", ""), webp.substr(0, 11), std::string("RIFF1234WAVEfmt ")})
        CHECK(!isPicture(file));
    for (size_t step : {1, 3, 7}) {
        SegmentUnwrapper unwrapper;
        for (size_t at = 0; at < picture.size(); at += step) {
            CHECK(!unwrapper.picture());
            unwrapper.feed(picture.data() + at, std::min(step, picture.size() - at), [](const char *, size_t) { return true; });
        }
        CHECK(unwrapper.picture());
    }
    // The same whatever the size of the pieces
    for (const auto &file : {media, png + chunk("IHDR", "x") + chunk("raWa", "ab") + chunk("raWa", media) + chunk("IEND", ""),
                             png + chunk("IHDR", "x") + chunk("IEND", "") + media, std::string("\x89PNx"), png.substr(0, 5)}) {
        for (size_t step = 1; step < 12; ++step) {
            SegmentUnwrapper unwrapper;
            std::string out;
            const ByteSink collect = [&](const char *d, size_t n) { out.append(d, n); return true; };
            for (size_t at = 0; at < file.size(); at += step)
                unwrapper.feed(file.data() + at, std::min(step, file.size() - at), collect);
            unwrapper.finish(collect);
            CHECK(out == unwrapSegment(file) && unwrapper.complete());
        }
    }

    // Catalog
    const CancelFlag go{false};
    FakeHttp http;
    const std::string root = "http://nas:8091/";
    StreamRequest routed;
    auto make = [&](const char *language) {
        return BackendMediaProvider(
            parseConfig(std::string(R"({"serverBaseUrl":"http://nas:8091","preferredSubtitleLanguage":")") + language + "\"}").config,
            http, [&](const StreamRequest &r) {
                if (!r.files.empty()) routed = r;
                return "proxy:" + r.url.path;
            });
    };
    auto provider = make("vie");
    const std::string movie = R"({"slug":"m","title":{"vi":"Phim","en":"Film"},"overview":{"en":"About"},"mediaType":"movie","year":2026,"runtime":90})";
    const std::string series = R"({"slug":"s","title":"Plain","mediaType":"tv"})";
    http.replies[root + "api/home"] = R"({"top":[)" + movie + R"(],"newSeries":[)" + series + R"(],"newMovies":[]})";
    const auto home = provider.getHome(go).sections;
    CHECK(home.size() == 2 && home[0].title == "Top" && home[0].items[0].title == "Phim");
    CHECK(home[1].items[0].type == MediaType::Series && home[1].items[0].title == "Plain");
    CHECK(make("eng").getHome(go).sections[0].items[0].title == "Film");
    CHECK(make("fra").getHome(go).sections[0].items[0].title == "Film"); // falls back to English
    http.replies[root + "api/home?q=a%20b"] = R"({"list":[)" + movie + "]}";
    CHECK(provider.search("a b", go).size() == 1);

    http.replies[root + "api/title/m"] = R"({"movie":)" + movie + R"(,"episodes":[]})";
    const auto details = provider.getTitle("m", go);
    CHECK(details.description == "About" && details.durationSeconds == 5400 && details.episodes.empty());
    http.replies[root + "api/title/s"] = R"({"movie":)" + series + R"(,"episodes":[
        {"season":2,"episode":1,"title":"C"},{"season":1,"episode":2,"title":"B","runtime":1},{"season":1,"episode":1}]})";
    const auto show = provider.getTitle("s", go);
    CHECK(show.episodes.size() == 3 && show.episodes[0].id == "s1e1" && show.episodes[2].id == "s2e1");
    CHECK(show.episodes[1].durationSeconds == 60 && (seasonsOf(show) == std::vector<int>{1, 2}));

    // Metadata, for show: a wrong type only leaves it out
    const std::string rich = R"({"slug":"r","title":"R","mediaType":"movie","poster":{"vi":"/p/r.jpg"},"backdrop":"b/r.jpg",
        "genres":{"en":["War"],"vi":["Phim Chiến Tranh","Phim Chiến Tranh"]},"country":{"vi":"Đức","en":"Germany"},
        "maxRes":"1080p","score":7.25,"viSubs":true,"viDub":false,"overview":{"vi":"Về"}})";
    const std::string odd = R"({"slug":"o","title":"O","mediaType":"movie","poster":"https://elsewhere/p.jpg","backdrop":7,
        "genres":[1,"War",""],"country":null,"maxRes":1080,"score":"high","viSubs":1,"overview":[]})";
    http.replies[root + "api/home"] = R"({"top":[)" + movie + R"(],"hero":[)" + rich + "," + odd + R"(],"genres":["War",3,"Phim Hài"]})";
    const auto page = provider.getHome(go);
    CHECK((page.genres == std::vector<std::string>{"War", "Phim Hài"}));
    CHECK(page.sections.size() == 2 && page.sections[0].title == "Featured" && page.sections[0].items.size() == 2);
    const auto &r = page.sections[0].items[0], &o = page.sections[0].items[1];
    CHECK(r.poster == root + "p/r.jpg" && r.backdrop == root + "b/r.jpg" && r.genres.size() == 1);
    CHECK(r.country == "Đức" && r.quality == "1080p" && r.score == 7.25 && r.subtitled && !r.dubbed && r.overview == "Về");
    CHECK(o.poster == "https://elsewhere/p.jpg" && o.backdrop.empty() && o.genres.size() == 1 && o.score == 0 && !o.subtitled);
    CHECK(o.country.empty() && o.quality.empty() && o.overview.empty());
    http.replies[root + "api/home"] = R"({"top":[)" + movie + "," + rich + R"(],"hero":[)" + rich + "]}";
    CHECK(provider.getHome(go).sections.size() == 1); // nothing new in "hero"
    http.replies[root + "p/r.jpg"] = "bytes";
    CHECK(provider.getImage(r.poster, go) == "bytes");
    // Pictures may be on another host, which must not learn the API key
    CHECK(has(errorOf([&] { provider.getImage(o.poster, go); }), "404"));
    http.replies[o.poster] = "far";
    Config keyed = parseConfig(R"({"serverBaseUrl":"http://nas:8091"})").config;
    keyed.apiKey = "secret";
    BackendMediaProvider withKey(keyed, http, [](const StreamRequest &request) { return request.url.str(); });
    CHECK(withKey.getImage(o.poster, go) == "far" && http.lastHeaders.empty());
    CHECK(withKey.getImage(r.poster, go) == "bytes" && http.lastHeaders.size() == 1);
    CHECK(has(errorOf([&] { provider.getImage("ftp://elsewhere/p.jpg", go); }), "invalid"));
    // Trouble that may pass is tried three times, a refusal once
    auto requestsOf = [&](std::vector<int> troubles, const CancelFlag &cancel, std::string &error) {
        http.troubles = std::move(troubles);
        const auto before = http.requested.size();
        error = errorOf([&] { provider.search("a b", cancel); });
        http.troubles.clear();
        return http.requested.size() - before;
    };
    std::string error;
    const CancelFlag stop{true};
    CHECK(requestsOf({0, 503}, go, error) == 3 && error == "(no error)");
    CHECK(requestsOf({0, 0, 0, 0}, go, error) == 3 && error == "no connection");
    CHECK(requestsOf({429, 0}, go, error) == 1 && has(error, "429"));
    CHECK(requestsOf({403, 0}, go, error) == 1 && requestsOf({0}, stop, error) == 1);

    // Series data, and the lists beside the home page
    const std::string airing = R"({"slug":"t","title":"T","mediaType":"tv","epCount":12,"epTotal":14,"nextAir":"2027-10-10"})";
    const std::string plain = R"({"slug":"u","title":"U","mediaType":"tv","epTotal":"x","nextAir":"soon"})";
    http.replies[root + "api/home"] = R"({"top":[)" + airing + "," + plain + R"(],"newSeries":[],"newMovies":[],
        "showMeta":{"t":{"episodes":3},"u":{"episodes":6},"v":1}})";
    const auto top = provider.getHome(go).sections.at(0);
    CHECK(top.title == "Top 2" && top.ranked && top.items[0].episodes == 12 && top.items[0].episodesPlanned == 14);
    CHECK(top.items[0].nextAir == "2027-10-10" && top.items[1].episodes == 6 && top.items[1].nextAir.empty());
    CHECK(has(errorOf([&] { provider.getGenres(go); }), "404"));
    http.replies[root + "api/genres"] = R"({"genres":[{"name":"Kids","count":8,"image":"https://pics/k.jpg"},{"name":"War"},{"count":1},2]})";
    const auto genres = provider.getGenres(go);
    CHECK(genres.size() == 2 && genres[0].count == 8 && genres[0].image == "https://pics/k.jpg" && genres[1].count == 0);
    http.replies[root + "api/home/genre?genre=A%20%26%20B"] = R"({"items":[)" + movie + "]}";
    CHECK(provider.genreTitles("A & B", go).size() == 1);
    http.replies[root + "api/home?q=ky"] = R"({"list":[)" + movie + "," + series + "]}";
    http.replies[root + "api/title/t"] = R"({"movie":)" + airing + R"(,"episodes":[{"season":1,"episode":1,"title":"One",
        "overview":"Start","still":"/s/1.jpg","score":7.2,"airDate":"2024-01-08"},{"season":1,"episode":2,"still":3,"score":"x","airDate":5}]})";
    const auto t = provider.getTitle("t", go).episodes;
    CHECK(t.size() == 2 && t[0].still == root + "s/1.jpg" && t[0].overview == "Start" && t[0].score == 7.2 && t[0].airDate == "2024-01-08");
    CHECK(t[1].still.empty() && t[1].score == 0 && t[1].airDate.empty());

    http.replies[root + "api/title/r"] = R"({"movie":)" + rich + R"(,"related":[)" + movie + "]}";
    CHECK(provider.getTitle("r", go).related.size() == 1);

    http.replies[root + "api/title/r"] = R"({"movie":)" + rich + R"(,"related":[{"slug":"x","mediaType":"live"}]})";
    CHECK(provider.getTitle("r", go).related.empty());
    http.replies[root + "api/home"] = R"({"top":[)" + movie + R"(],"hero":7})";
    CHECK(provider.getHome(go).sections.size() == 1);

    // Lists
    http.replies[root + "api/home?genre=Phim%20H%C3%A0i&type=tv&page=2"] = R"({"list":[)" + series + R"(],"more":true})";
    CatalogQuery query;
    query.genre = "Phim Hài";
    query.type = MediaType::Series;
    query.page = 2;
    const auto listed = provider.browse(query, go);
    CHECK(listed.items.size() == 1 && listed.more && provider.hasCatalog());
    CHECK(!provider.browse({"a b", "", {}, 1}, go).more);

    // Playback
    http.replies[root + "api/watch/s"] = R"({"movie":)" + series + R"(,"sources":[],"episodes":[
        {"season":1,"episode":1,"sources":[]},
        {"season":1,"episode":2,"title":"B","sources":[{"label":"L","url":"/api/hls/t/master.m3u8"}]}]})";
    http.replies[root + "api/hls/t/master.m3u8"] =
        "#EXTM3U\n#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"a\",LANGUAGE=\"vie\",URI=\"a.m3u8\"\n"
        "#EXT-X-MEDIA:TYPE=SUBTITLES,GROUP-ID=\"s\",NAME=\"Viet\",LANGUAGE=\"vie\",URI=\"s0.m3u8\"\n"
        "#EXT-X-MEDIA:TYPE=SUBTITLES,GROUP-ID=\"s\",NAME=\"Gone\",LANGUAGE=\"eng\",URI=\"s1.m3u8\"\n"
        "#EXT-X-STREAM-INF:BANDWIDTH=5,RESOLUTION=1280x720\nv720.m3u8\n"
        "#EXT-X-STREAM-INF:BANDWIDTH=9,RESOLUTION=1920x1080\nv1080.m3u8\n";
    http.replies[root + "api/hls/t/s0.m3u8"] = "#EXTM3U\n#EXTINF:20,\nvie.vtt\n#EXT-X-ENDLIST\n";
    http.replies[root + "api/hls/t/v720.m3u8"] =
        "#EXTM3U\n#EXT-X-TARGETDURATION:4\n#EXT-X-MAP:URI=\"/i.mp4\"\n#EXTINF:4,\n/0.m4s\n#EXT-X-ENDLIST\n";
    http.replies[root + "api/hls/t/v1080.m3u8"] = "#EXTM3U\n#EXTINF:4,\n/1.ts\n"; // live: no ENDLIST
    http.replies[root + "api/hls/t/a.m3u8"] =
        "#EXTM3U\n#EXT-X-TARGETDURATION:4\n#EXTINF:4,\n/a0.ts\n#EXTINF:4,\n/a1.ts\n#EXTINF:4,\n/a2.ts\n#EXT-X-ENDLIST\n";
    for (const char *file : {"i.mp4", "0.m4s", "a0.ts", "a1.ts", "a2.ts"}) http.replies[root + file] = file;
    const auto source = provider.getPlayback("s", "s1e2", 720, go);
    CHECK(source.separateAudio);
    const auto offered = parseHls(routed.files["/api/hls/t/master.m3u8"]);
    CHECK(offered.variants.size() == 1 && offered.variants[0].uri == "v720.m3u8" && offered.audio.size() == 1);
    // Fetched ahead: playlists, the init segment and two audio segments, no video
    CHECK(source.audio.empty() && routed.files.size() == 6 && routed.files.count("/i.mp4") && routed.files.count("/a1.ts"));
    CHECK(!routed.files.count("/0.m4s") && !routed.files.count("/a2.ts"));
    CHECK(source.url == "proxy:/api/hls/t/master.m3u8" && source.maxBandwidth == 5 && source.title == "Plain - B");
    CHECK(source.subtitles.size() == 2 && source.subtitles[0].url == "proxy:/api/hls/t/s0.m3u8");
    CHECK(!source.subtitles.empty() && source.subtitles[0].language == "vie" && source.subtitles[0].title == "Viet");
    CHECK(provider.getPlayback("s", "s1e2", 1080, go).maxBandwidth == 9);
    CHECK(!routed.files.count("/api/hls/t/v1080.m3u8")); // live, so never kept
    // Dozens of tracks: one audio is opened, and no subtitle is fetched before it is chosen
    {
        std::string master = "#EXTM3U\n";
        for (int i = 0; i < 62; ++i) {
            const auto n = std::to_string(i);
            master += "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"a\",NAME=\"T" + n + "\",LANGUAGE=\"" + (i == 40 ? "eng" : "x" + n) +
                      "\",URI=\"many" + n + ".m3u8\"\n";
            http.replies[root + "api/hls/t/many" + n + ".m3u8"] =
                "#EXTM3U\n#EXT-X-TARGETDURATION:4\n#EXTINF:4,\n/m" + n + ".ts\n#EXT-X-ENDLIST\n";
        }
        for (int i = 0; i < 66; ++i)
            master += "#EXT-X-MEDIA:TYPE=SUBTITLES,GROUP-ID=\"s\",NAME=\"S\",LANGUAGE=\"x\",URI=\"sub" + std::to_string(i) + ".m3u8\"\n";
        master += "#EXT-X-STREAM-INF:BANDWIDTH=5,RESOLUTION=1280x720,AUDIO=\"a\"\nv720.m3u8\n";
        http.replies[root + "api/hls/t/many.m3u8"] = master;
        http.replies[root + "api/watch/many"] = R"({"movie":)" + movie + R"(,"sources":[{"url":"/api/hls/t/many.m3u8"}]})";
        http.requested.clear();
        const auto many = provider.getPlayback("many", "", 720, go);
        CHECK(many.audio.size() == 62 && many.subtitles.size() == 66 && http.requested.size() <= 7);
        CHECK(!many.audio.empty() && many.audio[0].selected && many.separateAudio); // no preference
        auto kept = parseHls(routed.files["/api/hls/t/many.m3u8"]).audio;
        CHECK(kept.size() == 1 && kept[0].uri == "many0.m3u8");
        auto english = parseConfig(R"({"serverBaseUrl":"http://nas:8091","preferredAudioLanguage":"eng"})").config;
        BackendMediaProvider picky(english, http, [](const StreamRequest &) { return ""; });
        CHECK(picky.getPlayback("many", "", 720, go).audio[40].selected);
        picky.setLanguages("x9", "");
        CHECK(picky.getPlayback("many", "", 720, go).audio[9].selected);
        CHECK(provider.getPlayback("many", "", 720, go, many.audio[7]).audio[7].selected);
        kept = parseHls(routed.files["/api/hls/t/many.m3u8"]).audio;
        CHECK(kept.size() == 1 && kept[0].uri == "many7.m3u8");
    }
    // A broken source gives way to the next one
    http.replies[root + "api/watch/two"] = R"({"movie":)" + movie + R"(,"sources":[
        {"url":"/gone.m3u8"},{"url":"http://evil/x.m3u8"},{"url":"/api/hls/t/master.m3u8"}]})";
    CHECK(provider.getPlayback("two", "", 720, go).url == "proxy:/api/hls/t/master.m3u8");
    // So does a refused one, whether that shows in the init segment or the audio
    http.replies[root + "api/hls/no/master.m3u8"] =
        "#EXTM3U\n#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"a\",LANGUAGE=\"vie\",URI=\"/api/hls/t/a.m3u8\"\n"
        "#EXT-X-STREAM-INF:BANDWIDTH=5,RESOLUTION=1280x720\nv.m3u8\n";
    http.replies[root + "api/hls/no/v.m3u8"] =
        "#EXTM3U\n#EXT-X-TARGETDURATION:4\n#EXT-X-MAP:URI=\"/no.mp4\"\n#EXTINF:4,\n/0.m4s\n#EXT-X-ENDLIST\n";
    http.replies[root + "no.mp4"] = webp;
    http.replies[root + "api/watch/no"] = R"({"movie":)" + movie + R"(,"sources":[
        {"url":"/api/hls/no/master.m3u8"},{"url":"/api/hls/t/master.m3u8"}]})";
    CHECK(provider.getPlayback("no", "", 720, go).number == 1);
    CHECK(has(errorOf([&] { provider.getPlayback("no", "", 720, go, {}, 2); }), "permission"));
    http.replies[root + "a1.ts"] = picture;
    CHECK(has(errorOf([&] { provider.getPlayback("no", "", 720, go); }), "permission"));
    http.replies[root + "a1.ts"] = "a1.ts";
    // An audio file in byte ranges may be the whole film: not fetched ahead
    http.replies[root + "api/hls/t/a.m3u8"] =
        "#EXTM3U\n#EXT-X-TARGETDURATION:4\n#EXTINF:4,\n#EXT-X-BYTERANGE:9@0\n/a0.ts\n#EXT-X-ENDLIST\n";
    provider.getPlayback("s", "s1e2", 720, go);
    CHECK(!routed.files.count("/a0.ts"));
    CHECK(has(errorOf([&] { provider.getPlayback("s", "s1e1", 720, go); }), "no stream"));
    CHECK(has(errorOf([&] { provider.getPlayback("s", "s9e9", 720, go); }), "no longer"));

    // Only the configured server
    http.requested.clear();
    http.replies[root + "api/watch/m"] = R"({"movie":)" + movie + R"(,"sources":[{"url":"http://evil/x.m3u8"}]})";
    CHECK(has(errorOf([&] { provider.getPlayback("m", "", 720, go); }), "evil"));
    CHECK(http.requested.size() == 1);

    // Malformed replies
    http.replies[root + "api/title/m"] = "{}";
    CHECK(has(errorOf([&] { provider.getTitle("m", go); }), "movie"));
    http.replies[root + "api/home"] = R"({"top":[{"slug":"x","mediaType":"live"}]})";
    CHECK(has(errorOf([&] { provider.getHome(go); }), "live"));
    http.replies[root + "api/home"] = R"({"sections":[]})";
    CHECK(has(errorOf([&] { provider.getHome(go); }), "\"serverApi\": \"personal\""));
    http.replies[root + "api/home"] = R"({"top":[7]})";
    CHECK(has(errorOf([&] { provider.getHome(go); }), "unexpected reply"));
    return report("backend_provider");
}
