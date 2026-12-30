#include "config.hpp"

#include <cstdio>

#include <nlohmann/json.hpp>

namespace pp {
namespace {

using Json = nlohmann::json;

std::string readString(const Json &root, const char *key, std::vector<std::string> &errors) {
    const auto it = root.find(key);
    if (it == root.end()) return {};
    if (!it->is_string()) {
        errors.push_back(std::string(key) + " must be text in double quotes.");
        return {};
    }
    return it->get<std::string>();
}

std::string readLanguage(const Json &root, const char *key, std::vector<std::string> &errors) {
    const auto value = readString(root, key, errors);
    bool valid = value.empty() || value.size() == 2 || value.size() == 3;
    for (char c : value) valid = valid && c >= 'a' && c <= 'z';
    if (!valid) {
        errors.push_back(std::string(key) +
                         " must be a 2- or 3-letter lower-case code such as \"vie\", or \"\".");
        return {};
    }
    return value;
}

int readHeight(const Json &root, const char *key, int fallback, std::vector<std::string> &errors) {
    const auto it = root.find(key);
    if (it == root.end()) return fallback;
    if (it->is_number_integer()) {
        const auto value = it->get<double>();
        if (value >= 144 && value <= 2160) return int(value);
    }
    errors.push_back(std::string(key) + " must be a whole number from 144 to 2160.");
    return fallback;
}

} // namespace

ConfigResult parseConfig(const std::string &text) {
    ConfigResult result;
    auto &errors = result.errors;

    Json root;
    try {
        root = Json::parse(text);
    } catch (const Json::parse_error &e) {
        errors.push_back("The file is not valid JSON near character " + std::to_string(e.byte) +
                         ". Check for a missing quote or comma.");
        return result;
    }
    if (!root.is_object()) {
        errors.push_back("The file must contain one JSON object: { ... }.");
        return result;
    }

    auto &config = result.config;
    const auto base = readString(root, "serverBaseUrl", errors);
    if (const auto url = parseUrl(base)) {
        config.server = *url;
        if (url->path.find('?') != std::string::npos)
            errors.push_back("serverBaseUrl must not contain a query (\"?\").");
        else if (url->path.back() != '/')
            config.server.path += '/';
    } else if (base.find('@') != std::string::npos) {
        errors.push_back("serverBaseUrl must not contain a user name or password. Use apiKey.");
    } else {
        errors.push_back("Set serverBaseUrl to your server's address, "
                         "for example \"http://192.168.1.20:8080\".");
    }

    const auto api = readString(root, "serverApi", errors);
    if (api == "backend")
        config.api = ServerApi::Backend;
    else if (!api.empty() && api != "personal")
        errors.push_back("serverApi must be \"personal\" or \"backend\".");

    config.apiKey = readString(root, "apiKey", errors);
    for (unsigned char c : config.apiKey) {
        if (c <= 0x20 || c >= 0x7f) {
            errors.push_back("apiKey must not contain spaces, line breaks or accented letters.");
            break;
        }
    }

    config.preferredAudioLanguage = readLanguage(root, "preferredAudioLanguage", errors);
    config.preferredSubtitleLanguage = readLanguage(root, "preferredSubtitleLanguage", errors);
    config.maxHeightHandheld = readHeight(root, "maxHeightHandheld", 720, errors);
    config.maxHeightDocked = readHeight(root, "maxHeightDocked", 1080, errors);
    if (const auto it = root.find("autoUpdate"); it != root.end()) {
        if (it->is_boolean()) config.autoUpdate = it->get<bool>();
        else errors.push_back("autoUpdate must be true or false, without quotes.");
    }
    return result;
}

ConfigResult loadConfig(const std::string &path) {
    FILE *file = std::fopen(path.c_str(), "rb");
    if (!file) {
        ConfigResult result;
        result.errors.push_back("The file is missing. Copy config.example.json to this path "
                                "and set serverBaseUrl.");
        return result;
    }
    std::string text;
    char buffer[4096];
    size_t n;
    while ((n = std::fread(buffer, 1, sizeof buffer, file)) > 0 && text.size() < 64 * 1024)
        text.append(buffer, n);
    std::fclose(file);
    return parseConfig(text);
}

} // namespace pp
