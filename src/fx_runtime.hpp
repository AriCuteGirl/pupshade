#pragma once

#include <vulkan/vulkan.h>

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "fx_catalog.hpp"
#include "fx_compiler.hpp"
#include "fx_uniforms.hpp"

namespace pupshade {
struct DeviceData;
}

/// Runs compiled ReShade FX effects on the GPU.
///
/// A FxChain belongs to one swapchain. It keeps two private images the size
/// of the swapchain: `back`, which passes without a RenderTarget draw into,
/// and `color`, what the shaders sample as the backbuffer (semantic COLOR).
/// After every pass that drew into `back`, `back` is copied to `color`, so the
/// next pass sees the result. The final picture is always in `color`.
///
/// Every image rests in SHADER_READ_ONLY_OPTIMAL between operations. All work
/// goes into the caller's command buffer on one queue; barriers whose first
/// scope is ALL_COMMANDS order it against the previous frame.
namespace pupshade::fx {

class FxEffect;

/// What every effect of a chain shares.
struct ChainImages {
  VkExtent2D extent{};
  VkFormat format = VK_FORMAT_UNDEFINED;       // UNORM format of back/color
  VkFormat srgb_format = VK_FORMAT_UNDEFINED;  // its sRGB twin, or UNDEFINED
  VkImage back = VK_NULL_HANDLE;
  VkImage color = VK_NULL_HANDLE;
  VkImageView back_view = VK_NULL_HANDLE;  // render target views
  VkImageView back_srgb_view = VK_NULL_HANDLE;
  VkImageView color_view = VK_NULL_HANDLE;  // sampled views
  VkImageView color_srgb_view = VK_NULL_HANDLE;
  VkImageView blank_view = VK_NULL_HANDLE;  // 1x1 zero texture (unknown semantics)
  /// The game's depth as R32_SFLOAT at the chain's size (what DEPTH textures read).
  /// Zero until a depth buffer is found; filled by DepthInput before the effects.
  VkImage depth = VK_NULL_HANDLE;
  VkImageView depth_view = VK_NULL_HANDLE;
};

/// A compiled .fx file with all its GPU objects. Built on a worker thread,
/// used on the present thread.
class FxEffect {
 public:
  /// Creates every GPU object for `compiled`. Returns null and fills `error`
  /// (one line for the menu) when something is unsupported or fails.
  static std::unique_ptr<FxEffect> create(DeviceData& device, const CompiledEffect& compiled,
                                          const ChainImages& chain,
                                          const std::vector<std::filesystem::path>& texture_dirs,
                                          std::string& error);
  ~FxEffect();
  FxEffect(const FxEffect&) = delete;
  FxEffect& operator=(const FxEffect&) = delete;

  const std::filesystem::path& path() const { return path_; }
  const std::vector<TechniqueInfo>& techniques() const { return technique_infos_; }
  bool uses_depth() const { return uses_depth_; }
  const std::string& warnings() const { return warnings_; }
  Uniforms& uniforms() { return uniforms_; }

  /// Uploads this frame's uniforms. Call once per frame, outside a render pass,
  /// before record_technique().
  void record_uniforms(VkCommandBuffer cmd);
  /// Draws every pass of technique `index`.
  void record_technique(VkCommandBuffer cmd, size_t index);

 private:
  struct Texture;
  struct Pass;
  struct Technique;

  FxEffect(DeviceData& device, const CompiledEffect& compiled, const ChainImages& chain);
  bool create_textures(const std::vector<std::filesystem::path>& texture_dirs, std::string& error);
  bool create_samplers(std::string& error);
  bool create_uniform_buffer(std::string& error);
  bool create_passes(const CompiledEffect& compiled, std::string& error);
  bool create_pass(const CompiledEffect& compiled, const reshadefx::pass& info, Pass& pass,
                   std::string& error);
  void record_init(VkCommandBuffer cmd);
  void copy_back_to_color(VkCommandBuffer cmd);
  void generate_mipmaps(VkCommandBuffer cmd, const Texture& texture);
  const Texture* texture_named(const std::string& unique_name) const;
  std::optional<uint32_t> memory_type(uint32_t allowed, VkMemoryPropertyFlags wanted) const;

  DeviceData& device_;
  ChainImages chain_;
  std::filesystem::path path_;
  reshadefx::effect_module module_;
  Uniforms uniforms_;
  bool uses_depth_ = false;
  std::string warnings_;
  std::vector<TechniqueInfo> technique_infos_;
  std::vector<std::unique_ptr<Texture>> textures_;
  std::vector<VkSampler> samplers_;
  VkBuffer uniform_buffer_ = VK_NULL_HANDLE;
  VkDeviceMemory uniform_memory_ = VK_NULL_HANDLE;
  VkDeviceSize uniform_size_ = 0;
  VkDescriptorSetLayout uniform_layout_ = VK_NULL_HANDLE;
  VkDescriptorPool descriptor_pool_ = VK_NULL_HANDLE;
  VkDescriptorSet uniform_set_ = VK_NULL_HANDLE;
  std::vector<std::unique_ptr<Technique>> techniques_;
  bool initialized_ = false;
};

/// The effect files a chain should hold, by settings name.
struct ChainRequest {
  struct File {
    std::string name;
    std::filesystem::path path;
  };
  std::vector<File> files;
  CompileOptions options;
  std::vector<std::filesystem::path> texture_dirs;
  /// Files to compile again even if already loaded (their contents changed).
  std::vector<std::string> rebuild;
};

/// One loaded effect file.
struct LoadedEffect {
  std::string name;
  std::unique_ptr<FxEffect> effect;
};

/// A file that failed to load, with the message for the menu.
struct LoadError {
  std::string name;
  std::string message;
};

/// One technique to draw: effects()[effect].techniques()[technique].
struct ChainStep {
  size_t effect = 0;
  size_t technique = 0;
};

/// The swapchain's effect chain.
class FxChain {
 public:
  static std::unique_ptr<FxChain> create(DeviceData& device, VkFormat swapchain_format, VkExtent2D extent);
  ~FxChain();
  FxChain(const FxChain&) = delete;
  FxChain& operator=(const FxChain&) = delete;

  /// Makes the chain hold exactly the files of `request`. Files already loaded
  /// are kept; the others compile on a worker thread while the current effects
  /// keep running. A newer request replaces an older one still in progress.
  void load(ChainRequest request);
  /// True while a load is in progress.
  bool loading() const { return loading_.load(); }
  /// Moves finished work in. Returns nullopt when there was none, else the
  /// effects being replaced: the caller must wait until the GPU no longer uses
  /// them before dropping them.
  std::optional<std::vector<LoadedEffect>> adopt();

  std::vector<LoadedEffect>& effects() { return effects_; }
  const std::vector<LoadError>& errors() const { return errors_; }
  /// Index of the loaded effect called `name`, or nullopt.
  std::optional<size_t> find(const std::string& name) const;
  /// What record_effects() draws, in order. Indices must be valid for effects().
  void set_steps(std::vector<ChainStep> steps) { steps_ = std::move(steps); }

  /// Copies the presented image into the chain (it must be in TRANSFER_SRC_OPTIMAL).
  void record_input(VkCommandBuffer cmd, VkImage source);
  /// Draws the steps.
  /// `mark(i)` runs before step i and `mark(steps)` after the last (for GPU timing); may be empty.
  void record_effects(VkCommandBuffer cmd, const FrameInfo& frame,
                      const std::function<void(size_t)>& mark = nullptr);
  /// Effect file name of each step, in order (labels for timings).
  std::vector<std::string> step_names() const;
  /// The final picture, sampled with the view matching `swapchain_format`
  /// (sRGB swapchains read through the sRGB view, so values round-trip).
  VkImageView output_view(VkFormat swapchain_format) const;
  const ChainImages& images() const { return images_; }

 private:
  explicit FxChain(DeviceData& device);
  bool create_image(VkFormat format, VkExtent2D extent, VkImageUsageFlags usage, bool mutable_format,
                    VkImage& image, VkDeviceMemory& memory);
  void worker(ChainRequest request, std::vector<std::string> loaded, std::stop_token stop);

  DeviceData& device_;
  ChainImages images_;
  VkDeviceMemory back_memory_ = VK_NULL_HANDLE;
  VkDeviceMemory color_memory_ = VK_NULL_HANDLE;
  VkImage blank_ = VK_NULL_HANDLE;
  VkDeviceMemory blank_memory_ = VK_NULL_HANDLE;
  VkDeviceMemory depth_memory_ = VK_NULL_HANDLE;
  bool initialized_ = false;

  std::vector<LoadedEffect> effects_;
  std::vector<LoadError> errors_;
  std::vector<ChainStep> steps_;
  std::vector<std::string> requested_;  // names of the newest request, in order

  std::mutex pending_mutex_;
  bool pending_ready_ = false;
  std::vector<LoadedEffect> pending_effects_;
  std::vector<LoadError> pending_errors_;
  std::atomic<bool> loading_{false};
  std::jthread worker_;
};

/// The UNORM format with the same bits as `format` (sRGB swapchain formats
/// map to their UNORM twin); the twin sRGB format, or UNDEFINED.
VkFormat unorm_format_of(VkFormat format);
VkFormat srgb_format_of(VkFormat format);

}  // namespace pupshade::fx
