// Neutral data types shared by the provider, the UI and the player.
#pragma once
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace pp {

enum class MediaType { Movie, Series };

struct MediaSummary {
    std::string id;
    MediaType type = MediaType::Movie;
    std::string title;
    int year = 0; // 0 = unknown

    // For show; empty or 0 when the server does not say.
    std::string poster, backdrop; // addresses for IMediaProvider::getImage()
    std::string overview, country, quality;
    std::vector<std::string> genres;
    double score = 0; // out of 10
    bool dubbed = false, subtitled = false; // in the user's language
    int episodes = 0, episodesPlanned = 0;  // of a series: out now, and in all
    std::string nextAir;                    // of the next episode: YYYY-MM-DD
};

struct Episode {
    std::string id;
    int season = 1;
    int number = 0;
    std::string title;
    int durationSeconds = 0; // 0 = unknown
    std::string overview, still, airDate; // for show, like MediaSummary's
    double score = 0;
};

struct MediaDetails {
    MediaSummary summary;
    std::string description;
    int durationSeconds = 0;
    std::vector<MediaSummary> related;
    std::vector<Episode> episodes; // sorted by season, then number; empty for movies
};

struct HomeSection {
    std::string title;
    std::vector<MediaSummary> items;
    bool ranked = false; // the order is a ranking
    enum class Own { No, Continue, List } own = Own::No; // rows the app adds itself
};

struct Genre {
    std::string name;
    int count = 0; // 0 = unknown
    std::string image;
};

struct HomePage {
    std::vector<HomeSection> sections;
    std::vector<std::string> genres; // for CatalogQuery
};

// A list of titles, one page at a time. Empty fields do not filter.
struct CatalogQuery {
    std::string text, genre;
    std::optional<MediaType> type;
    int page = 1;
};

struct CatalogPage {
    std::vector<MediaSummary> items;
    bool more = false;
};

struct AudioTrackInfo {
    int id = 0; // player track id
    std::string language;
    std::string title;
    bool selected = false;
};

struct SubtitleTrackInfo {
    int id = 0; // player track id; 0 for a source that is not loaded yet
    std::string language;
    std::string title;
    std::string url; // external file, or empty when embedded in the stream
    bool selected = false;
};

// Where and how to start, when the same title is opened again at another quality.
struct ResumePoint {
    double position = 0; // seconds
    bool paused = false;
    int audio = 0;       // player track ids; 0 = choose by language
    int subtitle = -1;   // number in the subtitle menu, 0 = off, -1 = choose by language
    // Chosen by hand in an earlier episode, which may number its tracks in
    // another way. Used where the numbers above leave the choice open.
    std::optional<AudioTrackInfo> audioLike;
    std::optional<SubtitleTrackInfo> subtitleLike; // id -1 = off
};

// Everything the player needs, in absolute terms. It never sees API paths.
struct PlaybackSource {
    std::string url;
    std::string title;
    std::vector<std::pair<std::string, std::string>> headers;
    std::vector<SubtitleTrackInfo> subtitles;
    // Set when the title has too many audio tracks to open together: what there
    // is to choose from. The stream holds the selected one; ask for another
    // with getPlayback().
    std::vector<AudioTrackInfo> audio;
    bool separateAudio = false; // audio has its own streams; one inside the video is a duplicate
    int height = 0; // of the chosen HLS variant; 0 = unknown
    long maxBandwidth = 0; // bits/s of the chosen HLS variant; 0 = let the player choose
    int number = 0; // among the title's sources, from 0
    ResumePoint resume;
};

} // namespace pp
