// PupShade Vulkan layer entry points.
//
// M0 is a pass-through: every call goes straight to the next layer or the
// driver. It records instances, devices and swapchains so later milestones can
// add effect passes at vkQueuePresentKHR without changing this plumbing.

#include <vulkan/vk_layer.h>
#include <vulkan/vulkan.h>

#include <cerrno>  // program_invocation_short_name (GNU)
#include <memory>
#include <string_view>

#include "dispatch.hpp"
#include "log.hpp"

#define PUPSHADE_EXPORT extern "C" __attribute__((visibility("default")))

namespace pupshade {
namespace {

/// Finds the loader's link info in a create-info pNext chain. It carries the
/// next layer's proc-addr functions.
template <typename LinkInfo>
LinkInfo* find_link_info(const void* chain, VkStructureType type) {
  for (auto* info = static_cast<LinkInfo*>(const_cast<void*>(chain)); info != nullptr;
       info = static_cast<LinkInfo*>(const_cast<void*>(info->pNext))) {
    if (info->sType == type && info->function == VK_LAYER_LINK_INFO) {
      return info;
    }
  }
  return nullptr;
}

template <typename Fn, typename Getter, typename Handle>
Fn load(Getter getter, Handle handle, const char* name) {
  return reinterpret_cast<Fn>(getter(handle, name));
}

std::string_view process_name() {
  // Under Proton this is the game's .exe name; for native games, the binary.
  return program_invocation_short_name != nullptr ? program_invocation_short_name : "?";
}

VKAPI_ATTR VkResult VKAPI_CALL CreateInstance(const VkInstanceCreateInfo* create_info,
                                              const VkAllocationCallbacks* allocator,
                                              VkInstance* instance) {
  auto* link = find_link_info<VkLayerInstanceCreateInfo>(create_info->pNext,
                                                         VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO);
  if (link == nullptr || link->u.pLayerInfo == nullptr) {
    log::error("vkCreateInstance: loader link info missing; is the loader older than interface v2?");
    return VK_ERROR_INITIALIZATION_FAILED;
  }

  const PFN_vkGetInstanceProcAddr next_gipa = link->u.pLayerInfo->pfnNextGetInstanceProcAddr;
  auto next_create = load<PFN_vkCreateInstance>(next_gipa, static_cast<VkInstance>(nullptr), "vkCreateInstance");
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
  instances().add(dispatch_key(*instance), std::move(data));

  const VkApplicationInfo* app = create_info->pApplicationInfo;
  const char* app_name = app != nullptr && app->pApplicationName != nullptr ? app->pApplicationName : "?";
  const char* engine = app != nullptr && app->pEngineName != nullptr ? app->pEngineName : "?";
  log::info("{} {} active in '{}' (app '{}', engine '{}')", PUPSHADE_LAYER_NAME, PUPSHADE_VERSION,
            process_name(), app_name, engine);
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

VKAPI_ATTR VkResult VKAPI_CALL CreateDevice(VkPhysicalDevice physical_device,
                                            const VkDeviceCreateInfo* create_info,
                                            const VkAllocationCallbacks* allocator, VkDevice* device) {
  InstanceData* instance = instances().find(dispatch_key(physical_device));
  auto* link = find_link_info<VkLayerDeviceCreateInfo>(create_info->pNext,
                                                       VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO);
  if (instance == nullptr || link == nullptr || link->u.pLayerInfo == nullptr) {
    log::error("vkCreateDevice: {}", instance == nullptr ? "unknown physical device" : "loader link info missing");
    return VK_ERROR_INITIALIZATION_FAILED;
  }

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
  data->next_get_device_proc_addr = next_gdpa;
  data->destroy_device = load<PFN_vkDestroyDevice>(next_gdpa, *device, "vkDestroyDevice");
  data->create_swapchain = load<PFN_vkCreateSwapchainKHR>(next_gdpa, *device, "vkCreateSwapchainKHR");
  data->destroy_swapchain = load<PFN_vkDestroySwapchainKHR>(next_gdpa, *device, "vkDestroySwapchainKHR");
  data->queue_present = load<PFN_vkQueuePresentKHR>(next_gdpa, *device, "vkQueuePresentKHR");
  const bool has_swapchain = data->queue_present != nullptr;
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
  data->destroy_device(device, allocator);
  log::debug("device destroyed after {} presented frames", data->frames_presented.load());
}

VKAPI_ATTR VkResult VKAPI_CALL CreateSwapchainKHR(VkDevice device, const VkSwapchainCreateInfoKHR* create_info,
                                                  const VkAllocationCallbacks* allocator,
                                                  VkSwapchainKHR* swapchain) {
  DeviceData* data = devices().find(dispatch_key(device));
  if (data == nullptr || data->create_swapchain == nullptr) {
    log::error("vkCreateSwapchainKHR: unknown device or swapchain not enabled");
    return VK_ERROR_INITIALIZATION_FAILED;
  }

  const VkResult result = data->create_swapchain(device, create_info, allocator, swapchain);
  if (result != VK_SUCCESS) {
    log::warn("vkCreateSwapchainKHR failed: VkResult {}", static_cast<int>(result));
    return result;
  }

  const SwapchainData info{
      .extent = create_info->imageExtent,
      .format = create_info->imageFormat,
      .min_image_count = create_info->minImageCount,
      .present_mode = create_info->presentMode,
  };
  {
    std::lock_guard lock(data->swapchain_mutex);
    data->swapchains[*swapchain] = info;
  }
  log::info("swapchain {} {}x{}, format {}, {}+ images, present mode {}",
            create_info->oldSwapchain != VK_NULL_HANDLE ? "recreated" : "created", info.extent.width,
            info.extent.height, static_cast<int>(info.format), info.min_image_count,
            static_cast<int>(info.present_mode));
  return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL DestroySwapchainKHR(VkDevice device, VkSwapchainKHR swapchain,
                                               const VkAllocationCallbacks* allocator) {
  DeviceData* data = devices().find(dispatch_key(device));
  if (data == nullptr || data->destroy_swapchain == nullptr) {
    log::error("vkDestroySwapchainKHR: unknown device or swapchain not enabled");
    return;
  }
  {
    std::lock_guard lock(data->swapchain_mutex);
    data->swapchains.erase(swapchain);
  }
  data->destroy_swapchain(device, swapchain, allocator);
}

VKAPI_ATTR VkResult VKAPI_CALL QueuePresentKHR(VkQueue queue, const VkPresentInfoKHR* present_info) {
  DeviceData* data = devices().find(dispatch_key(queue));
  if (data == nullptr || data->queue_present == nullptr) {
    log::error("vkQueuePresentKHR: unknown queue");
    return VK_ERROR_DEVICE_LOST;
  }

  // M1 inserts the effect passes here, before handing the frame on.
  const uint64_t frame = ++data->frames_presented;
  if (frame == 1) {
    log::info("first frame presented");
  } else if (frame % 1000 == 0) {
    log::debug("{} frames presented", frame);
  }
  return data->queue_present(queue, present_info);
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetDeviceProcAddr(VkDevice device, const char* name);

/// Device-level functions this layer intercepts.
PFN_vkVoidFunction device_hook(std::string_view name) {
  if (name == "vkGetDeviceProcAddr") return reinterpret_cast<PFN_vkVoidFunction>(&GetDeviceProcAddr);
  if (name == "vkDestroyDevice") return reinterpret_cast<PFN_vkVoidFunction>(&DestroyDevice);
  if (name == "vkCreateSwapchainKHR") return reinterpret_cast<PFN_vkVoidFunction>(&CreateSwapchainKHR);
  if (name == "vkDestroySwapchainKHR") return reinterpret_cast<PFN_vkVoidFunction>(&DestroySwapchainKHR);
  if (name == "vkQueuePresentKHR") return reinterpret_cast<PFN_vkVoidFunction>(&QueuePresentKHR);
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
  }
  return next;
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
