#pragma once

#include <vulkan/vulkan.h>

#include <memory>
#include <optional>
#include <vector>

#include "fx_runtime.hpp"

namespace pupshade {

struct DeviceData;
struct SwapchainData;
struct FrameState;
class Overlay;

/// Values passed to the effect shader as push constants.
struct EffectParams {
  float sharpen = 0.0f;
  float vibrance = 0.0f;
};

/// Post-processing and menu for one swapchain.
///
/// Each present, it records a command buffer for the presented image that
/// copies the game's finished frame into the FX chain, runs the enabled
/// ReShade FX techniques, draws Clarity from the chain's result back into the
/// swapchain image (Clarity is always last, so sharpening comes after
/// everything else), then draws the menu on top.
class Effect {
 public:
  /// Builds all resources. Returns null (after logging the reason) if any
  /// step fails; everything created so far is released.
  static std::unique_ptr<Effect> create(DeviceData& device, VkSwapchainKHR swapchain,
                                        const SwapchainData& info, uint32_t queue_family);
  /// Destroys every resource. The caller must make sure the GPU is idle.
  ~Effect();

  Effect(const Effect&) = delete;
  Effect& operator=(const Effect&) = delete;

  uint32_t queue_family() const { return queue_family_; }

  /// Records and submits this frame's work for `image_index`, waiting on the
  /// game's semaphores. Returns the semaphore the present must wait on, or
  /// nullopt when there is nothing to do (effects off, menu closed) and the
  /// present should go through unchanged. Errors are logged.
  std::optional<VkSemaphore> submit(VkQueue queue, uint32_t image_index, uint32_t wait_count,
                                    const VkSemaphore* wait_semaphores, const FrameState& frame);

 private:
  struct Frame {
    VkImage swapchain_image = VK_NULL_HANDLE;
    VkImageView swapchain_view = VK_NULL_HANDLE;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    VkCommandBuffer commands = VK_NULL_HANDLE;
    VkSemaphore done = VK_NULL_HANDLE;
    VkFence in_flight = VK_NULL_HANDLE;  // signalled when the last submission for this image finished
  };

  explicit Effect(DeviceData& device);

  bool create_shared(VkFormat format, VkExtent2D extent);
  bool create_frame(Frame& frame, VkFormat format, VkExtent2D extent);
  void record_effect(const Frame& frame, const EffectParams& params, const FrameState& state);
  void start_fx_load();
  /// Takes finished FX loads; waits for in-flight frames before freeing the old effects.
  void adopt_fx();
  Overlay* overlay_for(VkQueue queue);

  DeviceData& device_;
  uint32_t queue_family_ = 0;
  VkFormat format_ = VK_FORMAT_UNDEFINED;
  VkExtent2D extent_{};
  uint32_t min_image_count_ = 0;
  std::unique_ptr<Overlay> overlay_;
  bool overlay_failed_ = false;
  VkRenderPass render_pass_ = VK_NULL_HANDLE;
  VkSampler sampler_ = VK_NULL_HANDLE;
  VkDescriptorSetLayout set_layout_ = VK_NULL_HANDLE;
  VkDescriptorPool descriptor_pool_ = VK_NULL_HANDLE;
  VkDescriptorSet descriptor_set_ = VK_NULL_HANDLE;  // Clarity's input: the chain's output
  std::unique_ptr<fx::FxChain> chain_;
  bool fx_supported_ = false;
  double timer_ms_ = 0.0;
  uint32_t frame_count_ = 0;
  VkPipelineLayout pipeline_layout_ = VK_NULL_HANDLE;
  VkPipeline pipeline_ = VK_NULL_HANDLE;
  VkCommandPool command_pool_ = VK_NULL_HANDLE;
  std::vector<Frame> frames_;
};

}  // namespace pupshade
