#include "image_cache.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <system_error>
#include <utility>

#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_MAX_DIMENSIONS 8192
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include <stb/stb_image.h>
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace pp {
namespace {

// For each output pixel, the input pixels it covers and their weights (sum 256).
struct Span {
    int first = 0;
    std::vector<int> weights;
};

std::vector<Span> spans(int out, double offset, double scale, int in) {
    std::vector<Span> result(static_cast<size_t>(out));
    const double half = std::max(scale, 1.0) / 2;
    for (int i = 0; i < out; ++i) {
        const double center = offset + (i + 0.5) * scale;
        const double from = std::clamp(center - half, 0.0, in - 1.0), to = std::clamp(center + half, from + 1e-3, double(in));
        auto &span = result[size_t(i)];
        span.first = int(from);
        int left = 256;
        for (int p = span.first; p < in && p < to; ++p) {
            const double covered = std::min(to, p + 1.0) - std::max(from, double(p));
            const int weight = std::min(left, int(std::lround(covered / (to - from) * 256)));
            span.weights.push_back(weight);
            left -= weight;
        }
        span.weights[span.weights.size() / 2] += left;
    }
    return result;
}

} // namespace

std::vector<uint8_t> decodeImage(const std::string &file, ImageKind kind) {
    const auto *bytes = reinterpret_cast<const stbi_uc *>(file.data());
    const int length = int(std::min<size_t>(file.size(), 32 * 1024 * 1024));
    int width = 0, height = 0, channels = 0;
    // The console has little memory to spare for a picture of any size.
    if (!stbi_info_from_memory(bytes, length, &width, &height, &channels) || long(width) * height > 16'000'000) return {};
    const std::unique_ptr<stbi_uc, void (*)(void *)> pixels(
        stbi_load_from_memory(bytes, length, &width, &height, &channels, 3), stbi_image_free);
    if (!pixels) return {};

    const auto [outWidth, outHeight] = imageSize(kind);
    const double scale = std::min(double(width) / outWidth, double(height) / outHeight);
    const auto columns = spans(outWidth, (width - outWidth * scale) / 2, scale, width);
    const auto rows = spans(outHeight, (height - outHeight * scale) / 2, scale, height);
    std::vector<uint8_t> out(size_t(outWidth) * size_t(outHeight) * 4, 255);
    std::vector<int> line(size_t(width) * 3);
    for (int y = 0; y < outHeight; ++y) {
        const auto &row = rows[size_t(y)];
        std::fill(line.begin(), line.end(), 0);
        for (size_t r = 0; r < row.weights.size(); ++r) {
            const auto *source = pixels.get() + (size_t(row.first) + r) * size_t(width) * 3;
            for (size_t i = 0; i < line.size(); ++i) line[i] += source[i] * row.weights[r];
        }
        auto *target = out.data() + size_t(y) * size_t(outWidth) * 4;
        for (const auto &column : columns) {
            for (size_t c = 0; c < 3; ++c) {
                int sum = 0;
                for (size_t i = 0; i < column.weights.size(); ++i)
                    sum += line[(size_t(column.first) + i) * 3 + c] * column.weights[i];
                target[c] = uint8_t(std::clamp((sum + 32768) >> 16, 0, 255));
            }
            target += 4;
        }
    }
    return out;
}

ImageCache::ImageCache(Fetch fetch, ITextures &textures) : fetch_(std::move(fetch)), textures_(textures) {
    // Few, because the console has twelve socket sessions; opening a title uses six.
    try {
        for (int i = 0; i < 3; ++i) threads_.emplace_back([this] { work(); });
    } catch (const std::system_error &) { // no threads: placeholders
    }
}

ImageCache::~ImageCache() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
        *cancel_ = true;
    }
    wake_.notify_all();
    for (auto &thread : threads_) thread.join();
}

void ImageCache::work() {
    std::unique_lock<std::mutex> lock(mutex_);
    while (true) {
        wake_.wait(lock, [&] { return stop_ || !queue_.empty(); });
        if (stop_) return;
        const Key key = std::move(queue_.back());
        queue_.pop_back();
        busy_.insert(key);
        const auto cancel = cancel_;
        lock.unlock();
        std::vector<uint8_t> pixels;
        try {
            const auto file = fetch_(key.second, *cancel);
            if (!*cancel) pixels = decodeImage(file, key.first);
            if (pixels.empty() && !*cancel) std::fprintf(stderr, "picture is not a JPEG or PNG: %s\n", key.second.c_str());
        } catch (const std::exception &e) {
            if (!*cancel) std::fprintf(stderr, "picture %s: %s\n", key.second.c_str(), e.what());
        }
        lock.lock();
        if (*cancel) busy_.erase(key);
        else loaded_.push_back({key, std::move(pixels)});
    }
}

ImageCache::Picture ImageCache::get(ImageKind kind, const std::string &url) {
    if (url.empty() || textures_.slots(kind) == 0) return {nullptr, 0, true};
    const Key key{kind, url};
    auto &entry = entries_[key];
    const bool asked = std::exchange(entry.lastUsed, frame_) == frame_; // already, in this frame
    if (!asked && entry.slot < 0 && (!entry.picture.failed || now_ - entry.failedAt > 20)) wanted_.push_back(key);
    return entry.picture;
}

// The GPU may still be drawing the last few frames, so their slots are taken.
int ImageCache::freeSlot(ImageKind kind) {
    std::vector<bool> used(size_t(textures_.slots(kind)));
    auto oldest = entries_.end();
    for (auto it = entries_.begin(); it != entries_.end(); ++it) {
        if (it->first.first != kind || it->second.slot < 0) continue;
        used[size_t(it->second.slot)] = true;
        if (oldest == entries_.end() || it->second.lastUsed < oldest->second.lastUsed) oldest = it;
    }
    const auto unused = std::find(used.begin(), used.end(), false);
    if (unused != used.end()) return int(unused - used.begin());
    if (oldest->second.lastUsed + 5 > frame_) return -1;
    const int slot = oldest->second.slot;
    entries_.erase(oldest);
    return slot;
}

void ImageCache::endFrame(double now) {
    now_ = now;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto &loaded : loaded_) ready_.push_back(std::move(loaded));
        loaded_.clear();
    }
    int uploads = 0;
    for (auto it = ready_.begin(); it != ready_.end();) {
        auto &entry = entries_[it->key];
        const bool wanted = entry.lastUsed + 30 > frame_;
        if (it->pixels.empty()) {
            entry.picture.failed = true;
            entry.failedAt = now;
        } else if (wanted) {
            const int slot = uploads < uploadsPerFrame ? freeSlot(it->key.first) : -1;
            if (slot < 0) {
                ++it;
                continue;
            }
            ++uploads;
            entry.slot = slot;
            entry.picture = {textures_.put(it->key.first, slot, it->pixels.data()), now, false};
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            busy_.erase(it->key);
        }
        it = ready_.erase(it);
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        queue_.clear();
        for (auto it = wanted_.rbegin(); it != wanted_.rend(); ++it) {
            const auto &entry = entries_[*it];
            const bool settled = entry.slot >= 0 || (entry.picture.failed && entry.failedAt == now); // just above
            if (!settled && !busy_.count(*it)) queue_.push_back(*it);
        }
        if (!queue_.empty()) wake_.notify_all();
    }
    wanted_.clear();
    ++frame_;
}

void ImageCache::pause() {
    wanted_.clear();
    std::lock_guard<std::mutex> lock(mutex_);
    queue_.clear();
    if (busy_.empty()) return;
    *cancel_ = true;
    cancel_ = std::make_shared<CancelFlag>(false);
}

} // namespace pp
