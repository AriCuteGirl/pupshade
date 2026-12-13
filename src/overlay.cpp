#include "overlay.hpp"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <format>
#include <mutex>
#include <span>
#include <utility>

#include "cursor_theme.hpp"
#include "dispatch.hpp"
#include "fonts.hpp"
#include "imgui.h"
#include "imgui_impl_vulkan.h"
#include "imgui_internal.h"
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
  const settings::MenuPrefs prefs = settings::load_menu_prefs();
  overlay->model_.theme = prefs.theme;
  ui::set_palette(overlay->theme_, overlay->model_.theme);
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
  overlay->load_cursor();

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

void Overlay::load_cursor() {
  const cursor_theme::Sources sources = cursor_theme::from_environment();
  // The desktop size is for the desktop's resolution; the menu scales with the game's.
  const float wanted = static_cast<float>(sources.size) * theme_.scale;
  // Freedesktop names first, then the old X11 ones older themes still use.
  static constexpr const char* kArrow[] = {"default", "left_ptr", "arrow"};
  static constexpr const char* kHand[] = {"pointer", "hand2", "hand1"};
  static constexpr const char* kText[] = {"text", "xterm", "ibeam"};
  static constexpr const char* kMove[] = {"move", "fleur", "all-scroll"};
  const std::pair<ImGuiMouseCursor, std::span<const char* const>> shapes[] = {
      {ImGuiMouseCursor_Arrow, kArrow},
      {ImGuiMouseCursor_Hand, kHand},
      {ImGuiMouseCursor_TextInput, kText},
      {ImGuiMouseCursor_ResizeAll, kMove},
  };
  for (const auto& [shape, names] : shapes) {
    const auto image = cursor_theme::load(sources, names, static_cast<uint32_t>(std::lround(wanted)));
    if (!image) {
      if (shape == ImGuiMouseCursor_Arrow) break;  // no theme: keep the built-in arrow everywhere
      continue;
    }
    auto texture = std::make_unique<ImTextureData>();
    texture->Create(ImTextureFormat_RGBA32, static_cast<int>(image->width), static_cast<int>(image->height));
    std::memcpy(texture->GetPixels(), image->rgba.data(), image->rgba.size());
    texture->UseColors = true;
    ImGui::RegisterUserTexture(texture.get());
    const float ratio = wanted / static_cast<float>(image->nominal_size);
    model_.cursors[static_cast<size_t>(shape)] = ui::CursorPicture{
        .texture = texture->GetTexRef(),
        .size = {static_cast<float>(image->width) * ratio, static_cast<float>(image->height) * ratio},
        .hot = {static_cast<float>(image->hot_x) * ratio, static_cast<float>(image->hot_y) * ratio},
    };
    cursor_textures_.push_back(std::move(texture));
  }
  if (model_.cursors[ImGuiMouseCursor_Arrow]) {
    log::info("menu cursor: theme '{}', {} px", sources.theme, std::lround(wanted));
  }
}

Overlay::~Overlay() {
  std::lock_guard lock(imgui_mutex());
  if (context_ != nullptr) {
    ImGui::SetCurrentContext(context_);
    if (backend_ready_) ImGui_ImplVulkan_Shutdown();  // frees every texture, ours too
    for (auto& texture : cursor_textures_) ImGui::UnregisterUserTexture(texture.get());
    ImGui::DestroyContext(context_);
  }
  if (render_pass_ != VK_NULL_HANDLE) device_.vk.DestroyRenderPass(device_.device, render_pass_, nullptr);
}

bool Overlay::build(const FrameState& frame) {
  if (!frame.menu_open && !frame.status_visible()) return false;
  std::lock_guard lock(imgui_mutex());
  ImGui::SetCurrentContext(context_);
  ImGuiIO& io = ImGui::GetIO();
  io.DeltaTime = frame.delta_seconds;
  if (!frame.menu_open) {
    // Menu closed: only the note. No input reaches it, and last_build_ stays as
    // it was so reopening the menu still counts as a reopen.
    io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
    ImGui_ImplVulkan_NewFrame();
    ImGui::NewFrame();
    ui::draw_toast(theme_, model_, frame.toast, frame.toast_hint, frame.toast_alpha, frame.toast_place,
                   frame.fps);
    ImGui::Render();
    return true;
  }
  const auto now = std::chrono::steady_clock::now();
  if (now - last_build_ > std::chrono::milliseconds(250)) {
    // Reopened: the menu, not a half-finished box edit.
    model_.hud_editing = false;
    model_.hud_drag = {};
    model_.nodes.drag = ui::MenuModel::NodeCanvas::Drag::None;
  }
  last_build_ = now;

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
  if (input.wheel != 0.0f) io.AddMouseWheelEvent(0.0f, input.wheel);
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
  io.AddKeyEvent(ImGuiKey_Backspace, key(Key::Backspace));
  if (!frame.capturing && !input.text.empty()) io.AddInputCharactersUTF8(input.text.c_str());

  Runtime& runtime = Runtime::get();
  ui::MenuModel& model = model_;
  const process::Identity& identity = runtime.identity();
  model.game = std::string(process::label(identity));
  model.engine = runtime.engine();
  model.fps = runtime.fps();
  model.effects = runtime.effects_enabled.load();
  model.compare = runtime.compare.load();
  model.timings = runtime.timings();
  const std::string theme_before = model.theme;
  model.status_show = runtime.status_show.load();
  model.status_place = runtime.status_place.load();
  model.show_fps = runtime.show_fps.load();
  const bool fps_before = model.show_fps;
  const settings::StatusShow show_before = model.status_show;
  const settings::StatusPlace place_before = model.status_place;
  model.compare_split = runtime.compare_split.load();
  model.clarity = runtime.clarity.load();
  model.depth = runtime.depth_settings();
  // Mid-drag the model holds boxes the runtime may not (a box just started).
  if (model.hud_drag.mode == ui::MenuModel::HudDrag::Mode::None) model.hud = runtime.hud_settings();
  const settings::DepthSettings depth_before = model.depth;
  model.depth_available = device_.depth != nullptr;
  const depth::Snapshot depth = model.depth_available ? device_.depth->snapshot() : depth::Snapshot{};
  model.depth_width = depth.view != VK_NULL_HANDLE ? static_cast<int>(depth.extent.width) : 0;
  model.depth_height = depth.view != VK_NULL_HANDLE ? static_cast<int>(depth.extent.height) : 0;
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
  fill_fx(runtime);

  ImGui_ImplVulkan_NewFrame();
  ImGui::NewFrame();
  ui::draw_menu(theme_, model);
  ImGui::Render();

  if (model.theme != theme_before) {
    // Next frame draws in the new colours.
    ui::set_palette(theme_, model.theme);
    ui::apply_style(theme_);
  }
  runtime.status_show = model.status_show;
  runtime.status_place = model.status_place;
  runtime.show_fps = model.show_fps;
  if (model.theme != theme_before || model.status_show != show_before || model.status_place != place_before ||
      model.show_fps != fps_before) {
    // Shared by every game.
    const settings::MenuPrefs prefs{model.theme, model.status_show, model.status_place, model.show_fps};
    if (const std::string error = settings::save_menu_prefs(prefs); !error.empty()) {
      log::error("menu settings: cannot save: {}", error);
    }
  }
  runtime.compare = model.compare && !model.hud_editing;
  runtime.compare_split = model.compare_split;
  if (model.effects != runtime.effects_enabled.load()) {
    runtime.effects_enabled = model.effects;
    log::info("effects {} (menu)", model.effects ? "on" : "off");
  }
  runtime.clarity = model.clarity;
  if (model.depth != depth_before) runtime.set_depth_settings(model.depth);
  {
    // Only finished, well-formed boxes reach the effect and the settings file.
    settings::HudSettings hud = model.hud;
    std::erase_if(hud.boxes, [](settings::HudBox& b) { return !settings::normalize(b); });
    if (hud != runtime.hud_settings()) runtime.set_hud_settings(std::move(hud));
  }
  runtime.sharpen = model.sharpen;
  runtime.vibrance = model.vibrance;
  if (model.close_requested) runtime.menu_open = false;
  apply_maker(runtime);
  apply_fx(runtime);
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

void Overlay::fill_fx(Runtime& runtime) {
  ui::MenuModel& model = model_;
  model.fx_status = runtime.fx_status();
  model.fx_supported = !model.fx_status || model.fx_status->supported;
  if (const auto catalog = runtime.fx_catalog()) {
    model.catalog.clear();
    for (const fx::CatalogFile& f : catalog->files) model.catalog.push_back(f.name);
  }
  if (model.shader_dirs.empty()) {
    std::error_code ec;
    const auto cwd = std::filesystem::current_path(ec);
    for (const auto& dir : fx::default_roots(ec ? std::filesystem::path() : cwd).shaders) {
      model.shader_dirs.push_back(dir.string());
    }
  }
  settings::FxSettings fx = runtime.fx_settings();
  // A file added as a whole turns into one row per technique once we know them,
  // so each can be switched on its own.
  if (fx.chain && model.fx_status) {
    std::vector<settings::FxEntry> expanded;
    bool split = false;
    for (const settings::FxEntry& e : *fx.chain) {
      const fx::FileStatus* file = nullptr;
      for (const fx::FileStatus& f : model.fx_status->files) {
        if (f.name == e.file && f.loaded) file = &f;
      }
      size_t visible = 0;
      if (file != nullptr && e.technique.empty()) {
        for (const auto& t : file->techniques) visible += t.hidden ? 0 : 1;
      }
      if (visible > 1) {
        split = true;
        for (const auto& t : file->techniques) {
          if (!t.hidden) expanded.push_back({e.file, t.name, e.enabled});
        }
      } else {
        expanded.push_back(e);
      }
    }
    if (split) {
      fx.chain = std::move(expanded);
      runtime.set_fx_settings(fx);
    }
  }
  model.chain = fx.chain.value_or(std::vector<settings::FxEntry>{});
  model.values = fx.values;
  model.preset = fx.preset;
  model.fx_changed = false;
  model.load_preset.reset();
  model.save_preset.reset();
  model.rescan_requested = false;
  if (model.tab == ui::Tab::Presets && presets_listed_for_ != ui::Tab::Presets)
    model.presets = settings::list_presets();
  if (model.tab == ui::Tab::Create && presets_listed_for_ != ui::Tab::Create) list_made();
  presets_listed_for_ = model.tab;
  model.maker_structure_changed = false;
  model.maker_values_changed = false;
  model.maker_create.reset();
  model.maker_open.reset();
  model.maker_close = false;
  model.maker_delete.reset();
}

void Overlay::list_made() {
  model_.made.clear();
  model_.maker_confirm_delete.clear();
  for (const maker::Recipe& recipe : maker::list()) model_.made.push_back(recipe.name);
}

void Overlay::start_making(Runtime& runtime, maker::Recipe recipe) {
  ui::MenuModel& model = model_;
  model.recipe = std::move(recipe);
  model.maker_expanded = -1;
  model.maker_notice.clear();
  runtime.rescan_shaders();  // a new file must be found before the chain can load it
  const std::string file = maker::catalog_name(model.recipe.name);
  const bool listed = std::any_of(model.chain.begin(), model.chain.end(),
                                  [&](const settings::FxEntry& e) { return e.file == file; });
  if (!listed) model.chain.push_back({file, "", true});
  sync_maker_values();
  log::info("maker: editing {}", file);
}

void Overlay::sync_maker_values() {
  ui::MenuModel& model = model_;
  // The menu's values for the made shader are exactly its blocks' values.
  auto& values = model.values[maker::catalog_name(model.recipe.name)];
  values.clear();
  for (const maker::Block& block : model.recipe.blocks) {
    const maker::BlockDef* def = maker::find_block(block.type);
    if (def == nullptr) continue;
    for (size_t p = 0; p < def->params.size() && p < block.values.size(); ++p) {
      values[maker::uniform_name(block, def->params[p])] = block.values[p];
    }
  }
  model.fx_changed = true;
}

void Overlay::save_made() {
  maker_save_due_.reset();
  if (std::string error = maker::save(model_.recipe); !error.empty()) {
    model_.maker_notice = "Couldn't save: " + error;
    log::error("maker: {}", error);
  }
}

void Overlay::delete_made(Runtime& runtime, const std::string& name) {
  ui::MenuModel& model = model_;
  if (std::string error = maker::remove(name); !error.empty()) {
    model.maker_notice = "Couldn't delete it: " + error;
    log::error("maker: deleting {}: {}", name, error);
    list_made();
    return;
  }
  // Take it out of this game's chain too, so it isn't reported as missing.
  const std::string file = maker::catalog_name(name);
  std::erase_if(model.chain, [&](const settings::FxEntry& e) { return e.file == file; });
  model.values.erase(file);
  model.fx_changed = true;
  model.maker_notice.clear();
  runtime.rescan_shaders();
  list_made();
  log::info("maker: deleted {}", file);
}

void Overlay::apply_maker(Runtime& runtime) {
  ui::MenuModel& model = model_;
  if (model.maker_create) {
    maker::Recipe recipe{maker::clean_name(*model.maker_create), {}};
    model.maker_name.fill('\0');
    for (maker::Recipe& existing : maker::list()) {
      if (existing.name == recipe.name) recipe = std::move(existing);  // never overwrite: open it instead
    }
    if (std::string error = maker::save(recipe); !error.empty()) {
      model.maker_notice = "Couldn't create it: " + error;
      log::error("maker: {}", error);
    } else {
      start_making(runtime, std::move(recipe));
    }
  }
  if (model.maker_open) {
    for (maker::Recipe& existing : maker::list()) {
      if (existing.name == *model.maker_open) start_making(runtime, std::move(existing));
    }
  }
  if (model.maker_delete) delete_made(runtime, *model.maker_delete);
  if (model.recipe.name.empty()) return;
  const auto now = std::chrono::steady_clock::now();
  if (model.maker_structure_changed) {
    // Blocks changed: write the file now and recompile it.
    save_made();
    sync_maker_values();
    runtime.request_fx_reload(maker::catalog_name(model.recipe.name));
  } else if (model.maker_values_changed) {
    // Values reach the running shader as uniforms at once; the file's defaults follow shortly.
    sync_maker_values();
    maker_save_due_ = now + std::chrono::milliseconds(800);
  }
  if (maker_save_due_ && now >= *maker_save_due_) save_made();
  if (model.maker_close) {
    if (maker_save_due_) save_made();
    model.recipe = {};
    model.nodes = {};
    model.maker_notice.clear();
    list_made();
  }
}

void Overlay::apply_fx(Runtime& runtime) {
  ui::MenuModel& model = model_;
  runtime.typing = model.typing;
  if (model.fx_changed) {
    settings::FxSettings fx = runtime.fx_settings();
    fx.chain = model.chain;
    fx.values = model.values;
    fx.preset.clear();  // edited: no longer exactly the preset
    runtime.set_fx_settings(std::move(fx));
  }
  if (model.load_preset) {
    settings::FxSettings fx;
    if (std::string error = settings::load_preset(*model.load_preset, fx); !error.empty()) {
      model.fx_notice = error;
      log::warn("fx: {}", error);
    } else {
      runtime.set_fx_settings(std::move(fx));
      model.fx_notice = std::format("Loaded \u201c{}\u201d", *model.load_preset);
      log::info("fx: preset '{}' loaded", *model.load_preset);
    }
  }
  if (model.save_preset) {
    settings::FxSettings fx = runtime.fx_settings();
    if (std::string error = settings::save_preset(*model.save_preset, fx); !error.empty()) {
      model.fx_notice = error;
      log::warn("fx: {}", error);
    } else {
      const auto path = settings::preset_path(*model.save_preset);
      fx.preset = path ? path->stem().string() : *model.save_preset;
      model.fx_notice = std::format("Saved \u201c{}\u201d", fx.preset);
      log::info("fx: preset '{}' saved", fx.preset);
      runtime.set_fx_settings(std::move(fx));
      model.preset_name.fill('\0');
      model.presets = settings::list_presets();
    }
  }
  if (model.rescan_requested) runtime.rescan_shaders();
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
