#pragma once

#include <vulkan/vulkan.h>

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace pupshade {

struct DeviceData;

/// Smoothed GPU time of the layer's work, for the menu.
struct GpuTimings {
  /// Per effect file, milliseconds (several techniques of one file add up).
  std::map<std::string, float> per_effect;
  /// Everything PupShade drew this frame: copy, depth, effects, output.
  float total_ms = 0.0f;
};

/// Measures the effect chain with GPU timestamps.
///
/// One query pool per frame slot (a swapchain image's command buffer). While
/// recording, `mark` starts a labelled interval; `collect` reads a slot back
/// once its fence has signalled, so it never waits on the GPU.
class GpuTimer {
 public:
  /// Null (and says why in the log) when the queue family has no timestamps.
  static std::unique_ptr<GpuTimer> create(DeviceData& device, uint32_t queue_family, size_t slots);
  ~GpuTimer();
  GpuTimer(const GpuTimer&) = delete;
  GpuTimer& operator=(const GpuTimer&) = delete;

  /// Resets `slot` and starts its first interval. Outside any render pass.
  void begin(VkCommandBuffer cmd, size_t slot, std::string label);
  /// Ends the running interval and starts `label`'s. Outside any render pass.
  void mark(VkCommandBuffer cmd, size_t slot, std::string label);
  /// Ends the last interval.
  void end(VkCommandBuffer cmd, size_t slot);
  /// Adds `slot`'s last results to the averages. Call after its fence signalled.
  void collect(size_t slot);
  /// The averages so far.
  GpuTimings timings() const;

 private:
  static constexpr uint32_t kQueries = 64;  // per slot; marks past it are dropped
  struct Slot {
    VkQueryPool pool = VK_NULL_HANDLE;
    std::vector<std::string> labels;  // interval i runs from query i to i + 1
    uint32_t written = 0;
    bool ended = false;
  };

  explicit GpuTimer(DeviceData& device) : device_(device) {}
  void write(VkCommandBuffer cmd, Slot& slot);

  DeviceData& device_;
  double ns_per_tick_ = 1.0;
  uint64_t mask_ = ~0ull;  // valid timestamp bits
  std::vector<Slot> slots_;
  std::map<std::string, float> average_;
  float total_ = 0.0f;
};

}  // namespace pupshade
