#pragma once

// Draws a PictureLook over a finished picture.

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "render/picture_look.h"
#include "render/vk_context.h"

namespace tox2 {

// Renderer thread. The caller keeps the device idle before destroying the pass.
class PictureLookPass {
public:
    // The picture, which the caller owns. `to` brings it into a layout, after everything recorded before.
    struct Picture {
        VkImage image = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        VkFormat format = VK_FORMAT_UNDEFINED;
        std::uint32_t width = 0, height = 0;
        std::function<void(VkImageLayout)> to;
    };

    explicit PictureLookPass(VkContext& context);
    ~PictureLookPass();
    PictureLookPass(const PictureLookPass&) = delete;
    PictureLookPass& operator=(const PictureLookPass&) = delete;

    // Outside a rendering instance. When the picture has another size than before, `retired` holds the images of the
    // old one, which commands in flight may still use. False with `error` on failure; the picture is untouched then.
    bool record(VkCommandBuffer cmd, const Picture& picture, const PictureLook& look, std::shared_ptr<void>& retired,
                std::string& error);
    // The next picture is not the one after the last, so nothing of that one stays in it.
    void forgetLast() { has_last_ = false; }

private:
    struct Image;
    struct Images;
    enum class Step : std::uint8_t { Blur, Combine };

    bool prepare(const Picture& picture, std::shared_ptr<void>& retired, std::string& error);
    bool createObjects(std::string& error);
    bool createPipeline(Step step, VkFormat format, std::string& error);
    void draw(VkCommandBuffer cmd, Step step, VkImageView target, std::uint32_t width, std::uint32_t height,
              const std::array<VkImageView, 4>& reads, const void* constants, std::uint32_t bytes);

    VkContext& context_;
    std::shared_ptr<Images> images_;
    bool has_last_ = false;
    VkSampler sampler_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout set_layout_ = VK_NULL_HANDLE;
    VkPipelineLayout pipeline_layout_ = VK_NULL_HANDLE;
    std::array<VkPipeline, 2> pipelines_{};
    VkFormat combined_format_ = VK_FORMAT_UNDEFINED;  // the format that the Combine pipeline writes
};

}  // namespace tox2
