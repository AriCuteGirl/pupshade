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
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

// SPIR-V of src/shaders/fullscreen.vert, generated at build time.
#include "fullscreen_vert.h"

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
/// A "game" depth pass: a 64x64 D32 depth buffer, cleared, then one
/// depth-only triangle covering it, so PupShade's depth tracker has something
/// to find (a depth buffer with draws, matching the swapchain size).
class DepthScene {
 public:
  DepthScene(VkPhysicalDevice gpu, VkDevice device, VkExtent2D extent) : device_(device), extent_(extent) {
    const VkImageCreateInfo image_info{.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
                                       .imageType = VK_IMAGE_TYPE_2D,
                                       .format = VK_FORMAT_D32_SFLOAT,
                                       .extent = {extent.width, extent.height, 1},
                                       .mipLevels = 1,
                                       .arrayLayers = 1,
                                       .samples = VK_SAMPLE_COUNT_1_BIT,
                                       .tiling = VK_IMAGE_TILING_OPTIMAL,
                                       .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                                       .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
    check(vkCreateImage(device, &image_info, nullptr, &image_), "create depth image");
    VkMemoryRequirements needs{};
    vkGetImageMemoryRequirements(device, image_, &needs);
    VkPhysicalDeviceMemoryProperties memory{};
    vkGetPhysicalDeviceMemoryProperties(gpu, &memory);
    uint32_t type = 0;
    while (type < memory.memoryTypeCount && !(needs.memoryTypeBits & (1u << type))) ++type;
    const VkMemoryAllocateInfo alloc{.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                                     .allocationSize = needs.size,
                                     .memoryTypeIndex = type};
    check(vkAllocateMemory(device, &alloc, nullptr, &memory_), "allocate depth memory");
    check(vkBindImageMemory(device, image_, memory_, 0), "bind depth memory");
    const VkImageViewCreateInfo view_info{.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
                                          .image = image_,
                                          .viewType = VK_IMAGE_VIEW_TYPE_2D,
                                          .format = VK_FORMAT_D32_SFLOAT,
                                          .subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1}};
    check(vkCreateImageView(device, &view_info, nullptr, &view_), "create depth view");

    const VkAttachmentDescription attachment{.format = VK_FORMAT_D32_SFLOAT,
                                             .samples = VK_SAMPLE_COUNT_1_BIT,
                                             .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
                                             .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
                                             .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                                             .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
                                             .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
                                             .finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    const VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    const VkSubpassDescription subpass{.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
                                       .pDepthStencilAttachment = &ref};
    const VkRenderPassCreateInfo pass_info{.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
                                           .attachmentCount = 1,
                                           .pAttachments = &attachment,
                                           .subpassCount = 1,
                                           .pSubpasses = &subpass};
    check(vkCreateRenderPass(device, &pass_info, nullptr, &pass_), "create depth pass");
    const VkFramebufferCreateInfo fb_info{.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
                                          .renderPass = pass_,
                                          .attachmentCount = 1,
                                          .pAttachments = &view_,
                                          .width = extent.width,
                                          .height = extent.height,
                                          .layers = 1};
    check(vkCreateFramebuffer(device, &fb_info, nullptr, &framebuffer_), "create depth framebuffer");

    const VkPipelineLayoutCreateInfo layout_info{.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    check(vkCreatePipelineLayout(device, &layout_info, nullptr, &layout_), "create pipeline layout");
    const VkShaderModuleCreateInfo module_info{.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                                               .codeSize = sizeof(kFullscreenVert),
                                               .pCode = kFullscreenVert};
    VkShaderModule vertex = VK_NULL_HANDLE;
    check(vkCreateShaderModule(device, &module_info, nullptr, &vertex), "create vertex shader");
    const VkPipelineShaderStageCreateInfo stage{.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                                .stage = VK_SHADER_STAGE_VERTEX_BIT,
                                                .module = vertex,
                                                .pName = "main"};
    const VkPipelineVertexInputStateCreateInfo vertex_input{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    const VkPipelineInputAssemblyStateCreateInfo assembly{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    const VkViewport viewport{0, 0, float(extent.width), float(extent.height), 0, 1};
    const VkRect2D scissor{{0, 0}, extent};
    const VkPipelineViewportStateCreateInfo viewport_state{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1,
        .pViewports = &viewport,
        .scissorCount = 1,
        .pScissors = &scissor};
    const VkPipelineRasterizationStateCreateInfo raster{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL,
        .cullMode = VK_CULL_MODE_NONE,
        .lineWidth = 1.0f};
    const VkPipelineMultisampleStateCreateInfo multisample{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    const VkPipelineDepthStencilStateCreateInfo depth{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = VK_TRUE,
        .depthWriteEnable = VK_TRUE,
        .depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL};
    const VkGraphicsPipelineCreateInfo pipeline_info{.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
                                                     .stageCount = 1,
                                                     .pStages = &stage,
                                                     .pVertexInputState = &vertex_input,
                                                     .pInputAssemblyState = &assembly,
                                                     .pViewportState = &viewport_state,
                                                     .pRasterizationState = &raster,
                                                     .pMultisampleState = &multisample,
                                                     .pDepthStencilState = &depth,
                                                     .layout = layout_,
                                                     .renderPass = pass_};
    const VkResult result =
        vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipeline_info, nullptr, &pipeline_);
    vkDestroyShaderModule(device, vertex, nullptr);
    check(result, "create depth pipeline");
  }
  ~DepthScene() {
    vkDestroyPipeline(device_, pipeline_, nullptr);
    vkDestroyPipelineLayout(device_, layout_, nullptr);
    vkDestroyFramebuffer(device_, framebuffer_, nullptr);
    vkDestroyRenderPass(device_, pass_, nullptr);
    vkDestroyImageView(device_, view_, nullptr);
    vkDestroyImage(device_, image_, nullptr);
    vkFreeMemory(device_, memory_, nullptr);
  }

  void record(VkCommandBuffer cmd) const {
    const VkClearValue clear{.depthStencil = {1.0f, 0}};
    const VkRenderPassBeginInfo begin{.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
                                      .renderPass = pass_,
                                      .framebuffer = framebuffer_,
                                      .renderArea = {{0, 0}, extent_},
                                      .clearValueCount = 1,
                                      .pClearValues = &clear};
    vkCmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRenderPass(cmd);
  }

 private:
  VkDevice device_;
  VkExtent2D extent_;
  VkImage image_ = VK_NULL_HANDLE;
  VkDeviceMemory memory_ = VK_NULL_HANDLE;
  VkImageView view_ = VK_NULL_HANDLE;
  VkRenderPass pass_ = VK_NULL_HANDLE;
  VkFramebuffer framebuffer_ = VK_NULL_HANDLE;
  VkPipelineLayout layout_ = VK_NULL_HANDLE;
  VkPipeline pipeline_ = VK_NULL_HANDLE;
};

void render_frames(int frames, const std::function<bool()>& until = nullptr, bool draw_depth = false) {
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
  std::unique_ptr<DepthScene> scene;
  if (draw_depth) scene = std::make_unique<DepthScene>(gpu, device, swapchain_info.imageExtent);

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
    if (scene) scene->record(cmd);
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

  scene.reset();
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
      // Also draws a depth pass: done once the effects read the game's depth.
      render_frames(
          3,
          [&] {
            const std::string log = read_file(log_path.string());
            return log.find("fx chain ready") != std::string::npos &&
                   log.find("depth: effects read") != std::string::npos;
          },
          true);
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
      expect(log.find("device destroyed after 3 presented frames") != std::string::npos,
             "layer counts frames");
    }
    expect(log.find("[pupshade error]") == std::string::npos, "layer logs no errors");
    expect(expect_menu == (log.find("menu ready") != std::string::npos), "menu is built only when open");
    if (expect_fx) {
      expect(until_met, "fx chain finished loading");
      expect(log.find("fx chain ready: 4 effects, 4 techniques, 1 failed") != std::string::npos,
             "four test effects load, the broken one is reported");
      expect(log.find("depth: using the game's 64x64 depth buffer") != std::string::npos,
             "the depth tracker finds the test's depth buffer");
    }
  } else {
    expect(!activated, "layer stays dormant");
  }
  if (validation_errors > 0) std::fprintf(stderr, "FAIL: %d validation errors\n", validation_errors);
  return failures == 0 ? 0 : 1;
}
