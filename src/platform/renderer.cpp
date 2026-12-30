// Derived from NXMP; see renderer.hpp.
// SPDX-License-Identifier: GPL-3.0-only
#include "renderer.hpp"

#include <imgui.h>
#include <switch.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <stdexcept>
#include <string>
#include <utility>

#include "crash_report.hpp"
#include "imgui_deko3d.h"

namespace pp {
namespace {
constexpr uint32_t alignUp(uint32_t v, uint32_t a) { return (v + a - 1) & ~(a - 1); }

bool mayRunOut = false; // while creating what the app can do without

// Replaces deko3d's own handler, for which every error is fatal.
void onError(void *, const char *context, DkResult result, const char *message) {
    std::fprintf(stderr, "deko3d: %s: %d %s\n", context ? context : "", int(result), message ? message : "");
    if (result != DkResult_Success && !(mayRunOut && result == DkResult_OutOfMemory)) std::abort();
}
} // namespace

dk::ImageLayout Renderer::layoutFor(unsigned width, unsigned height) {
    dk::ImageLayout layout;
    dk::ImageLayoutMaker{device_}
        .setFlags(DkImageFlags_UsageRender | DkImageFlags_UsagePresent | DkImageFlags_HwCompression |
                  DkImageFlags_Usage2DEngine)
        .setFormat(DkImageFormat_RGBA8_Unorm)
        .setDimensions(width, height)
        .initialize(layout);
    return layout;
}

Renderer::Renderer(bool fullMemory) {
    constexpr unsigned most[imageKinds] = {96, 5, 48}, few[imageKinds] = {36, 3, 24};
    static_assert(1 + 96 + 5 + 48 <= maxDescriptors);
    std::copy_n(fullMemory ? most : few, imageKinds, slots_);
    device_ = dk::DeviceMaker{}.setCbDebug(onError).create();
    queue_ = dk::QueueMaker{device_}.setFlags(DkQueueFlags_Graphics).create();

    const auto largest = layoutFor(1920, 1080);
    imageMemory_ = dk::MemBlockMaker{device_, alignUp((framebuffers + videoImages) *
                                                          alignUp(largest.getSize(), largest.getAlignment()),
                                                      DK_MEMBLOCK_ALIGNMENT)}
                       .setFlags(DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image)
                       .create();
    updateSize();

    commandMemory_ = dk::MemBlockMaker{device_, alignUp(commandSize * framebuffers, DK_MEMBLOCK_ALIGNMENT)}
                         .setFlags(DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached)
                         .create();
    commands_ = dk::CmdBufMaker{device_}.create();
    commands_.addMemory(commandMemory_, 0, commandMemory_.getSize());

    // Samplers first, then images. Slot 0 is the font.
    constexpr uint32_t samplersSize = maxDescriptors * sizeof(dk::SamplerDescriptor);
    constexpr uint32_t imagesSize = maxDescriptors * sizeof(dk::ImageDescriptor);
    descriptorMemory_ = dk::MemBlockMaker{device_, alignUp(samplersSize + imagesSize, DK_MEMBLOCK_ALIGNMENT)}
                            .setFlags(DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached)
                            .create();
    auto *samplers = static_cast<dk::SamplerDescriptor *>(descriptorMemory_.getCpuAddr());
    auto *images = reinterpret_cast<dk::ImageDescriptor *>(samplers + maxDescriptors);
    createTextures(images + 1);
    commands_.bindSamplerDescriptorSet(descriptorMemory_.getGpuAddr(), maxDescriptors);
    commands_.bindImageDescriptorSet(descriptorMemory_.getGpuAddr() + samplersSize, maxDescriptors);
    queue_.submitCommands(commands_.finishList());

    imgui::deko3d::init(device_, queue_, commands_, samplers[0], images[0], dkMakeTextureHandle(0, 0),
                        framebuffers);
}

Renderer::~Renderer() {
    detachPlayer();
    queue_.waitIdle();
    imgui::deko3d::exit();
    // Members are destroyed in reverse order: swapchain, memory, queue, device.
}

// Every texture exists from the start and only its pixels change, so the
// descriptors never do.
void Renderer::createTextures(dk::ImageDescriptor *descriptors) {
    dk::ImageLayout layouts[imageKinds];
    uint32_t strides[imageKinds], alignment = DK_MEMBLOCK_ALIGNMENT, size = 0, starts[imageKinds];
    unsigned count = 0;
    for (int kind = 0; kind < imageKinds; ++kind) {
        const auto [width, height] = imageSize(ImageKind(kind));
        auto &layout = layouts[kind];
        dk::ImageLayoutMaker{device_}
            .setFlags(0)
            .setFormat(DkImageFormat_RGBA8_Unorm)
            .setDimensions(uint32_t(width), uint32_t(height))
            .initialize(layout);
        strides[kind] = alignUp(uint32_t(layout.getSize()), layout.getAlignment());
        alignment = std::max(alignment, layout.getAlignment());
        starts[kind] = alignUp(size, alignment);
        size = starts[kind] + slots_[kind] * strides[kind];
        first_[kind] = count;
        count += slots_[kind];
    }
    mayRunOut = true;
    textureMemory_ = dk::MemBlockMaker{device_, alignUp(size, alignment)}
                         .setFlags(DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image)
                         .create();
    // One buffer holds a backdrop, the largest kind, and then its commands.
    const auto largest = imageSize(ImageKind::Backdrop);
    stagingSize_ = alignUp(uint32_t(largest.width * largest.height * 4), DK_MEMBLOCK_ALIGNMENT) + DK_MEMBLOCK_ALIGNMENT;
    stagingMemory_ = dk::MemBlockMaker{device_, stagingSize_ * uploads}
                         .setFlags(DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached)
                         .create();
    mayRunOut = false;
    if (!textureMemory_ || !stagingMemory_) {
        std::fprintf(stderr, "renderer: no memory for pictures\n");
        std::fill(std::begin(slots_), std::end(slots_), 0);
        textureMemory_ = nullptr;
        stagingMemory_ = nullptr;
        return;
    }
    uploadCommands_ = dk::CmdBufMaker{device_}.create();
    textures_.resize(count);
    for (int kind = 0; kind < imageKinds; ++kind)
        for (unsigned i = 0; i < slots_[kind]; ++i) {
            auto &texture = textures_[first_[kind] + i];
            texture.initialize(layouts[kind], textureMemory_, starts[kind] + i * strides[kind]);
            descriptors[first_[kind] + i].initialize(texture);
        }
}

int Renderer::slots(ImageKind kind) const { return int(slots_[int(kind)]); }

ImTextureID Renderer::put(ImageKind kind, int slot, const uint8_t *rgba) {
    static_assert(ImageCache::uploadsPerFrame < int(uploads));
    const unsigned index = first_[int(kind)] + unsigned(slot);
    const auto [width, height] = imageSize(kind);
    if (static bool first = true; std::exchange(first, false)) crashStage("first picture upload");
    const unsigned turn = nextUpload_;
    nextUpload_ = (nextUpload_ + 1) % uploads;
    uploaded_[turn].wait(); // the GPU has finished with this buffer
    const uint32_t offset = turn * stagingSize_;
    std::memcpy(static_cast<uint8_t *>(stagingMemory_.getCpuAddr()) + offset, rgba, size_t(width) * size_t(height) * 4);

    uploadCommands_.clear();
    uploadCommands_.addMemory(stagingMemory_, offset + stagingSize_ - DK_MEMBLOCK_ALIGNMENT, DK_MEMBLOCK_ALIGNMENT);
    dk::ImageView view{textures_[index]};
    uploadCommands_.copyBufferToImage({stagingMemory_.getGpuAddr() + offset}, view,
                                      {0, 0, 0, uint32_t(width), uint32_t(height), 1});
    uploadCommands_.barrier(DkBarrier_Full, DkInvalidateFlags_Image);
    uploadCommands_.signalFence(uploaded_[turn]);
    queue_.submitCommands(uploadCommands_.finishList());
    queue_.flush();
    return imgui::deko3d::makeTextureID(dkMakeTextureHandle(1 + index, 0));
}

void Renderer::attachPlayer(mpv_handle *mpv) {
    mpv_deko3d_init_params deko{};
    deko.device = device_;
    int advanced = 1;
    mpv_render_param params[] = {
        {MPV_RENDER_PARAM_API_TYPE, const_cast<char *>(MPV_RENDER_API_TYPE_DEKO3D)},
        {MPV_RENDER_PARAM_DEKO3D_INIT_PARAMS, &deko},
        {MPV_RENDER_PARAM_ADVANCED_CONTROL, &advanced},
        {MPV_RENDER_PARAM_INVALID, nullptr},
    };
    if (const int rc = mpv_render_context_create(&context_, mpv, params); rc < 0) {
        context_ = nullptr;
        throw std::runtime_error(std::string("mpv_render_context_create: ") + mpv_error_string(rc));
    }
    videoThread_ = std::jthread([this](std::stop_token stop) { videoLoop(stop); });
    mpv_render_context_set_update_callback(
        context_, [](void *self) { static_cast<Renderer *>(self)->requestVideoFrame(false); }, this);
}

void Renderer::detachPlayer() {
    if (!context_) return;
    mpv_render_context_set_update_callback(context_, nullptr, nullptr);
    videoThread_.request_stop();
    {
        std::lock_guard lock(wakeMutex_); // so the notification cannot be missed
        wake_.notify_all();
    }
    videoThread_.join();
    mpv_render_context_free(context_);
    context_ = nullptr;
}

void Renderer::updateSize() {
    const bool docked = appletGetOperationMode() == AppletOperationMode_Console;
    const unsigned height = docked ? 1080 : 720;
    if (height == height_) return;
    {
        std::lock_guard lock(videoMutex_);
        queue_.waitIdle();
        width_ = docked ? 1920 : 1280;
        height_ = height;
        latestVideo_ = -1;
        buildSwapchain();
    }
    requestVideoFrame(true); // mpv sends no update while paused
}

void Renderer::buildSwapchain() {
    swapchain_ = nullptr;
    const auto layout = layoutFor(width_, height_);
    const auto size = alignUp(layout.getSize(), layout.getAlignment());
    std::array<DkImage const *, framebuffers> images;
    for (unsigned i = 0; i < framebuffers; ++i) {
        framebuffer_[i].initialize(layout, imageMemory_, i * size);
        images[i] = &framebuffer_[i];
    }
    for (unsigned i = 0; i < videoImages; ++i)
        video_[i].initialize(layout, imageMemory_, (framebuffers + i) * size);
    swapchain_ = dk::SwapchainMaker{device_, nwindowGetDefault(), images}.create();
}

void Renderer::begin() {
    slot_ = queue_.acquireImage(swapchain_);
    frameDone_[slot_].wait(); // the GPU is done with this slot's command memory
}

void Renderer::present(bool video) {
    const int slot = slot_;
    commands_.clear();
    commands_.addMemory(commandMemory_, slot * commandSize, commandSize);

    dk::ImageView target{framebuffer_[slot]};
    commands_.bindRenderTargets(&target);
    commands_.setViewports(0, DkViewport{0.0f, 0.0f, float(width_), float(height_)});
    commands_.setScissors(0, DkScissor{0, 0, width_, height_});
    commands_.clearColor(0, DkColorMask_RGBA, 0.0f, 0.0f, 0.0f, 1.0f);
    queue_.submitCommands(commands_.finishList());

    if (const int source = latestVideo_; video && source >= 0) {
        const DkImageRect all{0, 0, 0, width_, height_, 1};
        commands_.copyImage(dk::ImageView{video_[source]}, all, target, all);
        commands_.signalFence(videoCopied_[source]);
        queue_.submitCommands(commands_.finishList());
    }

    imgui::deko3d::render(device_, queue_, commands_, slot);
    commands_.barrier(DkBarrier_Fragments, 0);
    commands_.signalFence(frameDone_[slot]);
    queue_.submitCommands(commands_.finishList());
    queue_.presentImage(swapchain_, slot);
}

void Renderer::forgetVideo() { latestVideo_ = -1; }

void Renderer::requestVideoFrame(bool force) {
    std::lock_guard lock(wakeMutex_);
    frameWanted_ = true;
    forceFrame_ = forceFrame_ || force;
    wake_.notify_one();
}

void Renderer::videoLoop(std::stop_token stop) {
    dk::Fence rendered;
    int slot = 0;
    while (true) {
        bool force;
        {
            std::unique_lock lock(wakeMutex_);
            wake_.wait(lock, [&] { return frameWanted_ || stop.stop_requested(); });
            if (stop.stop_requested()) return;
            frameWanted_ = false;
            force = std::exchange(forceFrame_, false);
        }
        // Always call update(): with advanced control, mpv relies on it.
        const bool newFrame = mpv_render_context_update(context_) & MPV_RENDER_UPDATE_FRAME;
        if (!newFrame && !force) continue;

        std::lock_guard lock(videoMutex_);
        slot = (slot + 1) % int(videoImages);
        mpv_deko3d_fbo target{};
        target.tex = &video_[slot];
        target.ready_fence = &videoCopied_[slot];
        target.done_fence = &rendered;
        target.w = int(width_);
        target.h = int(height_);
        target.format = DkImageFormat_RGBA8_Unorm;
        mpv_render_param params[] = {{MPV_RENDER_PARAM_DEKO3D_FBO, &target}, {MPV_RENDER_PARAM_INVALID, nullptr}};
        mpv_render_context_render(context_, params);
        rendered.wait();
        latestVideo_ = slot;
        mpv_render_context_report_swap(context_);
    }
}

} // namespace pp
