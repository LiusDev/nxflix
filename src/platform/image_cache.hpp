// Posters, backdrops and stills: fetched and decoded on three threads, kept in a fixed
// number of equally sized textures. The latest files stay in memory. Knows nothing of the GPU.
#pragma once
#include <imgui.h>

#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "../core/provider.hpp"

namespace pp {

enum class ImageKind { Poster, Backdrop, Still }; // a still is a small 16:9 picture
constexpr int imageKinds = 3;
struct ImageSize {
    int width, height;
};
constexpr ImageSize imageSize(ImageKind kind) {
    return kind == ImageKind::Poster ? ImageSize{240, 360} : kind == ImageKind::Still ? ImageSize{320, 180} : ImageSize{960, 540};
}

// JPEG or PNG to RGBA, scaled and cropped to fill imageSize(kind). Empty if damaged.
std::vector<uint8_t> decodeImage(const std::string &file, ImageKind kind);

class ITextures {
public:
    virtual ~ITextures() = default;
    virtual int slots(ImageKind kind) const = 0;
    // Replaces what the slot holds. Called at most `uploadsPerFrame` times a frame.
    virtual ImTextureID put(ImageKind kind, int slot, const uint8_t *rgba) = 0;
};

class ImageCache {
public:
    static constexpr int uploadsPerFrame = 2;
    using Fetch = std::function<std::string(const std::string &url, const CancelFlag &cancel)>;

    ImageCache(Fetch fetch, ITextures &textures);
    ~ImageCache();
    ImageCache(const ImageCache &) = delete;
    ImageCache &operator=(const ImageCache &) = delete;

    struct Picture {
        ImTextureID texture = nullptr; // null = not there (yet)
        double since = 0;              // when it arrived
        bool failed = false;
    };
    // Ask again every frame while the picture is wanted; the first asked for in
    // a frame is fetched first, and what is no longer asked for is dropped.
    Picture get(ImageKind kind, const std::string &url);
    void endFrame(double now);
    // Stops all transfers, to leave the network to the player.
    void pause();

private:
    using Key = std::pair<ImageKind, std::string>;
    struct Entry {
        Picture picture;
        int slot = -1;
        long lastUsed = -1;
        double failedAt = 0;
    };
    struct Loaded {
        Key key;
        std::vector<uint8_t> pixels;
    };

    struct File {
        std::shared_ptr<const std::string> data;
        long lastUsed = 0;
    };

    void work();
    void keep(const std::string &url, std::shared_ptr<const std::string> file);
    int freeSlot(ImageKind kind);

    Fetch fetch_;
    ITextures &textures_;
    const size_t maxFiles_; // bytes
    std::map<Key, Entry> entries_;
    std::vector<Key> wanted_;
    std::vector<Loaded> ready_;
    long frame_ = 0;
    double now_ = 0;

    std::mutex mutex_; // guards the rest
    std::condition_variable wake_;
    std::vector<Key> queue_; // next one last
    std::set<Key> busy_;     // being fetched, or in loaded_
    std::vector<Loaded> loaded_;
    std::map<std::string, File> files_; // by address
    size_t filesSize_ = 0;
    long uses_ = 0;
    std::shared_ptr<CancelFlag> cancel_ = std::make_shared<CancelFlag>(false);
    bool stop_ = false;
    std::vector<std::thread> threads_;
};

} // namespace pp
