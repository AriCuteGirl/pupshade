#pragma once

#include <vulkan/vulkan.h>

#include <cstdint>
#include <memory>

#include "depth.hpp"

namespace pupshade {

struct DeviceData;

/// Turns the depth tracker's copy of the game's depth buffer into the FX
/// chain's R32_SFLOAT depth image, which DEPTH textures read.
///
/// One per swapchain (it renders at the chain's size). The tracker's copy can
/// change when the game picks another depth buffer; `needs_rebind` says so and
/// the owner rebinds once no frame in flight still reads the old one.
class DepthInput {
 public:
  /// Null (after logging why) if a resource cannot be created.
  static std::unique_ptr<DepthInput> create(DeviceData& device, VkImageView target, VkExtent2D extent);
  ~DepthInput();
  DepthInput(const DepthInput&) = delete;
  DepthInput& operator=(const DepthInput&) = delete;

  /// True when `snapshot` has a copy that differs from the one bound.
  bool needs_rebind(const depth::Snapshot& snapshot) const;
  /// Points the pass at `snapshot`'s copy. The GPU must not be using the old one.
  void rebind(const depth::Snapshot& snapshot);
  /// Records the conversion if a copy is bound; the target ends in SHADER_READ_ONLY.
  /// Without one, the target keeps what it had (zero, or the last depth seen).
  void record(VkCommandBuffer cmd) const;
  bool bound() const { return generation_ != 0; }

 private:
  explicit DepthInput(DeviceData& device) : device_(device) {}
  bool init(VkImageView target, VkExtent2D extent);

  DeviceData& device_;
  VkExtent2D extent_{};
  uint64_t generation_ = 0;  // snapshot generation bound; 0 = none
  VkRenderPass render_pass_ = VK_NULL_HANDLE;
  VkFramebuffer framebuffer_ = VK_NULL_HANDLE;
  VkSampler sampler_ = VK_NULL_HANDLE;
  VkDescriptorSetLayout set_layout_ = VK_NULL_HANDLE;
  VkDescriptorPool pool_ = VK_NULL_HANDLE;
  VkDescriptorSet set_ = VK_NULL_HANDLE;
  VkPipelineLayout pipeline_layout_ = VK_NULL_HANDLE;
  VkPipeline pipeline_ = VK_NULL_HANDLE;
};

}  // namespace pupshade
