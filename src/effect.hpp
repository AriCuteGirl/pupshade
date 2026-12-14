#pragma once

#include <vulkan/vulkan.h>

#include <chrono>
#include <memory>
#include <optional>
#include <vector>

#include "depth_input.hpp"
#include "fx_runtime.hpp"
#include "gpu_timer.hpp"
#include "settings.hpp"

namespace pupshade {

struct DeviceData;
struct SwapchainData;
struct FrameState;
class Overlay;

/// Values passed to the effect shader as push constants.
struct EffectParams {
  float sharpen = 0.0f;
  float vibrance = 0.0f;
  uint32_t box_count = 0;  // HUD boxes, see settings::HudBox
  float split = -1.0f;     // compare line, 0..1 across the screen; < 0 off
  float boxes[settings::kMaxHudBoxes][4] = {};
};
static_assert(sizeof(EffectParams) <= 128, "Vulkan only promises 128 bytes of push constants");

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
  void record_effect(const Frame& frame, size_t slot, const EffectParams& params, const FrameState& state,
                     bool depth);
  /// Follows the runtime's FX settings: loads/unloads files, sets the draw
  /// order and uniform values, and publishes the state for the menu.
  void sync_fx();
  /// Takes finished FX loads; waits for in-flight frames before freeing the old
  /// effects. True if the effect list changed.
  bool adopt_fx();
  void load_fx_files();
  void apply_fx_settings();
  void publish_fx_status();
  Overlay* overlay_for(VkQueue queue);
  /// Follows the depth tracker's choice; true if the conversion pass should run.
  bool sync_depth();
  /// Blocks until no submitted frame is still running.
  void wait_for_frames(const char* why);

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
  std::unique_ptr<DepthInput> depth_input_;  // null without a depth tracker
  std::unique_ptr<GpuTimer> timer_;          // null when the queue has no timestamps
  std::chrono::steady_clock::time_point timings_published_{};
  bool fx_supported_ = false;
  uint64_t fx_version_seen_ = 0;
  std::vector<std::string> fx_rebuild_;  // files whose contents changed, for the next load
  settings::FxSettings fx_settings_;
  std::vector<std::string> fx_requested_;   // file names of the last load request
  settings::DepthSettings depth_settings_;  // depth macros of the last load request
  std::vector<fx::LoadError> fx_missing_;   // requested files not found on disk
  bool fx_was_loading_ = false;
  double timer_ms_ = 0.0;
  uint32_t frame_count_ = 0;
  VkPipelineLayout pipeline_layout_ = VK_NULL_HANDLE;
  VkPipeline pipeline_ = VK_NULL_HANDLE;
  VkCommandPool command_pool_ = VK_NULL_HANDLE;
  std::vector<Frame> frames_;
};

}  // namespace pupshade
