#include "overlay.hpp"

#include <algorithm>
#include <cfloat>
#include <cstring>
#include <mutex>

#include "dispatch.hpp"
#include "fonts.hpp"
#include "imgui.h"
#include "imgui_impl_vulkan.h"
#include "log.hpp"
#include "runtime.hpp"

namespace pupshade {
namespace {

// The ImGui Vulkan backend keeps its function pointers in globals, and ImGui's
// current context is global too: all overlay work is serialised.
std::mutex& imgui_mutex() {
  static auto* mutex = new std::mutex();
  return *mutex;
}

/// ImGui allocates its own command buffers for texture uploads; like ours,
/// they need the loader's dispatch pointer.
VKAPI_ATTR VkResult VKAPI_CALL allocate_command_buffers(VkDevice device,
                                                        const VkCommandBufferAllocateInfo* info,
                                                        VkCommandBuffer* buffers) {
  DeviceData* data = devices().find(dispatch_key(device));
  if (data == nullptr) return VK_ERROR_DEVICE_LOST;
  const VkResult result = data->vk.AllocateCommandBuffers(device, info, buffers);
  if (result != VK_SUCCESS) return result;
  for (uint32_t i = 0; i < info->commandBufferCount; ++i) {
    const VkResult set = data->set_loader_data(device, buffers[i]);
    if (set != VK_SUCCESS) return set;
  }
  return VK_SUCCESS;
}

/// Resolves the functions the ImGui backend calls to the next layer, never
/// back through the loader (which would re-enter this layer).
PFN_vkVoidFunction load_for_imgui(const char* name, void* user_data) {
  auto* data = static_cast<DeviceData*>(user_data);
  if (std::strcmp(name, "vkAllocateCommandBuffers") == 0) {
    return reinterpret_cast<PFN_vkVoidFunction>(&allocate_command_buffers);
  }
  if (PFN_vkVoidFunction fn = data->next_get_device_proc_addr(data->device, name)) {
    return fn;
  }
  return data->instance->next_get_instance_proc_addr(data->instance->instance, name);
}

void check_vk(VkResult result) {
  if (result != VK_SUCCESS) log::error("menu renderer: VkResult {}", static_cast<int>(result));
}

ImFont* add_font(std::span<const unsigned char> ttf) {
  ImFontConfig config;
  config.FontDataOwnedByAtlas = false;  // embedded in .rodata
  config.OversampleH = 2;
  return ImGui::GetIO().Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(ttf.data()),
                                                    static_cast<int>(ttf.size()), 0.0f, &config);
}

}  // namespace

std::unique_ptr<Overlay> Overlay::create(DeviceData& device, VkQueue queue, uint32_t queue_family,
                                         VkFormat format, VkExtent2D extent, uint32_t image_count,
                                         uint32_t min_image_count) {
  std::lock_guard lock(imgui_mutex());
  std::unique_ptr<Overlay> overlay(new Overlay(device, extent));

  // Draws over the existing image (LOAD) and leaves it ready to present.
  const VkAttachmentDescription attachment{
      .flags = 0,
      .format = format,
      .samples = VK_SAMPLE_COUNT_1_BIT,
      .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD,
      .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
      .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
      .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
      .initialLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
      .finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
  };
  const VkAttachmentReference color_ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
  const VkSubpassDescription subpass{
      .flags = 0,
      .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
      .inputAttachmentCount = 0,
      .pInputAttachments = nullptr,
      .colorAttachmentCount = 1,
      .pColorAttachments = &color_ref,
      .pResolveAttachments = nullptr,
      .pDepthStencilAttachment = nullptr,
      .preserveAttachmentCount = 0,
      .pPreserveAttachments = nullptr,
  };
  // Wait for whatever wrote the image before (the game or our effect pass).
  const VkSubpassDependency dependency = present_pass_dependency();
  const VkRenderPassCreateInfo render_pass_info{
      .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
      .pNext = nullptr,
      .flags = 0,
      .attachmentCount = 1,
      .pAttachments = &attachment,
      .subpassCount = 1,
      .pSubpasses = &subpass,
      .dependencyCount = 1,
      .pDependencies = &dependency,
  };
  const VkResult result =
      device.vk.CreateRenderPass(device.device, &render_pass_info, nullptr, &overlay->render_pass_);
  if (result != VK_SUCCESS) {
    log::error("menu setup: create render pass failed (VkResult {})", static_cast<int>(result));
    return nullptr;
  }

  overlay->context_ = ImGui::CreateContext();
  ImGui::SetCurrentContext(overlay->context_);
  ImGuiIO& io = ImGui::GetIO();
  io.IniFilename = nullptr;  // never write imgui.ini into the game's folder
  io.LogFilename = nullptr;
  io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
  io.MouseDrawCursor = false;  // ui::draw_menu draws its own pointer
  io.DisplaySize = {static_cast<float>(extent.width), static_cast<float>(extent.height)};

  overlay->theme_.scale = std::clamp(static_cast<float>(extent.height) / 1080.0f, 0.9f, 2.5f);
  ui::apply_style(overlay->theme_);
  overlay->model_.regular = add_font(fonts::inter_regular());
  overlay->model_.semibold = add_font(fonts::inter_semibold());
  if (overlay->model_.regular == nullptr || overlay->model_.semibold == nullptr) {
    log::error("menu setup: cannot load the embedded fonts");
    return nullptr;
  }

  if (!ImGui_ImplVulkan_LoadFunctions(VK_API_VERSION_1_0, &load_for_imgui, &device)) {
    log::error("menu setup: Vulkan functions for the menu renderer are missing");
    return nullptr;
  }
  ImGui_ImplVulkan_InitInfo init{};
  init.ApiVersion = VK_API_VERSION_1_0;
  init.Instance = device.instance->instance;
  init.PhysicalDevice = device.physical_device;
  init.Device = device.device;
  init.QueueFamily = queue_family;
  init.Queue = queue;
  init.DescriptorPoolSize =
      IMGUI_IMPL_VULKAN_MINIMUM_SAMPLED_IMAGE_POOL_SIZE + IMGUI_IMPL_VULKAN_MINIMUM_SAMPLER_POOL_SIZE;
  init.MinImageCount = std::max(2u, min_image_count);
  init.ImageCount = std::max(init.MinImageCount, image_count);
  init.PipelineInfoMain.RenderPass = overlay->render_pass_;
  init.PipelineInfoMain.Subpass = 0;
  init.PipelineInfoMain.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
  init.CheckVkResultFn = &check_vk;
  if (!ImGui_ImplVulkan_Init(&init)) {
    log::error("menu setup: ImGui Vulkan backend failed to initialise");
    return nullptr;
  }
  overlay->backend_ready_ = true;

  ui::MenuModel& model = overlay->model_;
  model.version = "v" PUPSHADE_VERSION;
  const settings::Settings defaults;
  model.default_sharpen = defaults.sharpen;
  model.default_vibrance = defaults.vibrance;
  model.width = extent.width;
  model.height = extent.height;
  log::info("menu ready ({:.2f}x scale)", overlay->theme_.scale);
  return overlay;
}

Overlay::~Overlay() {
  std::lock_guard lock(imgui_mutex());
  if (context_ != nullptr) {
    ImGui::SetCurrentContext(context_);
    if (backend_ready_) ImGui_ImplVulkan_Shutdown();
    ImGui::DestroyContext(context_);
  }
  if (render_pass_ != VK_NULL_HANDLE) device_.vk.DestroyRenderPass(device_.device, render_pass_, nullptr);
}

bool Overlay::build(const FrameState& frame) {
  if (!frame.menu_open) return false;
  std::lock_guard lock(imgui_mutex());
  ImGui::SetCurrentContext(context_);
  ImGuiIO& io = ImGui::GetIO();
  io.DeltaTime = frame.delta_seconds;

  const InputState& input = frame.input;
  if (input.has_pointer && input.window_width > 0 && input.window_height > 0) {
    // The game window and the swapchain can differ in size (scaling, gamescope).
    io.AddMousePosEvent(input.pointer_x * static_cast<float>(extent_.width) / input.window_width,
                        input.pointer_y * static_cast<float>(extent_.height) / input.window_height);
  } else {
    io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
  }
  io.AddMouseButtonEvent(ImGuiMouseButton_Left, input.left_button);
  io.AddMouseButtonEvent(ImGuiMouseButton_Right, input.right_button);
  // While a new hotkey is being captured, the keys belong to that, not to navigation
  // (Enter would otherwise click the focused key button again).
  const auto key = [&](Key k) { return !frame.capturing && input.down(k); };
  io.AddKeyEvent(ImGuiKey_UpArrow, key(Key::Up));
  io.AddKeyEvent(ImGuiKey_DownArrow, key(Key::Down));
  io.AddKeyEvent(ImGuiKey_LeftArrow, key(Key::Left));
  io.AddKeyEvent(ImGuiKey_RightArrow, key(Key::Right));
  io.AddKeyEvent(ImGuiKey_Enter, key(Key::Enter));
  io.AddKeyEvent(ImGuiKey_Space, key(Key::Space));
  io.AddKeyEvent(ImGuiKey_Tab, key(Key::Tab));
  io.AddKeyEvent(ImGuiMod_Shift, key(Key::Shift));

  Runtime& runtime = Runtime::get();
  ui::MenuModel& model = model_;
  const process::Identity& identity = runtime.identity();
  model.game = std::string(process::label(identity));
  model.engine = runtime.engine();
  model.fps = runtime.fps();
  model.effects = runtime.effects_enabled.load();
  model.sharpen = runtime.sharpen.load();
  model.vibrance = runtime.vibrance.load();
  model.close_requested = false;
  model.menu_key = keybind::label(runtime.binding(Key::Menu));
  model.effects_key = keybind::label(runtime.binding(Key::Effects));
  const std::optional<Key> listening = runtime.rebinding();
  model.listening = !listening                ? ui::Hotkey::None
                    : *listening == Key::Menu ? ui::Hotkey::Menu
                                              : ui::Hotkey::Effects;
  model.controls_notice = runtime.controls_notice();
  model.settings_error = runtime.settings_error();
  model.rebind_request.reset();

  ImGui_ImplVulkan_NewFrame();
  ImGui::NewFrame();
  ui::draw_menu(theme_, model);
  ImGui::Render();

  if (model.effects != runtime.effects_enabled.load()) {
    runtime.effects_enabled = model.effects;
    log::info("effects {} (menu)", model.effects ? "on" : "off");
  }
  runtime.sharpen = model.sharpen;
  runtime.vibrance = model.vibrance;
  if (model.close_requested) runtime.menu_open = false;
  if (model.rebind_request) {
    switch (*model.rebind_request) {
      case ui::Hotkey::None:
        runtime.request_rebind(std::nullopt);
        break;
      case ui::Hotkey::Menu:
        runtime.request_rebind(Key::Menu);
        break;
      case ui::Hotkey::Effects:
        runtime.request_rebind(Key::Effects);
        break;
    }
  }
  return true;
}

void Overlay::record(VkCommandBuffer commands, VkFramebuffer framebuffer) {
  std::lock_guard lock(imgui_mutex());
  ImGui::SetCurrentContext(context_);
  const VkRenderPassBeginInfo pass{
      .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
      .pNext = nullptr,
      .renderPass = render_pass_,
      .framebuffer = framebuffer,
      .renderArea = {{0, 0}, extent_},
      .clearValueCount = 0,
      .pClearValues = nullptr,
  };
  device_.vk.CmdBeginRenderPass(commands, &pass, VK_SUBPASS_CONTENTS_INLINE);
  ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), commands);
  device_.vk.CmdEndRenderPass(commands);
}

}  // namespace pupshade
