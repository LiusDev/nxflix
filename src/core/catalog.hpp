// Pure helpers over the DTOs.
#pragma once
#include <string>
#include <vector>

#include "models.hpp"

namespace pp {

// Season numbers in order, without duplicates.
std::vector<int> seasonsOf(const MediaDetails &details);
std::vector<Episode> episodesOf(const MediaDetails &details, int season);
const Episode *findEpisode(const MediaDetails &details, const std::string &episodeId);

// "vie" -> "vie,vi": the forms that streams use for one language.
std::string languageAliases(const std::string &code);
// Those to offer as a choice, and "vie" -> "Vietnamese"; an unknown code as it is.
std::vector<std::string> languageCodes();
std::string languageName(const std::string &code);
bool sameLanguage(const std::string &a, const std::string &b);

std::string formatTime(double seconds); // "4:05", "1:02:03"

} // namespace pp
