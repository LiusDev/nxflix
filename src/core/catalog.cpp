#include "catalog.hpp"

#include <cstdio>

namespace pp {
namespace {
// ISO 639-1, 639-2/T, 639-2/B. Codes not listed only match themselves.
const char *const languages[][3] = {
    {"vi", "vie", ""},    {"en", "eng", ""},    {"ja", "jpn", ""},    {"ko", "kor", ""},
    {"zh", "zho", "chi"}, {"fr", "fra", "fre"}, {"de", "deu", "ger"}, {"es", "spa", ""},
    {"it", "ita", ""},    {"pt", "por", ""},    {"ru", "rus", ""},    {"th", "tha", ""},
    {"id", "ind", ""},
};
} // namespace

std::vector<int> seasonsOf(const MediaDetails &details) {
    std::vector<int> out;
    for (const auto &e : details.episodes)
        if (out.empty() || out.back() != e.season) out.push_back(e.season);
    return out;
}

// Providers sort the episodes by season.
Episodes episodesOf(const MediaDetails &details, int season) {
    const auto *first = details.episodes.data(), *end = first + details.episodes.size();
    while (first != end && first->season != season) ++first;
    const auto *last = first;
    while (last != end && last->season == season) ++last;
    return {first, last};
}

const Episode *findEpisode(const MediaDetails &details, const std::string &episodeId) {
    for (const auto &e : details.episodes)
        if (e.id == episodeId) return &e;
    return nullptr;
}

const Episode *episodeAfter(const MediaDetails &details, const std::string &episodeId) {
    const auto *episode = findEpisode(details, episodeId);
    return episode && episode != &details.episodes.back() ? episode + 1 : nullptr;
}

std::vector<std::string> languageCodes() {
    std::vector<std::string> out;
    for (const auto &row : languages) out.push_back(row[1]);
    return out;
}

std::string languageName(const std::string &code) {
    static const char *const names[] = {"Vietnamese", "English", "Japanese", "Korean", "Chinese", "French", "German",
                                        "Spanish", "Italian", "Portuguese", "Russian", "Thai", "Indonesian"};
    static_assert(sizeof names / sizeof *names == sizeof languages / sizeof *languages);
    for (size_t i = 0; i < sizeof names / sizeof *names; ++i)
        if (sameLanguage(code, languages[i][1])) return names[i];
    return code;
}

std::string languageAliases(const std::string &code) {
    std::string out = code;
    for (const auto &row : languages) {
        if (code.empty() || (code != row[0] && code != row[1] && code != row[2])) continue;
        for (const char *alias : row)
            if (*alias && code != alias) out += std::string(",") + alias;
    }
    return out;
}

bool sameLanguage(const std::string &a, const std::string &b) {
    if (a.empty() || b.empty()) return false;
    const auto primary = b.substr(0, b.find('-')); // "vi-VN" -> "vi"
    return ("," + languageAliases(a) + ",").find("," + primary + ",") != std::string::npos;
}

std::string formatTime(double seconds) {
    const int s = seconds > 0 ? int(seconds) : 0;
    char out[32];
    if (s >= 3600)
        std::snprintf(out, sizeof out, "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
    else
        std::snprintf(out, sizeof out, "%d:%02d", s / 60, s % 60);
    return out;
}

} // namespace pp
