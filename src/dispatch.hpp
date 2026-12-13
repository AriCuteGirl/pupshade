#pragma once

#include <vulkan/vk_layer.h>
#include <vulkan/vulkan.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <unordered_map>
#include <vector>

#include "depth.hpp"
#include "vk_dispatch.hpp"

namespace pupshade {

class Effect;

/// The loader stores its dispatch table pointer as the first word of every
/// dispatchable handle; children (physical devices, queues) share their
/// parent's key, which is how we find our state from any handle.
template <typename Handle>
void* dispatch_key(Handle handle) {
  return *reinterpret_cast<void**>(handle);
}

struct InstanceData {
  VkInstance instance = VK_NULL_HANDLE;
  PFN_vkGetInstanceProcAddr next_get_instance_proc_addr = nullptr;
  PFN_vkDestroyInstance destroy_instance = nullptr;
  PFN_vkGetPhysicalDeviceMemoryProperties get_memory_properties = nullptr;
  PFN_vkGetPhysicalDeviceQueueFamilyProperties get_queue_family_properties = nullptr;
  PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR get_surface_capabilities = nullptr;
  PFN_vkGetPhysicalDeviceProperties get_properties = nullptr;
  PFN_vkGetPhysicalDeviceFormatProperties get_format_properties = nullptr;
  /// VkApplicationInfo::apiVersion the game asked for (1.0 when it gave none).
  uint32_t api_version = VK_API_VERSION_1_0;

  /// X11 window behind each Xlib/XCB surface, so the menu can read the
  /// pointer relative to the game window. Guarded by surface_mutex.
  std::mutex surface_mutex;
  std::unordered_map<VkSurfaceKHR, unsigned long> surface_windows;
  /// Returns the window for `surface`, or 0 when it is not an X11 surface.
  unsigned long window_of(VkSurfaceKHR surface);
};

struct SwapchainData {
  VkExtent2D extent{};
  VkFormat format = VK_FORMAT_UNDEFINED;
  uint32_t min_image_count = 0;
  VkPresentModeKHR present_mode = VK_PRESENT_MODE_FIFO_KHR;
  /// X11 window this swapchain presents to; 0 when unknown (Wayland, headless).
  unsigned long window = 0;
  /// False when the surface cannot give us the image usages the effect needs.
  bool effect_capable = false;
  /// Set after a failed effect setup, so we do not retry every frame.
  bool effect_failed = false;
  /// Built lazily on the first present, once we know the presenting queue.
  std::unique_ptr<Effect> effect;

  SwapchainData();
  SwapchainData(SwapchainData&&) noexcept;
  SwapchainData& operator=(SwapchainData&&) noexcept;
  ~SwapchainData();
};

struct DeviceData {
  VkDevice device = VK_NULL_HANDLE;
  VkPhysicalDevice physical_device = VK_NULL_HANDLE;
  InstanceData* instance = nullptr;
  PFN_vkGetDeviceProcAddr next_get_device_proc_addr = nullptr;
  /// Gives objects the layer creates itself (command buffers) a loader dispatch pointer.
  PFN_vkSetDeviceLoaderData set_loader_data = nullptr;
  DeviceDispatch vk;
  VkPhysicalDeviceMemoryProperties memory_properties{};
  VkPhysicalDeviceProperties properties{};
  /// Vulkan version usable on this device: the lower of the game's and the driver's.
  uint32_t api_version = VK_API_VERSION_1_0;
  std::vector<VkQueueFamilyProperties> queue_families;

  std::mutex queue_mutex;
  std::unordered_map<VkQueue, uint32_t> queue_family_of;

  /// Finds and copies the game's depth buffer; null when the layer is inactive.
  std::unique_ptr<depth::Tracker> depth;

  std::mutex swapchain_mutex;
  std::unordered_map<VkSwapchainKHR, SwapchainData> swapchains;
  std::atomic<uint64_t> frames_presented{0};

  void remember_queue(VkQueue queue, uint32_t family);
  std::optional<uint32_t> family_of(VkQueue queue);
};

/// Thread-safe map from dispatch key to per-object layer state.
/// Lookups take a shared lock, so the per-frame present path never contends
/// with other readers. Vulkan forbids destroying an object while it is in use,
/// so a pointer returned by find() stays valid until the matching remove().
template <typename T>
class Registry {
 public:
  void add(void* key, std::unique_ptr<T> data) {
    std::unique_lock lock(mutex_);
    map_[key] = std::move(data);
  }

  T* find(void* key) const {
    std::shared_lock lock(mutex_);
    auto it = map_.find(key);
    return it == map_.end() ? nullptr : it->second.get();
  }

  std::unique_ptr<T> remove(void* key) {
    std::unique_lock lock(mutex_);
    auto node = map_.extract(key);
    return node.empty() ? nullptr : std::move(node.mapped());
  }

 private:
  mutable std::shared_mutex mutex_;
  std::unordered_map<void*, std::unique_ptr<T>> map_;
};

Registry<InstanceData>& instances();
Registry<DeviceData>& devices();

}  // namespace pupshade
