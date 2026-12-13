#pragma once

#include <vulkan/vulkan.h>

#include <memory>
#include <vector>

namespace pupshade {

struct DeviceData;
struct SwapchainData;

/// Values passed to the effect shader as push constants.
struct EffectParams {
  float sharpen = 0.0f;
  float vibrance = 0.0f;
};

/// The post-processing pass for one swapchain.
///
/// For each swapchain image it pre-records a command buffer that copies the
/// game's finished frame into a private image, then draws the effect from that
/// copy back into the swapchain image. Recording once per image keeps the
/// per-frame cost to one vkQueueSubmit.
class Effect {
 public:
  /// Builds all resources. Returns null (after logging the reason) if any
  /// step fails; everything created so far is released.
  static std::unique_ptr<Effect> create(DeviceData& device, VkSwapchainKHR swapchain,
                                        const SwapchainData& info, uint32_t queue_family,
                                        const EffectParams& params);
  /// Destroys every resource. The caller must make sure the GPU is idle.
  ~Effect();

  Effect(const Effect&) = delete;
  Effect& operator=(const Effect&) = delete;

  uint32_t queue_family() const { return queue_family_; }
  VkCommandBuffer command_buffer(uint32_t image_index) const { return frames_.at(image_index).commands; }
  /// Signalled when the effect for this image has finished; present waits on it.
  VkSemaphore done_semaphore(uint32_t image_index) const { return frames_.at(image_index).done; }

 private:
  struct Frame {
    VkImage swapchain_image = VK_NULL_HANDLE;
    VkImageView swapchain_view = VK_NULL_HANDLE;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    VkImage copy = VK_NULL_HANDLE;
    VkDeviceMemory copy_memory = VK_NULL_HANDLE;
    VkImageView copy_view = VK_NULL_HANDLE;
    VkDescriptorSet descriptor_set = VK_NULL_HANDLE;
    VkCommandBuffer commands = VK_NULL_HANDLE;
    VkSemaphore done = VK_NULL_HANDLE;
  };

  explicit Effect(DeviceData& device) : device_(device) {}

  bool create_shared(VkFormat format, VkExtent2D extent);
  bool create_frame(Frame& frame, VkFormat format, VkExtent2D extent);
  bool record(Frame& frame, VkExtent2D extent, const EffectParams& params);

  DeviceData& device_;
  uint32_t queue_family_ = 0;
  VkRenderPass render_pass_ = VK_NULL_HANDLE;
  VkSampler sampler_ = VK_NULL_HANDLE;
  VkDescriptorSetLayout set_layout_ = VK_NULL_HANDLE;
  VkDescriptorPool descriptor_pool_ = VK_NULL_HANDLE;
  VkPipelineLayout pipeline_layout_ = VK_NULL_HANDLE;
  VkPipeline pipeline_ = VK_NULL_HANDLE;
  VkCommandPool command_pool_ = VK_NULL_HANDLE;
  std::vector<Frame> frames_;
};

}  // namespace pupshade
