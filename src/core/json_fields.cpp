#include "json_fields.hpp"

namespace pp::fields {

void malformed(const std::string &what) {
    throw ProviderError("The server sent an unexpected reply: " + what + ".");
}

Json parseObject(const std::string &body) {
    auto json = Json::parse(body, nullptr, false);
    if (!json.is_object()) malformed("not a JSON object");
    return json;
}

const Json &list(const Json &object, const char *key) {
    static const Json empty = Json::array();
    const auto it = object.find(key);
    if (it == object.end() || it->is_null()) return empty;
    if (!it->is_array()) malformed(std::string("\"") + key + "\" is not a list");
    return *it;
}

std::string text(const Json &object, const char *key, bool required) {
    if (!object.is_object()) malformed("a list entry is not an object");
    const auto it = object.find(key);
    if (it != object.end() && it->is_string() && !(required && it->get_ref<const std::string &>().empty()))
        return it->get<std::string>();
    if (required || (it != object.end() && !it->is_null() && !it->is_string()))
        malformed(std::string("\"") + key + "\" is missing or not text");
    return {};
}

int number(const Json &object, const char *key, int fallback) {
    const auto it = object.find(key);
    if (it == object.end() || it->is_null()) return fallback;
    if (!it->is_number()) malformed(std::string("\"") + key + "\" is not a number");
    const auto value = it->get<double>();
    if (!(value >= 0 && value <= 1e9)) malformed(std::string("\"") + key + "\" is out of range");
    return int(value);
}

} // namespace pp::fields
