#include "depth.hpp"

#include <algorithm>

#include "dispatch.hpp"
#include "log.hpp"

namespace pupshade::depth {
namespace {

bool is_depth_format(VkFormat format) {
  switch (format) {
    case VK_FORMAT_D16_UNORM:
    case VK_FORMAT_X8_D24_UNORM_PACK32:
    case VK_FORMAT_D32_SFLOAT:
    case VK_FORMAT_D16_UNORM_S8_UINT:
    case VK_FORMAT_D24_UNORM_S8_UINT:
    case VK_FORMAT_D32_SFLOAT_S8_UINT:
      return true;
    default:
      return false;
  }
}

bool has_stencil(VkFormat format) {
  return format == VK_FORMAT_D16_UNORM_S8_UINT || format == VK_FORMAT_D24_UNORM_S8_UINT ||
         format == VK_FORMAT_D32_SFLOAT_S8_UINT;
}

/// Every aspect of the format: barriers on combined depth-stencil images must
/// name both.
VkImageAspectFlags all_aspects(VkFormat format) {
  return VK_IMAGE_ASPECT_DEPTH_BIT | (has_stencil(format) ? VK_IMAGE_ASPECT_STENCIL_BIT : 0);
}

DeviceData& device_of(void* handle) { return *devices().find(dispatch_key(handle)); }

}  // namespace

Tracker::~Tracker() {
  destroy_copy(copy_);
  for (Copy& copy : retired_) destroy_copy(copy);
}

// ---- objects -------------------------------------------------------------

void Tracker::adjust_image(VkImageCreateInfo& info) const {
  if (!is_depth_format(info.format) || (info.usage & VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT) == 0)
    return;
  VkFormatProperties props{};
  device_.instance->get_format_properties(device_.physical_device, info.format, &props);
  if ((props.optimalTilingFeatures & VK_FORMAT_FEATURE_TRANSFER_SRC_BIT) != 0) {
    info.usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
  }
}

void Tracker::image_created(VkImage image, const VkImageCreateInfo& info) {
  if (!is_depth_format(info.format) || (info.usage & VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT) == 0)
    return;
  ImageInfo entry{
      .format = info.format,
      .extent = {info.extent.width, info.extent.height},
      .candidate = info.samples == VK_SAMPLE_COUNT_1_BIT && info.mipLevels == 1 && info.arrayLayers == 1 &&
                   info.imageType == VK_IMAGE_TYPE_2D && (info.usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0,
  };
  std::lock_guard lock(mutex_);
  images_[image] = entry;
}

void Tracker::image_destroyed(VkImage image) {
  std::lock_guard lock(mutex_);
  images_.erase(image);
  frame_.erase(image);
  if (selected_ == image) selected_ = VK_NULL_HANDLE;
}

void Tracker::view_created(VkImageView view, const VkImageViewCreateInfo& info) {
  std::lock_guard lock(mutex_);
  if (images_.contains(info.image)) views_[view] = info.image;
}

void Tracker::view_destroyed(VkImageView view) {
  std::lock_guard lock(mutex_);
  views_.erase(view);
}

void Tracker::render_pass_created(VkRenderPass pass, int depth_attachment, bool clears,
                                  VkImageLayout final_layout) {
  if (depth_attachment < 0) return;
  std::lock_guard lock(mutex_);
  passes_[pass] = {depth_attachment, clears, final_layout};
}

void Tracker::render_pass_destroyed(VkRenderPass pass) {
  std::lock_guard lock(mutex_);
  passes_.erase(pass);
}

void Tracker::framebuffer_created(VkFramebuffer framebuffer, std::vector<VkImageView> views) {
  std::lock_guard lock(mutex_);
  framebuffers_[framebuffer] = std::move(views);
}

void Tracker::framebuffer_destroyed(VkFramebuffer framebuffer) {
  std::lock_guard lock(mutex_);
  framebuffers_.erase(framebuffer);
}

// ---- recording -----------------------------------------------------------

Tracker::CmdState& Tracker::state_of(VkCommandBuffer cmd) {
  // Draws are the hot path: remember the last command buffer this thread used.
  // Map nodes never move, and entries are only reset, never erased.
  thread_local const Tracker* cached_tracker = nullptr;
  thread_local VkCommandBuffer cached_cmd = VK_NULL_HANDLE;
  thread_local CmdState* cached_state = nullptr;
  if (cached_tracker == this && cached_cmd == cmd) return *cached_state;
  std::lock_guard lock(mutex_);
  CmdState& state = commands_[cmd];
  cached_tracker = this;
  cached_cmd = cmd;
  cached_state = &state;
  return state;
}

void Tracker::begin_commands(VkCommandBuffer cmd) { state_of(cmd) = {}; }

void Tracker::open_pass(CmdState& state, VkImage image, bool clears, VkImageLayout layout_after) {
  state = {};
  std::lock_guard lock(mutex_);
  const auto it = images_.find(image);
  if (it == images_.end() || !it->second.candidate) return;
  FrameStats& stats = frame_[image];
  // A clear starts a new segment, unless nothing was drawn since the last one.
  if (clears && stats.segments.back() > 0) stats.segments.push_back(0);
  state.image = image;
  state.layout_after = layout_after;
  state.segment = static_cast<uint32_t>(stats.segments.size() - 1);
}

void Tracker::begin_render_pass(VkCommandBuffer cmd, VkRenderPass pass, VkFramebuffer framebuffer,
                                const VkImageView* imageless_views, uint32_t imageless_count) {
  CmdState& state = state_of(cmd);
  VkImage image = VK_NULL_HANDLE;
  PassInfo info;
  {
    std::lock_guard lock(mutex_);
    const auto p = passes_.find(pass);
    if (p != passes_.end()) {
      info = p->second;
      const auto index = static_cast<uint32_t>(info.depth_attachment);
      VkImageView view = VK_NULL_HANDLE;
      if (imageless_views != nullptr && index < imageless_count) {
        view = imageless_views[index];
      } else if (const auto f = framebuffers_.find(framebuffer);
                 f != framebuffers_.end() && index < f->second.size()) {
        view = f->second[index];
      }
      if (const auto v = views_.find(view); v != views_.end()) image = v->second;
    }
  }
  if (image == VK_NULL_HANDLE) {
    state = {};
    return;
  }
  open_pass(state, image, info.clears, info.final_layout);
}

void Tracker::begin_rendering(VkCommandBuffer cmd, VkImageView view, bool clears, VkImageLayout layout) {
  CmdState& state = state_of(cmd);
  VkImage image = VK_NULL_HANDLE;
  {
    std::lock_guard lock(mutex_);
    if (const auto v = views_.find(view); v != views_.end()) image = v->second;
  }
  if (image == VK_NULL_HANDLE) {
    state = {};
    return;
  }
  open_pass(state, image, clears, layout);
}

void Tracker::draw(VkCommandBuffer cmd) {
  CmdState& state = state_of(cmd);
  if (state.image != VK_NULL_HANDLE) ++state.draws;
}

void Tracker::end_pass(VkCommandBuffer cmd) {
  CmdState& state = state_of(cmd);
  if (state.image == VK_NULL_HANDLE) return;
  const CmdState done = state;
  state = {};
  if (done.draws == 0) return;
  bool copy = false;
  {
    std::lock_guard lock(mutex_);
    FrameStats& stats = frame_[done.image];
    if (done.segment < stats.segments.size()) stats.segments[done.segment] += done.draws;
    stats.total += done.draws;
    copy = copying_ && done.image == selected_ && done.segment == best_segment_ &&
           copy_.image != VK_NULL_HANDLE && done.layout_after != VK_IMAGE_LAYOUT_UNDEFINED;
  }
  if (copy) record_copy(cmd, done.image, done.layout_after);
}

void Tracker::clear_image(VkImage image) {
  std::lock_guard lock(mutex_);
  const auto it = frame_.find(image);
  if (it != frame_.end() && it->second.segments.back() > 0) it->second.segments.push_back(0);
}

void Tracker::record_copy(VkCommandBuffer cmd, VkImage source, VkImageLayout layout) {
  Copy target;
  {
    std::lock_guard lock(mutex_);
    target = copy_;
  }
  const DeviceDispatch& vk = device_.vk;
  const VkImageSubresourceRange source_range{all_aspects(target.format), 0, 1, 0, 1};
  const VkImageSubresourceRange target_range{all_aspects(target.format), 0, 1, 0, 1};
  constexpr VkPipelineStageFlags kDepthStages =
      VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
  constexpr VkAccessFlags kDepthAccess =
      VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

  // Before: the game's depth to TRANSFER_SRC; ours from whatever it held (it
  // is overwritten whole) to TRANSFER_DST, after the effects' last read.
  const VkImageMemoryBarrier before[] = {
      {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
       VK_ACCESS_TRANSFER_READ_BIT, layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_QUEUE_FAMILY_IGNORED,
       VK_QUEUE_FAMILY_IGNORED, source, source_range},
      {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_READ_BIT,
       VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
       VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, target.image, target_range},
  };
  vk.CmdPipelineBarrier(cmd, kDepthStages | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                        VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, before);
  const VkImageCopy region{
      .srcSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1},
      .srcOffset = {},
      .dstSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1},
      .dstOffset = {},
      .extent = {target.extent.width, target.extent.height, 1},
  };
  vk.CmdCopyImage(cmd, source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, target.image,
                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
  // After: the game's depth back as it was; ours readable by fragment shaders.
  const VkImageMemoryBarrier after[] = {
      {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, VK_ACCESS_TRANSFER_READ_BIT, kDepthAccess,
       VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, layout, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, source,
       source_range},
      {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, VK_ACCESS_TRANSFER_WRITE_BIT,
       VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
       VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED,
       target.image, target_range},
  };
  vk.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                        kDepthStages | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                        0, 0, nullptr, 0, nullptr, 2, after);
}

// ---- present -------------------------------------------------------------

void Tracker::end_frame(VkQueue queue, uint32_t family, VkExtent2D swapchain) {
  std::unique_lock lock(mutex_);
  // Whoever wants depth asks again during this present; the next frame copies only then.
  const bool wanted = wanted_.exchange(false, std::memory_order_relaxed);
  copying_ = wanted;
  VkImage best = VK_NULL_HANDLE;
  uint32_t best_total = 0;
  for (const auto& [image, stats] : frame_) {
    const auto info = images_.find(image);
    if (info == images_.end() || !info->second.candidate) continue;
    // Shadow maps and small buffers are rarely the scene's depth.
    const VkExtent2D size = info->second.extent;
    if (size.width * 2 < swapchain.width || size.height * 2 < swapchain.height) continue;
    if (stats.total > best_total) {
      best = image;
      best_total = stats.total;
    }
  }
  if (best != VK_NULL_HANDLE) {
    const auto& segments = frame_[best].segments;
    best_segment_ =
        static_cast<uint32_t>(std::max_element(segments.begin(), segments.end()) - segments.begin());
    const ImageInfo info = images_[best];
    if (best != selected_) {
      log::debug("depth: chose {}x{} (format {}), {} draws", info.extent.width, info.extent.height,
                 static_cast<int>(info.format), best_total);
    }
    selected_ = best;
    if (wanted && (copy_.format != info.format || copy_.extent.width != info.extent.width ||
                   copy_.extent.height != info.extent.height)) {
      lock.unlock();  // make_copy waits on the GPU
      if (!make_copy(queue, family, info.format, info.extent)) {
        std::lock_guard relock(mutex_);
        selected_ = VK_NULL_HANDLE;
      }
      lock.lock();
    }
  }
  last_draws_ = best_total;
  frame_.clear();
}

Snapshot Tracker::snapshot() const {
  std::lock_guard lock(mutex_);
  return {copy_.view, copy_.extent, copy_.format, generation_, selected_ != VK_NULL_HANDLE ? last_draws_ : 0};
}

bool Tracker::make_copy(VkQueue queue, uint32_t family, VkFormat format, VkExtent2D extent) {
  const DeviceDispatch& vk = device_.vk;
  const VkDevice dev = device_.device;
  VkFormatProperties props{};
  device_.instance->get_format_properties(device_.physical_device, format, &props);
  if ((props.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) == 0) {
    log::warn("depth: format {} cannot be sampled on this GPU; no depth for effects",
              static_cast<int>(format));
    return false;
  }
  Copy made;
  made.format = format;
  made.extent = extent;
  const VkImageCreateInfo image_info{
      .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
      .pNext = nullptr,
      .flags = 0,
      .imageType = VK_IMAGE_TYPE_2D,
      .format = format,
      .extent = {extent.width, extent.height, 1},
      .mipLevels = 1,
      .arrayLayers = 1,
      .samples = VK_SAMPLE_COUNT_1_BIT,
      .tiling = VK_IMAGE_TILING_OPTIMAL,
      .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
      .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
      .queueFamilyIndexCount = 0,
      .pQueueFamilyIndices = nullptr,
      .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
  };
  VkResult result = vk.CreateImage(dev, &image_info, nullptr, &made.image);
  VkMemoryRequirements req{};
  if (result == VK_SUCCESS) vk.GetImageMemoryRequirements(dev, made.image, &req);
  std::optional<uint32_t> type;
  for (uint32_t i = 0; result == VK_SUCCESS && i < device_.memory_properties.memoryTypeCount; ++i) {
    if ((req.memoryTypeBits & (1u << i)) != 0 &&
        (device_.memory_properties.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0) {
      type = i;
      break;
    }
  }
  if (result == VK_SUCCESS && !type) result = VK_ERROR_OUT_OF_DEVICE_MEMORY;
  if (result == VK_SUCCESS) {
    const VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, req.size, *type};
    result = vk.AllocateMemory(dev, &alloc, nullptr, &made.memory);
  }
  if (result == VK_SUCCESS) result = vk.BindImageMemory(dev, made.image, made.memory, 0);
  if (result == VK_SUCCESS) {
    const VkImageViewCreateInfo view_info{
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .image = made.image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = format,
        .components = {},
        .subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1},
    };
    result = vk.CreateImageView(dev, &view_info, nullptr, &made.view);
  }

  // Put it in SHADER_READ once, so effects can sample it before the first copy.
  VkCommandPool pool = VK_NULL_HANDLE;
  VkCommandBuffer cmd = VK_NULL_HANDLE;
  VkFence fence = VK_NULL_HANDLE;
  if (result == VK_SUCCESS) {
    const VkCommandPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr,
                                            VK_COMMAND_POOL_CREATE_TRANSIENT_BIT, family};
    result = vk.CreateCommandPool(dev, &pool_info, nullptr, &pool);
  }
  if (result == VK_SUCCESS) {
    const VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, pool,
                                            VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
    result = vk.AllocateCommandBuffers(dev, &alloc, &cmd);
    if (result == VK_SUCCESS) result = device_.set_loader_data(dev, cmd);
  }
  if (result == VK_SUCCESS) {
    const VkFenceCreateInfo fence_info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, nullptr, 0};
    result = vk.CreateFence(dev, &fence_info, nullptr, &fence);
  }
  if (result == VK_SUCCESS) {
    const VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr,
                                         VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr};
    result = vk.BeginCommandBuffer(cmd, &begin);
  }
  if (result == VK_SUCCESS) {
    const VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                                       nullptr,
                                       0,
                                       VK_ACCESS_SHADER_READ_BIT,
                                       VK_IMAGE_LAYOUT_UNDEFINED,
                                       VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                       VK_QUEUE_FAMILY_IGNORED,
                                       VK_QUEUE_FAMILY_IGNORED,
                                       made.image,
                                       {all_aspects(format), 0, 1, 0, 1}};
    vk.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0,
                          nullptr, 0, nullptr, 1, &barrier);
    result = vk.EndCommandBuffer(cmd);
  }
  if (result == VK_SUCCESS) {
    const VkSubmitInfo submit{
        VK_STRUCTURE_TYPE_SUBMIT_INFO, nullptr, 0, nullptr, nullptr, 1, &cmd, 0, nullptr};
    result = vk.QueueSubmit(queue, 1, &submit, fence);
  }
  if (result == VK_SUCCESS) result = vk.WaitForFences(dev, 1, &fence, VK_TRUE, UINT64_MAX);
  if (fence != VK_NULL_HANDLE) vk.DestroyFence(dev, fence, nullptr);
  if (pool != VK_NULL_HANDLE) vk.DestroyCommandPool(dev, pool, nullptr);

  if (result != VK_SUCCESS) {
    log::error("depth: cannot make the depth copy ({}x{}): VkResult {}", extent.width, extent.height,
               static_cast<int>(result));
    destroy_copy(made);
    return false;
  }
  std::lock_guard lock(mutex_);
  // The game's command buffers recorded with the old copy may still run: keep it.
  if (copy_.image != VK_NULL_HANDLE) retired_.push_back(copy_);
  copy_ = made;
  ++generation_;
  log::info("depth: using the game's {}x{} depth buffer", extent.width, extent.height);
  return true;
}

void Tracker::destroy_copy(Copy& copy) {
  const DeviceDispatch& vk = device_.vk;
  if (copy.view != VK_NULL_HANDLE) vk.DestroyImageView(device_.device, copy.view, nullptr);
  if (copy.image != VK_NULL_HANDLE) vk.DestroyImage(device_.device, copy.image, nullptr);
  if (copy.memory != VK_NULL_HANDLE) vk.FreeMemory(device_.device, copy.memory, nullptr);
  copy = {};
}

// ---- hooks ---------------------------------------------------------------
namespace {

VKAPI_ATTR VkResult VKAPI_CALL CreateImage(VkDevice device, const VkImageCreateInfo* info,
                                           const VkAllocationCallbacks* allocator, VkImage* image) {
  DeviceData& data = device_of(device);
  if (data.depth == nullptr || info == nullptr) return data.vk.CreateImage(device, info, allocator, image);
  VkImageCreateInfo adjusted = *info;
  data.depth->adjust_image(adjusted);
  VkResult result = data.vk.CreateImage(device, &adjusted, allocator, image);
  if (result != VK_SUCCESS && adjusted.usage != info->usage) {
    // Never let our extra usage cost the game an image.
    result = data.vk.CreateImage(device, info, allocator, image);
    if (result == VK_SUCCESS) data.depth->image_created(*image, *info);
    return result;
  }
  if (result == VK_SUCCESS) data.depth->image_created(*image, adjusted);
  return result;
}

VKAPI_ATTR void VKAPI_CALL DestroyImage(VkDevice device, VkImage image,
                                        const VkAllocationCallbacks* allocator) {
  DeviceData& data = device_of(device);
  if (data.depth != nullptr && image != VK_NULL_HANDLE) data.depth->image_destroyed(image);
  data.vk.DestroyImage(device, image, allocator);
}

VKAPI_ATTR VkResult VKAPI_CALL CreateImageView(VkDevice device, const VkImageViewCreateInfo* info,
                                               const VkAllocationCallbacks* allocator, VkImageView* view) {
  DeviceData& data = device_of(device);
  const VkResult result = data.vk.CreateImageView(device, info, allocator, view);
  if (result == VK_SUCCESS && data.depth != nullptr) data.depth->view_created(*view, *info);
  return result;
}

VKAPI_ATTR void VKAPI_CALL DestroyImageView(VkDevice device, VkImageView view,
                                            const VkAllocationCallbacks* allocator) {
  DeviceData& data = device_of(device);
  if (data.depth != nullptr && view != VK_NULL_HANDLE) data.depth->view_destroyed(view);
  data.vk.DestroyImageView(device, view, allocator);
}

template <typename Attachment, typename Subpass>
void note_render_pass(Tracker* tracker, VkRenderPass pass, uint32_t attachment_count,
                      const Attachment* attachments, uint32_t subpass_count, const Subpass* subpasses) {
  if (tracker == nullptr) return;
  for (uint32_t s = 0; s < subpass_count; ++s) {
    const auto* ref = subpasses[s].pDepthStencilAttachment;
    if (ref == nullptr || ref->attachment == VK_ATTACHMENT_UNUSED || ref->attachment >= attachment_count)
      continue;
    const auto& a = attachments[ref->attachment];
    tracker->render_pass_created(pass, static_cast<int>(ref->attachment),
                                 a.loadOp == VK_ATTACHMENT_LOAD_OP_CLEAR, a.finalLayout);
    return;
  }
}

VKAPI_ATTR VkResult VKAPI_CALL CreateRenderPass(VkDevice device, const VkRenderPassCreateInfo* info,
                                                const VkAllocationCallbacks* allocator, VkRenderPass* pass) {
  DeviceData& data = device_of(device);
  const VkResult result = data.vk.CreateRenderPass(device, info, allocator, pass);
  if (result == VK_SUCCESS) {
    note_render_pass(data.depth.get(), *pass, info->attachmentCount, info->pAttachments, info->subpassCount,
                     info->pSubpasses);
  }
  return result;
}

template <PFN_vkCreateRenderPass2 DeviceDispatch::*Next>
VKAPI_ATTR VkResult VKAPI_CALL CreateRenderPass2(VkDevice device, const VkRenderPassCreateInfo2* info,
                                                 const VkAllocationCallbacks* allocator, VkRenderPass* pass) {
  DeviceData& data = device_of(device);
  const VkResult result = (data.vk.*Next)(device, info, allocator, pass);
  if (result == VK_SUCCESS) {
    note_render_pass(data.depth.get(), *pass, info->attachmentCount, info->pAttachments, info->subpassCount,
                     info->pSubpasses);
  }
  return result;
}

VKAPI_ATTR void VKAPI_CALL DestroyRenderPass(VkDevice device, VkRenderPass pass,
                                             const VkAllocationCallbacks* allocator) {
  DeviceData& data = device_of(device);
  if (data.depth != nullptr && pass != VK_NULL_HANDLE) data.depth->render_pass_destroyed(pass);
  data.vk.DestroyRenderPass(device, pass, allocator);
}

VKAPI_ATTR VkResult VKAPI_CALL CreateFramebuffer(VkDevice device, const VkFramebufferCreateInfo* info,
                                                 const VkAllocationCallbacks* allocator,
                                                 VkFramebuffer* framebuffer) {
  DeviceData& data = device_of(device);
  const VkResult result = data.vk.CreateFramebuffer(device, info, allocator, framebuffer);
  if (result == VK_SUCCESS && data.depth != nullptr &&
      (info->flags & VK_FRAMEBUFFER_CREATE_IMAGELESS_BIT) == 0) {
    data.depth->framebuffer_created(*framebuffer,
                                    {info->pAttachments, info->pAttachments + info->attachmentCount});
  }
  return result;
}

VKAPI_ATTR void VKAPI_CALL DestroyFramebuffer(VkDevice device, VkFramebuffer framebuffer,
                                              const VkAllocationCallbacks* allocator) {
  DeviceData& data = device_of(device);
  if (data.depth != nullptr && framebuffer != VK_NULL_HANDLE) data.depth->framebuffer_destroyed(framebuffer);
  data.vk.DestroyFramebuffer(device, framebuffer, allocator);
}

VKAPI_ATTR VkResult VKAPI_CALL BeginCommandBuffer(VkCommandBuffer cmd, const VkCommandBufferBeginInfo* info) {
  DeviceData& data = device_of(cmd);
  const VkResult result = data.vk.BeginCommandBuffer(cmd, info);
  if (result == VK_SUCCESS && data.depth != nullptr) data.depth->begin_commands(cmd);
  return result;
}

/// Imageless framebuffers name their views at begin time.
void begin_pass(DeviceData& data, VkCommandBuffer cmd, const VkRenderPassBeginInfo* info) {
  if (data.depth == nullptr || info == nullptr) return;
  const VkImageView* views = nullptr;
  uint32_t count = 0;
  for (auto* next = static_cast<const VkBaseInStructure*>(info->pNext); next != nullptr; next = next->pNext) {
    if (next->sType == VK_STRUCTURE_TYPE_RENDER_PASS_ATTACHMENT_BEGIN_INFO) {
      const auto* attachments = reinterpret_cast<const VkRenderPassAttachmentBeginInfo*>(next);
      views = attachments->pAttachments;
      count = attachments->attachmentCount;
    }
  }
  data.depth->begin_render_pass(cmd, info->renderPass, info->framebuffer, views, count);
}

VKAPI_ATTR void VKAPI_CALL CmdBeginRenderPass(VkCommandBuffer cmd, const VkRenderPassBeginInfo* info,
                                              VkSubpassContents contents) {
  DeviceData& data = device_of(cmd);
  data.vk.CmdBeginRenderPass(cmd, info, contents);
  begin_pass(data, cmd, info);
}

template <PFN_vkCmdBeginRenderPass2 DeviceDispatch::*Next>
VKAPI_ATTR void VKAPI_CALL CmdBeginRenderPass2(VkCommandBuffer cmd, const VkRenderPassBeginInfo* info,
                                               const VkSubpassBeginInfo* subpass) {
  DeviceData& data = device_of(cmd);
  (data.vk.*Next)(cmd, info, subpass);
  begin_pass(data, cmd, info);
}

VKAPI_ATTR void VKAPI_CALL CmdEndRenderPass(VkCommandBuffer cmd) {
  DeviceData& data = device_of(cmd);
  data.vk.CmdEndRenderPass(cmd);
  if (data.depth != nullptr) data.depth->end_pass(cmd);
}

template <PFN_vkCmdEndRenderPass2 DeviceDispatch::*Next>
VKAPI_ATTR void VKAPI_CALL CmdEndRenderPass2(VkCommandBuffer cmd, const VkSubpassEndInfo* info) {
  DeviceData& data = device_of(cmd);
  (data.vk.*Next)(cmd, info);
  if (data.depth != nullptr) data.depth->end_pass(cmd);
}

template <PFN_vkCmdBeginRendering DeviceDispatch::*Next>
VKAPI_ATTR void VKAPI_CALL CmdBeginRendering(VkCommandBuffer cmd, const VkRenderingInfo* info) {
  DeviceData& data = device_of(cmd);
  (data.vk.*Next)(cmd, info);
  if (data.depth == nullptr || info == nullptr) return;
  // A pass resumed from an earlier suspended one continues it; it is not new.
  const VkRenderingAttachmentInfo* depth = info->pDepthAttachment;
  if (depth == nullptr || depth->imageView == VK_NULL_HANDLE) {
    data.depth->begin_rendering(cmd, VK_NULL_HANDLE, false, VK_IMAGE_LAYOUT_UNDEFINED);
    return;
  }
  data.depth->begin_rendering(
      cmd, depth->imageView, depth->loadOp == VK_ATTACHMENT_LOAD_OP_CLEAR,
      (info->flags & VK_RENDERING_SUSPENDING_BIT) != 0 ? VK_IMAGE_LAYOUT_UNDEFINED : depth->imageLayout);
}

template <PFN_vkCmdEndRendering DeviceDispatch::*Next>
VKAPI_ATTR void VKAPI_CALL CmdEndRendering(VkCommandBuffer cmd) {
  DeviceData& data = device_of(cmd);
  (data.vk.*Next)(cmd);
  if (data.depth != nullptr) data.depth->end_pass(cmd);
}

VKAPI_ATTR void VKAPI_CALL CmdDraw(VkCommandBuffer cmd, uint32_t vertices, uint32_t instances,
                                   uint32_t first_vertex, uint32_t first_instance) {
  DeviceData& data = device_of(cmd);
  data.vk.CmdDraw(cmd, vertices, instances, first_vertex, first_instance);
  if (data.depth != nullptr) data.depth->draw(cmd);
}

VKAPI_ATTR void VKAPI_CALL CmdDrawIndexed(VkCommandBuffer cmd, uint32_t indices, uint32_t instances,
                                          uint32_t first_index, int32_t vertex_offset,
                                          uint32_t first_instance) {
  DeviceData& data = device_of(cmd);
  data.vk.CmdDrawIndexed(cmd, indices, instances, first_index, vertex_offset, first_instance);
  if (data.depth != nullptr) data.depth->draw(cmd);
}

template <PFN_vkCmdDrawIndirect DeviceDispatch::*Next>
VKAPI_ATTR void VKAPI_CALL CmdDrawIndirect(VkCommandBuffer cmd, VkBuffer buffer, VkDeviceSize offset,
                                           uint32_t count, uint32_t stride) {
  DeviceData& data = device_of(cmd);
  (data.vk.*Next)(cmd, buffer, offset, count, stride);
  if (data.depth != nullptr) data.depth->draw(cmd);
}

template <PFN_vkCmdDrawIndirectCount DeviceDispatch::*Next>
VKAPI_ATTR void VKAPI_CALL CmdDrawIndirectCount(VkCommandBuffer cmd, VkBuffer buffer, VkDeviceSize offset,
                                                VkBuffer count_buffer, VkDeviceSize count_offset,
                                                uint32_t max_count, uint32_t stride) {
  DeviceData& data = device_of(cmd);
  (data.vk.*Next)(cmd, buffer, offset, count_buffer, count_offset, max_count, stride);
  if (data.depth != nullptr) data.depth->draw(cmd);
}

VKAPI_ATTR void VKAPI_CALL CmdClearDepthStencilImage(VkCommandBuffer cmd, VkImage image, VkImageLayout layout,
                                                     const VkClearDepthStencilValue* value, uint32_t count,
                                                     const VkImageSubresourceRange* ranges) {
  DeviceData& data = device_of(cmd);
  data.vk.CmdClearDepthStencilImage(cmd, image, layout, value, count, ranges);
  if (data.depth != nullptr) data.depth->clear_image(image);
}

template <typename Fn>
PFN_vkVoidFunction as_void(Fn fn) {
  return reinterpret_cast<PFN_vkVoidFunction>(fn);
}

}  // namespace

PFN_vkVoidFunction hook(std::string_view name) {
  using D = DeviceDispatch;
  if (name == "vkCreateImage") return as_void(&CreateImage);
  if (name == "vkDestroyImage") return as_void(&DestroyImage);
  if (name == "vkCreateImageView") return as_void(&CreateImageView);
  if (name == "vkDestroyImageView") return as_void(&DestroyImageView);
  if (name == "vkCreateRenderPass") return as_void(&CreateRenderPass);
  if (name == "vkCreateRenderPass2") return as_void(&CreateRenderPass2<&D::CreateRenderPass2>);
  if (name == "vkCreateRenderPass2KHR") return as_void(&CreateRenderPass2<&D::CreateRenderPass2KHR>);
  if (name == "vkDestroyRenderPass") return as_void(&DestroyRenderPass);
  if (name == "vkCreateFramebuffer") return as_void(&CreateFramebuffer);
  if (name == "vkDestroyFramebuffer") return as_void(&DestroyFramebuffer);
  if (name == "vkBeginCommandBuffer") return as_void(&BeginCommandBuffer);
  if (name == "vkCmdBeginRenderPass") return as_void(&CmdBeginRenderPass);
  if (name == "vkCmdBeginRenderPass2") return as_void(&CmdBeginRenderPass2<&D::CmdBeginRenderPass2>);
  if (name == "vkCmdBeginRenderPass2KHR") return as_void(&CmdBeginRenderPass2<&D::CmdBeginRenderPass2KHR>);
  if (name == "vkCmdEndRenderPass") return as_void(&CmdEndRenderPass);
  if (name == "vkCmdEndRenderPass2") return as_void(&CmdEndRenderPass2<&D::CmdEndRenderPass2>);
  if (name == "vkCmdEndRenderPass2KHR") return as_void(&CmdEndRenderPass2<&D::CmdEndRenderPass2KHR>);
  if (name == "vkCmdBeginRendering") return as_void(&CmdBeginRendering<&D::CmdBeginRendering>);
  if (name == "vkCmdBeginRenderingKHR") return as_void(&CmdBeginRendering<&D::CmdBeginRenderingKHR>);
  if (name == "vkCmdEndRendering") return as_void(&CmdEndRendering<&D::CmdEndRendering>);
  if (name == "vkCmdEndRenderingKHR") return as_void(&CmdEndRendering<&D::CmdEndRenderingKHR>);
  if (name == "vkCmdDraw") return as_void(&CmdDraw);
  if (name == "vkCmdDrawIndexed") return as_void(&CmdDrawIndexed);
  if (name == "vkCmdDrawIndirect") return as_void(&CmdDrawIndirect<&D::CmdDrawIndirect>);
  if (name == "vkCmdDrawIndexedIndirect") return as_void(&CmdDrawIndirect<&D::CmdDrawIndexedIndirect>);
  if (name == "vkCmdDrawIndirectCount") return as_void(&CmdDrawIndirectCount<&D::CmdDrawIndirectCount>);
  if (name == "vkCmdDrawIndirectCountKHR") return as_void(&CmdDrawIndirectCount<&D::CmdDrawIndirectCountKHR>);
  if (name == "vkCmdDrawIndexedIndirectCount") {
    return as_void(&CmdDrawIndirectCount<&D::CmdDrawIndexedIndirectCount>);
  }
  if (name == "vkCmdDrawIndexedIndirectCountKHR") {
    return as_void(&CmdDrawIndirectCount<&D::CmdDrawIndexedIndirectCountKHR>);
  }
  if (name == "vkCmdClearDepthStencilImage") return as_void(&CmdClearDepthStencilImage);
  return nullptr;
}

}  // namespace pupshade::depth
