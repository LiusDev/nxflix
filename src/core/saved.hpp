// What the app keeps about titles in its own files on the SD card.
#pragma once
#include <optional>
#include <string>

#include <nlohmann/json.hpp>

#include "models.hpp"

namespace pp::saved {

using Json = nlohmann::json;

// These read files that may be damaged, and never throw.
std::string text(const Json &object, const char *key);
double number(const Json &object, const char *key, double most);
Json toJson(const MediaSummary &title);
std::optional<MediaSummary> summary(const Json &json);

// An object, or null if there is no usable file.
Json read(const std::string &path);
// Writes beside the old file first, so that a power cut cannot lose both.
bool write(const std::string &path, const Json &json);

} // namespace pp::saved
