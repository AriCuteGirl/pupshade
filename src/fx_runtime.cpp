#include "fx_runtime.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <unordered_set>

#include "dispatch.hpp"
#include "log.hpp"

// stb_image (public domain / MIT, vendored) decodes texture files that
// effects name with a `source` annotation. Only the formats shader packs use,
// and a size cap so a broken file cannot ask for gigabytes.
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_BMP
#define STBI_ONLY_TGA
#define STBI_NO_STDIO_WARNINGS
#define STBI_MAX_DIMENSIONS 16384
#include "stb_image.h"

namespace pupshade::fx {
namespace {

constexpr VkImageSubresourceRange kColorRange{VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0, 1};
constexpr VkPipelineStageFlags kShaderStages =
    VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;

bool ok(VkResult result, const char* what, std::string& error) {
  if (result == VK_SUCCESS) return true;
  error = std::format("{} failed (VkResult {})", what, static_cast<int>(result));
  return false;
}

VkImageMemoryBarrier barrier(VkImage image, VkImageLayout from, VkImageLayout to, VkAccessFlags src,
                             VkAccessFlags dst, VkImageSubresourceRange range = kColorRange) {
  return {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
          nullptr,
          src,
          dst,
          from,
          to,
          VK_QUEUE_FAMILY_IGNORED,
          VK_QUEUE_FAMILY_IGNORED,
          image,
          range};
}

struct FormatPair {
  VkFormat unorm;
  VkFormat srgb;
};

FormatPair texture_format(reshadefx::texture_format format) {
  using F = reshadefx::texture_format;
  switch (format) {
    case F::r8:
      return {VK_FORMAT_R8_UNORM, VK_FORMAT_UNDEFINED};
    case F::r16:
      return {VK_FORMAT_R16_UNORM, VK_FORMAT_UNDEFINED};
    case F::r16f:
      return {VK_FORMAT_R16_SFLOAT, VK_FORMAT_UNDEFINED};
    case F::r32f:
      return {VK_FORMAT_R32_SFLOAT, VK_FORMAT_UNDEFINED};
    case F::r32u:
      return {VK_FORMAT_R32_UINT, VK_FORMAT_UNDEFINED};
    case F::r32i:
      return {VK_FORMAT_R32_SINT, VK_FORMAT_UNDEFINED};
    case F::rg8:
      return {VK_FORMAT_R8G8_UNORM, VK_FORMAT_UNDEFINED};
    case F::rg16:
      return {VK_FORMAT_R16G16_UNORM, VK_FORMAT_UNDEFINED};
    case F::rg16f:
      return {VK_FORMAT_R16G16_SFLOAT, VK_FORMAT_UNDEFINED};
    case F::rg32f:
      return {VK_FORMAT_R32G32_SFLOAT, VK_FORMAT_UNDEFINED};
    case F::rgba8:
      return {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_SRGB};
    case F::rgba16:
      return {VK_FORMAT_R16G16B16A16_UNORM, VK_FORMAT_UNDEFINED};
    case F::rgba16f:
      return {VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_UNDEFINED};
    case F::rgba32f:
      return {VK_FORMAT_R32G32B32A32_SFLOAT, VK_FORMAT_UNDEFINED};
    case F::rgba32u:
      return {VK_FORMAT_R32G32B32A32_UINT, VK_FORMAT_UNDEFINED};
    case F::rgba32i:
      return {VK_FORMAT_R32G32B32A32_SINT, VK_FORMAT_UNDEFINED};
    case F::rgb10a2:
      return {VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_FORMAT_UNDEFINED};
    case F::rg11b10f:
      return {VK_FORMAT_B10G11R11_UFLOAT_PACK32, VK_FORMAT_UNDEFINED};
    default:
      return {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_SRGB};
  }
}

VkFilter filter_bit(reshadefx::filter_mode mode, unsigned shift) {
  return (static_cast<unsigned>(mode) >> shift) & 1u ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
}

VkSamplerAddressMode address_mode(reshadefx::texture_address_mode mode) {
  switch (mode) {
    case reshadefx::texture_address_mode::wrap:
      return VK_SAMPLER_ADDRESS_MODE_REPEAT;
    case reshadefx::texture_address_mode::mirror:
      return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
    case reshadefx::texture_address_mode::border:
      return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    default:
      return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  }
}

VkBlendFactor blend_factor(reshadefx::blend_factor factor) {
  using B = reshadefx::blend_factor;
  switch (factor) {
    case B::zero:
      return VK_BLEND_FACTOR_ZERO;
    case B::one:
      return VK_BLEND_FACTOR_ONE;
    case B::source_color:
      return VK_BLEND_FACTOR_SRC_COLOR;
    case B::one_minus_source_color:
      return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
    case B::dest_color:
      return VK_BLEND_FACTOR_DST_COLOR;
    case B::one_minus_dest_color:
      return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
    case B::source_alpha:
      return VK_BLEND_FACTOR_SRC_ALPHA;
    case B::one_minus_source_alpha:
      return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    case B::dest_alpha:
      return VK_BLEND_FACTOR_DST_ALPHA;
    case B::one_minus_dest_alpha:
      return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
    default:
      return VK_BLEND_FACTOR_ONE;
  }
}

VkBlendOp blend_op(reshadefx::blend_op op) {
  using O = reshadefx::blend_op;
  switch (op) {
    case O::subtract:
      return VK_BLEND_OP_SUBTRACT;
    case O::reverse_subtract:
      return VK_BLEND_OP_REVERSE_SUBTRACT;
    case O::min:
      return VK_BLEND_OP_MIN;
    case O::max:
      return VK_BLEND_OP_MAX;
    default:
      return VK_BLEND_OP_ADD;
  }
}

VkPrimitiveTopology topology(reshadefx::primitive_topology value) {
  using P = reshadefx::primitive_topology;
  switch (value) {
    case P::point_list:
      return VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
    case P::line_list:
      return VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
    case P::line_strip:
      return VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;
    case P::triangle_strip:
      return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
    default:
      return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  }
}

/// Finds a texture file the way ReShade does: next to the effect, then in each texture dir.
std::optional<std::filesystem::path> find_texture_file(const std::string& name,
                                                       const std::filesystem::path& effect_path,
                                                       const std::vector<std::filesystem::path>& dirs) {
  std::error_code ec;
  const std::filesystem::path relative(name);
  if (relative.is_absolute() || relative.lexically_normal().string().starts_with("..")) {
    return std::nullopt;  // only files inside the shader folders, never elsewhere on disk
  }
  std::vector<std::filesystem::path> candidates{effect_path.parent_path() / relative};
  for (const auto& dir : dirs) candidates.push_back(dir / relative);
  for (const auto& path : candidates) {
    if (std::filesystem::is_regular_file(path, ec)) return path;
  }
  return std::nullopt;
}

}  // namespace

VkFormat unorm_format_of(VkFormat format) {
  switch (format) {
    case VK_FORMAT_B8G8R8A8_SRGB:
      return VK_FORMAT_B8G8R8A8_UNORM;
    case VK_FORMAT_R8G8B8A8_SRGB:
      return VK_FORMAT_R8G8B8A8_UNORM;
    case VK_FORMAT_A8B8G8R8_SRGB_PACK32:
      return VK_FORMAT_A8B8G8R8_UNORM_PACK32;
    default:
      return format;
  }
}

VkFormat srgb_format_of(VkFormat format) {
  switch (unorm_format_of(format)) {
    case VK_FORMAT_B8G8R8A8_UNORM:
      return VK_FORMAT_B8G8R8A8_SRGB;
    case VK_FORMAT_R8G8B8A8_UNORM:
      return VK_FORMAT_R8G8B8A8_SRGB;
    case VK_FORMAT_A8B8G8R8_UNORM_PACK32:
      return VK_FORMAT_A8B8G8R8_SRGB_PACK32;
    default:
      return VK_FORMAT_UNDEFINED;
  }
}

// ---------------------------------------------------------------------------
// FxEffect

struct FxEffect::Texture {
  std::string unique_name;
  VkImage image = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  VkImageView view = VK_NULL_HANDLE;  // all mips, sampled
  VkImageView srgb_view = VK_NULL_HANDLE;
  VkImageView target_view = VK_NULL_HANDLE;  // mip 0, render target
  VkImageView target_srgb_view = VK_NULL_HANDLE;
  VkFormat format = VK_FORMAT_UNDEFINED;
  VkFormat srgb_format = VK_FORMAT_UNDEFINED;
  VkExtent2D extent{};
  uint32_t levels = 1;
  bool can_blit_mips = false;
  bool external = false;  // the chain's back buffer or the blank texture
  // Pixels from a `source` file, uploaded on the first frame.
  VkBuffer staging = VK_NULL_HANDLE;
  VkDeviceMemory staging_memory = VK_NULL_HANDLE;
};

struct FxEffect::Pass {
  VkRenderPass render_pass = VK_NULL_HANDLE;
  VkFramebuffer framebuffer = VK_NULL_HANDLE;
  VkPipelineLayout layout = VK_NULL_HANDLE;
  VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
  VkDescriptorSet set = VK_NULL_HANDLE;
  VkPipeline pipeline = VK_NULL_HANDLE;
  VkExtent2D extent{};
  uint32_t vertex_count = 3;
  bool to_back_buffer = false;
  bool clear = false;
  uint32_t attachment_count = 0;
  std::vector<const Texture*> mip_targets;  // targets whose mips are rebuilt afterwards
};

struct FxEffect::Technique {
  std::vector<Pass> passes;
};

FxEffect::FxEffect(DeviceData& device, const CompiledEffect& compiled, const ChainImages& chain)
    : device_(device),
      chain_(chain),
      path_(compiled.path),
      module_(compiled.module),
      uniforms_(compiled.module),
      uses_depth_(compiled.uses_depth),
      warnings_(compiled.warnings) {}

std::optional<uint32_t> FxEffect::memory_type(uint32_t allowed, VkMemoryPropertyFlags wanted) const {
  const auto& props = device_.memory_properties;
  for (uint32_t i = 0; i < props.memoryTypeCount; ++i) {
    if ((allowed & (1u << i)) && (props.memoryTypes[i].propertyFlags & wanted) == wanted) return i;
  }
  return std::nullopt;
}

std::unique_ptr<FxEffect> FxEffect::create(DeviceData& device, const CompiledEffect& compiled,
                                           const ChainImages& chain,
                                           const std::vector<std::filesystem::path>& texture_dirs,
                                           std::string& error) {
  std::unique_ptr<FxEffect> effect(new FxEffect(device, compiled, chain));
  for (const reshadefx::technique& t : compiled.module.techniques) {
    for (const reshadefx::pass& p : t.passes) {
      if (!p.cs_entry_point.empty()) {
        error = "compute passes are not supported yet (technique " + t.name + ")";
        return nullptr;
      }
    }
    TechniqueInfo info;
    info.name = t.name;
    info.label = annotation_string(t.annotations, "ui_label");
    if (info.label.empty()) info.label = t.name;
    info.tooltip = annotation_string(t.annotations, "ui_tooltip");
    info.enabled_by_default = annotation_float(t.annotations, "enabled", 0.0f) != 0.0f;
    info.hidden = annotation_float(t.annotations, "hidden", 0.0f) != 0.0f;
    effect->technique_infos_.push_back(std::move(info));
  }
  if (!effect->create_textures(texture_dirs, error) || !effect->create_samplers(error) ||
      !effect->create_uniform_buffer(error) || !effect->create_passes(compiled, error)) {
    return nullptr;
  }
  return effect;
}

bool FxEffect::create_textures(const std::vector<std::filesystem::path>& texture_dirs, std::string& error) {
  const DeviceDispatch& vk = device_.vk;
  const VkDevice dev = device_.device;
  for (const reshadefx::texture& info : module_.textures) {
    auto texture = std::make_unique<Texture>();
    texture->unique_name = info.unique_name;
    if (info.semantic == "COLOR" || info.semantic == "SV_TARGET") {
      texture->external = true;
      texture->view = chain_.color_view;
      texture->srgb_view =
          chain_.color_srgb_view != VK_NULL_HANDLE ? chain_.color_srgb_view : chain_.color_view;
      texture->format = chain_.format;
      texture->extent = chain_.extent;
      textures_.push_back(std::move(texture));
      continue;
    }
    if (!info.semantic.empty()) {
      // DEPTH is the game's depth (zero until one is found); anything unknown reads as zero.
      texture->external = true;
      if (info.semantic == "DEPTH") {
        texture->view = texture->srgb_view = chain_.depth_view;
        texture->format = VK_FORMAT_R32_SFLOAT;
        texture->extent = chain_.extent;
      } else {
        warnings_ += "texture semantic " + info.semantic + " is not supported\n";
        texture->view = texture->srgb_view = chain_.blank_view;
      }
      textures_.push_back(std::move(texture));
      continue;
    }
    if (info.type != reshadefx::texture_type::texture_2d) {
      error = "texture " + info.name + ": only 2D textures are supported";
      return false;
    }
    const FormatPair formats = texture_format(info.format);
    texture->format = formats.unorm;
    texture->srgb_format = formats.srgb;
    texture->extent = {std::max(1u, info.width), std::max(1u, info.height)};
    texture->levels = std::max<uint32_t>(1, info.levels);

    VkFormatProperties props{};
    device_.instance->get_format_properties(device_.physical_device, texture->format, &props);
    const VkFormatFeatureFlags features = props.optimalTilingFeatures;
    if (!(features & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) ||
        (info.render_target && !(features & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT))) {
      error = "texture " + info.name + ": the GPU does not support its format";
      return false;
    }
    texture->can_blit_mips = (features & VK_FORMAT_FEATURE_BLIT_SRC_BIT) &&
                             (features & VK_FORMAT_FEATURE_BLIT_DST_BIT) &&
                             (features & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT);
    if (texture->levels > 1 && !texture->can_blit_mips) {
      warnings_ += "texture " + info.name + ": mipmaps cannot be generated for its format\n";
    }

    VkImageUsageFlags usage =
        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (info.render_target) usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    const bool mutable_format = texture->srgb_format != VK_FORMAT_UNDEFINED;
    const VkImageCreateInfo image_info{
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .pNext = nullptr,
        .flags =
            mutable_format ? VkImageCreateFlags{VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT} : VkImageCreateFlags{0},
        .imageType = VK_IMAGE_TYPE_2D,
        .format = texture->format,
        .extent = {texture->extent.width, texture->extent.height, 1},
        .mipLevels = texture->levels,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = usage,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .queueFamilyIndexCount = 0,
        .pQueueFamilyIndices = nullptr,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    if (!ok(vk.CreateImage(dev, &image_info, nullptr, &texture->image), "create texture", error))
      return false;
    VkMemoryRequirements req{};
    vk.GetImageMemoryRequirements(dev, texture->image, &req);
    auto type = memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (!type) type = memory_type(req.memoryTypeBits, 0);
    if (!type) {
      error = "no memory type for texture " + info.name;
      return false;
    }
    const VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, req.size, *type};
    if (!ok(vk.AllocateMemory(dev, &alloc, nullptr, &texture->memory), "allocate texture memory", error) ||
        !ok(vk.BindImageMemory(dev, texture->image, texture->memory, 0), "bind texture memory", error)) {
      return false;
    }
    auto make_view = [&](VkFormat format, uint32_t levels, VkImageView& view) {
      const VkImageViewCreateInfo view_info{
          .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
          .pNext = nullptr,
          .flags = 0,
          .image = texture->image,
          .viewType = VK_IMAGE_VIEW_TYPE_2D,
          .format = format,
          .components = {},
          .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, 1},
      };
      return ok(vk.CreateImageView(dev, &view_info, nullptr, &view), "create texture view", error);
    };
    if (!make_view(texture->format, texture->levels, texture->view)) return false;
    if (mutable_format && !make_view(texture->srgb_format, texture->levels, texture->srgb_view)) return false;
    if (!mutable_format) texture->srgb_view = texture->view;
    if (info.render_target) {
      if (!make_view(texture->format, 1, texture->target_view)) return false;
      if (mutable_format && !make_view(texture->srgb_format, 1, texture->target_srgb_view)) return false;
      if (!mutable_format) texture->target_srgb_view = texture->target_view;
    }

    const std::string source = annotation_string(info.annotations, "source");
    if (!source.empty()) {
      const auto file = find_texture_file(source, path_, texture_dirs);
      // Without its file the effect would draw garbage (a LUT turns the screen black): refuse it.
      if (!file) {
        error = "texture file " + source + " not found";
        textures_.push_back(std::move(texture));
        return false;
      }
      {
        int width = 0, height = 0, channels = 0;
        stbi_uc* pixels = stbi_load(file->c_str(), &width, &height, &channels, 4);
        if (pixels == nullptr) {
          error = "texture file " + source + ": " + stbi_failure_reason();
          textures_.push_back(std::move(texture));
          return false;
        }
        {
          const uint32_t texel_size = info.format == reshadefx::texture_format::r8      ? 1
                                      : info.format == reshadefx::texture_format::rg8   ? 2
                                      : info.format == reshadefx::texture_format::rgba8 ? 4
                                                                                        : 0;
          if (texel_size == 0) {
            stbi_image_free(pixels);
            error = "texture file " + source + ": only R8, RG8 and RGBA8 textures can load files";
            textures_.push_back(std::move(texture));
            return false;
          }
          {
            if (static_cast<uint32_t>(width) != texture->extent.width ||
                static_cast<uint32_t>(height) != texture->extent.height) {
              warnings_ += std::format("texture file {} is {}x{}, the effect asks for {}x{}: resized\n",
                                       source, width, height, texture->extent.width, texture->extent.height);
            }
            const VkDeviceSize size =
                static_cast<VkDeviceSize>(texture->extent.width) * texture->extent.height * texel_size;
            const VkBufferCreateInfo buffer_info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                                                 nullptr,
                                                 0,
                                                 size,
                                                 VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                                 VK_SHARING_MODE_EXCLUSIVE,
                                                 0,
                                                 nullptr};
            bool uploaded =
                ok(vk.CreateBuffer(dev, &buffer_info, nullptr, &texture->staging), "create staging", error);
            VkMemoryRequirements buffer_req{};
            std::optional<uint32_t> host_type;
            if (uploaded) {
              vk.GetBufferMemoryRequirements(dev, texture->staging, &buffer_req);
              host_type = memory_type(buffer_req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                                     VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
              if (!host_type) {
                error = "no host-visible memory for texture uploads";
                uploaded = false;
              }
            }
            void* mapped = nullptr;
            if (uploaded) {
              const VkMemoryAllocateInfo staging_alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr,
                                                       buffer_req.size, *host_type};
              uploaded =
                  ok(vk.AllocateMemory(dev, &staging_alloc, nullptr, &texture->staging_memory),
                     "allocate staging", error) &&
                  ok(vk.BindBufferMemory(dev, texture->staging, texture->staging_memory, 0), "bind staging",
                     error) &&
                  ok(vk.MapMemory(dev, texture->staging_memory, 0, size, 0, &mapped), "map staging", error);
            }
            if (uploaded) {
              // Nearest-neighbour resample into the declared size, keeping the channels the format has.
              auto* out = static_cast<uint8_t*>(mapped);
              for (uint32_t y = 0; y < texture->extent.height; ++y) {
                const uint32_t sy = y * static_cast<uint32_t>(height) / texture->extent.height;
                for (uint32_t x = 0; x < texture->extent.width; ++x) {
                  const uint32_t sx = x * static_cast<uint32_t>(width) / texture->extent.width;
                  std::memcpy(out + (static_cast<size_t>(y) * texture->extent.width + x) * texel_size,
                              pixels + (static_cast<size_t>(sy) * width + sx) * 4, texel_size);
                }
              }
              vk.UnmapMemory(dev, texture->staging_memory);
            }
            stbi_image_free(pixels);
            if (!uploaded) {
              textures_.push_back(std::move(texture));  // so the destructor frees what was made
              return false;
            }
          }
        }
      }
    }
    textures_.push_back(std::move(texture));
  }
  return true;
}

bool FxEffect::create_samplers(std::string& error) {
  for (const reshadefx::sampler& info : module_.samplers) {
    const VkSamplerCreateInfo sampler_info{
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .magFilter = filter_bit(info.filter, 2),
        .minFilter = filter_bit(info.filter, 4),
        .mipmapMode = (static_cast<unsigned>(info.filter) & 1u) ? VK_SAMPLER_MIPMAP_MODE_LINEAR
                                                                : VK_SAMPLER_MIPMAP_MODE_NEAREST,
        .addressModeU = address_mode(info.address_u),
        .addressModeV = address_mode(info.address_v),
        .addressModeW = address_mode(info.address_w),
        .mipLodBias = std::clamp(info.lod_bias, -15.0f, 15.0f),
        .anisotropyEnable = VK_FALSE,
        .maxAnisotropy = 1.0f,
        .compareEnable = VK_FALSE,
        .compareOp = VK_COMPARE_OP_ALWAYS,
        .minLod = std::max(0.0f, info.min_lod),
        .maxLod = std::max(std::max(0.0f, info.min_lod), std::min(info.max_lod, VK_LOD_CLAMP_NONE)),
        .borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK,
        .unnormalizedCoordinates = VK_FALSE,
    };
    VkSampler sampler = VK_NULL_HANDLE;
    if (!ok(device_.vk.CreateSampler(device_.device, &sampler_info, nullptr, &sampler), "create sampler",
            error)) {
      return false;
    }
    samplers_.push_back(sampler);
  }
  return true;
}

bool FxEffect::create_uniform_buffer(std::string& error) {
  const DeviceDispatch& vk = device_.vk;
  const VkDevice dev = device_.device;
  uniform_size_ = std::max<VkDeviceSize>(16, uniforms_.data().size());
  if (uniform_size_ > 65536) {  // vkCmdUpdateBuffer's limit
    error = "uniform block is larger than 64 KiB";
    return false;
  }
  const VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                                nullptr,
                                0,
                                uniform_size_,
                                VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                VK_SHARING_MODE_EXCLUSIVE,
                                0,
                                nullptr};
  if (!ok(vk.CreateBuffer(dev, &info, nullptr, &uniform_buffer_), "create uniform buffer", error))
    return false;
  VkMemoryRequirements req{};
  vk.GetBufferMemoryRequirements(dev, uniform_buffer_, &req);
  auto type = memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  if (!type) type = memory_type(req.memoryTypeBits, 0);
  if (!type) {
    error = "no memory type for the uniform buffer";
    return false;
  }
  const VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, req.size, *type};
  if (!ok(vk.AllocateMemory(dev, &alloc, nullptr, &uniform_memory_), "allocate uniform memory", error) ||
      !ok(vk.BindBufferMemory(dev, uniform_buffer_, uniform_memory_, 0), "bind uniform memory", error)) {
    return false;
  }

  const VkDescriptorSetLayoutBinding binding{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
                                             VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                                             nullptr};
  const VkDescriptorSetLayoutCreateInfo layout_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                                    nullptr, 0, 1, &binding};
  if (!ok(vk.CreateDescriptorSetLayout(dev, &layout_info, nullptr, &uniform_layout_), "create uniform layout",
          error)) {
    return false;
  }

  // One pool for the uniform set and one sampler set per pass.
  uint32_t pass_count = 0;
  uint32_t sampler_count = 0;
  for (const reshadefx::technique& t : module_.techniques) {
    for (const reshadefx::pass& p : t.passes) {
      ++pass_count;
      sampler_count += static_cast<uint32_t>(p.texture_bindings.size());
    }
  }
  const VkDescriptorPoolSize sizes[] = {
      {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1},
      {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, std::max(1u, sampler_count)},
  };
  const VkDescriptorPoolCreateInfo pool_info{
      VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, pass_count + 1, 2, sizes};
  if (!ok(vk.CreateDescriptorPool(dev, &pool_info, nullptr, &descriptor_pool_), "create descriptor pool",
          error)) {
    return false;
  }
  const VkDescriptorSetAllocateInfo set_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr,
                                             descriptor_pool_, 1, &uniform_layout_};
  if (!ok(vk.AllocateDescriptorSets(dev, &set_info, &uniform_set_), "allocate uniform set", error))
    return false;
  const VkDescriptorBufferInfo buffer{uniform_buffer_, 0, uniform_size_};
  const VkWriteDescriptorSet write{
      VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, uniform_set_, 0,      0, 1,
      VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,      nullptr, &buffer,      nullptr};
  vk.UpdateDescriptorSets(dev, 1, &write, 0, nullptr);
  return true;
}

const FxEffect::Texture* FxEffect::texture_named(const std::string& unique_name) const {
  for (const auto& texture : textures_) {
    if (texture->unique_name == unique_name) return texture.get();
  }
  return nullptr;
}

bool FxEffect::create_passes(const CompiledEffect& compiled, std::string& error) {
  for (const reshadefx::technique& t : module_.techniques) {
    auto technique = std::make_unique<Technique>();
    technique->passes.resize(t.passes.size());
    techniques_.push_back(std::move(technique));
    for (size_t i = 0; i < t.passes.size(); ++i) {
      if (!create_pass(compiled, t.passes[i], techniques_.back()->passes[i], error)) {
        error = "technique " + t.name + ", pass " + std::to_string(i) + ": " + error;
        return false;
      }
    }
  }
  return true;
}

bool FxEffect::create_pass(const CompiledEffect& compiled, const reshadefx::pass& info, Pass& pass,
                           std::string& error) {
  const DeviceDispatch& vk = device_.vk;
  const VkDevice dev = device_.device;
  if (info.stencil_enable)
    warnings_ += "stencil is not supported yet; pass " + info.name + " draws without it\n";

  // Targets: the named textures, or the chain's back buffer.
  std::vector<VkImageView> views;
  std::vector<VkFormat> formats;
  for (uint32_t i = 0; i < 8 && !info.render_target_names[i].empty(); ++i) {
    const Texture* target = texture_named(info.render_target_names[i]);
    if (target == nullptr || target->external || target->target_view == VK_NULL_HANDLE) {
      error = "render target " + info.render_target_names[i] + " cannot be drawn into";
      return false;
    }
    const bool srgb = info.srgb_write_enable && target->srgb_format != VK_FORMAT_UNDEFINED;
    views.push_back(srgb ? target->target_srgb_view : target->target_view);
    formats.push_back(srgb ? target->srgb_format : target->format);
    if (pass.extent.width == 0) pass.extent = target->extent;
    if (target->levels > 1 && info.generate_mipmaps && target->can_blit_mips)
      pass.mip_targets.push_back(target);
  }
  if (views.empty()) {
    pass.to_back_buffer = true;
    const bool srgb = info.srgb_write_enable && chain_.srgb_format != VK_FORMAT_UNDEFINED;
    views.push_back(srgb ? chain_.back_srgb_view : chain_.back_view);
    formats.push_back(srgb ? chain_.srgb_format : chain_.format);
    pass.extent = chain_.extent;
  }
  if (info.viewport_width != 0 && info.viewport_height != 0) {
    pass.extent = {std::min(info.viewport_width, pass.extent.width),
                   std::min(info.viewport_height, pass.extent.height)};
  }
  pass.attachment_count = static_cast<uint32_t>(views.size());
  pass.clear = info.clear_render_targets;
  pass.vertex_count = info.num_vertices;

  // Render pass: images rest in SHADER_READ_ONLY_OPTIMAL before and after.
  std::vector<VkAttachmentDescription> attachments;
  std::vector<VkAttachmentReference> refs;
  for (uint32_t i = 0; i < views.size(); ++i) {
    attachments.push_back({0, formats[i], VK_SAMPLE_COUNT_1_BIT,
                           pass.clear ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD,
                           VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                           VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                           VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL});
    refs.push_back({i, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL});
  }
  const VkSubpassDescription subpass{0,
                                     VK_PIPELINE_BIND_POINT_GRAPHICS,
                                     0,
                                     nullptr,
                                     static_cast<uint32_t>(refs.size()),
                                     refs.data(),
                                     nullptr,
                                     nullptr,
                                     0,
                                     nullptr};
  const VkSubpassDependency dependencies[] = {
      {VK_SUBPASS_EXTERNAL, 0,
       VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | kShaderStages | VK_PIPELINE_STAGE_TRANSFER_BIT,
       VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | kShaderStages,
       VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
       VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
           VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_UNIFORM_READ_BIT,
       0},
      {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
       kShaderStages | VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
       VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
       VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
           VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
       0},
  };
  const VkRenderPassCreateInfo render_pass_info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
                                                nullptr,
                                                0,
                                                static_cast<uint32_t>(attachments.size()),
                                                attachments.data(),
                                                1,
                                                &subpass,
                                                2,
                                                dependencies};
  if (!ok(vk.CreateRenderPass(dev, &render_pass_info, nullptr, &pass.render_pass), "create render pass",
          error)) {
    return false;
  }
  // The framebuffer is the size of the first target; the viewport may be smaller.
  const VkExtent2D fb_extent =
      pass.to_back_buffer ? chain_.extent : texture_named(info.render_target_names[0])->extent;
  for (uint32_t i = 1; i < views.size(); ++i) {
    const VkExtent2D other = texture_named(info.render_target_names[i])->extent;
    if (other.width != fb_extent.width || other.height != fb_extent.height) {
      error = "render targets of one pass must be the same size";
      return false;
    }
  }
  const VkFramebufferCreateInfo fb_info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
                                        nullptr,
                                        0,
                                        pass.render_pass,
                                        static_cast<uint32_t>(views.size()),
                                        views.data(),
                                        fb_extent.width,
                                        fb_extent.height,
                                        1};
  if (!ok(vk.CreateFramebuffer(dev, &fb_info, nullptr, &pass.framebuffer), "create framebuffer", error))
    return false;

  // Set 1: the textures this pass samples, at the bindings the compiler chose.
  std::vector<VkDescriptorSetLayoutBinding> bindings;
  std::vector<VkDescriptorImageInfo> images;
  std::unordered_set<uint32_t> used_bindings;
  for (const reshadefx::texture_binding& b : info.texture_bindings) {
    if (!used_bindings.insert(b.entry_point_binding).second) continue;
    if (b.index >= module_.samplers.size()) {
      error = "sampler binding out of range";
      return false;
    }
    const reshadefx::sampler& sampler = module_.samplers[b.index];
    const Texture* texture = texture_named(sampler.texture_name);
    if (texture == nullptr) {
      error = "sampler " + sampler.name + " names an unknown texture";
      return false;
    }
    for (const VkImageView& target : views) {
      if (target == texture->target_view || target == texture->target_srgb_view) {
        error = "pass samples the texture it draws into";
        return false;
      }
    }
    bindings.push_back({b.entry_point_binding, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
                        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr});
    images.push_back({samplers_[b.index], b.srgb ? texture->srgb_view : texture->view,
                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL});
  }
  const VkDescriptorSetLayoutCreateInfo set_layout_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                                        nullptr, 0, static_cast<uint32_t>(bindings.size()),
                                                        bindings.data()};
  if (!ok(vk.CreateDescriptorSetLayout(dev, &set_layout_info, nullptr, &pass.set_layout), "create set layout",
          error)) {
    return false;
  }
  const VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr,
                                          descriptor_pool_, 1, &pass.set_layout};
  if (!ok(vk.AllocateDescriptorSets(dev, &alloc, &pass.set), "allocate pass set", error)) return false;
  std::vector<VkWriteDescriptorSet> writes;
  for (size_t i = 0; i < bindings.size(); ++i) {
    writes.push_back({VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, pass.set, bindings[i].binding, 0, 1,
                      VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &images[i], nullptr, nullptr});
  }
  vk.UpdateDescriptorSets(dev, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);

  const VkDescriptorSetLayout set_layouts[] = {uniform_layout_, pass.set_layout};
  const VkPipelineLayoutCreateInfo layout_info{
      VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 2, set_layouts, 0, nullptr};
  if (!ok(vk.CreatePipelineLayout(dev, &layout_info, nullptr, &pass.layout), "create pipeline layout",
          error)) {
    return false;
  }

  // Shaders.
  const Shader* vs = compiled.find_shader(info.vs_entry_point);
  const Shader* ps = compiled.find_shader(info.ps_entry_point);
  if (vs == nullptr || ps == nullptr) {
    error = "missing vertex or pixel shader";
    return false;
  }
  VkShaderModule modules[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
  const Shader* shaders[2] = {vs, ps};
  bool built = true;
  for (int i = 0; i < 2 && built; ++i) {
    const VkShaderModuleCreateInfo module_info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0,
                                               shaders[i]->spirv.size() * sizeof(uint32_t),
                                               shaders[i]->spirv.data()};
    built = ok(vk.CreateShaderModule(dev, &module_info, nullptr, &modules[i]), "create shader module", error);
  }
  if (built) {
    const VkPipelineShaderStageCreateInfo stages[] = {
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT,
         modules[0], vs->entry_point.c_str(), nullptr},
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT,
         modules[1], ps->entry_point.c_str(), nullptr},
    };
    const VkPipelineVertexInputStateCreateInfo vertex_input{
        VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, nullptr, 0, 0, nullptr, 0, nullptr};
    const VkPipelineInputAssemblyStateCreateInfo assembly{
        VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, nullptr, 0, topology(info.topology),
        VK_FALSE};
    // FX shaders use D3D clip space (+Y up). A negative-height viewport (core
    // since Vulkan 1.1) flips it, as ReShade's own Vulkan backend does.
    const VkViewport viewport{0.0f,
                              static_cast<float>(pass.extent.height),
                              static_cast<float>(pass.extent.width),
                              -static_cast<float>(pass.extent.height),
                              0.0f,
                              1.0f};
    const VkRect2D scissor{{0, 0}, pass.extent};
    const VkPipelineViewportStateCreateInfo viewport_state{
        VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, nullptr, 0, 1, &viewport, 1, &scissor};
    VkPipelineRasterizationStateCreateInfo raster{};
    raster.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = VK_CULL_MODE_NONE;
    raster.frontFace = VK_FRONT_FACE_CLOCKWISE;
    raster.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo multisample{};
    multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    std::vector<VkPipelineColorBlendAttachmentState> blends;
    for (uint32_t i = 0; i < pass.attachment_count; ++i) {
      blends.push_back({info.blend_enable[i] ? VK_TRUE : VK_FALSE,
                        blend_factor(info.source_color_blend_factor[i]),
                        blend_factor(info.dest_color_blend_factor[i]), blend_op(info.color_blend_op[i]),
                        blend_factor(info.source_alpha_blend_factor[i]),
                        blend_factor(info.dest_alpha_blend_factor[i]), blend_op(info.alpha_blend_op[i]),
                        static_cast<VkColorComponentFlags>(info.render_target_write_mask[i] & 0xF)});
    }
    const VkPipelineColorBlendStateCreateInfo blend_state{
        VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        nullptr,
        0,
        VK_FALSE,
        VK_LOGIC_OP_COPY,
        pass.attachment_count,
        blends.data(),
        {0.0f, 0.0f, 0.0f, 0.0f}};
    const VkGraphicsPipelineCreateInfo pipeline_info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
                                                     nullptr,
                                                     0,
                                                     2,
                                                     stages,
                                                     &vertex_input,
                                                     &assembly,
                                                     nullptr,
                                                     &viewport_state,
                                                     &raster,
                                                     &multisample,
                                                     nullptr,
                                                     &blend_state,
                                                     nullptr,
                                                     pass.layout,
                                                     pass.render_pass,
                                                     0,
                                                     VK_NULL_HANDLE,
                                                     -1};
    built = ok(vk.CreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &pipeline_info, nullptr, &pass.pipeline),
               "create pipeline", error);
  }
  for (VkShaderModule module : modules) {
    if (module != VK_NULL_HANDLE) vk.DestroyShaderModule(dev, module, nullptr);
  }
  return built;
}

void FxEffect::record_init(VkCommandBuffer cmd) {
  const DeviceDispatch& vk = device_.vk;
  // New images start UNDEFINED: zero them (render targets read as black, like
  // ReShade) or upload their file, then leave them ready for sampling.
  std::vector<VkImageMemoryBarrier> to_dst;
  for (const auto& t : textures_) {
    if (!t->external) {
      to_dst.push_back(barrier(t->image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
                               VK_ACCESS_TRANSFER_WRITE_BIT));
    }
  }
  if (to_dst.empty()) return;
  vk.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr,
                        0, nullptr, static_cast<uint32_t>(to_dst.size()), to_dst.data());
  std::vector<VkImageMemoryBarrier> to_read;
  for (const auto& t : textures_) {
    if (t->external) continue;
    const VkClearColorValue zero{};
    vk.CmdClearColorImage(cmd, t->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &kColorRange);
    if (t->staging != VK_NULL_HANDLE) {
      const VkBufferImageCopy region{
          0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {t->extent.width, t->extent.height, 1}};
      // The clear and the copy both write: order them.
      const VkImageMemoryBarrier after_clear =
          barrier(t->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                  VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
      vk.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                            nullptr, 0, nullptr, 1, &after_clear);
      vk.CmdCopyBufferToImage(cmd, t->staging, t->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    }
    to_read.push_back(barrier(t->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
                              VK_ACCESS_SHADER_READ_BIT));
  }
  vk.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                        kShaderStages | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0,
                        nullptr, static_cast<uint32_t>(to_read.size()), to_read.data());
  for (const auto& t : textures_) {
    if (t->staging != VK_NULL_HANDLE && t->levels > 1 && t->can_blit_mips) generate_mipmaps(cmd, *t);
  }
}

void FxEffect::record_uniforms(VkCommandBuffer cmd) {
  const DeviceDispatch& vk = device_.vk;
  if (!initialized_) {
    record_init(cmd);
    initialized_ = true;
  }
  const std::span<const uint8_t> data = uniforms_.data();
  if (data.empty()) return;
  // Earlier frames read the buffer in shaders; this write must wait for them.
  VkBufferMemoryBarrier before{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
                               nullptr,
                               VK_ACCESS_UNIFORM_READ_BIT,
                               VK_ACCESS_TRANSFER_WRITE_BIT,
                               VK_QUEUE_FAMILY_IGNORED,
                               VK_QUEUE_FAMILY_IGNORED,
                               uniform_buffer_,
                               0,
                               VK_WHOLE_SIZE};
  vk.CmdPipelineBarrier(cmd, kShaderStages, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 1, &before, 0,
                        nullptr);
  vk.CmdUpdateBuffer(cmd, uniform_buffer_, 0, data.size(), data.data());
  VkBufferMemoryBarrier after = before;
  after.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  after.dstAccessMask = VK_ACCESS_UNIFORM_READ_BIT;
  vk.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, kShaderStages, 0, 0, nullptr, 1, &after, 0,
                        nullptr);
}

void FxEffect::copy_back_to_color(VkCommandBuffer cmd) {
  const DeviceDispatch& vk = device_.vk;
  const VkImageMemoryBarrier to_copy[] = {
      barrier(chain_.back, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
              VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT),
      barrier(chain_.color, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
              VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_TRANSFER_WRITE_BIT),
  };
  vk.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | kShaderStages,
                        VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, to_copy);
  const VkImageCopy region{{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                           {0, 0, 0},
                           {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                           {0, 0, 0},
                           {chain_.extent.width, chain_.extent.height, 1}};
  vk.CmdCopyImage(cmd, chain_.back, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, chain_.color,
                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
  const VkImageMemoryBarrier to_read[] = {
      barrier(chain_.back, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
              VK_ACCESS_TRANSFER_READ_BIT, 0),
      barrier(chain_.color, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
              VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT),
  };
  vk.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                        kShaderStages | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0,
                        nullptr, 2, to_read);
}

void FxEffect::generate_mipmaps(VkCommandBuffer cmd, const Texture& t) {
  const DeviceDispatch& vk = device_.vk;
  // Level 0 becomes a blit source, the rest destinations; then all go back to sampling.
  const VkImageMemoryBarrier start[] = {
      barrier(t.image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
              VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
              VK_ACCESS_TRANSFER_READ_BIT, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}),
      barrier(t.image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
              VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
              {VK_IMAGE_ASPECT_COLOR_BIT, 1, t.levels - 1, 0, 1}),
  };
  vk.CmdPipelineBarrier(
      cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | kShaderStages | VK_PIPELINE_STAGE_TRANSFER_BIT,
      VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, start);
  int32_t width = static_cast<int32_t>(t.extent.width);
  int32_t height = static_cast<int32_t>(t.extent.height);
  for (uint32_t level = 1; level < t.levels; ++level) {
    const int32_t next_width = std::max(1, width / 2);
    const int32_t next_height = std::max(1, height / 2);
    const VkImageBlit blit{{VK_IMAGE_ASPECT_COLOR_BIT, level - 1, 0, 1},
                           {{0, 0, 0}, {width, height, 1}},
                           {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, 1},
                           {{0, 0, 0}, {next_width, next_height, 1}}};
    vk.CmdBlitImage(cmd, t.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, t.image,
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
    // This level is the source of the next blit.
    const VkImageMemoryBarrier step =
        barrier(t.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                {VK_IMAGE_ASPECT_COLOR_BIT, level, 1, 0, 1});
    vk.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr,
                          0, nullptr, 1, &step);
    width = next_width;
    height = next_height;
  }
  const VkImageMemoryBarrier done =
      barrier(t.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
              VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
  vk.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                        kShaderStages | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0,
                        nullptr, 1, &done);
}

void FxEffect::record_technique(VkCommandBuffer cmd, size_t index) {
  if (index >= techniques_.size()) return;
  const DeviceDispatch& vk = device_.vk;
  for (const Pass& pass : techniques_[index]->passes) {
    std::array<VkClearValue, 8> clears{};
    const VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
                                      nullptr,
                                      pass.render_pass,
                                      pass.framebuffer,
                                      {{0, 0}, pass.extent},
                                      pass.clear ? pass.attachment_count : 0u,
                                      clears.data()};
    vk.CmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
    vk.CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pass.pipeline);
    const VkDescriptorSet sets[] = {uniform_set_, pass.set};
    vk.CmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pass.layout, 0, 2, sets, 0, nullptr);
    vk.CmdDraw(cmd, pass.vertex_count, 1, 0, 0);
    vk.CmdEndRenderPass(cmd);
    if (pass.to_back_buffer) copy_back_to_color(cmd);
    for (const Texture* target : pass.mip_targets) generate_mipmaps(cmd, *target);
  }
}

FxEffect::~FxEffect() {
  const DeviceDispatch& vk = device_.vk;
  const VkDevice dev = device_.device;
  for (auto& technique : techniques_) {
    for (Pass& p : technique->passes) {
      if (p.pipeline) vk.DestroyPipeline(dev, p.pipeline, nullptr);
      if (p.layout) vk.DestroyPipelineLayout(dev, p.layout, nullptr);
      if (p.set_layout) vk.DestroyDescriptorSetLayout(dev, p.set_layout, nullptr);
      if (p.framebuffer) vk.DestroyFramebuffer(dev, p.framebuffer, nullptr);
      if (p.render_pass) vk.DestroyRenderPass(dev, p.render_pass, nullptr);
    }
  }
  if (descriptor_pool_) vk.DestroyDescriptorPool(dev, descriptor_pool_, nullptr);
  if (uniform_layout_) vk.DestroyDescriptorSetLayout(dev, uniform_layout_, nullptr);
  if (uniform_buffer_) vk.DestroyBuffer(dev, uniform_buffer_, nullptr);
  if (uniform_memory_) vk.FreeMemory(dev, uniform_memory_, nullptr);
  for (VkSampler s : samplers_) vk.DestroySampler(dev, s, nullptr);
  for (auto& t : textures_) {
    if (t->external) continue;
    // sRGB views alias the plain ones for formats without an sRGB twin: destroy each once.
    std::unordered_set<VkImageView> views{t->view, t->srgb_view, t->target_view, t->target_srgb_view};
    for (VkImageView view : views) {
      if (view != VK_NULL_HANDLE) vk.DestroyImageView(dev, view, nullptr);
    }
    if (t->image) vk.DestroyImage(dev, t->image, nullptr);
    if (t->memory) vk.FreeMemory(dev, t->memory, nullptr);
    if (t->staging) vk.DestroyBuffer(dev, t->staging, nullptr);
    if (t->staging_memory) vk.FreeMemory(dev, t->staging_memory, nullptr);
  }
}

// ---------------------------------------------------------------------------
// FxChain

FxChain::FxChain(DeviceData& device) : device_(device) {}

bool FxChain::create_image(VkFormat format, VkExtent2D extent, VkImageUsageFlags usage, bool mutable_format,
                           VkImage& image, VkDeviceMemory& memory) {
  const DeviceDispatch& vk = device_.vk;
  const VkDevice dev = device_.device;
  std::string error;
  const VkImageCreateInfo info{
      .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
      .pNext = nullptr,
      .flags =
          mutable_format ? VkImageCreateFlags{VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT} : VkImageCreateFlags{0},
      .imageType = VK_IMAGE_TYPE_2D,
      .format = format,
      .extent = {extent.width, extent.height, 1},
      .mipLevels = 1,
      .arrayLayers = 1,
      .samples = VK_SAMPLE_COUNT_1_BIT,
      .tiling = VK_IMAGE_TILING_OPTIMAL,
      .usage = usage,
      .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
      .queueFamilyIndexCount = 0,
      .pQueueFamilyIndices = nullptr,
      .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
  };
  if (!ok(vk.CreateImage(dev, &info, nullptr, &image), "create chain image", error)) {
    log::error("fx: {}", error);
    return false;
  }
  VkMemoryRequirements req{};
  vk.GetImageMemoryRequirements(dev, image, &req);
  const auto& props = device_.memory_properties;
  std::optional<uint32_t> type;
  for (uint32_t i = 0; i < props.memoryTypeCount && !type; ++i) {
    if ((req.memoryTypeBits & (1u << i)) &&
        (props.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) {
      type = i;
    }
  }
  for (uint32_t i = 0; i < props.memoryTypeCount && !type; ++i) {
    if (req.memoryTypeBits & (1u << i)) type = i;
  }
  if (!type) {
    log::error("fx: no memory type for chain image");
    return false;
  }
  const VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, req.size, *type};
  if (!ok(vk.AllocateMemory(dev, &alloc, nullptr, &memory), "allocate chain memory", error) ||
      !ok(vk.BindImageMemory(dev, image, memory, 0), "bind chain memory", error)) {
    log::error("fx: {}", error);
    return false;
  }
  return true;
}

std::unique_ptr<FxChain> FxChain::create(DeviceData& device, VkFormat swapchain_format, VkExtent2D extent) {
  std::unique_ptr<FxChain> chain(new FxChain(device));
  ChainImages& im = chain->images_;
  im.extent = extent;
  im.format = unorm_format_of(swapchain_format);
  im.srgb_format = srgb_format_of(swapchain_format);
  const bool mutable_format = im.srgb_format != VK_FORMAT_UNDEFINED;
  const VkImageUsageFlags usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                                  VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  if (!chain->create_image(im.format, extent, usage, mutable_format, im.back, chain->back_memory_) ||
      !chain->create_image(im.format, extent, usage, mutable_format, im.color, chain->color_memory_) ||
      !chain->create_image(VK_FORMAT_R8G8B8A8_UNORM, {1, 1},
                           VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, false, chain->blank_,
                           chain->blank_memory_) ||
      !chain->create_image(
          VK_FORMAT_R32_SFLOAT, extent,
          VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
          false, im.depth, chain->depth_memory_)) {
    return nullptr;
  }
  const DeviceDispatch& vk = device.vk;
  auto make_view = [&](VkImage image, VkFormat format, VkImageView& view) {
    const VkImageViewCreateInfo info{
        VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, nullptr, 0, image, VK_IMAGE_VIEW_TYPE_2D, format, {},
        {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    std::string error;
    if (!ok(vk.CreateImageView(device.device, &info, nullptr, &view), "create chain view", error)) {
      log::error("fx: {}", error);
      return false;
    }
    return true;
  };
  if (!make_view(im.back, im.format, im.back_view) || !make_view(im.color, im.format, im.color_view) ||
      !make_view(chain->blank_, VK_FORMAT_R8G8B8A8_UNORM, im.blank_view) ||
      !make_view(im.depth, VK_FORMAT_R32_SFLOAT, im.depth_view)) {
    return nullptr;
  }
  if (mutable_format) {
    if (!make_view(im.back, im.srgb_format, im.back_srgb_view) ||
        !make_view(im.color, im.srgb_format, im.color_srgb_view)) {
      return nullptr;
    }
  } else {
    im.back_srgb_view = im.back_view;
    im.color_srgb_view = im.color_view;
  }
  return chain;
}

FxChain::~FxChain() {
  // The worker may still be building against our images: stop it first.
  if (worker_.joinable()) {
    worker_.request_stop();
    worker_.join();
  }
  effects_.clear();
  pending_effects_.clear();
  const DeviceDispatch& vk = device_.vk;
  const VkDevice dev = device_.device;
  std::unordered_set<VkImageView> views{images_.back_view,       images_.back_srgb_view, images_.color_view,
                                        images_.color_srgb_view, images_.blank_view,     images_.depth_view};
  for (VkImageView view : views) {
    if (view != VK_NULL_HANDLE) vk.DestroyImageView(dev, view, nullptr);
  }
  for (VkImage image : {images_.back, images_.color, blank_, images_.depth}) {
    if (image != VK_NULL_HANDLE) vk.DestroyImage(dev, image, nullptr);
  }
  for (VkDeviceMemory memory : {back_memory_, color_memory_, blank_memory_, depth_memory_}) {
    if (memory != VK_NULL_HANDLE) vk.FreeMemory(dev, memory, nullptr);
  }
}

void FxChain::load(ChainRequest request) {
  if (worker_.joinable()) {
    worker_.request_stop();
    worker_.join();
  }
  std::vector<std::string> loaded;
  for (const LoadedEffect& e : effects_) {
    const bool stale =
        std::find(request.rebuild.begin(), request.rebuild.end(), e.name) != request.rebuild.end();
    if (!stale) loaded.push_back(e.name);
  }
  loading_ = true;
  worker_ = std::jthread(
      [this, request = std::move(request), loaded = std::move(loaded)](std::stop_token stop) mutable {
        worker(std::move(request), std::move(loaded), stop);
      });
}

void FxChain::worker(ChainRequest request, std::vector<std::string> loaded, std::stop_token stop) {
  std::vector<LoadedEffect> built;
  std::vector<LoadError> errors;
  std::vector<std::string> names;
  for (const ChainRequest::File& file : request.files) {
    names.push_back(file.name);
    if (std::find(loaded.begin(), loaded.end(), file.name) != loaded.end()) continue;
    if (stop.stop_requested()) return;
    CompileOptions options = request.options;
    options.include_dirs.insert(options.include_dirs.begin(), file.path.parent_path());
    const CompileResult compiled = compile(file.path, options);
    if (!compiled.effect) {
      log::warn("fx: {} failed to compile:\n{}", file.name, compiled.errors);
      errors.push_back({file.name, compiled.errors});
      continue;
    }
    std::string error;
    std::unique_ptr<FxEffect> effect =
        FxEffect::create(device_, *compiled.effect, images_, request.texture_dirs, error);
    if (effect == nullptr) {
      log::warn("fx: {}: {}", file.name, error);
      errors.push_back({file.name, error});
      continue;
    }
    if (!effect->warnings().empty()) log::debug("fx: {} warnings:\n{}", file.name, effect->warnings());
    built.push_back({file.name, std::move(effect)});
  }
  std::lock_guard lock(pending_mutex_);
  pending_effects_ = std::move(built);
  pending_errors_ = std::move(errors);
  requested_ = std::move(names);
  pending_ready_ = true;
  loading_ = false;
}

std::optional<size_t> FxChain::find(const std::string& name) const {
  for (size_t i = 0; i < effects_.size(); ++i) {
    if (effects_[i].name == name) return i;
  }
  return std::nullopt;
}

std::optional<std::vector<LoadedEffect>> FxChain::adopt() {
  std::lock_guard lock(pending_mutex_);
  if (!pending_ready_) return std::nullopt;
  pending_ready_ = false;
  // New list in request order: kept effects move over, fresh ones join, the rest retire.
  std::vector<LoadedEffect> next;
  for (const std::string& name : requested_) {
    auto take = [&](std::vector<LoadedEffect>& from) {
      for (LoadedEffect& e : from) {
        if (e.effect != nullptr && e.name == name) {
          next.push_back(std::move(e));
          return true;
        }
      }
      return false;
    };
    // Freshly built first: a rebuilt file replaces the loaded one, which retires.
    if (!take(pending_effects_)) take(effects_);
  }
  std::vector<LoadedEffect> retired;
  for (LoadedEffect& e : effects_) {
    if (e.effect != nullptr) retired.push_back(std::move(e));
  }
  effects_ = std::move(next);
  errors_ = std::move(pending_errors_);
  pending_effects_.clear();
  steps_.clear();  // indices changed: the owner sets new steps
  size_t techniques = 0;
  for (const LoadedEffect& e : effects_) techniques += e.effect->techniques().size();
  log::info("fx chain ready: {} effects, {} techniques, {} failed", effects_.size(), techniques,
            errors_.size());
  return retired;
}

void FxChain::record_input(VkCommandBuffer cmd, VkImage source) {
  const DeviceDispatch& vk = device_.vk;
  if (!initialized_) {
    // The blank texture is zero forever, depth until a depth buffer is found;
    // back and color are overwritten below.
    const VkImageMemoryBarrier init[] = {
        barrier(blank_, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
                VK_ACCESS_TRANSFER_WRITE_BIT),
        barrier(images_.depth, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
                VK_ACCESS_TRANSFER_WRITE_BIT),
    };
    vk.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                          nullptr, 0, nullptr, 2, init);
    const VkClearColorValue zero{};
    vk.CmdClearColorImage(cmd, blank_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &kColorRange);
    vk.CmdClearColorImage(cmd, images_.depth, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &kColorRange);
    const VkImageMemoryBarrier ready[] = {
        barrier(blank_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT),
        barrier(images_.depth, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT),
    };
    vk.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                          kShaderStages | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0,
                          nullptr, 2, ready);
  }
  // Previous frame: back/color were sampled, drawn into or copied. Wait for all of it.
  const VkImageLayout old_layout =
      initialized_ ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED;
  const VkImageMemoryBarrier to_dst[] = {
      barrier(images_.back, old_layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
              VK_ACCESS_TRANSFER_WRITE_BIT),
      barrier(images_.color, old_layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
              VK_ACCESS_TRANSFER_WRITE_BIT),
  };
  vk.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                        nullptr, 0, nullptr, 2, to_dst);
  initialized_ = true;
  const VkImageCopy region{{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                           {0, 0, 0},
                           {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                           {0, 0, 0},
                           {images_.extent.width, images_.extent.height, 1}};
  vk.CmdCopyImage(cmd, source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, images_.back,
                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
  vk.CmdCopyImage(cmd, source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, images_.color,
                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
  const VkImageMemoryBarrier to_read[] = {
      barrier(images_.back, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
              VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_COLOR_ATTACHMENT_READ_BIT),
      barrier(images_.color, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
              VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT),
  };
  vk.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                        kShaderStages | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0,
                        nullptr, 2, to_read);
}

std::vector<std::string> FxChain::step_names() const {
  std::vector<std::string> names;
  for (const ChainStep& step : steps_) {
    names.push_back(step.effect < effects_.size() ? effects_[step.effect].name : std::string());
  }
  return names;
}

void FxChain::record_effects(VkCommandBuffer cmd, const FrameInfo& frame,
                             const std::function<void(size_t)>& mark) {
  // Uniforms first (transfers cannot happen inside the passes), once per effect.
  std::vector<bool> uploaded(effects_.size(), false);
  for (const ChainStep& step : steps_) {
    if (step.effect >= effects_.size() || uploaded[step.effect]) continue;
    uploaded[step.effect] = true;
    FxEffect& effect = *effects_[step.effect].effect;
    effect.uniforms().update_sources(frame);
    effect.record_uniforms(cmd);
  }
  for (size_t i = 0; i < steps_.size(); ++i) {
    if (mark) mark(i);
    const ChainStep& step = steps_[i];
    if (step.effect < effects_.size()) effects_[step.effect].effect->record_technique(cmd, step.technique);
  }
  if (mark) mark(steps_.size());
}

VkImageView FxChain::output_view(VkFormat swapchain_format) const {
  return swapchain_format == images_.srgb_format ? images_.color_srgb_view : images_.color_view;
}

}  // namespace pupshade::fx
