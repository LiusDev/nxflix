#include "image_cache.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iterator>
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

#ifdef NXFLIX_LIBJPEG
#include <csetjmp>
#include <jpeglib.h>
#include <jerror.h>
#endif

namespace pp {
namespace {

struct Pixels {
    std::unique_ptr<stbi_uc, void (*)(void *)> rgb{nullptr, stbi_image_free};
    int width = 0, height = 0;
};

#ifdef NXFLIX_LIBJPEG
struct JpegErrors {
    jpeg_error_mgr base; // first, so that a pointer to it is one to this
    jmp_buf leave;
};
void jpegFailed(j_common_ptr info) { std::longjmp(reinterpret_cast<JpegErrors *>(info->err)->leave, 1); }
void jpegMessage(j_common_ptr info, int level) {
    if (level < 0 && info->err->msg_code == JWRN_JPEG_EOF) jpegFailed(info); // cut short
}

// Several times as fast as stb_image, above all because it can decode straight
// to a smaller size. No objects with destructors here: errors use longjmp.
stbi_uc *decodeJpeg(const std::string &file, int minWidth, int minHeight, int *width, int *height) {
    jpeg_decompress_struct info;
    JpegErrors errors;
    stbi_uc *volatile out = nullptr;
    info.err = jpeg_std_error(&errors.base);
    errors.base.error_exit = jpegFailed;
    errors.base.emit_message = jpegMessage;
    if (setjmp(errors.leave)) {
        jpeg_destroy_decompress(&info);
        std::free(out);
        return nullptr;
    }
    jpeg_create_decompress(&info);
    jpeg_mem_src(&info, reinterpret_cast<const unsigned char *>(file.data()), static_cast<unsigned long>(file.size()));
    jpeg_read_header(&info, TRUE);
    if (long(info.image_width) * long(info.image_height) > 16'000'000) jpegFailed(reinterpret_cast<j_common_ptr>(&info));
    info.out_color_space = JCS_RGB;
    info.scale_denom = 8;
    for (info.scale_num = 1; info.scale_num < 8; ++info.scale_num) {
        jpeg_calc_output_dimensions(&info);
        if (int(info.output_width) >= minWidth && int(info.output_height) >= minHeight) break;
    }
    jpeg_start_decompress(&info);
    const size_t stride = size_t(info.output_width) * 3;
    out = static_cast<stbi_uc *>(std::malloc(stride * info.output_height));
    if (!out) jpegFailed(reinterpret_cast<j_common_ptr>(&info));
    while (info.output_scanline < info.output_height) {
        JSAMPROW row = out + stride * info.output_scanline;
        jpeg_read_scanlines(&info, &row, 1);
    }
    *width = int(info.output_width);
    *height = int(info.output_height);
    jpeg_finish_decompress(&info);
    jpeg_destroy_decompress(&info);
    return out;
}
#endif

Pixels decode(const std::string &file, ImageSize wanted) {
    Pixels out;
#ifdef NXFLIX_LIBJPEG
    if (file.compare(0, 2, "\xff\xd8") == 0) {
        out.rgb.reset(decodeJpeg(file, wanted.width, wanted.height, &out.width, &out.height));
        if (out.rgb) return out;
    }
#endif
    (void)wanted;
    const auto *bytes = reinterpret_cast<const stbi_uc *>(file.data());
    const int length = int(std::min<size_t>(file.size(), 32 * 1024 * 1024));
    int channels = 0;
    // The console has little memory to spare for a picture of any size.
    if (!stbi_info_from_memory(bytes, length, &out.width, &out.height, &channels) || long(out.width) * out.height > 16'000'000)
        return out;
    out.rgb.reset(stbi_load_from_memory(bytes, length, &out.width, &out.height, &channels, 3));
    return out;
}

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
    const auto decoded = decode(file, imageSize(kind));
    if (!decoded.rgb) return {};
    const int width = decoded.width, height = decoded.height;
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
            const auto *source = decoded.rgb.get() + (size_t(row.first) + r) * size_t(width) * 3;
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

ImageCache::ImageCache(Fetch fetch, ITextures &textures) : fetch_(std::move(fetch)), textures_(textures),
      maxFiles_(textures.slots(ImageKind::Poster) >= 96 ? 32 * 1024 * 1024 : 6 * 1024 * 1024) {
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
        std::shared_ptr<const std::string> file;
        if (const auto kept = files_.find(key.second); kept != files_.end()) {
            file = kept->second.data;
            kept->second.lastUsed = ++uses_;
        }
        lock.unlock();
        std::vector<uint8_t> pixels;
        try {
            const bool fetched = !file;
            if (fetched) file = std::make_shared<const std::string>(fetch_(key.second, *cancel));
            if (!*cancel) pixels = decodeImage(*file, key.first);
            if (fetched && !pixels.empty()) keep(key.second, file);
            if (pixels.empty() && !*cancel) std::fprintf(stderr, "picture is not a JPEG or PNG: %s\n", key.second.c_str());
        } catch (const std::exception &e) {
            if (!*cancel) std::fprintf(stderr, "picture %s: %s\n", key.second.c_str(), e.what());
        }
        lock.lock();
        if (*cancel) busy_.erase(key);
        else loaded_.push_back({key, std::move(pixels)});
    }
}

// Textures are few; the files are small, and spare the network when a picture
// comes back into view.
void ImageCache::keep(const std::string &url, std::shared_ptr<const std::string> file) {
    if (file->size() > maxFiles_ / 8) return;
    std::lock_guard<std::mutex> lock(mutex_);
    auto &kept = files_[url];
    if (kept.data) filesSize_ -= kept.data->size();
    filesSize_ += file->size();
    kept = {std::move(file), ++uses_};
    while (filesSize_ > maxFiles_) {
        const auto oldest = std::min_element(files_.begin(), files_.end(), [](const auto &a, const auto &b) {
            return a.second.lastUsed < b.second.lastUsed;
        });
        filesSize_ -= oldest->second.data->size();
        files_.erase(oldest);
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
    if (entries_.size() > 2000) // long lists leave many behind
        for (auto it = entries_.begin(); it != entries_.end();)
            it = it->second.slot < 0 && it->second.lastUsed + 600 < frame_ ? entries_.erase(it) : std::next(it);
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
