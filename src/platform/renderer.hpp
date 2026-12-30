// deko3d presentation of mpv video plus Dear ImGui.
//
// Derived from NXMP's source/backends/nxmp-render.{h,cpp}
// (https://github.com/proconsule/nxmp), copyright proconsule and darkxex, which
// is based on https://github.com/averne/SwitchWave and
// https://github.com/averne/Fizeau.
// SPDX-License-Identifier: GPL-3.0-only
//
// Changes from NXMP: a fixed set of image textures; framebuffer memory is sized for 1080p so
// docking can resize in place; the render thread waits on a predicate.
#pragma once
#include <deko3d.hpp>
#include <mpv/render_dk3d.h>

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <vector>
#include <thread>

#include "image_cache.hpp"

namespace pp {

class Renderer : public ITextures {
public:
    explicit Renderer(bool fullMemory); // needs an ImGui context with its fonts built
    ~Renderer() override; // call detachPlayer() first
    Renderer(const Renderer &) = delete;
    Renderer &operator=(const Renderer &) = delete;

    void attachPlayer(mpv_handle *mpv); // throws std::runtime_error
    void detachPlayer();                // call before destroying the mpv handle

    // Follows dock changes. Call once per frame, before the UI is laid out.
    void updateSize();
    unsigned width() const { return width_; }
    unsigned height() const { return height_; }

    // Waits until the screen can take another picture. Read the buttons after
    // this, not before, or they are a frame old when the picture appears.
    void begin();
    // Presents ImGui's draw data, over the latest video frame if wanted.
    void present(bool video);
    // Pictures for the UI. No slots if there is no memory for them.
    int slots(ImageKind kind) const override;
    ImTextureID put(ImageKind kind, int slot, const uint8_t *rgba) override;

    void forgetVideo(); // so the next title does not start with an old frame

private:
    static constexpr unsigned framebuffers = 3, videoImages = 3;
    static constexpr unsigned commandSize = 0x10000, maxDescriptors = 256;
    static constexpr unsigned uploads = 3; // staging buffers, used in turn

    dk::ImageLayout layoutFor(unsigned width, unsigned height);
    void createTextures(dk::ImageDescriptor *descriptors);
    void buildSwapchain();
    void requestVideoFrame(bool force);
    void videoLoop(std::stop_token stop);

    dk::UniqueDevice device_;
    dk::UniqueQueue queue_;
    dk::UniqueMemBlock imageMemory_, commandMemory_, descriptorMemory_;
    dk::UniqueCmdBuf commands_;
    dk::Image framebuffer_[framebuffers], video_[videoImages];
    dk::Fence frameDone_[framebuffers], videoCopied_[videoImages];
    dk::UniqueSwapchain swapchain_;
    // Descriptor 0 is the font; the pictures follow, one ImageKind after another.
    unsigned slots_[imageKinds] = {}, first_[imageKinds] = {};
    dk::UniqueMemBlock textureMemory_, stagingMemory_;
    std::vector<dk::Image> textures_;
    dk::UniqueCmdBuf uploadCommands_;
    dk::Fence uploaded_[uploads];
    uint32_t stagingSize_ = 0;
    unsigned nextUpload_ = 0;
    unsigned width_ = 0, height_ = 0;
    int slot_ = 0; // the framebuffer being drawn

    mpv_render_context *context_ = nullptr;
    std::mutex videoMutex_; // guards video_, width_/height_ and rendering into them
    std::atomic_int latestVideo_ = -1;

    std::mutex wakeMutex_;
    std::condition_variable wake_;
    bool frameWanted_ = false, forceFrame_ = false; // guarded by wakeMutex_
    std::jthread videoThread_;
};

} // namespace pp
