#include "update.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>
#include <nlohmann/json.hpp>

namespace pp {
namespace {

using Json = nlohmann::json;

constexpr uint64_t largest = 200 * 1024 * 1024;

std::string textOf(const Json &object, const char *key) {
    const auto it = object.find(key);
    return it != object.end() && it->is_string() ? it->get<std::string>() : "";
}

// Exactly X.Y.Z, without signs or anything after it
bool parseVersion(const std::string &text, unsigned (&out)[3]) {
    size_t at = 0;
    for (int i = 0; i < 3; ++i) {
        const size_t start = at;
        out[i] = 0;
        while (at < text.size() && text[at] >= '0' && text[at] <= '9' && at - start < 6) out[i] = out[i] * 10 + unsigned(text[at++] - '0');
        if (at == start) return false;
        if (i < 2 && (at >= text.size() || text[at++] != '.')) return false;
    }
    return at == text.size();
}

} // namespace

bool newerVersion(const std::string &a, const std::string &b) {
    unsigned x[3], y[3];
    return parseVersion(a, x) && parseVersion(b, y) && std::lexicographical_compare(y, y + 3, x, x + 3);
}

std::string plainNotes(const std::string &markdown) {
    std::string out;
    bool blank = true; // no blank lines at the start, and never two together
    for (size_t pos = 0; pos < markdown.size();) {
        const auto end = std::min(markdown.find('\n', pos), markdown.size());
        auto line = markdown.substr(pos, end - pos);
        pos = end + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (const auto mark = line.find_first_not_of('#'); mark != std::string::npos && mark > 0 && line[mark] == ' ')
            line.erase(0, mark + 1);
        const auto indent = line.find_first_not_of(' ');
        if (indent != std::string::npos && indent + 1 < line.size() && (line[indent] == '-' || line[indent] == '*') && line[indent + 1] == ' ')
            line.replace(indent, 1, "\xE2\x80\xA2");
        for (const char *mark : {"**", "`"})
            for (size_t at; (at = line.find(mark)) != std::string::npos;) line.erase(at, std::strlen(mark));
        for (size_t open = 0; (open = line.find('[', open)) != std::string::npos;) { // [text](address)
            const auto middle = line.find("](", open), close = middle == std::string::npos ? middle : line.find(')', middle);
            if (close == std::string::npos) break;
            line.erase(middle, close - middle + 1);
            line.erase(open, 1);
        }
        if (line.empty() && blank) continue;
        blank = line.empty();
        out += line + "\n";
    }
    while (!out.empty() && out.back() == '\n') out.pop_back();
    return out;
}

std::optional<Release> releaseFrom(const std::string &json, const std::string &current) {
    const auto root = Json::parse(json, nullptr, false);
    if (!root.is_object()) throw ProviderError("GitHub's reply is not a release.");
    Release out;
    out.version = textOf(root, "tag_name");
    if (!out.version.empty() && out.version[0] == 'v') out.version.erase(0, 1);
    if (!newerVersion(out.version, current)) return std::nullopt;
    out.notes = plainNotes(textOf(root, "body"));
    const auto assets = root.find("assets");
    if (assets == root.end() || !assets->is_array()) return std::nullopt;
    for (const auto &asset : *assets) {
        if (!asset.is_object() || textOf(asset, "name") != "nxflix.nro") continue;
        const auto size = asset.find("size");
        const auto digest = textOf(asset, "digest");
        out.url = textOf(asset, "browser_download_url");
        if (size == asset.end() || !size->is_number_unsigned() || digest.size() != 71 || digest.compare(0, 7, "sha256:") != 0 ||
            out.url.compare(0, 19, "https://github.com/") != 0)
            return std::nullopt;
        out.size = size->get<uint64_t>();
        out.sha256 = digest.substr(7);
        if (out.size == 0 || out.size > largest) return std::nullopt;
        return out;
    }
    return std::nullopt; // its build has not finished
}

void downloadRelease(IHttpClient &http, const Release &release, const std::string &path, std::atomic_int &percent,
                     const CancelFlag &cancel) {
    percent = 0;
    std::remove(path.c_str());
    std::unique_ptr<std::FILE, int (*)(std::FILE *)> file(std::fopen(path.c_str(), "wb"), std::fclose);
    if (!file) throw ProviderError("Cannot write to the SD card.");
    std::string problem;
    try {
        // The card is far faster with large writes than with curl's small ones.
        std::setvbuf(file.get(), nullptr, _IOFBF, 256 * 1024);
        Sha256 hash;
        uint64_t done = 0;
        const auto status = http.stream(release.url, {}, cancel, [&](const char *data, size_t size) {
            if (done + size > release.size) problem = "The download is larger than announced.";
            else if (std::fwrite(data, 1, size, file.get()) != size) problem = "Cannot write to the SD card. Is it full?";
            if (!problem.empty()) return false;
            hash.add(data, size);
            done += size;
            percent = int(done * 100 / release.size);
            return true;
        });
        if (status != 200) problem = "GitHub answered HTTP " + std::to_string(status) + ".";
        else if (std::fclose(file.release()) != 0) problem = "Cannot write to the SD card. Is it full?";
        else if (done != release.size || hash.hex() != release.sha256) problem = "The download is damaged.";
    } catch (const std::exception &e) {
        if (problem.empty()) problem = e.what();
    }
    if (problem.empty()) return;
    file.reset();
    std::remove(path.c_str());
    throw ProviderError(problem);
}

bool installUpdate(const std::string &fresh, const std::string &app) {
    const auto old = app + ".bak"; // the Homebrew Menu lists only *.nro
    std::remove(old.c_str());
    if (std::rename(app.c_str(), old.c_str()) != 0) return false;
    if (std::rename(fresh.c_str(), app.c_str()) == 0) return true;
    std::rename(old.c_str(), app.c_str());
    return false;
}

std::optional<UpdateRecord> loadUpdateRecord(const std::string &path) {
    std::unique_ptr<std::FILE, int (*)(std::FILE *)> file(std::fopen(path.c_str(), "rb"), [](std::FILE *f) { return f ? std::fclose(f) : 0; });
    if (!file) return std::nullopt;
    std::string text(256 * 1024, '\0');
    text.resize(std::fread(&text[0], 1, text.size(), file.get()));
    const auto root = Json::parse(text, nullptr, false);
    if (!root.is_object() || textOf(root, "version").empty()) return std::nullopt;
    return UpdateRecord{textOf(root, "version"), textOf(root, "notes")};
}

bool saveUpdateRecord(const std::string &path, const UpdateRecord &record) {
    const auto text = Json{{"version", record.version}, {"notes", record.notes}}.dump(1, ' ', false, Json::error_handler_t::replace);
    std::FILE *file = std::fopen(path.c_str(), "wb");
    if (!file) return false;
    const bool written = std::fwrite(text.data(), 1, text.size(), file) == text.size();
    return std::fclose(file) == 0 && written;
}

// FIPS 180-4
void Sha256::block(const uint8_t *data) {
    static constexpr uint32_t k[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be,
        0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa,
        0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85,
        0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
        0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f,
        0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
    const auto turn = [](uint32_t x, int n) { return x >> n | x << (32 - n); };
    uint32_t w[64], s[8];
    for (int i = 0; i < 16; ++i)
        w[i] = uint32_t(data[4 * i]) << 24 | uint32_t(data[4 * i + 1]) << 16 | uint32_t(data[4 * i + 2]) << 8 | data[4 * i + 3];
    for (int i = 16; i < 64; ++i)
        w[i] = w[i - 16] + (turn(w[i - 15], 7) ^ turn(w[i - 15], 18) ^ w[i - 15] >> 3) + w[i - 7] +
               (turn(w[i - 2], 17) ^ turn(w[i - 2], 19) ^ w[i - 2] >> 10);
    std::copy(state_, state_ + 8, s);
    for (int i = 0; i < 64; ++i) {
        const uint32_t a = s[7] + (turn(s[4], 6) ^ turn(s[4], 11) ^ turn(s[4], 25)) + ((s[4] & s[5]) ^ (~s[4] & s[6])) + k[i] + w[i];
        const uint32_t b = (turn(s[0], 2) ^ turn(s[0], 13) ^ turn(s[0], 22)) + ((s[0] & s[1]) ^ (s[0] & s[2]) ^ (s[1] & s[2]));
        std::copy_backward(s, s + 7, s + 8);
        s[4] += a;
        s[0] = a + b;
    }
    for (int i = 0; i < 8; ++i) state_[i] += s[i];
}

void Sha256::add(const void *data, size_t size) {
    auto *bytes = static_cast<const uint8_t *>(data);
    while (size > 0) {
        const size_t used = total_ % 64, part = std::min(size, 64 - used);
        std::memcpy(buffer_ + used, bytes, part);
        total_ += part;
        bytes += part;
        size -= part;
        if (used + part == 64) block(buffer_);
    }
}

std::string Sha256::hex() {
    const uint64_t bits = total_ * 8;
    add("\x80", 1);
    while (total_ % 64 != 56) add("\0", 1);
    uint8_t length[8];
    for (int i = 0; i < 8; ++i) length[i] = uint8_t(bits >> (56 - 8 * i));
    add(length, 8);
    char out[65];
    for (int i = 0; i < 8; ++i) std::snprintf(out + 8 * i, 9, "%08x", unsigned(state_[i]));
    return out;
}

} // namespace pp
