#include "effect.hpp"

#include <algorithm>
#include <cstdint>
#include <format>

#include "dispatch.hpp"
#include "log.hpp"
#include "overlay.hpp"
#include "process.hpp"
#include "runtime.hpp"
// SPIR-V generated at build time from src/shaders by glslangValidator.
#include "clarity_frag.h"
#include "fullscreen_vert.h"
#include "gpu_timer.hpp"

namespace pupshade {
namespace {

bool succeeded(VkResult result, const char* what) {
  if (result != VK_SUCCESS) {
    log::error("effect setup: {} failed (VkResult {})", what, static_cast<int>(result));
    return false;
  }
  return true;
}

VkImageMemoryBarrier image_barrier(VkImage image, VkImageLayout from, VkImageLayout to,
                                   VkAccessFlags src_access, VkAccessFlags dst_access) {
  return VkImageMemoryBarrier{
      .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
      .pNext = nullptr,
      .srcAccessMask = src_access,
      .dstAccessMask = dst_access,
      .oldLayout = from,
      .newLayout = to,
      .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
      .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
      .image = image,
      .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
  };
}

}  // namespace

std::unique_ptr<Effect> Effect::create(DeviceData& device, VkSwapchainKHR swapchain,
                                       const SwapchainData& info, uint32_t queue_family) {
  std::unique_ptr<Effect> effect(new Effect(device));
  effect->queue_family_ = queue_family;
  effect->format_ = info.format;
  effect->extent_ = info.extent;
  effect->min_image_count_ = info.min_image_count;
  const DeviceDispatch& vk = device.vk;

  uint32_t image_count = 0;
  if (!succeeded(vk.GetSwapchainImagesKHR(device.device, swapchain, &image_count, nullptr),
                 "get swapchain images")) {
    return nullptr;
  }
  std::vector<VkImage> images(image_count);
  if (!succeeded(vk.GetSwapchainImagesKHR(device.device, swapchain, &image_count, images.data()),
                 "get swapchain images")) {
    return nullptr;
  }

  effect->frames_.resize(image_count);
  for (uint32_t i = 0; i < image_count; ++i) {
    effect->frames_[i].swapchain_image = images[i];
  }
  effect->chain_ = fx::FxChain::create(device, info.format, info.extent);
  if (effect->chain_ == nullptr || !effect->create_shared(info.format, info.extent)) {
    return nullptr;
  }
  if (device.depth != nullptr) {
    // Without it effects still run; DEPTH textures just stay zero.
    effect->depth_input_ =
        DepthInput::create(device, effect->chain_->images().depth_view, effect->chain_->images().extent);
  }
  for (Frame& frame : effect->frames_) {
    if (!effect->create_frame(frame, info.format, info.extent)) {
      return nullptr;
    }
  }
  effect->timer_ = GpuTimer::create(device, queue_family, effect->frames_.size());
  log::info("effect ready: {} images, {}x{}", image_count, info.extent.width, info.extent.height);
  // ReShadeFX emits SPIR-V 1.3, which needs Vulkan 1.1 (every DXVK/VKD3D game has it).
  effect->fx_supported_ = device.api_version >= VK_API_VERSION_1_1;
  if (!effect->fx_supported_) {
    log::warn("fx: the game uses Vulkan 1.0; ReShade FX effects are off");
    fx::Status status;
    status.supported = false;
    Runtime::get().publish_fx_status(std::move(status));
  }
  return effect;
}

bool Effect::create_shared(VkFormat format, VkExtent2D extent) {
  const DeviceDispatch& vk = device_.vk;
  const VkDevice dev = device_.device;

  // The render pass leaves the image ready to present. It loads the game's
  // frame so pixels in HUD boxes, which the shader skips, keep it.
  const VkAttachmentDescription attachment{
      .flags = 0,
      .format = format,
      .samples = VK_SAMPLE_COUNT_1_BIT,
      .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD,
      .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
      .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
      .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
      .initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
      .finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
  };
  const VkAttachmentReference color_ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
  const VkSubpassDescription subpass{
      .flags = 0,
      .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
      .inputAttachmentCount = 0,
      .pInputAttachments = nullptr,
      .colorAttachmentCount = 1,
      .pColorAttachments = &color_ref,
      .pResolveAttachments = nullptr,
      .pDepthStencilAttachment = nullptr,
      .preserveAttachmentCount = 0,
      .pPreserveAttachments = nullptr,
  };
  const VkSubpassDependency dependency = present_pass_dependency();
  const VkRenderPassCreateInfo render_pass_info{
      .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
      .pNext = nullptr,
      .flags = 0,
      .attachmentCount = 1,
      .pAttachments = &attachment,
      .subpassCount = 1,
      .pSubpasses = &subpass,
      .dependencyCount = 1,
      .pDependencies = &dependency,
  };
  if (!succeeded(vk.CreateRenderPass(dev, &render_pass_info, nullptr, &render_pass_), "create render pass")) {
    return false;
  }

  const VkSamplerCreateInfo sampler_info{
      .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
      .pNext = nullptr,
      .flags = 0,
      .magFilter = VK_FILTER_NEAREST,
      .minFilter = VK_FILTER_NEAREST,
      .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
      .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
      .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
      .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
      .mipLodBias = 0.0f,
      .anisotropyEnable = VK_FALSE,
      .maxAnisotropy = 1.0f,
      .compareEnable = VK_FALSE,
      .compareOp = VK_COMPARE_OP_NEVER,
      .minLod = 0.0f,
      .maxLod = 0.0f,
      .borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK,
      .unnormalizedCoordinates = VK_FALSE,
  };
  if (!succeeded(vk.CreateSampler(dev, &sampler_info, nullptr, &sampler_), "create sampler")) {
    return false;
  }

  const VkDescriptorSetLayoutBinding binding{
      .binding = 0,
      .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
      .descriptorCount = 1,
      .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
      .pImmutableSamplers = &sampler_,
  };
  const VkDescriptorSetLayoutCreateInfo set_layout_info{
      .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
      .pNext = nullptr,
      .flags = 0,
      .bindingCount = 1,
      .pBindings = &binding,
  };
  if (!succeeded(vk.CreateDescriptorSetLayout(dev, &set_layout_info, nullptr, &set_layout_),
                 "create descriptor set layout")) {
    return false;
  }

  const VkDescriptorPoolSize pool_size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1};
  const VkDescriptorPoolCreateInfo pool_info{
      .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
      .pNext = nullptr,
      .flags = 0,
      .maxSets = 1,
      .poolSizeCount = 1,
      .pPoolSizes = &pool_size,
  };
  if (!succeeded(vk.CreateDescriptorPool(dev, &pool_info, nullptr, &descriptor_pool_),
                 "create descriptor pool")) {
    return false;
  }
  const VkDescriptorSetAllocateInfo set_info{
      .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
      .pNext = nullptr,
      .descriptorPool = descriptor_pool_,
      .descriptorSetCount = 1,
      .pSetLayouts = &set_layout_,
  };
  if (!succeeded(vk.AllocateDescriptorSets(dev, &set_info, &descriptor_set_), "allocate descriptor set")) {
    return false;
  }
  const VkDescriptorImageInfo image_info{VK_NULL_HANDLE, chain_->output_view(format),
                                         VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
  const VkWriteDescriptorSet write{
      .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
      .pNext = nullptr,
      .dstSet = descriptor_set_,
      .dstBinding = 0,
      .dstArrayElement = 0,
      .descriptorCount = 1,
      .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
      .pImageInfo = &image_info,
      .pBufferInfo = nullptr,
      .pTexelBufferView = nullptr,
  };
  vk.UpdateDescriptorSets(dev, 1, &write, 0, nullptr);

  const VkPushConstantRange push_range{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(EffectParams)};
  const VkPipelineLayoutCreateInfo pipeline_layout_info{
      .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
      .pNext = nullptr,
      .flags = 0,
      .setLayoutCount = 1,
      .pSetLayouts = &set_layout_,
      .pushConstantRangeCount = 1,
      .pPushConstantRanges = &push_range,
  };
  if (!succeeded(vk.CreatePipelineLayout(dev, &pipeline_layout_info, nullptr, &pipeline_layout_),
                 "create pipeline layout")) {
    return false;
  }

  VkShaderModule vertex = VK_NULL_HANDLE;
  VkShaderModule fragment = VK_NULL_HANDLE;
  const VkShaderModuleCreateInfo vertex_info{
      .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
      .pNext = nullptr,
      .flags = 0,
      .codeSize = sizeof(kFullscreenVert),
      .pCode = kFullscreenVert,
  };
  const VkShaderModuleCreateInfo fragment_info{
      .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
      .pNext = nullptr,
      .flags = 0,
      .codeSize = sizeof(kClarityFrag),
      .pCode = kClarityFrag,
  };
  bool ok =
      succeeded(vk.CreateShaderModule(dev, &vertex_info, nullptr, &vertex), "create vertex shader") &&
      succeeded(vk.CreateShaderModule(dev, &fragment_info, nullptr, &fragment), "create fragment shader");

  if (ok) {
    const VkPipelineShaderStageCreateInfo stages[] = {
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vertex,
         "main", nullptr},
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT,
         fragment, "main", nullptr},
    };
    const VkPipelineVertexInputStateCreateInfo vertex_input{
        VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, nullptr, 0, 0, nullptr, 0, nullptr};
    const VkPipelineInputAssemblyStateCreateInfo input_assembly{
        VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, nullptr, 0,
        VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_FALSE};
    const VkViewport viewport{0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height),
                              0.0f, 1.0f};
    const VkRect2D scissor{{0, 0}, extent};
    const VkPipelineViewportStateCreateInfo viewport_state{
        VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, nullptr, 0, 1, &viewport, 1, &scissor};
    const VkPipelineRasterizationStateCreateInfo rasterization{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .depthClampEnable = VK_FALSE,
        .rasterizerDiscardEnable = VK_FALSE,
        .polygonMode = VK_POLYGON_MODE_FILL,
        .cullMode = VK_CULL_MODE_NONE,
        .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
        .depthBiasEnable = VK_FALSE,
        .depthBiasConstantFactor = 0.0f,
        .depthBiasClamp = 0.0f,
        .depthBiasSlopeFactor = 0.0f,
        .lineWidth = 1.0f,
    };
    const VkPipelineMultisampleStateCreateInfo multisample{
        VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        nullptr,
        0,
        VK_SAMPLE_COUNT_1_BIT,
        VK_FALSE,
        0.0f,
        nullptr,
        VK_FALSE,
        VK_FALSE};
    const VkPipelineColorBlendAttachmentState blend_attachment{
        .blendEnable = VK_FALSE,
        .srcColorBlendFactor = VK_BLEND_FACTOR_ONE,
        .dstColorBlendFactor = VK_BLEND_FACTOR_ZERO,
        .colorBlendOp = VK_BLEND_OP_ADD,
        .srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
        .dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO,
        .alphaBlendOp = VK_BLEND_OP_ADD,
        .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
                          VK_COLOR_COMPONENT_A_BIT,
    };
    const VkPipelineColorBlendStateCreateInfo color_blend{
        VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        nullptr,
        0,
        VK_FALSE,
        VK_LOGIC_OP_COPY,
        1,
        &blend_attachment,
        {0.0f, 0.0f, 0.0f, 0.0f}};
    const VkGraphicsPipelineCreateInfo pipeline_info{
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .stageCount = 2,
        .pStages = stages,
        .pVertexInputState = &vertex_input,
        .pInputAssemblyState = &input_assembly,
        .pTessellationState = nullptr,
        .pViewportState = &viewport_state,
        .pRasterizationState = &rasterization,
        .pMultisampleState = &multisample,
        .pDepthStencilState = nullptr,
        .pColorBlendState = &color_blend,
        .pDynamicState = nullptr,
        .layout = pipeline_layout_,
        .renderPass = render_pass_,
        .subpass = 0,
        .basePipelineHandle = VK_NULL_HANDLE,
        .basePipelineIndex = -1,
    };
    ok = succeeded(vk.CreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &pipeline_info, nullptr, &pipeline_),
                   "create pipeline");
  }
  // Modules are only needed while the pipeline is created.
  if (vertex != VK_NULL_HANDLE) vk.DestroyShaderModule(dev, vertex, nullptr);
  if (fragment != VK_NULL_HANDLE) vk.DestroyShaderModule(dev, fragment, nullptr);
  if (!ok) {
    return false;
  }

  const VkCommandPoolCreateInfo pool_create{
      .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
      .pNext = nullptr,
      .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
      .queueFamilyIndex = queue_family_,
  };
  return succeeded(vk.CreateCommandPool(dev, &pool_create, nullptr, &command_pool_), "create command pool");
}

bool Effect::create_frame(Frame& frame, VkFormat format, VkExtent2D extent) {
  const DeviceDispatch& vk = device_.vk;
  const VkDevice dev = device_.device;

  VkImageViewCreateInfo view_info{
      .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
      .pNext = nullptr,
      .flags = 0,
      .image = frame.swapchain_image,
      .viewType = VK_IMAGE_VIEW_TYPE_2D,
      .format = format,
      .components = {},
      .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
  };
  if (!succeeded(vk.CreateImageView(dev, &view_info, nullptr, &frame.swapchain_view),
                 "create swapchain view")) {
    return false;
  }

  const VkFramebufferCreateInfo framebuffer_info{
      .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
      .pNext = nullptr,
      .flags = 0,
      .renderPass = render_pass_,
      .attachmentCount = 1,
      .pAttachments = &frame.swapchain_view,
      .width = extent.width,
      .height = extent.height,
      .layers = 1,
  };
  if (!succeeded(vk.CreateFramebuffer(dev, &framebuffer_info, nullptr, &frame.framebuffer),
                 "create framebuffer")) {
    return false;
  }

  const VkSemaphoreCreateInfo semaphore_info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, nullptr, 0};
  if (!succeeded(vk.CreateSemaphore(dev, &semaphore_info, nullptr, &frame.done), "create semaphore"))
    return false;
  const VkFenceCreateInfo fence_info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, nullptr,
                                     VK_FENCE_CREATE_SIGNALED_BIT};
  if (!succeeded(vk.CreateFence(dev, &fence_info, nullptr, &frame.in_flight), "create fence")) return false;

  const VkCommandBufferAllocateInfo command_info{
      .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
      .pNext = nullptr,
      .commandPool = command_pool_,
      .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
      .commandBufferCount = 1,
  };
  if (!succeeded(vk.AllocateCommandBuffers(dev, &command_info, &frame.commands), "allocate command buffer")) {
    return false;
  }
  // Command buffers we allocate need the loader's dispatch pointer, like any
  // dispatchable handle the application would get.
  return succeeded(device_.set_loader_data(dev, frame.commands), "set loader data on command buffer");
}

void Effect::record_effect(const Frame& frame, size_t slot, const EffectParams& params,
                           const FrameState& state, bool depth) {
  const VkExtent2D extent = extent_;
  const DeviceDispatch& vk = device_.vk;
  const VkCommandBuffer cmd = frame.commands;

  // 1. The game's frame goes into the chain.
  const VkImageMemoryBarrier to_copy = image_barrier(frame.swapchain_image, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                                                     VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                                     VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
  vk.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                        nullptr, 0, nullptr, 1, &to_copy);
  // Unlabelled intervals (copy, depth, output) count towards the total only.
  if (timer_) timer_->begin(cmd, slot, "");
  chain_->record_input(cmd, frame.swapchain_image);
  if (depth) depth_input_->record(cmd);

  // 2. ReShade FX techniques, in order.
  if (fx_supported_) {
    fx::FrameInfo info;
    timer_ms_ += state.delta_seconds * 1000.0;
    info.timer_ms = timer_ms_;
    info.frame_time_ms = state.delta_seconds * 1000.0f;
    info.frame_count = frame_count_++;
    info.overlay_open = state.menu_open;
    if (timer_) {
      const std::vector<std::string> names = chain_->step_names();
      chain_->record_effects(cmd, info, [&](size_t step) {
        timer_->mark(cmd, slot, step < names.size() ? names[step] : std::string());
      });
    } else {
      chain_->record_effects(cmd, info);
    }
  }

  // 3. The swapchain image is drawn into; the chain output is already readable.
  const VkImageMemoryBarrier to_draw =
      image_barrier(frame.swapchain_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                    VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_ACCESS_TRANSFER_READ_BIT,
                    VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
  vk.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0,
                        0, nullptr, 0, nullptr, 1, &to_draw);

  // 4. Clarity from the chain output; the render pass ends in PRESENT_SRC.
  const VkRenderPassBeginInfo pass{
      .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
      .pNext = nullptr,
      .renderPass = render_pass_,
      .framebuffer = frame.framebuffer,
      .renderArea = {{0, 0}, extent},
      .clearValueCount = 0,
      .pClearValues = nullptr,
  };
  vk.CmdBeginRenderPass(cmd, &pass, VK_SUBPASS_CONTENTS_INLINE);
  vk.CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_);
  vk.CmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout_, 0, 1, &descriptor_set_, 0,
                           nullptr);
  vk.CmdPushConstants(cmd, pipeline_layout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(params), &params);
  vk.CmdDraw(cmd, 3, 1, 0, 0);
  vk.CmdEndRenderPass(cmd);
  if (timer_) timer_->end(cmd, slot);
}

void Effect::sync_fx() {
  if (!fx_supported_) return;
  Runtime& runtime = Runtime::get();
  const bool adopted = adopt_fx();
  const uint64_t version = runtime.fx_settings_version();
  const bool changed = version != fx_version_seen_;
  if (changed) {
    fx_version_seen_ = version;
    fx_settings_ = runtime.fx_settings();
    if (std::vector<std::string> reloads = runtime.take_fx_reloads(); !reloads.empty()) {
      fx_rebuild_ = std::move(reloads);
      fx_requested_.clear();  // same names, new contents: load them again
    }
    load_fx_files();
  }
  if (changed || adopted) apply_fx_settings();
  const bool loading = chain_->loading();
  if (changed || adopted || loading != fx_was_loading_) publish_fx_status();
  fx_was_loading_ = loading;
}

void Effect::load_fx_files() {
  const std::shared_ptr<const fx::Catalog> catalog = Runtime::get().fx_catalog();
  // Files with an enabled technique, plus loaded ones still listed (so turning a
  // technique off and on again is instant), in chain order.
  std::vector<std::string> names;
  const std::vector<settings::FxEntry> chain = fx_settings_.chain.value_or(std::vector<settings::FxEntry>{});
  for (const settings::FxEntry& e : chain) {
    if (std::find(names.begin(), names.end(), e.file) != names.end()) continue;
    if (e.enabled || chain_->find(e.file)) names.push_back(e.file);
  }
  const settings::DepthSettings depth = Runtime::get().depth_settings();
  if (names == fx_requested_ && depth == depth_settings_) return;
  fx_requested_ = names;
  depth_settings_ = depth;

  fx::ChainRequest request;
  fx_missing_.clear();
  for (const std::string& name : names) {
    const auto path = catalog ? catalog->resolve(name) : std::nullopt;
    if (!path) {
      log::warn("fx: shader file '{}' not found in the shader folders", name);
      fx_missing_.push_back({name, "File not found in the shader folders. Moved or renamed?"});
      continue;
    }
    request.files.push_back({name, *path});
  }
  if (catalog) {
    request.options.include_dirs = catalog->include_dirs;
    request.texture_dirs = catalog->texture_dirs;
  }
  for (const auto& file : request.files) request.texture_dirs.push_back(file.path.parent_path());
  request.options.width = extent_.width;
  request.options.height = extent_.height;
  request.options.color_bit_depth =
      format_ == VK_FORMAT_A2B10G10R10_UNORM_PACK32 || format_ == VK_FORMAT_A2R10G10B10_UNORM_PACK32 ? 10 : 8;
  request.options.vendor_id = device_.properties.vendorID;
  request.options.device_id = device_.properties.deviceID;
  request.options.application = process::label(Runtime::get().identity());
  if (const auto dot = request.options.application.rfind('.'); dot != std::string::npos) {
    request.options.application.resize(dot);  // ReShade hashes the exe name without ".exe"
  }
  // ReShade.fxh reads these to linearise DEPTH (its own defaults are the same).
  request.options.macros = {
      {"RESHADE_DEPTH_INPUT_IS_REVERSED", depth.reversed ? "1" : "0"},
      {"RESHADE_DEPTH_INPUT_IS_UPSIDE_DOWN", depth.upside_down ? "1" : "0"},
      {"RESHADE_DEPTH_INPUT_IS_LOGARITHMIC", depth.logarithmic ? "1" : "0"},
      {"RESHADE_DEPTH_LINEARIZATION_FAR_PLANE", std::format("{:.1f}", depth.far_plane)},
  };
  request.rebuild = std::exchange(fx_rebuild_, {});
  log::info("fx: loading {} effect file(s)", request.files.size());
  chain_->load(std::move(request));
}

void Effect::apply_fx_settings() {
  std::vector<fx::LoadedEffect>& effects = chain_->effects();
  // Uniform values: the user's where set, the shader's default elsewhere.
  for (fx::LoadedEffect& loaded : effects) {
    fx::Uniforms& uniforms = loaded.effect->uniforms();
    const auto file = fx_settings_.values.find(loaded.name);
    for (size_t i = 0; i < uniforms.infos().size(); ++i) {
      if (uniforms.infos()[i].source != fx::Source::kNone) continue;
      uniforms.reset(i);
      if (file == fx_settings_.values.end()) continue;
      if (const auto value = file->second.find(uniforms.infos()[i].name); value != file->second.end()) {
        uniforms.set(i, value->second);
      }
    }
  }
  // Draw order: the chain, enabled entries only.
  std::vector<fx::ChainStep> steps;
  for (const settings::FxEntry& e : fx_settings_.chain.value_or(std::vector<settings::FxEntry>{})) {
    if (!e.enabled) continue;
    const std::optional<size_t> index = chain_->find(e.file);
    if (!index) continue;
    const auto& techniques = effects[*index].effect->techniques();
    for (size_t t = 0; t < techniques.size(); ++t) {
      const bool wanted = e.technique.empty() ? (!techniques[t].hidden || techniques[t].enabled_by_default)
                                              : techniques[t].name == e.technique;
      if (wanted) steps.push_back({*index, t});
    }
  }
  chain_->set_steps(std::move(steps));
}

void Effect::publish_fx_status() {
  fx::Status status;
  status.loading = chain_->loading();
  for (const fx::LoadedEffect& loaded : chain_->effects()) {
    fx::FileStatus file;
    file.name = loaded.name;
    file.loaded = true;
    file.uses_depth = loaded.effect->uses_depth();
    file.techniques = loaded.effect->techniques();
    fx::Uniforms defaults = loaded.effect->uniforms();
    file.uniforms = defaults.infos();
    for (size_t i = 0; i < file.uniforms.size(); ++i) {
      defaults.reset(i);
      file.defaults.push_back(defaults.get(i));
    }
    status.files.push_back(std::move(file));
  }
  std::vector<fx::LoadError> errors = fx_missing_;
  errors.insert(errors.end(), chain_->errors().begin(), chain_->errors().end());
  for (const fx::LoadError& error : errors) {
    fx::FileStatus file;
    file.name = error.name;
    file.error = error.message;
    status.files.push_back(std::move(file));
  }
  Runtime::get().publish_fx_status(std::move(status));
}

bool Effect::adopt_fx() {
  std::optional<std::vector<fx::LoadedEffect>> retired = chain_->adopt();
  if (!retired) return false;
  if (retired->empty()) return true;
  // Rare (only when the effect list changes): wait until no frame uses them.
  wait_for_frames("wait for frames before freeing effects");
  return true;
}

void Effect::wait_for_frames(const char* why) {
  std::vector<VkFence> fences;
  for (const Frame& f : frames_) fences.push_back(f.in_flight);
  succeeded(device_.vk.WaitForFences(device_.device, static_cast<uint32_t>(fences.size()), fences.data(),
                                     VK_TRUE, UINT64_MAX),
            why);
}

bool Effect::sync_depth() {
  if (depth_input_ == nullptr || !fx_supported_) return false;
  const bool wanted = std::any_of(chain_->effects().begin(), chain_->effects().end(),
                                  [](const fx::LoadedEffect& e) { return e.effect->uses_depth(); });
  if (!wanted) return false;
  device_.depth->want_copy();
  const depth::Snapshot snapshot = device_.depth->snapshot();
  if (depth_input_->needs_rebind(snapshot)) {
    // Rare (the game picked another depth buffer): no frame may still read the old copy.
    wait_for_frames("wait for frames before switching depth buffers");
    depth_input_->rebind(snapshot);
  }
  return depth_input_->bound();
}

Overlay* Effect::overlay_for(VkQueue queue) {
  if (overlay_ == nullptr && !overlay_failed_) {
    overlay_ = Overlay::create(device_, queue, queue_family_, format_, extent_,
                               static_cast<uint32_t>(frames_.size()), min_image_count_);
    overlay_failed_ = overlay_ == nullptr;
  }
  return overlay_.get();
}

std::optional<VkSemaphore> Effect::submit(VkQueue queue, uint32_t image_index, uint32_t wait_count,
                                          const VkSemaphore* wait_semaphores, const FrameState& state) {
  if (image_index >= frames_.size()) {
    log::error("present of unknown swapchain image {}", image_index);
    return std::nullopt;
  }
  sync_fx();
  Overlay* overlay = state.menu_open || state.status_visible() ? overlay_for(queue) : nullptr;
  const bool menu = overlay != nullptr && overlay->build(state);
  if (!state.effects && !menu) {
    return std::nullopt;
  }

  const DeviceDispatch& vk = device_.vk;
  const VkDevice dev = device_.device;
  const Frame& frame = frames_[image_index];
  // Before this frame's fence is reset: switching depth buffers waits on all of them.
  const bool depth = state.effects && sync_depth();
  // The previous submission for this image normally finished long ago; this
  // only waits if the game presents the same image twice in a row very fast.
  if (!succeeded(vk.WaitForFences(dev, 1, &frame.in_flight, VK_TRUE, UINT64_MAX),
                 "wait for previous frame")) {
    return std::nullopt;
  }
  if (timer_) {
    // This image's last submission is done, so its timestamps are ready.
    timer_->collect(image_index);
    const auto now = std::chrono::steady_clock::now();
    if (now - timings_published_ > std::chrono::milliseconds(250)) {
      timings_published_ = now;
      Runtime::get().publish_timings(timer_->timings());
    }
  }
  if (!succeeded(vk.ResetFences(dev, 1, &frame.in_flight), "reset fence") ||
      !succeeded(vk.ResetCommandBuffer(frame.commands, 0), "reset command buffer")) {
    return std::nullopt;
  }

  const VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr,
                                       VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr};
  if (!succeeded(vk.BeginCommandBuffer(frame.commands, &begin), "begin command buffer")) return std::nullopt;
  if (state.effects) {
    const Runtime& runtime = Runtime::get();
    // Clarity off = both at 0, which the pass leaves bit-exact (it still copies the chain out).
    const bool clarity = runtime.clarity.load();
    EffectParams params;
    params.sharpen = clarity ? runtime.sharpen.load() : 0.0f;
    params.vibrance = clarity ? runtime.vibrance.load() : 0.0f;
    if (const settings::HudSettings hud = runtime.hud_settings(); hud.enabled) {
      for (const settings::HudBox& box : hud.boxes) {
        if (params.box_count == settings::kMaxHudBoxes) break;
        float* out = params.boxes[params.box_count++];
        out[0] = box.left;
        out[1] = box.top;
        out[2] = box.right;
        out[3] = box.bottom;
      }
    }
    // Compare only while the menu is open: it is for tuning, not for playing.
    if (state.menu_open && runtime.compare.load()) params.split = runtime.compare_split.load();
    record_effect(frame, image_index, params, state, depth);
  }
  if (menu) {
    overlay->record(frame.commands, frame.framebuffer);
  }
  if (!succeeded(vk.EndCommandBuffer(frame.commands), "end command buffer")) return std::nullopt;

  // Run after the game's rendering, then let the present wait for us.
  const std::vector<VkPipelineStageFlags> wait_stages(wait_count, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
  const VkSubmitInfo submit_info{
      .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
      .pNext = nullptr,
      .waitSemaphoreCount = wait_count,
      .pWaitSemaphores = wait_semaphores,
      .pWaitDstStageMask = wait_stages.data(),
      .commandBufferCount = 1,
      .pCommandBuffers = &frame.commands,
      .signalSemaphoreCount = 1,
      .pSignalSemaphores = &frame.done,
  };
  if (!succeeded(vk.QueueSubmit(queue, 1, &submit_info, frame.in_flight), "submit frame")) {
    return std::nullopt;
  }
  return frame.done;
}

Effect::Effect(DeviceData& device) : device_(device) {}

Effect::~Effect() {
  const DeviceDispatch& vk = device_.vk;
  const VkDevice dev = device_.device;
  overlay_.reset();
  depth_input_.reset();
  timer_.reset();
  chain_.reset();
  for (Frame& frame : frames_) {
    if (frame.in_flight) vk.DestroyFence(dev, frame.in_flight, nullptr);
    if (frame.done) vk.DestroySemaphore(dev, frame.done, nullptr);
    if (frame.framebuffer) vk.DestroyFramebuffer(dev, frame.framebuffer, nullptr);
    if (frame.swapchain_view) vk.DestroyImageView(dev, frame.swapchain_view, nullptr);
  }
  // Destroying the pools frees the command buffers and descriptor sets in them.
  if (command_pool_) vk.DestroyCommandPool(dev, command_pool_, nullptr);
  if (pipeline_) vk.DestroyPipeline(dev, pipeline_, nullptr);
  if (pipeline_layout_) vk.DestroyPipelineLayout(dev, pipeline_layout_, nullptr);
  if (descriptor_pool_) vk.DestroyDescriptorPool(dev, descriptor_pool_, nullptr);
  if (set_layout_) vk.DestroyDescriptorSetLayout(dev, set_layout_, nullptr);
  if (sampler_) vk.DestroySampler(dev, sampler_, nullptr);
  if (render_pass_) vk.DestroyRenderPass(dev, render_pass_, nullptr);
}

}  // namespace pupshade
