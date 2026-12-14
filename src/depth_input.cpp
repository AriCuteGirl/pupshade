#include "depth_input.hpp"

#include "dispatch.hpp"
#include "log.hpp"
// SPIR-V generated at build time from src/shaders by glslangValidator.
#include "depth_frag.h"
#include "fullscreen_vert.h"

namespace pupshade {
namespace {

bool succeeded(VkResult result, const char* what) {
  if (result != VK_SUCCESS) {
    log::error("depth input: {} failed (VkResult {})", what, static_cast<int>(result));
    return false;
  }
  return true;
}

struct PushConstants {
  float inv_width;
  float inv_height;
};

}  // namespace

std::unique_ptr<DepthInput> DepthInput::create(DeviceData& device, VkImageView target, VkExtent2D extent) {
  std::unique_ptr<DepthInput> input(new DepthInput(device));
  if (!input->init(target, extent)) return nullptr;
  return input;
}

bool DepthInput::init(VkImageView target, VkExtent2D extent) {
  const DeviceDispatch& vk = device_.vk;
  const VkDevice dev = device_.device;
  extent_ = extent;

  // Whole target is overwritten, so its old contents are not loaded.
  const VkAttachmentDescription attachment{
      .flags = 0,
      .format = VK_FORMAT_R32_SFLOAT,
      .samples = VK_SAMPLE_COUNT_1_BIT,
      .loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
      .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
      .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
      .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
      .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
      .finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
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
  const VkSubpassDependency dependencies[] = {
      // Last frame's effects finished reading the target, and the game's copy
      // (a transfer) is visible to our fragment shader.
      {VK_SUBPASS_EXTERNAL, 0,
       VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
           VK_PIPELINE_STAGE_TRANSFER_BIT,
       VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
       VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT, 0},
      // The effects read the result.
      {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
       VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
       VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, 0},
  };
  const VkRenderPassCreateInfo pass_info{
      .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
      .pNext = nullptr,
      .flags = 0,
      .attachmentCount = 1,
      .pAttachments = &attachment,
      .subpassCount = 1,
      .pSubpasses = &subpass,
      .dependencyCount = 2,
      .pDependencies = dependencies,
  };
  if (!succeeded(vk.CreateRenderPass(dev, &pass_info, nullptr, &render_pass_), "create render pass")) {
    return false;
  }
  const VkFramebufferCreateInfo framebuffer_info{
      .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
      .pNext = nullptr,
      .flags = 0,
      .renderPass = render_pass_,
      .attachmentCount = 1,
      .pAttachments = &target,
      .width = extent.width,
      .height = extent.height,
      .layers = 1,
  };
  if (!succeeded(vk.CreateFramebuffer(dev, &framebuffer_info, nullptr, &framebuffer_),
                 "create framebuffer")) {
    return false;
  }

  // Nearest: blending depth across edges invents surfaces that are not there.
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
      .compareOp = VK_COMPARE_OP_ALWAYS,
      .minLod = 0.0f,
      .maxLod = 0.0f,
      .borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK,
      .unnormalizedCoordinates = VK_FALSE,
  };
  if (!succeeded(vk.CreateSampler(dev, &sampler_info, nullptr, &sampler_), "create sampler")) return false;

  const VkDescriptorSetLayoutBinding binding{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
                                             VK_SHADER_STAGE_FRAGMENT_BIT, &sampler_};
  const VkDescriptorSetLayoutCreateInfo layout_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                                    nullptr, 0, 1, &binding};
  const VkDescriptorPoolSize pool_size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1};
  const VkDescriptorPoolCreateInfo pool_info{
      VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, 1, 1, &pool_size};
  if (!succeeded(vk.CreateDescriptorSetLayout(dev, &layout_info, nullptr, &set_layout_),
                 "create set layout") ||
      !succeeded(vk.CreateDescriptorPool(dev, &pool_info, nullptr, &pool_), "create descriptor pool")) {
    return false;
  }
  const VkDescriptorSetAllocateInfo set_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, pool_,
                                             1, &set_layout_};
  if (!succeeded(vk.AllocateDescriptorSets(dev, &set_info, &set_), "allocate descriptor set")) return false;

  const VkPushConstantRange push_range{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(PushConstants)};
  const VkPipelineLayoutCreateInfo pipeline_layout_info{
      VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 1, &set_layout_, 1, &push_range};
  if (!succeeded(vk.CreatePipelineLayout(dev, &pipeline_layout_info, nullptr, &pipeline_layout_),
                 "create pipeline layout")) {
    return false;
  }

  VkShaderModule vertex = VK_NULL_HANDLE;
  VkShaderModule fragment = VK_NULL_HANDLE;
  const VkShaderModuleCreateInfo vertex_info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0,
                                             sizeof(kFullscreenVert), kFullscreenVert};
  const VkShaderModuleCreateInfo fragment_info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0,
                                               sizeof(kDepthFrag), kDepthFrag};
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
        .colorWriteMask = VK_COLOR_COMPONENT_R_BIT,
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
  return ok;
}

DepthInput::~DepthInput() {
  const DeviceDispatch& vk = device_.vk;
  const VkDevice dev = device_.device;
  if (pipeline_) vk.DestroyPipeline(dev, pipeline_, nullptr);
  if (pipeline_layout_) vk.DestroyPipelineLayout(dev, pipeline_layout_, nullptr);
  // Destroying the pool frees the set.
  if (pool_) vk.DestroyDescriptorPool(dev, pool_, nullptr);
  if (set_layout_) vk.DestroyDescriptorSetLayout(dev, set_layout_, nullptr);
  if (sampler_) vk.DestroySampler(dev, sampler_, nullptr);
  if (framebuffer_) vk.DestroyFramebuffer(dev, framebuffer_, nullptr);
  if (render_pass_) vk.DestroyRenderPass(dev, render_pass_, nullptr);
}

bool DepthInput::needs_rebind(const depth::Snapshot& snapshot) const {
  return snapshot.view != VK_NULL_HANDLE && snapshot.generation != generation_;
}

void DepthInput::rebind(const depth::Snapshot& snapshot) {
  const VkDescriptorImageInfo image{VK_NULL_HANDLE, snapshot.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
  const VkWriteDescriptorSet write{
      .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
      .pNext = nullptr,
      .dstSet = set_,
      .dstBinding = 0,
      .dstArrayElement = 0,
      .descriptorCount = 1,
      .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
      .pImageInfo = &image,
      .pBufferInfo = nullptr,
      .pTexelBufferView = nullptr,
  };
  device_.vk.UpdateDescriptorSets(device_.device, 1, &write, 0, nullptr);
  if (generation_ == 0)
    log::info("depth: effects read the game's {}x{} depth", snapshot.extent.width, snapshot.extent.height);
  generation_ = snapshot.generation;
}

void DepthInput::record(VkCommandBuffer cmd) const {
  if (!bound()) return;
  const DeviceDispatch& vk = device_.vk;
  const VkRenderPassBeginInfo begin{
      .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
      .pNext = nullptr,
      .renderPass = render_pass_,
      .framebuffer = framebuffer_,
      .renderArea = {{0, 0}, extent_},
      .clearValueCount = 0,
      .pClearValues = nullptr,
  };
  const PushConstants push{1.0f / static_cast<float>(extent_.width),
                           1.0f / static_cast<float>(extent_.height)};
  vk.CmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
  vk.CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_);
  vk.CmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout_, 0, 1, &set_, 0, nullptr);
  vk.CmdPushConstants(cmd, pipeline_layout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push), &push);
  vk.CmdDraw(cmd, 3, 1, 0, 0);
  vk.CmdEndRenderPass(cmd);
}

}  // namespace pupshade
