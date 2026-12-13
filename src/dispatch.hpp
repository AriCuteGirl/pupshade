#pragma once

#include <vulkan/vk_layer.h>
#include <vulkan/vulkan.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>

namespace pupshade {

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
};

struct SwapchainData {
  VkExtent2D extent{};
  VkFormat format = VK_FORMAT_UNDEFINED;
  uint32_t min_image_count = 0;
  VkPresentModeKHR present_mode = VK_PRESENT_MODE_FIFO_KHR;
};

struct DeviceData {
  VkDevice device = VK_NULL_HANDLE;
  VkPhysicalDevice physical_device = VK_NULL_HANDLE;
  PFN_vkGetDeviceProcAddr next_get_device_proc_addr = nullptr;
  PFN_vkDestroyDevice destroy_device = nullptr;
  // Null when the game did not enable VK_KHR_swapchain on this device.
  PFN_vkCreateSwapchainKHR create_swapchain = nullptr;
  PFN_vkDestroySwapchainKHR destroy_swapchain = nullptr;
  PFN_vkQueuePresentKHR queue_present = nullptr;

  std::mutex swapchain_mutex;
  std::unordered_map<VkSwapchainKHR, SwapchainData> swapchains;
  std::atomic<uint64_t> frames_presented{0};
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
