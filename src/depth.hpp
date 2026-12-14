#pragma once

#include <vulkan/vulkan.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace pupshade {

struct DeviceData;

namespace depth {

/// What the effects can read: the copy of the game's depth buffer made during
/// the last frame. `view` is null until a depth buffer has been chosen.
struct Snapshot {
  VkImageView view = VK_NULL_HANDLE;
  VkExtent2D extent{};
  VkFormat format = VK_FORMAT_UNDEFINED;
  /// Changes whenever `view` does, so users can rebind.
  uint64_t generation = 0;
  /// Draws into the chosen depth buffer last frame (0: nothing to show).
  uint32_t draws = 0;
};

/// Finds the game's main depth buffer and copies it, ReShade-style.
///
/// While the game records commands, it counts draws per depth buffer, split
/// into segments at each clear. At every present it picks the depth buffer
/// with the most draws (single-sample, one mip and layer, at least half the
/// swapchain's size) and that buffer's busiest segment. During the next frame,
/// at the end of each render pass in that segment, a copy of the depth buffer
/// is recorded into the game's own command buffer, outside the pass, so a
/// later clear (first-person weapon, HUD) cannot wipe it first.
///
/// One per device. Calls come from the game's threads (recording, object
/// creation) and from present; all shared state is behind one mutex, except
/// draw counting, which only touches its command buffer's own record (command
/// buffers are externally synchronised by Vulkan's rules).
class Tracker {
 public:
  explicit Tracker(DeviceData& device) : device_(device) {}
  ~Tracker();
  Tracker(const Tracker&) = delete;
  Tracker& operator=(const Tracker&) = delete;

  // Object lifetimes.
  /// Adds TRANSFER_SRC to a depth attachment's usage so it can be copied.
  void adjust_image(VkImageCreateInfo& info) const;
  void image_created(VkImage image, const VkImageCreateInfo& info);
  void image_destroyed(VkImage image);
  void view_created(VkImageView view, const VkImageViewCreateInfo& info);
  void view_destroyed(VkImageView view);
  /// `depth_attachment`: index of the attachment any subpass uses as depth, or -1.
  void render_pass_created(VkRenderPass pass, int depth_attachment, bool clears, VkImageLayout final_layout);
  void render_pass_destroyed(VkRenderPass pass);
  void framebuffer_created(VkFramebuffer framebuffer, std::vector<VkImageView> views);
  void framebuffer_destroyed(VkFramebuffer framebuffer);

  // Recording.
  void begin_commands(VkCommandBuffer cmd);
  void begin_render_pass(VkCommandBuffer cmd, VkRenderPass pass, VkFramebuffer framebuffer,
                         const VkImageView* imageless_views, uint32_t imageless_count);
  void begin_rendering(VkCommandBuffer cmd, VkImageView view, bool clears, VkImageLayout layout);
  void draw(VkCommandBuffer cmd);
  /// Call after the next layer's end-of-pass; may record the copy.
  void end_pass(VkCommandBuffer cmd);
  void clear_image(VkImage image);

  // Present.
  /// Picks the depth buffer for the next frame. `queue` (of `family`) is used
  /// once to prepare a new copy image.
  void end_frame(VkQueue queue, uint32_t family, VkExtent2D swapchain);
  /// Asks for a depth copy during the next frame. Effects call it every frame they
  /// read depth; end_frame clears it, so with nothing asking the game pays no copy.
  void want_copy() { wanted_.store(true, std::memory_order_relaxed); }
  Snapshot snapshot() const;

 private:
  struct ImageInfo {
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkExtent2D extent{};
    bool candidate = false;  // single-sample, 1 mip, 1 layer, copyable
  };
  struct PassInfo {
    int depth_attachment = -1;
    bool clears = false;
    VkImageLayout final_layout = VK_IMAGE_LAYOUT_UNDEFINED;
  };
  struct CmdState {
    VkImage image = VK_NULL_HANDLE;  // depth image of the open pass, if any
    VkImageLayout layout_after = VK_IMAGE_LAYOUT_UNDEFINED;
    uint32_t draws = 0;
    uint32_t segment = 0;
  };
  struct FrameStats {
    std::vector<uint32_t> segments{0};  // draws per segment, split at clears
    uint32_t total = 0;
  };
  struct Copy {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkExtent2D extent{};
  };

  CmdState& state_of(VkCommandBuffer cmd);
  void open_pass(CmdState& state, VkImage image, bool clears, VkImageLayout layout_after);
  void record_copy(VkCommandBuffer cmd, VkImage source, VkImageLayout layout);
  bool make_copy(VkQueue queue, uint32_t family, VkFormat format, VkExtent2D extent);
  void destroy_copy(Copy& copy);

  DeviceData& device_;
  mutable std::mutex mutex_;
  std::atomic<bool> wanted_{false};
  bool copying_ = false;  // this frame records copies (wanted_ at its start); under mutex_
  std::unordered_map<VkImage, ImageInfo> images_;
  std::unordered_map<VkImageView, VkImage> views_;
  std::unordered_map<VkRenderPass, PassInfo> passes_;
  std::unordered_map<VkFramebuffer, std::vector<VkImageView>> framebuffers_;
  std::unordered_map<VkCommandBuffer, CmdState> commands_;
  std::unordered_map<VkImage, FrameStats> frame_;

  VkImage selected_ = VK_NULL_HANDLE;
  uint32_t best_segment_ = 0;
  uint32_t last_draws_ = 0;
  Copy copy_;
  /// Copies the game's recorded command buffers may still name: freed with the device.
  std::vector<Copy> retired_;
  uint64_t generation_ = 0;
};

/// The layer's hook for `name` when it is a function the tracker watches, else null.
PFN_vkVoidFunction hook(std::string_view name);

}  // namespace depth
}  // namespace pupshade
