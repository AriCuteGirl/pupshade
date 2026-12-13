// End-to-end smoke test: loads the layer through the real Vulkan loader,
// presents a few frames to a headless swapchain, and checks the layer's log.
//
// Usage: smoke_test <layer name> <manifest> <work dir> active|dormant
// The manifest is installed into <work dir>/xdg as a private XDG_DATA_HOME, so
// the loader finds this build rather than any PupShade on the machine. The
// layer logs to <work dir>/pupshade.log (set PUPSHADE_LOG_FILE to match).
// With "active", the layer must be enabled and must have seen the swapchain
// and the first present. With "dormant", it must be found but stay inactive.
// Khronos validation is enabled when installed, and any error it reports fails
// the test.

#include <vulkan/vulkan.h>

#include <chrono>
#include <cstdio>
#include <functional>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

bool until_met = false;

void check(VkResult result, const char* what) {
  if (result != VK_SUCCESS) {
    throw std::runtime_error(std::string(what) + " failed: VkResult " + std::to_string(result));
  }
}

int validation_errors = 0;

VKAPI_ATTR VkBool32 VKAPI_CALL on_validation(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                             VkDebugUtilsMessageTypeFlagsEXT,
                                             const VkDebugUtilsMessengerCallbackDataEXT* data, void*) {
  if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
    std::fprintf(stderr, "validation: %s\n", data->pMessage);
    ++validation_errors;
  }
  return VK_FALSE;
}

bool has_layer(const char* name) {
  uint32_t count = 0;
  check(vkEnumerateInstanceLayerProperties(&count, nullptr), "vkEnumerateInstanceLayerProperties");
  std::vector<VkLayerProperties> layers(count);
  check(vkEnumerateInstanceLayerProperties(&count, layers.data()), "vkEnumerateInstanceLayerProperties");
  for (const auto& layer : layers) {
    if (std::strcmp(layer.layerName, name) == 0) return true;
  }
  return false;
}

std::string read_file(const std::string& path) {
  std::ifstream in(path);
  std::stringstream text;
  text << in.rdbuf();
  return text.str();
}

/// Creates an instance, a device and a headless swapchain, then presents
/// `frames` frames that are only transitioned to PRESENT_SRC.
/// Renders `frames` frames; with `until`, keeps going (up to 20 s) until it returns true, then 3 more.
void render_frames(int frames, const std::function<bool()>& until = nullptr) {
  const bool validate = has_layer("VK_LAYER_KHRONOS_validation");
  std::vector<const char*> layers;
  std::vector<const char*> extensions = {VK_KHR_SURFACE_EXTENSION_NAME,
                                         VK_EXT_HEADLESS_SURFACE_EXTENSION_NAME};
  if (validate) {
    layers.push_back("VK_LAYER_KHRONOS_validation");
    extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
  }

  const VkApplicationInfo app{.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
                              .pApplicationName = "pupshade-smoke",
                              .pEngineName = "pupshade-test",
                              .apiVersion = VK_API_VERSION_1_1};
  const VkInstanceCreateInfo instance_info{.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
                                           .pApplicationInfo = &app,
                                           .enabledLayerCount = static_cast<uint32_t>(layers.size()),
                                           .ppEnabledLayerNames = layers.data(),
                                           .enabledExtensionCount = static_cast<uint32_t>(extensions.size()),
                                           .ppEnabledExtensionNames = extensions.data()};
  VkInstance instance = VK_NULL_HANDLE;
  check(vkCreateInstance(&instance_info, nullptr, &instance), "vkCreateInstance");

  VkDebugUtilsMessengerEXT messenger = VK_NULL_HANDLE;
  if (validate) {
    auto create_messenger = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
        vkGetInstanceProcAddr(instance, "vkCreateDebugUtilsMessengerEXT"));
    const VkDebugUtilsMessengerCreateInfoEXT messenger_info{
        .sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
        .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
        .messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT,
        .pfnUserCallback = on_validation};
    check(create_messenger(instance, &messenger_info, nullptr, &messenger), "vkCreateDebugUtilsMessengerEXT");
  }

  auto create_headless = reinterpret_cast<PFN_vkCreateHeadlessSurfaceEXT>(
      vkGetInstanceProcAddr(instance, "vkCreateHeadlessSurfaceEXT"));
  const VkHeadlessSurfaceCreateInfoEXT surface_info{.sType =
                                                        VK_STRUCTURE_TYPE_HEADLESS_SURFACE_CREATE_INFO_EXT};
  VkSurfaceKHR surface = VK_NULL_HANDLE;
  check(create_headless(instance, &surface_info, nullptr, &surface), "vkCreateHeadlessSurfaceEXT");

  uint32_t gpu_count = 1;
  VkPhysicalDevice gpu = VK_NULL_HANDLE;
  const VkResult enum_result = vkEnumeratePhysicalDevices(instance, &gpu_count, &gpu);
  if ((enum_result != VK_SUCCESS && enum_result != VK_INCOMPLETE) || gpu_count == 0) {
    throw std::runtime_error("no Vulkan device found");
  }

  uint32_t family_count = 0;
  vkGetPhysicalDeviceQueueFamilyProperties(gpu, &family_count, nullptr);
  std::vector<VkQueueFamilyProperties> families(family_count);
  vkGetPhysicalDeviceQueueFamilyProperties(gpu, &family_count, families.data());
  uint32_t family = UINT32_MAX;
  for (uint32_t i = 0; i < family_count; ++i) {
    VkBool32 can_present = VK_FALSE;
    check(vkGetPhysicalDeviceSurfaceSupportKHR(gpu, i, surface, &can_present), "surface support");
    if ((families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && can_present) {
      family = i;
      break;
    }
  }
  if (family == UINT32_MAX) throw std::runtime_error("no graphics queue that can present");

  const float priority = 1.0f;
  const VkDeviceQueueCreateInfo queue_info{.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
                                           .queueFamilyIndex = family,
                                           .queueCount = 1,
                                           .pQueuePriorities = &priority};
  const char* device_extensions[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
  const VkDeviceCreateInfo device_info{.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
                                       .queueCreateInfoCount = 1,
                                       .pQueueCreateInfos = &queue_info,
                                       .enabledExtensionCount = 1,
                                       .ppEnabledExtensionNames = device_extensions};
  VkDevice device = VK_NULL_HANDLE;
  check(vkCreateDevice(gpu, &device_info, nullptr, &device), "vkCreateDevice");
  VkQueue queue = VK_NULL_HANDLE;
  vkGetDeviceQueue(device, family, 0, &queue);

  VkSurfaceCapabilitiesKHR caps{};
  check(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu, surface, &caps), "surface capabilities");
  uint32_t format_count = 1;
  VkSurfaceFormatKHR format{};
  const VkResult format_result = vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, &format_count, &format);
  if (format_result != VK_SUCCESS && format_result != VK_INCOMPLETE) check(format_result, "surface formats");

  const VkSwapchainCreateInfoKHR swapchain_info{
      .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
      .surface = surface,
      .minImageCount = caps.minImageCount,
      .imageFormat = format.format,
      .imageColorSpace = format.colorSpace,
      .imageExtent = caps.currentExtent.width == UINT32_MAX ? VkExtent2D{64, 64} : caps.currentExtent,
      .imageArrayLayers = 1,
      .imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
      .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,
      .preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR,
      .compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
      .presentMode = VK_PRESENT_MODE_FIFO_KHR,
      .clipped = VK_TRUE};
  VkSwapchainKHR swapchain = VK_NULL_HANDLE;
  check(vkCreateSwapchainKHR(device, &swapchain_info, nullptr, &swapchain), "vkCreateSwapchainKHR");

  uint32_t image_count = 0;
  check(vkGetSwapchainImagesKHR(device, swapchain, &image_count, nullptr), "swapchain images");
  std::vector<VkImage> images(image_count);
  check(vkGetSwapchainImagesKHR(device, swapchain, &image_count, images.data()), "swapchain images");

  const VkCommandPoolCreateInfo pool_info{.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                          .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
                                          .queueFamilyIndex = family};
  VkCommandPool pool = VK_NULL_HANDLE;
  check(vkCreateCommandPool(device, &pool_info, nullptr, &pool), "vkCreateCommandPool");
  const VkCommandBufferAllocateInfo alloc_info{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                                               .commandPool = pool,
                                               .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
                                               .commandBufferCount = 1};
  VkCommandBuffer cmd = VK_NULL_HANDLE;
  check(vkAllocateCommandBuffers(device, &alloc_info, &cmd), "vkAllocateCommandBuffers");

  const VkFenceCreateInfo fence_info{.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
  VkFence acquired = VK_NULL_HANDLE;
  check(vkCreateFence(device, &fence_info, nullptr, &acquired), "vkCreateFence");
  const VkSemaphoreCreateInfo semaphore_info{.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
  VkSemaphore rendered = VK_NULL_HANDLE;
  check(vkCreateSemaphore(device, &semaphore_info, nullptr, &rendered), "vkCreateSemaphore");

  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
  for (int frame = 0; frame < frames; ++frame) {
    if (until && frame == frames - 1 && !until() && std::chrono::steady_clock::now() < deadline) {
      frames += 1;  // not there yet: one more frame
    } else if (until && frame == frames - 1 && frames < 10000 && until()) {
      until_met = true;
    }
    uint32_t index = 0;
    check(vkAcquireNextImageKHR(device, swapchain, UINT64_MAX, VK_NULL_HANDLE, acquired, &index), "acquire");
    check(vkWaitForFences(device, 1, &acquired, VK_TRUE, UINT64_MAX), "wait for acquire");
    check(vkResetFences(device, 1, &acquired), "reset fence");

    const VkCommandBufferBeginInfo begin{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                         .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    check(vkBeginCommandBuffer(cmd, &begin), "begin command buffer");
    const VkImageMemoryBarrier to_present{.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                                          .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
                                          .newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                                          .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                          .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                          .image = images[index],
                                          .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0,
                         nullptr, 0, nullptr, 1, &to_present);
    check(vkEndCommandBuffer(cmd), "end command buffer");

    const VkSubmitInfo submit{.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
                              .commandBufferCount = 1,
                              .pCommandBuffers = &cmd,
                              .signalSemaphoreCount = 1,
                              .pSignalSemaphores = &rendered};
    check(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE), "vkQueueSubmit");
    const VkPresentInfoKHR present{.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
                                   .waitSemaphoreCount = 1,
                                   .pWaitSemaphores = &rendered,
                                   .swapchainCount = 1,
                                   .pSwapchains = &swapchain,
                                   .pImageIndices = &index};
    check(vkQueuePresentKHR(queue, &present), "vkQueuePresentKHR");
    check(vkQueueWaitIdle(queue), "vkQueueWaitIdle");
  }

  vkDestroySemaphore(device, rendered, nullptr);
  vkDestroyFence(device, acquired, nullptr);
  vkDestroyCommandPool(device, pool, nullptr);
  vkDestroySwapchainKHR(device, swapchain, nullptr);
  vkDestroyDevice(device, nullptr);
  vkDestroySurfaceKHR(instance, surface, nullptr);
  if (messenger != VK_NULL_HANDLE) {
    auto destroy_messenger = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
        vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT"));
    destroy_messenger(instance, messenger, nullptr);
  }
  vkDestroyInstance(instance, nullptr);
  if (!validate) std::fprintf(stderr, "note: Khronos validation layer not installed; ran without it\n");
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 5) {
    std::fprintf(stderr, "usage: %s <layer name> <manifest> <work dir> active|dormant\n", argv[0]);
    return 2;
  }
  namespace fs = std::filesystem;
  const std::string layer_name = argv[1];
  const fs::path manifest = argv[2];
  const fs::path work_dir = argv[3];
  // "active": effect only; "menu": effect plus the in-game menu; "fx": ReShade FX
  // effects from PUPSHADE_FX; else dormant.
  const bool expect_menu = std::strcmp(argv[4], "menu") == 0;
  const bool expect_fx = std::strcmp(argv[4], "fx") == 0;
  const bool expect_active = expect_menu || expect_fx || std::strcmp(argv[4], "active") == 0;

  bool listed = false;
  try {
    fs::remove_all(work_dir);
    const fs::path layer_dir = work_dir / "xdg" / "vulkan" / "implicit_layer.d";
    fs::create_directories(layer_dir);
    fs::copy_file(manifest, layer_dir / "pupshade.json");
    if (setenv("XDG_DATA_HOME", (work_dir / "xdg").c_str(), 1) != 0) {
      throw std::runtime_error("setenv XDG_DATA_HOME failed");
    }
    listed = has_layer(layer_name.c_str());
    if (expect_fx) {
      const fs::path log_path = work_dir / "pupshade.log";
      render_frames(3, [&] { return read_file(log_path.string()).find("fx chain ready") != std::string::npos; });
    } else {
      render_frames(3);
    }
  } catch (const std::exception& e) {
    std::fprintf(stderr, "FAIL: %s\n", e.what());
    return 1;
  }

  const std::string log = read_file((work_dir / "pupshade.log").string());
  std::fprintf(stderr, "--- layer log ---\n%s-----------------\n", log.c_str());
  int failures = validation_errors;
  auto expect = [&](bool ok, const char* what) {
    if (!ok) {
      std::fprintf(stderr, "FAIL: %s\n", what);
      ++failures;
    }
  };
  const bool activated =
      log.find(layer_name + " ") != std::string::npos && log.find("active in") != std::string::npos;
  if (expect_active) {
    expect(listed, "loader lists the layer");
    expect(activated, "layer logs activation");
    expect(log.find("app 'pupshade-smoke'") != std::string::npos, "layer sees the application name");
    expect(log.find("swapchain created 64x64") != std::string::npos, "layer sees swapchain creation");
    expect(log.find("first frame presented") != std::string::npos, "layer sees the first present");
    expect(log.find("effect ready: ") != std::string::npos, "effect pass is built and used");
    if (!expect_fx) {
      expect(log.find("device destroyed after 3 presented frames") != std::string::npos, "layer counts frames");
    }
    expect(log.find("[pupshade error]") == std::string::npos, "layer logs no errors");
    expect(expect_menu == (log.find("menu ready") != std::string::npos), "menu is built only when open");
    if (expect_fx) {
      expect(until_met, "fx chain finished loading");
      expect(log.find("fx chain ready: 4 effects, 4 techniques, 1 failed") != std::string::npos,
             "four test effects load, the broken one is reported");
    }
  } else {
    expect(!activated, "layer stays dormant");
  }
  if (validation_errors > 0) std::fprintf(stderr, "FAIL: %d validation errors\n", validation_errors);
  return failures == 0 ? 0 : 1;
}
