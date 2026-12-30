// Checked access to JSON the server sent. Failures become ProviderErrors.
#pragma once
#include <string>

#include <nlohmann/json.hpp>

#include "provider.hpp"

namespace pp::fields {

using Json = nlohmann::json;

[[noreturn]] void malformed(const std::string &what);
Json parseObject(const std::string &body);
const Json &list(const Json &object, const char *key);   // absent or null = empty
std::string text(const Json &object, const char *key, bool required = false);
int number(const Json &object, const char *key, int fallback = 0);

} // namespace pp::fields
