// The picture cache: decoding, order, limits, and stopping for playback.
#include <atomic>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <mutex>

#include "../src/platform/image_cache.hpp"
#include "check.hpp"

using namespace pp;

namespace {
void put32(std::string &out, uint32_t v) {
    for (int shift = 24; shift >= 0; shift -= 8) out += char(v >> shift);
}
void chunk(std::string &out, const std::string &type, const std::string &data) {
    put32(out, uint32_t(data.size()));
    out += type + data;
    put32(out, 0); // stb_image does not check it
}
// A PNG whose left half is red and right half is blue.
std::string png(int width, int height) {
    std::string raw;
    for (int y = 0; y < height; ++y) {
        raw += '\0';
        for (int x = 0; x < width; ++x) raw += x < width / 2 ? std::string("\xff\0\0", 3) : std::string("\0\0\xff", 3);
    }
    std::string zlib = "\x78\x01"; // stored blocks
    for (size_t at = 0; at < raw.size(); at += 65535) {
        const auto part = raw.substr(at, 65535);
        const auto n = uint16_t(part.size());
        zlib += char(at + 65535 >= raw.size());
        for (const uint16_t v : {n, uint16_t(~n)}) zlib += {char(v & 255), char(v >> 8)};
        zlib += part;
    }
    put32(zlib, 0);
    std::string out = "\x89PNG\r\n\x1a\n", header;
    put32(header, uint32_t(width));
    put32(header, uint32_t(height));
    header += std::string("\x08\x02\0\0\0", 5);
    chunk(out, "IHDR", header);
    chunk(out, "IDAT", zlib);
    chunk(out, "IEND", "");
    return out;
}

struct Textures : ITextures {
    int posters = 4, puts = 0;
    int slots(ImageKind kind) const override { return kind == ImageKind::Poster ? posters : 2; }
    ImTextureID put(ImageKind, int slot, const uint8_t *) override {
        ++puts;
        return reinterpret_cast<ImTextureID>(size_t(slot) + 1);
    }
};
} // namespace

int main() {
    for (const auto [w, h] : {std::pair{480, 720}, {900, 360}, {100, 100}, {1, 1}, {241, 361}}) {
        const auto pixels = decodeImage(png(w, h), ImageKind::Poster);
        CHECK(pixels.size() == 240 * 360 * 4);
        if (pixels.empty() || w == 1) continue;
        const auto *row = pixels.data() + 180 * 240 * 4;
        CHECK(row[4 * 4] == 255 && row[4 * 4 + 2] == 0 && row[4 * 4 + 3] == 255);
        CHECK(row[235 * 4] == 0 && row[235 * 4 + 2] == 255);
    }
    { // the same picture as a JPEG of 960x1440
        std::ifstream in("tests/data/halves.jpg", std::ios::binary);
        const std::string jpeg((std::istreambuf_iterator<char>(in)), {});
        for (const auto kind : {ImageKind::Poster, ImageKind::Backdrop, ImageKind::Still}) {
            const auto [width, height] = imageSize(kind);
            const auto pixels = decodeImage(jpeg, kind);
            CHECK(pixels.size() == size_t(width * height * 4));
            if (pixels.empty()) continue;
            const auto *row = pixels.data() + height / 2 * width * 4, *end = row + (width - 1) * 4;
            CHECK(row[0] > 240 && row[1] < 15 && row[2] < 15 && row[3] == 255);
            CHECK(end[0] < 15 && end[1] < 15 && end[2] > 240 && end[3] == 255);
        }
        CHECK(decodeImage(jpeg.substr(0, 200), ImageKind::Poster).empty());
        decodeImage(jpeg.substr(0, jpeg.size() / 2), ImageKind::Poster); // whatever comes of it, no crash
    }
    CHECK(decodeImage("", ImageKind::Poster).empty());
    CHECK(decodeImage("<html>", ImageKind::Poster).empty());
    CHECK(decodeImage(png(50, 50).substr(0, 60), ImageKind::Backdrop).empty());
    CHECK(decodeImage(png(8000, 3).replace(20, 4, std::string("\0\0\x1f\0", 4)), ImageKind::Poster).empty()); // 8000x7936

    Textures textures;
    std::mutex mutex;
    std::vector<std::string> order;
    std::atomic_int active{0}, most{0}, cancelled{0};
    std::atomic_bool block{false};
    const auto file = png(24, 36);
    ImageCache cache([&](const std::string &url, const CancelFlag &cancel) {
        most = std::max(most.load(), ++active);
        {
            std::lock_guard<std::mutex> lock(mutex);
            order.push_back(url);
        }
        do std::this_thread::sleep_for(std::chrono::milliseconds(3));
        while (block && !cancel);
        --active;
        if (cancel) {
            ++cancelled;
            throw ProviderError("Cancelled.");
        }
        if (url == "bad") throw ProviderError("404");
        return url == "text" ? std::string("hello") : file;
    }, textures);
    double now = 0;
    auto show = [&](const std::vector<std::string> &urls, int frames) {
        int there = 0;
        for (int i = 0; i < frames; ++i) {
            there = 0;
            for (const auto &url : urls) there += cache.get(ImageKind::Poster, url).texture != nullptr;
            cache.endFrame(now += 1.0 / 60);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return there;
    };

    CHECK(show({"a", "b", "c", "bad", "text", ""}, 100) == 3);
    CHECK(textures.puts == 3 && order.size() == 5 && most <= 3);
    CHECK(cache.get(ImageKind::Poster, "bad").failed && cache.get(ImageKind::Poster, "text").failed);
    CHECK(cache.get(ImageKind::Poster, "").failed && !cache.get(ImageKind::Poster, "a").failed);
    show({"a", "b", "c", "bad"}, 100);
    CHECK(order.size() == 5); // neither fetched again nor retried at once
    now += 30;
    show({"bad"}, 20);
    CHECK(order.size() == 6 && order.back() == "bad");

    // Four slots: the two longest unused make room, and come back when asked for
    CHECK(show({"b", "c"}, 10) == 2);
    CHECK(show({"b", "c", "d", "e"}, 100) == 4);
    CHECK(textures.puts == 5);
    const auto fetched = order.size();
    CHECK(show({"a", "d"}, 100) == 2);
    CHECK(textures.puts == 6);
    CHECK(order.size() == fetched); // "a" lost its texture, but its file was still here
    // More than fit at once: no slot is taken from a picture on screen
    const int before = textures.puts;
    CHECK(show({"a", "d", "f", "g", "h", "i"}, 100) == 4);
    CHECK(textures.puts <= before + 4);

    // What is no longer wanted is not fetched
    order.clear();
    block = true;
    show({"q1", "q2", "q3", "q4", "q5"}, 10);
    show({"z"}, 10);
    block = false;
    show({"z"}, 50);
    CHECK(order.size() == 4 && order[3] == "z");

    // Asked for twice in a frame, fetched once
    order.clear();
    show({"t", "t", "t"}, 50);
    CHECK(order.size() == 1);

    // Playback: transfers stop at once, and start again afterwards
    order.clear();
    block = true;
    show({"p1", "p2", "p3", "p4"}, 10);
    CHECK(active == 3);
    cache.pause();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK(active == 0 && cancelled == 3 && order.size() == 3);
    block = false;
    CHECK(show({"p1", "p2", "p3", "p4"}, 100) == 4);
    CHECK(most == 3);

    // Without memory for textures there are only placeholders
    textures.posters = 0;
    CHECK(cache.get(ImageKind::Poster, "a").failed);
    block = true; // the destructor must not wait for a transfer
    cache.get(ImageKind::Backdrop, "last");
    cache.endFrame(now);
    return report("images");
}
