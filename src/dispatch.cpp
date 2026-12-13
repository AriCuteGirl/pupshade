#include "dispatch.hpp"

#include "effect.hpp"

namespace pupshade {

unsigned long InstanceData::window_of(VkSurfaceKHR surface) {
  std::lock_guard lock(surface_mutex);
  auto it = surface_windows.find(surface);
  return it == surface_windows.end() ? 0 : it->second;
}

// Defined here, where Effect is complete, so unique_ptr<Effect> can be destroyed.
SwapchainData::SwapchainData() = default;
SwapchainData::SwapchainData(SwapchainData&&) noexcept = default;
SwapchainData& SwapchainData::operator=(SwapchainData&&) noexcept = default;
SwapchainData::~SwapchainData() = default;

void DeviceData::remember_queue(VkQueue queue, uint32_t family) {
  std::lock_guard lock(queue_mutex);
  queue_family_of[queue] = family;
}

std::optional<uint32_t> DeviceData::family_of(VkQueue queue) {
  std::lock_guard lock(queue_mutex);
  auto it = queue_family_of.find(queue);
  return it == queue_family_of.end() ? std::nullopt : std::optional(it->second);
}

// Leaked on purpose: games may destroy Vulkan objects from atexit handlers
// after our static destructors would have run.
Registry<InstanceData>& instances() {
  static auto* registry = new Registry<InstanceData>();
  return *registry;
}

Registry<DeviceData>& devices() {
  static auto* registry = new Registry<DeviceData>();
  return *registry;
}

}  // namespace pupshade
