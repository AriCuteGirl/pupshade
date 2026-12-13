#pragma once

#include <vulkan/vulkan.h>

#include <chrono>
#include <memory>
#include <optional>
#include <vector>

#include "ui.hpp"

struct ImGuiContext;

namespace pupshade {

class Runtime;

/// External dependency shared by the effect and menu render passes. The two
/// passes use each other's framebuffers, which needs identical dependencies
/// for render pass compatibility. It also orders the menu after the effect.
inline VkSubpassDependency present_pass_dependency() {
  return {
      .srcSubpass = VK_SUBPASS_EXTERNAL,
      .dstSubpass = 0,
      .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
      .dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
      .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
      .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
      .dependencyFlags = 0,
  };
}

struct DeviceData;
struct FrameState;

/// The in-game menu for one swapchain: a Dear ImGui context, its Vulkan
/// backend and a render pass that draws on top of the (processed) frame.
class Overlay {
 public:
  /// Returns null (after logging) if the backend cannot be set up.
  static std::unique_ptr<Overlay> create(DeviceData& device, VkQueue queue, uint32_t queue_family,
                                         VkFormat format, VkExtent2D extent, uint32_t image_count,
                                         uint32_t min_image_count);
  ~Overlay();

  Overlay(const Overlay&) = delete;
  Overlay& operator=(const Overlay&) = delete;

  /// Builds this frame's menu from input and the runtime's settings, and
  /// writes back what the user changed. Returns false when there is nothing
  /// to draw.
  bool build(const FrameState& frame);
  /// Records the overlay pass. The image must be in PRESENT_SRC layout; it is
  /// left in PRESENT_SRC.
  void record(VkCommandBuffer commands, VkFramebuffer framebuffer);

 private:
  Overlay(DeviceData& device, VkExtent2D extent) : device_(device), extent_(extent) {}

  DeviceData& device_;
  VkExtent2D extent_;
  VkRenderPass render_pass_ = VK_NULL_HANDLE;
  ImGuiContext* context_ = nullptr;
  bool backend_ready_ = false;
  std::vector<std::unique_ptr<ImTextureData>> cursor_textures_;  // registered with ImGui while they live
  ui::Theme theme_;
  ui::MenuModel model_;
  std::optional<ui::Tab> presets_listed_for_;  // refresh the preset list when the tab opens
  /// When the menu was last drawn: a gap means it was closed, and the box editor starts over.
  std::chrono::steady_clock::time_point last_build_{};

  /// Uploads the desktop's cursor for the menu, if one is found.
  void load_cursor();
  /// Copies FX state into the model before drawing, and applies its edits after.
  void fill_fx(Runtime& runtime);
  void apply_fx(Runtime& runtime);
  /// Shader maker requests: create, open, save (now or shortly), reload, close.
  void apply_maker(Runtime& runtime);
  void start_making(Runtime& runtime, maker::Recipe recipe);
  void sync_maker_values();
  void delete_made(Runtime& runtime, const std::string& name);
  void save_made();
  void list_made();
  /// When the made shader's file should next be written (values settle first).
  std::optional<std::chrono::steady_clock::time_point> maker_save_due_;
};

}  // namespace pupshade
