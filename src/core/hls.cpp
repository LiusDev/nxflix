#include "hls.hpp"

#include <algorithm>
#include <cstdlib>

#include "catalog.hpp"

namespace pp {
namespace {

// Value of NAME in an attribute list, honouring quoted commas.
std::string attribute(const std::string &line, const std::string &name) {
    size_t pos = line.find(':');
    if (pos == std::string::npos) return {};
    ++pos;
    while (pos < line.size()) {
        const auto eq = line.find('=', pos);
        if (eq == std::string::npos) break;
        auto key = line.substr(pos, eq - pos);
        key.erase(0, key.find_first_not_of(' ') == std::string::npos ? 0 : key.find_first_not_of(' '));
        const bool quoted = eq + 1 < line.size() && line[eq + 1] == '"';
        const auto start = eq + 1 + (quoted ? 1 : 0);
        auto end = line.find(quoted ? '"' : ',', start);
        if (end == std::string::npos) end = line.size();
        if (key == name) return line.substr(start, end - start);
        const auto comma = line.find(',', end);
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
    return {};
}

bool startsWith(const std::string &s, const char *prefix) { return s.rfind(prefix, 0) == 0; }

} // namespace

HlsPlaylist parseHls(const std::string &text) {
    HlsPlaylist out;
    out.valid = startsWith(text, "#EXTM3U") || startsWith(text, "\xEF\xBB\xBF#EXTM3U");

    HlsVariant pending;
    bool havePending = false;
    size_t pos = startsWith(text, "\xEF\xBB\xBF") ? 3 : 0;
    while (pos < text.size()) {
        auto end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        auto line = text.substr(pos, end - pos);
        pos = end + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.empty()) continue;

        if (line[0] != '#') {
            out.uris.push_back(line);
            if (havePending) {
                pending.uri = line;
                out.variants.push_back(pending);
                havePending = false;
            }
        } else if (startsWith(line, "#EXT-X-STREAM-INF:")) {
            pending = {};
            pending.audioGroup = attribute(line, "AUDIO");
            pending.bandwidth = std::strtol(attribute(line, "BANDWIDTH").c_str(), nullptr, 10);
            const auto resolution = attribute(line, "RESOLUTION");
            const auto x = resolution.find('x');
            if (x != std::string::npos) pending.height = std::atoi(resolution.c_str() + x + 1);
            havePending = true;
        } else if (startsWith(line, "#EXT-X-MEDIA:") && attribute(line, "TYPE") == "SUBTITLES") {
            const auto uri = attribute(line, "URI");
            if (!uri.empty()) {
                out.uris.push_back(uri);
                out.subtitles.push_back({uri, attribute(line, "LANGUAGE"), attribute(line, "NAME")});
            }
        } else if (startsWith(line, "#EXT-X-")) {
            const auto uri = attribute(line, "URI");
            if (!uri.empty()) out.uris.push_back(uri);
            if (!uri.empty() && startsWith(line, "#EXT-X-MEDIA:") && attribute(line, "TYPE") == "AUDIO")
                out.audio.push_back({uri, attribute(line, "LANGUAGE"), attribute(line, "GROUP-ID"),
                                     attribute(line, "NAME"), attribute(line, "DEFAULT") == "YES"});
            if (startsWith(line, "#EXT-X-ENDLIST")) out.ended = true;
            if (startsWith(line, "#EXT-X-MAP:")) out.map = uri;
            if (startsWith(line, "#EXT-X-TARGETDURATION:")) out.targetDuration = std::atoi(line.c_str() + 22);
            if (line.find("BYTERANGE") != std::string::npos) out.byteRanges = true;
        }
    }
    return out;
}

const HlsVariant *pickVariant(const HlsPlaylist &playlist, int maxHeight, const std::string &audioLanguage) {
    const HlsVariant *fits = nullptr, *shortest = nullptr, *unstated = nullptr;
    for (const auto &v : playlist.variants) {
        if (v.height <= 0) {
            if (!unstated || v.bandwidth > unstated->bandwidth) unstated = &v;
            continue;
        }
        if (v.height <= maxHeight && (!fits || v.bandwidth > fits->bandwidth)) fits = &v;
        if (!shortest || v.height < shortest->height) shortest = &v;
    }
    const auto *best = fits ? fits : shortest ? shortest : unstated;
    if (!best) return nullptr;
    auto speaks = [&](const HlsVariant &v) {
        return std::any_of(playlist.audio.begin(), playlist.audio.end(), [&](const HlsAudio &a) {
            return v.hasAudio(a.group) && sameLanguage(audioLanguage, a.language);
        });
    };
    for (const auto &v : playlist.variants)
        if (v.height == best->height && (v.uri == best->uri || v.bandwidth == best->bandwidth) && speaks(v)) return &v;
    return best;
}

std::string keepVariant(const std::string &master, const HlsVariant &variant, const std::string &audioUri) {
    std::string out, streamInfo; // streamInfo waits until its URI line is known
    bool found = false;
    for (size_t pos = 0; pos < master.size();) {
        const auto end = std::min(master.find('\n', pos), master.size());
        auto line = master.substr(pos, end - pos);
        pos = end + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (startsWith(line, "#EXT-X-STREAM-INF:")) {
            streamInfo = line;
            continue;
        }
        if (startsWith(line, "#EXT-X-MEDIA:") && attribute(line, "TYPE") == "AUDIO" &&
            (!variant.hasAudio(attribute(line, "GROUP-ID")) || (!audioUri.empty() && attribute(line, "URI") != audioUri)))
            continue;
        if (startsWith(line, "#EXT-X-I-FRAME-STREAM-INF:")) continue;
        if (!line.empty() && line[0] != '#') {
            const bool keep = !found && line == variant.uri && attribute(streamInfo, "AUDIO") == variant.audioGroup;
            if (keep) out += streamInfo + "\n";
            streamInfo.clear();
            if (!keep) continue;
            found = true;
        }
        out += line + "\n";
    }
    return out;
}

} // namespace pp
