#pragma once
#include <string>
#include <vector>

namespace pp {

struct HlsVariant {
    std::string uri;
    long bandwidth = 0;
    int height = 0; // 0 = not stated
    std::string audioGroup;

    // A variant that names no group is taken to go with all of them.
    bool hasAudio(const std::string &group) const { return audioGroup.empty() || audioGroup == group; }
};

struct HlsAudio {
    std::string uri;
    std::string language;
    std::string group;
    std::string title;
    bool isDefault = false;
};

struct HlsSubtitle {
    std::string uri;
    std::string language;
    std::string title;
};

struct HlsPlaylist {
    bool valid = false; // starts with #EXTM3U
    std::vector<HlsVariant> variants;  // empty for a media playlist
    std::vector<std::string> uris;     // every URI the playlist names
    std::vector<HlsSubtitle> subtitles;
    std::vector<HlsAudio> audio; // separate audio playlists
    bool ended = false; // EXT-X-ENDLIST: a media playlist that will not change
    int targetDuration = 0;       // seconds; the longest segment
    bool byteRanges = false;      // segments are parts of larger files
    std::string map;              // URI of the initialization segment
};

HlsPlaylist parseHls(const std::string &text);

// The highest-bandwidth variant no taller than maxHeight. If all are taller,
// the shortest one. Variants without a height (often audio only) come last.
// nullptr when there are no variants. Variants may differ only in their audio
// codec; the first with audio in the preferred language then wins.
const HlsVariant *pickVariant(const HlsPlaylist &playlist, int maxHeight, const std::string &audioLanguage = "");

// A master playlist reduced to one variant and its own audio. FFmpeg opens all
// that a playlist lists, even the same video several times. `audioUri` keeps
// only that audio; "" keeps all of the variant's.
std::string keepVariant(const std::string &master, const HlsVariant &variant, const std::string &audioUri = "");

} // namespace pp
