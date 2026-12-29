#include "render/picture_look_pass.h"

#include <algorithm>
#include <iterator>
#include <vector>

#include "render/shader_compiler.h"

namespace tox2 {

namespace {

constexpr VkFormat kGlowFormat = VK_FORMAT_R16G16B16A16_SFLOAT;  // 8 bits show steps in a wide blur
// The size of the picture that is blurred. The width of a glow counts in its pixels.
constexpr std::uint32_t kSmallWidth = 320, kSmallHeight = 180;
constexpr std::uint32_t kReads = 4;

constexpr const char* kVertexGlsl = R"(#version 450
void main() {
  vec2 p = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";

struct BlurConstants {
    float step[2];
    float width;
};
constexpr const char* kBlurGlsl = R"(#version 450
layout(push_constant) uniform Blur { vec2 step; float width; } pc;
layout(set = 0, binding = 0) uniform sampler2D picture;
layout(location = 0) out vec4 result;
void main() {
  vec2 uv = gl_FragCoord.xy / vec2(textureSize(picture, 0));
  int reach = int(ceil(2.5 * pc.width));
  vec3 sum = vec3(0.0);
  float total = 0.0;
  for (int i = -reach; i <= reach; ++i) {
    float share = exp(-0.5 * float(i * i) / (pc.width * pc.width));
    sum += share * texture(picture, uv + pc.step * float(i)).rgb;
    total += share;
  }
  result = vec4(sum / total, 1.0);
}
)";

struct CombineConstants {
    float glow[PictureLook::kGlows][4];  // color and strength
    float again;
    float size;
};
constexpr const char* kCombineGlsl = R"(#version 450
layout(push_constant) uniform Combine { vec4 glow[2]; float again; float size; } pc;
layout(set = 0, binding = 0) uniform sampler2D picture;
layout(set = 0, binding = 1) uniform sampler2D glow0;
layout(set = 0, binding = 2) uniform sampler2D glow1;
layout(set = 0, binding = 3) uniform sampler2D last;
layout(location = 0) out vec4 result;
void main() {
  vec4 now = texelFetch(picture, ivec2(gl_FragCoord.xy), 0);
  vec2 uv = gl_FragCoord.xy / vec2(textureSize(picture, 0));
  vec3 color = now.rgb;
  color = mix(color, max(color, texture(glow0, uv).rgb * pc.glow[0].rgb), pc.glow[0].a);
  color = mix(color, max(color, texture(glow1, uv).rgb * pc.glow[1].rgb), pc.glow[1].a);
  if (pc.again > 0.0) color = mix(color, texture(last, (uv - 0.5) / pc.size + 0.5).rgb, pc.again);
  result = vec4(color, now.a);
}
)";
// Only names in the shader cache, which tells different texts apart by itself.
constexpr std::uint64_t kVertexKey = 0x6c6f6f6b0001ull, kBlurKey = 0x6c6f6f6b0002ull, kCombineKey = 0x6c6f6f6b0003ull;

void barrier(VkCommandBuffer cmd, VkImage image, VkImageLayout from, VkImageLayout to) {
    VkImageMemoryBarrier2 change{};
    change.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    change.srcStageMask = change.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT |
                                                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                                                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    change.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
    change.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    change.oldLayout = from;
    change.newLayout = to;
    change.srcQueueFamilyIndex = change.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    change.image = image;
    change.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkDependencyInfo dependency{};
    dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dependency.imageMemoryBarrierCount = 1;
    dependency.pImageMemoryBarriers = &change;
    vkCmdPipelineBarrier2(cmd, &dependency);
}

}  // namespace

struct PictureLookPass::Image {
    VkContext* context = nullptr;
    VkImage image = VK_NULL_HANDLE;
    VmaAllocation allocation = nullptr;
    VkImageView view = VK_NULL_HANDLE;
    std::uint32_t width = 0, height = 0;

    Image() = default;
    Image(const Image&) = delete;
    Image& operator=(const Image&) = delete;
    ~Image() {
        if (view != VK_NULL_HANDLE) vkDestroyImageView(context->device(), view, nullptr);
        if (image != VK_NULL_HANDLE) vmaDestroyImage(context->allocator(), image, allocation);
    }

    bool create(VkContext& owner, VkFormat format, VkImageUsageFlags usage, std::uint32_t w, std::uint32_t h) {
        context = &owner;
        width = w;
        height = h;
        VkImageCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        info.imageType = VK_IMAGE_TYPE_2D;
        info.format = format;
        info.extent = {w, h, 1};
        info.mipLevels = info.arrayLayers = 1;
        info.samples = VK_SAMPLE_COUNT_1_BIT;
        info.tiling = VK_IMAGE_TILING_OPTIMAL;
        info.usage = usage | VK_IMAGE_USAGE_SAMPLED_BIT;
        VmaAllocationCreateInfo where{};
        where.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        if (vmaCreateImage(owner.allocator(), &info, &where, &image, &allocation, nullptr) != VK_SUCCESS) {
            image = VK_NULL_HANDLE;
            return false;
        }
        VkImageViewCreateInfo view_info{};
        view_info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        view_info.image = image;
        view_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view_info.format = format;
        view_info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        if (vkCreateImageView(owner.device(), &view_info, nullptr, &view) == VK_SUCCESS) return true;
        view = VK_NULL_HANDLE;
        return false;
    }
    [[nodiscard]] VkOffset3D end() const {
        return {static_cast<std::int32_t>(width), static_cast<std::int32_t>(height), 1};
    }
};

struct PictureLookPass::Images {
    VkFormat format = VK_FORMAT_UNDEFINED;
    Image copy;   // the picture as it was
    Image last;   // the last one with its look
    Image half;   // on the way to `small`, so that no pixel is left out
    Image small;  // what is blurred
    Image between;
    std::array<Image, PictureLook::kGlows> glows;
};

PictureLookPass::PictureLookPass(VkContext& context) : context_(context) {}

PictureLookPass::~PictureLookPass() {
    images_.reset();
    const VkDevice device = context_.device();
    for (const VkPipeline pipeline : pipelines_)
        if (pipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, pipeline, nullptr);
    if (pipeline_layout_ != VK_NULL_HANDLE) vkDestroyPipelineLayout(device, pipeline_layout_, nullptr);
    if (set_layout_ != VK_NULL_HANDLE) vkDestroyDescriptorSetLayout(device, set_layout_, nullptr);
    if (sampler_ != VK_NULL_HANDLE) vkDestroySampler(device, sampler_, nullptr);
}

bool PictureLookPass::prepare(const Picture& picture, std::shared_ptr<void>& retired, std::string& error) {
    if (images_ && images_->format == picture.format && images_->copy.width == picture.width &&
        images_->copy.height == picture.height)
        return true;
    auto made = std::make_shared<Images>();
    made->format = picture.format;
    constexpr VkImageUsageFlags kCopied = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    constexpr VkImageUsageFlags kPassedOn = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    constexpr VkImageUsageFlags kDrawn = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    bool ok = made->copy.create(context_, picture.format, kCopied, picture.width, picture.height) &&
              made->last.create(context_, picture.format, kCopied, picture.width, picture.height) &&
              made->half.create(context_, picture.format, kPassedOn, std::max(picture.width / 2u, kSmallWidth * 2u),
                                std::max(picture.height / 2u, kSmallHeight * 2u)) &&
              made->small.create(context_, kGlowFormat, kCopied, kSmallWidth, kSmallHeight) &&
              made->between.create(context_, kGlowFormat, kDrawn, kSmallWidth, kSmallHeight);
    for (Image& glow : made->glows) ok = ok && glow.create(context_, kGlowFormat, kDrawn, kSmallWidth, kSmallHeight);
    if (!ok) {
        error = "no images for the look of the picture";
        return false;
    }
    retired = std::move(images_);
    images_ = std::move(made);
    has_last_ = false;
    return true;
}

bool PictureLookPass::createObjects(std::string& error) {
    const VkDevice device = context_.device();
    if (sampler_ == VK_NULL_HANDLE) {
        VkSamplerCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        info.magFilter = info.minFilter = VK_FILTER_LINEAR;
        info.addressModeU = info.addressModeV = info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        if (vkCreateSampler(device, &info, nullptr, &sampler_) != VK_SUCCESS) sampler_ = VK_NULL_HANDLE;
    }
    if (set_layout_ == VK_NULL_HANDLE) {
        std::array<VkDescriptorSetLayoutBinding, kReads> bindings{};
        for (std::uint32_t i = 0; i < kReads; ++i) {
            bindings[i].binding = i;
            bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            bindings[i].descriptorCount = 1;
            bindings[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        }
        VkDescriptorSetLayoutCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        info.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;
        info.bindingCount = kReads;
        info.pBindings = bindings.data();
        if (vkCreateDescriptorSetLayout(device, &info, nullptr, &set_layout_) != VK_SUCCESS)
            set_layout_ = VK_NULL_HANDLE;
    }
    if (pipeline_layout_ == VK_NULL_HANDLE && set_layout_ != VK_NULL_HANDLE) {
        const VkPushConstantRange push{.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
                                       .offset = 0,
                                       .size = std::max(sizeof(BlurConstants), sizeof(CombineConstants))};
        VkPipelineLayoutCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        info.setLayoutCount = 1;
        info.pSetLayouts = &set_layout_;
        info.pushConstantRangeCount = 1;
        info.pPushConstantRanges = &push;
        if (vkCreatePipelineLayout(device, &info, nullptr, &pipeline_layout_) != VK_SUCCESS)
            pipeline_layout_ = VK_NULL_HANDLE;
    }
    if (sampler_ != VK_NULL_HANDLE && pipeline_layout_ != VK_NULL_HANDLE) return true;
    error = "no sampler or layouts for the look of the picture";
    return false;
}

bool PictureLookPass::createPipeline(Step step, VkFormat format, std::string& error) {
    VkPipeline& pipeline = pipelines_[static_cast<std::size_t>(step)];
    if (pipeline != VK_NULL_HANDLE) return true;
    const VkDevice device = context_.device();
    const bool blur = step == Step::Blur;
    const auto vertex = compileGlsl(ShaderStage::Vertex, kVertexGlsl, kVertexKey);
    const auto fragment =
            compileGlsl(ShaderStage::Fragment, blur ? kBlurGlsl : kCombineGlsl, blur ? kBlurKey : kCombineKey);
    if (!vertex || !fragment) {
        error = "a shader for the look of the picture did not compile: " + (vertex ? fragment.error() : vertex.error());
        return false;
    }
    std::array<VkPipelineShaderStageCreateInfo, 2> stages{};
    const std::array<const std::vector<std::uint32_t>*, 2> codes{&*vertex, &*fragment};
    bool ok = true;
    for (std::size_t i = 0; i < stages.size(); ++i) {
        VkShaderModuleCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        info.codeSize = codes[i]->size() * sizeof(std::uint32_t);
        info.pCode = codes[i]->data();
        stages[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[i].stage = i == 0 ? VK_SHADER_STAGE_VERTEX_BIT : VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[i].pName = "main";
        if (vkCreateShaderModule(device, &info, nullptr, &stages[i].module) != VK_SUCCESS) {
            stages[i].module = VK_NULL_HANDLE;
            ok = false;
        }
    }

    VkPipelineVertexInputStateCreateInfo vertex_input{};
    vertex_input.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    VkPipelineInputAssemblyStateCreateInfo assembly{};
    assembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo viewport{};
    viewport.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewport.viewportCount = viewport.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo raster{};
    raster.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = VK_CULL_MODE_NONE;
    raster.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo samples{};
    samples.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    samples.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState attachment{};
    attachment.colorWriteMask =
            VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo blend{};
    blend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    blend.attachmentCount = 1;
    blend.pAttachments = &attachment;
    constexpr std::array kDynamic{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{};
    dynamic.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamic.dynamicStateCount = static_cast<std::uint32_t>(kDynamic.size());
    dynamic.pDynamicStates = kDynamic.data();
    VkPipelineRenderingCreateInfo rendering{};
    rendering.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachmentFormats = &format;
    VkGraphicsPipelineCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    info.pNext = &rendering;
    info.stageCount = static_cast<std::uint32_t>(stages.size());
    info.pStages = stages.data();
    info.pVertexInputState = &vertex_input;
    info.pInputAssemblyState = &assembly;
    info.pViewportState = &viewport;
    info.pRasterizationState = &raster;
    info.pMultisampleState = &samples;
    info.pColorBlendState = &blend;
    info.pDynamicState = &dynamic;
    info.layout = pipeline_layout_;
    ok = ok && vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline) == VK_SUCCESS;
    for (const VkPipelineShaderStageCreateInfo& stage : stages)
        if (stage.module != VK_NULL_HANDLE) vkDestroyShaderModule(device, stage.module, nullptr);
    if (ok) return true;
    pipeline = VK_NULL_HANDLE;
    error = "no pipeline for the look of the picture";
    return false;
}

void PictureLookPass::draw(VkCommandBuffer cmd, Step step, VkImageView target, std::uint32_t width,
                           std::uint32_t height, const std::array<VkImageView, 4>& reads, const void* constants,
                           std::uint32_t bytes) {
    VkRenderingAttachmentInfo attachment{};
    attachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    attachment.imageView = target;
    attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    attachment.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo rendering{};
    rendering.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    rendering.renderArea = {{0, 0}, {width, height}};
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments = &attachment;
    vkCmdBeginRendering(cmd, &rendering);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines_[static_cast<std::size_t>(step)]);
    const VkViewport viewport{0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height), 0.0f, 1.0f};
    const VkRect2D scissor{{0, 0}, {width, height}};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    std::array<VkDescriptorImageInfo, kReads> infos{};
    std::array<VkWriteDescriptorSet, kReads> writes{};
    for (std::uint32_t i = 0; i < kReads; ++i) {
        infos[i] = {sampler_, reads[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[i].dstBinding = i;
        writes[i].descriptorCount = 1;
        writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[i].pImageInfo = &infos[i];
    }
    vkCmdPushDescriptorSetKHR(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout_, 0, kReads, writes.data());
    vkCmdPushConstants(cmd, pipeline_layout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0, bytes, constants);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRendering(cmd);
}

bool PictureLookPass::record(VkCommandBuffer cmd, const Picture& picture, const PictureLook& look,
                             std::shared_ptr<void>& retired, std::string& error) {
    if (combined_format_ != picture.format && combined_format_ != VK_FORMAT_UNDEFINED) {
        error = "the picture changed its format";
        return false;
    }
    if (!createObjects(error) || !createPipeline(Step::Blur, kGlowFormat, error) ||
        !createPipeline(Step::Combine, picture.format, error) || !prepare(picture, retired, error))
        return false;
    combined_format_ = picture.format;

    constexpr VkImageLayout kNew = VK_IMAGE_LAYOUT_UNDEFINED, kWrite = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                            kCopy = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                            kRead = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                            kDraw = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    constexpr VkImageSubresourceLayers kWhole{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    const auto copyPicture = [&](const Image& to) {
        picture.to(kCopy);
        barrier(cmd, to.image, kNew, kWrite);
        VkImageCopy region{};
        region.srcSubresource = region.dstSubresource = kWhole;
        region.extent = {picture.width, picture.height, 1};
        vkCmdCopyImage(cmd, picture.image, kCopy, to.image, kWrite, 1, &region);
        barrier(cmd, to.image, kWrite, kRead);
    };
    Images& images = *images_;
    copyPicture(images.copy);
    if (look.glowsAtAll()) {
        const auto shrink = [&](VkImage from, VkOffset3D end, const Image& to) {
            barrier(cmd, to.image, kNew, kWrite);
            VkImageBlit region{};
            region.srcSubresource = region.dstSubresource = kWhole;
            region.srcOffsets[1] = end;
            region.dstOffsets[1] = to.end();
            vkCmdBlitImage(cmd, from, kCopy, to.image, kWrite, 1, &region, VK_FILTER_LINEAR);
        };
        shrink(picture.image, images.copy.end(), images.half);
        barrier(cmd, images.half.image, kWrite, kCopy);
        shrink(images.half.image, images.half.end(), images.small);
        barrier(cmd, images.small.image, kWrite, kRead);
    }
    // Every view that a step is given has to be readable, also those it does not look at.
    const VkImageView any = images.copy.view;
    std::array<VkImageView, PictureLook::kGlows> glows{any, any};
    CombineConstants combine{};
    for (std::size_t i = 0; i < look.glows.size(); ++i) {
        const PictureGlow& glow = look.glows[i];
        if (glow.strength <= 0.0f) continue;
        const float width = std::clamp(glow.width, 0.1f, 32.0f);
        const auto blur = [&](const Image& from, const Image& to, float x, float y) {
            const BlurConstants constants{{x / kSmallWidth, y / kSmallHeight}, width};
            barrier(cmd, to.image, kNew, kDraw);
            draw(cmd, Step::Blur, to.view, to.width, to.height, {from.view, any, any, any}, &constants,
                 sizeof(constants));
            barrier(cmd, to.image, kDraw, kRead);
        };
        blur(images.small, images.between, 1.0f, 0.0f);
        blur(images.between, images.glows[i], 0.0f, 1.0f);
        glows[i] = images.glows[i].view;
        std::ranges::copy(glow.color, combine.glow[i]);
        combine.glow[i][3] = std::min(glow.strength, 1.0f);
    }
    combine.again = has_last_ ? std::clamp(look.again, 0.0f, 1.0f) : 0.0f;
    combine.size = std::max(look.size, 0.1f);
    picture.to(kDraw);
    draw(cmd, Step::Combine, picture.view, picture.width, picture.height,
         {images.copy.view, glows[0], glows[1], has_last_ ? images.last.view : any}, &combine, sizeof(combine));
    if (look.again > 0.0f) copyPicture(images.last);
    has_last_ = look.again > 0.0f;
    return true;
}

}  // namespace tox2
