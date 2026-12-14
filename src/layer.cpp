// PupShade Vulkan layer entry points.
//
// Every call goes to the next layer or the driver. On vkQueuePresentKHR the
// layer submits its effect and menu pass for the presented image first and
// makes the present wait for it. In helper processes (gamescope, Wine helpers)
// or with effects off and the menu closed, presents pass straight through.

#include <vulkan/vk_layer.h>
#include <vulkan/vulkan.h>

#include <algorithm>
#include <memory>
#include <mutex>
#include <optional>
#include <string_view>
#include <vector>

#include "dispatch.hpp"
#include "effect.hpp"
#include "log.hpp"
#include "runtime.hpp"

#define PUPSHADE_EXPORT extern "C" __attribute__((visibility("default")))

namespace pupshade {
namespace {

/// Finds a loader entry in a create-info pNext chain: the link info (next
/// layer's proc-addr functions) or the loader-data callback.
template <typename LoaderInfo>
LoaderInfo* find_loader_info(const void* chain, VkStructureType type,
                             VkLayerFunction function = VK_LAYER_LINK_INFO) {
  for (auto* info = static_cast<LoaderInfo*>(const_cast<void*>(chain)); info != nullptr;
       info = static_cast<LoaderInfo*>(const_cast<void*>(info->pNext))) {
    if (info->sType == type && info->function == function) {
      return info;
    }
  }
  return nullptr;
}

template <typename Fn, typename Getter, typename Handle>
Fn load(Getter getter, Handle handle, const char* name) {
  return reinterpret_cast<Fn>(getter(handle, name));
}

VKAPI_ATTR VkResult VKAPI_CALL CreateInstance(const VkInstanceCreateInfo* create_info,
                                              const VkAllocationCallbacks* allocator, VkInstance* instance) {
  auto* link = find_loader_info<VkLayerInstanceCreateInfo>(create_info->pNext,
                                                           VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO);
  if (link == nullptr || link->u.pLayerInfo == nullptr) {
    log::error("vkCreateInstance: loader link info missing; is the loader older than interface v2?");
    return VK_ERROR_INITIALIZATION_FAILED;
  }

  const PFN_vkGetInstanceProcAddr next_gipa = link->u.pLayerInfo->pfnNextGetInstanceProcAddr;
  auto next_create =
      load<PFN_vkCreateInstance>(next_gipa, static_cast<VkInstance>(nullptr), "vkCreateInstance");
  if (next_create == nullptr) {
    log::error("vkCreateInstance: next layer does not provide vkCreateInstance");
    return VK_ERROR_INITIALIZATION_FAILED;
  }

  // Advance the chain so the next layer sees its own link info.
  link->u.pLayerInfo = link->u.pLayerInfo->pNext;
  const VkResult result = next_create(create_info, allocator, instance);
  if (result != VK_SUCCESS) {
    return result;
  }

  auto data = std::make_unique<InstanceData>();
  data->instance = *instance;
  data->next_get_instance_proc_addr = next_gipa;
  data->destroy_instance = load<PFN_vkDestroyInstance>(next_gipa, *instance, "vkDestroyInstance");
  data->get_memory_properties = load<PFN_vkGetPhysicalDeviceMemoryProperties>(
      next_gipa, *instance, "vkGetPhysicalDeviceMemoryProperties");
  data->get_queue_family_properties = load<PFN_vkGetPhysicalDeviceQueueFamilyProperties>(
      next_gipa, *instance, "vkGetPhysicalDeviceQueueFamilyProperties");
  // Null unless the game enabled VK_KHR_surface on this instance.
  data->get_surface_capabilities = load<PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR>(
      next_gipa, *instance, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
  data->get_properties =
      load<PFN_vkGetPhysicalDeviceProperties>(next_gipa, *instance, "vkGetPhysicalDeviceProperties");
  data->get_format_properties = load<PFN_vkGetPhysicalDeviceFormatProperties>(
      next_gipa, *instance, "vkGetPhysicalDeviceFormatProperties");
  if (create_info->pApplicationInfo != nullptr && create_info->pApplicationInfo->apiVersion != 0) {
    data->api_version = create_info->pApplicationInfo->apiVersion;
  }
  instances().add(dispatch_key(*instance), std::move(data));

  Runtime& runtime = Runtime::get();
  const VkApplicationInfo* app = create_info->pApplicationInfo;
  const char* app_name = app != nullptr && app->pApplicationName != nullptr ? app->pApplicationName : "?";
  const char* engine = app != nullptr && app->pEngineName != nullptr ? app->pEngineName : "?";
  if (runtime.active()) {
    if (std::string_view(engine) != "?") runtime.set_engine(engine);
    log::info("{} {} active in '{}' (app '{}', engine '{}')", PUPSHADE_LAYER_NAME, PUPSHADE_VERSION,
              process::label(runtime.identity()), app_name, engine);
  }
  return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL DestroyInstance(VkInstance instance, const VkAllocationCallbacks* allocator) {
  if (instance == VK_NULL_HANDLE) {
    return;
  }
  auto data = instances().remove(dispatch_key(instance));
  if (data == nullptr) {
    log::error("vkDestroyInstance: unknown instance");
    return;
  }
  data->destroy_instance(instance, allocator);
  log::debug("instance destroyed");
}

// Mirrors of VkXlibSurfaceCreateInfoKHR / VkXcbSurfaceCreateInfoKHR, so the
// layer builds without X11 headers. Only the window field is read.
struct XlibSurfaceCreateInfo {
  VkStructureType sType;
  const void* pNext;
  VkFlags flags;
  void* dpy;
  unsigned long window;
};
struct XcbSurfaceCreateInfo {
  VkStructureType sType;
  const void* pNext;
  VkFlags flags;
  void* connection;
  uint32_t window;
};
using CreateXlibSurface = VkResult(VKAPI_PTR*)(VkInstance, const XlibSurfaceCreateInfo*,
                                               const VkAllocationCallbacks*, VkSurfaceKHR*);
using CreateXcbSurface = VkResult(VKAPI_PTR*)(VkInstance, const XcbSurfaceCreateInfo*,
                                              const VkAllocationCallbacks*, VkSurfaceKHR*);

/// Calls the next layer's surface constructor and remembers the X window.
template <typename Fn, typename Info>
VkResult create_x11_surface(const char* name, VkInstance instance, const Info* create_info,
                            const VkAllocationCallbacks* allocator, VkSurfaceKHR* surface) {
  InstanceData* data = instances().find(dispatch_key(instance));
  Fn next = data != nullptr ? load<Fn>(data->next_get_instance_proc_addr, instance, name) : nullptr;
  if (next == nullptr) {
    log::error("{}: unknown instance or extension not enabled", name);
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  const VkResult result = next(instance, create_info, allocator, surface);
  if (result == VK_SUCCESS) {
    std::lock_guard lock(data->surface_mutex);
    data->surface_windows[*surface] = static_cast<unsigned long>(create_info->window);
  }
  return result;
}

VKAPI_ATTR VkResult VKAPI_CALL CreateXlibSurfaceKHR(VkInstance instance, const XlibSurfaceCreateInfo* info,
                                                    const VkAllocationCallbacks* allocator,
                                                    VkSurfaceKHR* surface) {
  return create_x11_surface<CreateXlibSurface>("vkCreateXlibSurfaceKHR", instance, info, allocator, surface);
}

VKAPI_ATTR VkResult VKAPI_CALL CreateXcbSurfaceKHR(VkInstance instance, const XcbSurfaceCreateInfo* info,
                                                   const VkAllocationCallbacks* allocator,
                                                   VkSurfaceKHR* surface) {
  return create_x11_surface<CreateXcbSurface>("vkCreateXcbSurfaceKHR", instance, info, allocator, surface);
}

VKAPI_ATTR void VKAPI_CALL DestroySurfaceKHR(VkInstance instance, VkSurfaceKHR surface,
                                             const VkAllocationCallbacks* allocator) {
  InstanceData* data = instances().find(dispatch_key(instance));
  auto next = data != nullptr ? load<PFN_vkDestroySurfaceKHR>(data->next_get_instance_proc_addr, instance,
                                                              "vkDestroySurfaceKHR")
                              : nullptr;
  if (next == nullptr) {
    log::error("vkDestroySurfaceKHR: unknown instance");
    return;
  }
  {
    std::lock_guard lock(data->surface_mutex);
    data->surface_windows.erase(surface);
  }
  next(instance, surface, allocator);
}

VKAPI_ATTR VkResult VKAPI_CALL CreateDevice(VkPhysicalDevice physical_device,
                                            const VkDeviceCreateInfo* create_info,
                                            const VkAllocationCallbacks* allocator, VkDevice* device) {
  InstanceData* instance = instances().find(dispatch_key(physical_device));
  auto* link = find_loader_info<VkLayerDeviceCreateInfo>(create_info->pNext,
                                                         VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO);
  if (instance == nullptr || link == nullptr || link->u.pLayerInfo == nullptr) {
    log::error("vkCreateDevice: {}",
               instance == nullptr ? "unknown physical device" : "loader link info missing");
    return VK_ERROR_INITIALIZATION_FAILED;
  }

  auto* loader_data = find_loader_info<VkLayerDeviceCreateInfo>(
      create_info->pNext, VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO, VK_LOADER_DATA_CALLBACK);
  const PFN_vkGetInstanceProcAddr next_gipa = link->u.pLayerInfo->pfnNextGetInstanceProcAddr;
  const PFN_vkGetDeviceProcAddr next_gdpa = link->u.pLayerInfo->pfnNextGetDeviceProcAddr;
  auto next_create = load<PFN_vkCreateDevice>(next_gipa, instance->instance, "vkCreateDevice");
  if (next_create == nullptr) {
    log::error("vkCreateDevice: next layer does not provide vkCreateDevice");
    return VK_ERROR_INITIALIZATION_FAILED;
  }

  link->u.pLayerInfo = link->u.pLayerInfo->pNext;
  const VkResult result = next_create(physical_device, create_info, allocator, device);
  if (result != VK_SUCCESS) {
    return result;
  }

  auto data = std::make_unique<DeviceData>();
  data->device = *device;
  data->physical_device = physical_device;
  data->instance = instance;
  data->next_get_device_proc_addr = next_gdpa;
  data->set_loader_data = loader_data != nullptr ? loader_data->u.pfnSetDeviceLoaderData : nullptr;
  data->vk.load(next_gdpa, *device);
  instance->get_memory_properties(physical_device, &data->memory_properties);
  instance->get_properties(physical_device, &data->properties);
  data->api_version = std::min(instance->api_version, data->properties.apiVersion);
  uint32_t family_count = 0;
  instance->get_queue_family_properties(physical_device, &family_count, nullptr);
  data->queue_families.resize(family_count);
  instance->get_queue_family_properties(physical_device, &family_count, data->queue_families.data());
  const bool has_swapchain = data->vk.QueuePresentKHR != nullptr;
  if (data->set_loader_data == nullptr) {
    log::warn("loader did not provide vkSetDeviceLoaderData; effects disabled on this device");
  }
  // Depth tracking watches the game's own commands: only where PupShade is on,
  // and only if the player asked for it (it costs frames in some games).
  if (Runtime::get().active() && data->set_loader_data != nullptr) {
    if (Runtime::get().depth_settings().enabled) {
      data->depth = std::make_unique<depth::Tracker>(*data);
    } else {
      log::info("depth: off (Settings > Depth, or PUPSHADE_DEPTH=1)");
    }
  }
  devices().add(dispatch_key(*device), std::move(data));

  log::debug("device created (swapchain {})", has_swapchain ? "enabled" : "not enabled");
  return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL DestroyDevice(VkDevice device, const VkAllocationCallbacks* allocator) {
  if (device == VK_NULL_HANDLE) {
    return;
  }
  auto data = devices().remove(dispatch_key(device));
  if (data == nullptr) {
    log::error("vkDestroyDevice: unknown device");
    return;
  }
  // Games should destroy swapchains first; release any effects they left behind.
  if (!data->swapchains.empty()) {
    data->vk.DeviceWaitIdle(device);
    data->swapchains.clear();
  }
  if (data->depth != nullptr) {
    data->vk.DeviceWaitIdle(device);
    data->depth.reset();
  }
  data->vk.DestroyDevice(device, allocator);
  log::debug("device destroyed after {} presented frames", data->frames_presented.load());
}

VKAPI_ATTR void VKAPI_CALL GetDeviceQueue(VkDevice device, uint32_t family, uint32_t index, VkQueue* queue) {
  DeviceData* data = devices().find(dispatch_key(device));
  if (data == nullptr) {
    log::error("vkGetDeviceQueue: unknown device");
    return;
  }
  data->vk.GetDeviceQueue(device, family, index, queue);
  if (*queue != VK_NULL_HANDLE) data->remember_queue(*queue, family);
}

VKAPI_ATTR void VKAPI_CALL GetDeviceQueue2(VkDevice device, const VkDeviceQueueInfo2* info, VkQueue* queue) {
  DeviceData* data = devices().find(dispatch_key(device));
  if (data == nullptr || data->vk.GetDeviceQueue2 == nullptr) {
    log::error("vkGetDeviceQueue2: unknown device");
    return;
  }
  data->vk.GetDeviceQueue2(device, info, queue);
  if (*queue != VK_NULL_HANDLE) data->remember_queue(*queue, info->queueFamilyIndex);
}

/// Usages the effect needs on swapchain images: copy out, then draw back in.
constexpr VkImageUsageFlags kEffectUsage =
    VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;

bool surface_supports_effect(const DeviceData& data, VkSurfaceKHR surface) {
  if (data.instance->get_surface_capabilities == nullptr) return false;
  VkSurfaceCapabilitiesKHR caps{};
  if (data.instance->get_surface_capabilities(data.physical_device, surface, &caps) != VK_SUCCESS)
    return false;
  return (caps.supportedUsageFlags & kEffectUsage) == kEffectUsage;
}

VKAPI_ATTR VkResult VKAPI_CALL CreateSwapchainKHR(VkDevice device,
                                                  const VkSwapchainCreateInfoKHR* create_info,
                                                  const VkAllocationCallbacks* allocator,
                                                  VkSwapchainKHR* swapchain) {
  DeviceData* data = devices().find(dispatch_key(device));
  if (data == nullptr || data->vk.CreateSwapchainKHR == nullptr) {
    log::error("vkCreateSwapchainKHR: unknown device or swapchain not enabled");
    return VK_ERROR_INITIALIZATION_FAILED;
  }

  VkSwapchainCreateInfoKHR info = *create_info;
  const bool capable = Runtime::get().active() && data->set_loader_data != nullptr &&
                       surface_supports_effect(*data, create_info->surface);
  if (capable) {
    info.imageUsage |= kEffectUsage;
  }

  const VkResult result = data->vk.CreateSwapchainKHR(device, &info, allocator, swapchain);
  if (result != VK_SUCCESS) {
    log::warn("vkCreateSwapchainKHR failed: VkResult {}", static_cast<int>(result));
    return result;
  }

  SwapchainData swapchain_data;
  swapchain_data.extent = info.imageExtent;
  swapchain_data.format = info.imageFormat;
  swapchain_data.min_image_count = info.minImageCount;
  swapchain_data.present_mode = info.presentMode;
  swapchain_data.effect_capable = capable;
  swapchain_data.window = data->instance->window_of(create_info->surface);
  if (capable && swapchain_data.window != 0) {
    Runtime::get().set_window(swapchain_data.window);
  }
  {
    std::lock_guard lock(data->swapchain_mutex);
    data->swapchains[*swapchain] = std::move(swapchain_data);
  }
  log::info("swapchain {} {}x{}, format {}, {}+ images, present mode {}{}",
            create_info->oldSwapchain != VK_NULL_HANDLE ? "recreated" : "created", info.imageExtent.width,
            info.imageExtent.height, static_cast<int>(info.imageFormat), info.minImageCount,
            static_cast<int>(info.presentMode),
            capable || !Runtime::get().active() ? "" : " (surface does not allow effects)");
  return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL DestroySwapchainKHR(VkDevice device, VkSwapchainKHR swapchain,
                                               const VkAllocationCallbacks* allocator) {
  DeviceData* data = devices().find(dispatch_key(device));
  if (data == nullptr || data->vk.DestroySwapchainKHR == nullptr) {
    log::error("vkDestroySwapchainKHR: unknown device or swapchain not enabled");
    return;
  }
  SwapchainData removed;
  {
    std::lock_guard lock(data->swapchain_mutex);
    auto node = data->swapchains.extract(swapchain);
    if (!node.empty()) removed = std::move(node.mapped());
  }
  if (removed.effect != nullptr) {
    // Our last submissions may still read the swapchain images.
    data->vk.DeviceWaitIdle(device);
    removed.effect.reset();
  }
  data->vk.DestroySwapchainKHR(device, swapchain, allocator);
}

/// Returns the effect for this swapchain, building it on first use. Null when
/// the swapchain cannot take effects. Caller holds swapchain_mutex.
Effect* effect_for(DeviceData& data, VkSwapchainKHR swapchain, uint32_t queue_family) {
  auto it = data.swapchains.find(swapchain);
  if (it == data.swapchains.end()) return nullptr;
  SwapchainData& sc = it->second;
  if (!sc.effect_capable || sc.effect_failed) return nullptr;
  if (sc.effect != nullptr) {
    // Command buffers belong to one queue family.
    return sc.effect->queue_family() == queue_family ? sc.effect.get() : nullptr;
  }
  if ((data.queue_families.at(queue_family).queueFlags & VK_QUEUE_GRAPHICS_BIT) == 0) {
    log::warn("game presents from a queue without graphics support; effects off for this swapchain");
    sc.effect_failed = true;
    return nullptr;
  }
  sc.effect = Effect::create(data, swapchain, sc, queue_family);
  sc.effect_failed = sc.effect == nullptr;
  return sc.effect.get();
}

VKAPI_ATTR VkResult VKAPI_CALL QueuePresentKHR(VkQueue queue, const VkPresentInfoKHR* present_info) {
  DeviceData* data = devices().find(dispatch_key(queue));
  if (data == nullptr || data->vk.QueuePresentKHR == nullptr) {
    log::error("vkQueuePresentKHR: unknown queue");
    return VK_ERROR_DEVICE_LOST;
  }

  const uint64_t frame = ++data->frames_presented;
  if (frame == 1) {
    log::info("first frame presented");
  } else if (frame % 1000 == 0) {
    log::debug("{} frames presented", frame);
  }

  Runtime& runtime = Runtime::get();
  const std::optional<uint32_t> family = data->family_of(queue);
  if (!runtime.active() || !family) {
    return data->vk.QueuePresentKHR(queue, present_info);
  }
  // Input and the hotkeys are handled even with effects off, so End and Home
  // always work. Multi-swapchain presents (rare) pass through.
  if (data->depth != nullptr && present_info->swapchainCount == 1) {
    VkExtent2D extent{};
    {
      std::lock_guard lock(data->swapchain_mutex);
      const auto it = data->swapchains.find(present_info->pSwapchains[0]);
      if (it != data->swapchains.end()) extent = it->second.extent;
    }
    if (extent.width > 0) data->depth->end_frame(queue, *family, extent);
  }
  const FrameState state = runtime.begin_frame();
  if ((!state.effects && !state.menu_open && !state.status_visible()) || present_info->swapchainCount != 1) {
    return data->vk.QueuePresentKHR(queue, present_info);
  }

  std::optional<VkSemaphore> done;
  {
    std::lock_guard lock(data->swapchain_mutex);
    if (Effect* effect = effect_for(*data, present_info->pSwapchains[0], *family)) {
      done = effect->submit(queue, present_info->pImageIndices[0], present_info->waitSemaphoreCount,
                            present_info->pWaitSemaphores, state);
    }
  }
  if (!done) {
    return data->vk.QueuePresentKHR(queue, present_info);
  }

  VkPresentInfoKHR present = *present_info;
  present.waitSemaphoreCount = 1;
  present.pWaitSemaphores = &*done;
  return data->vk.QueuePresentKHR(queue, &present);
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetDeviceProcAddr(VkDevice device, const char* name);

/// Device-level functions this layer intercepts.
PFN_vkVoidFunction device_hook(std::string_view name) {
  if (name == "vkGetDeviceProcAddr") return reinterpret_cast<PFN_vkVoidFunction>(&GetDeviceProcAddr);
  if (name == "vkDestroyDevice") return reinterpret_cast<PFN_vkVoidFunction>(&DestroyDevice);
  if (name == "vkCreateSwapchainKHR") return reinterpret_cast<PFN_vkVoidFunction>(&CreateSwapchainKHR);
  if (name == "vkDestroySwapchainKHR") return reinterpret_cast<PFN_vkVoidFunction>(&DestroySwapchainKHR);
  if (name == "vkQueuePresentKHR") return reinterpret_cast<PFN_vkVoidFunction>(&QueuePresentKHR);
  if (name == "vkGetDeviceQueue") return reinterpret_cast<PFN_vkVoidFunction>(&GetDeviceQueue);
  if (name == "vkGetDeviceQueue2") return reinterpret_cast<PFN_vkVoidFunction>(&GetDeviceQueue2);
  return nullptr;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetDeviceProcAddr(VkDevice device, const char* name) {
  DeviceData* data = devices().find(dispatch_key(device));
  if (data == nullptr || name == nullptr) {
    return nullptr;
  }
  const PFN_vkVoidFunction next = data->next_get_device_proc_addr(device, name);
  // Only hook what the driver actually exposes, so a disabled extension stays
  // invisible to the game.
  if (next != nullptr) {
    if (PFN_vkVoidFunction hook = device_hook(name)) {
      return hook;
    }
    if (data->depth != nullptr) {
      if (PFN_vkVoidFunction hook = depth::hook(name)) return hook;
    }
  }
  return next;
}

/// Instance-level functions this layer intercepts once the instance exists.
PFN_vkVoidFunction instance_hook(std::string_view name) {
  if (name == "vkCreateXlibSurfaceKHR") return reinterpret_cast<PFN_vkVoidFunction>(&CreateXlibSurfaceKHR);
  if (name == "vkCreateXcbSurfaceKHR") return reinterpret_cast<PFN_vkVoidFunction>(&CreateXcbSurfaceKHR);
  if (name == "vkDestroySurfaceKHR") return reinterpret_cast<PFN_vkVoidFunction>(&DestroySurfaceKHR);
  return nullptr;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetInstanceProcAddr(VkInstance instance, const char* name) {
  if (name == nullptr) {
    return nullptr;
  }
  const std::string_view fn = name;
  if (fn == "vkGetInstanceProcAddr") return reinterpret_cast<PFN_vkVoidFunction>(&GetInstanceProcAddr);
  if (fn == "vkCreateInstance") return reinterpret_cast<PFN_vkVoidFunction>(&CreateInstance);
  if (fn == "vkDestroyInstance") return reinterpret_cast<PFN_vkVoidFunction>(&DestroyInstance);
  if (fn == "vkCreateDevice") return reinterpret_cast<PFN_vkVoidFunction>(&CreateDevice);

  if (instance == VK_NULL_HANDLE) {
    return nullptr;
  }
  InstanceData* data = instances().find(dispatch_key(instance));
  if (data == nullptr) {
    return nullptr;
  }
  const PFN_vkVoidFunction next = data->next_get_instance_proc_addr(instance, name);
  if (next != nullptr) {
    if (PFN_vkVoidFunction hook = instance_hook(fn)) {
      return hook;
    }
    if (PFN_vkVoidFunction hook = device_hook(fn)) {
      return hook;
    }
  }
  return next;
}

}  // namespace
}  // namespace pupshade

PUPSHADE_EXPORT VKAPI_ATTR VkResult VKAPI_CALL
vkNegotiateLoaderLayerInterfaceVersion(VkNegotiateLayerInterface* version) {
  if (version == nullptr || version->sType != LAYER_NEGOTIATE_INTERFACE_STRUCT) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  if (version->loaderLayerInterfaceVersion < 2) {
    pupshade::log::error("Vulkan loader is too old (layer interface {}); need 2 or newer",
                         version->loaderLayerInterfaceVersion);
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  version->loaderLayerInterfaceVersion = 2;
  version->pfnGetInstanceProcAddr = &pupshade::GetInstanceProcAddr;
  version->pfnGetDeviceProcAddr = &pupshade::GetDeviceProcAddr;
  version->pfnGetPhysicalDeviceProcAddr = nullptr;
  return VK_SUCCESS;
}
