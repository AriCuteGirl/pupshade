#pragma once

#include <vulkan/vulkan.h>

namespace pupshade {

/// Every device-level function the layer calls on the next layer/driver.
/// Add a name here and it is declared and loaded automatically.
#define PUPSHADE_DEVICE_FUNCTIONS(X) \
  X(DestroyDevice)                   \
  X(DeviceWaitIdle)                  \
  X(GetDeviceQueue)                  \
  X(GetDeviceQueue2)                 \
  X(QueueSubmit)                     \
  X(CreateSwapchainKHR)              \
  X(DestroySwapchainKHR)             \
  X(GetSwapchainImagesKHR)           \
  X(QueuePresentKHR)                 \
  X(CreateImage)                     \
  X(DestroyImage)                    \
  X(GetImageMemoryRequirements)      \
  X(AllocateMemory)                  \
  X(FreeMemory)                      \
  X(BindImageMemory)                 \
  X(CreateImageView)                 \
  X(DestroyImageView)                \
  X(CreateSampler)                   \
  X(DestroySampler)                  \
  X(CreateRenderPass)                \
  X(DestroyRenderPass)               \
  X(CreateFramebuffer)               \
  X(DestroyFramebuffer)              \
  X(CreateShaderModule)              \
  X(DestroyShaderModule)             \
  X(CreateDescriptorSetLayout)       \
  X(DestroyDescriptorSetLayout)      \
  X(CreateDescriptorPool)            \
  X(DestroyDescriptorPool)           \
  X(AllocateDescriptorSets)          \
  X(UpdateDescriptorSets)            \
  X(CreatePipelineLayout)            \
  X(DestroyPipelineLayout)           \
  X(CreateGraphicsPipelines)         \
  X(DestroyPipeline)                 \
  X(CreateCommandPool)               \
  X(DestroyCommandPool)              \
  X(AllocateCommandBuffers)          \
  X(BeginCommandBuffer)              \
  X(EndCommandBuffer)                \
  X(CmdPipelineBarrier)              \
  X(CmdCopyImage)                    \
  X(CmdBeginRenderPass)              \
  X(CmdEndRenderPass)                \
  X(CmdBindPipeline)                 \
  X(CmdBindDescriptorSets)           \
  X(CmdPushConstants)                \
  X(CmdDraw)                         \
  X(CreateSemaphore)                 \
  X(DestroySemaphore)                \
  X(CreateFence)                     \
  X(DestroyFence)                    \
  X(WaitForFences)                   \
  X(ResetFences)                     \
  X(ResetCommandBuffer)              \
  X(CreateBuffer)                    \
  X(DestroyBuffer)                   \
  X(GetBufferMemoryRequirements)     \
  X(BindBufferMemory)                \
  X(MapMemory)                       \
  X(UnmapMemory)                     \
  X(CmdUpdateBuffer)                 \
  X(CmdCopyBufferToImage)            \
  X(CmdBlitImage)                    \
  X(CmdClearColorImage)              \
  X(CreateRenderPass2)               \
  X(CreateRenderPass2KHR)            \
  X(CmdBeginRenderPass2)             \
  X(CmdBeginRenderPass2KHR)          \
  X(CmdEndRenderPass2)               \
  X(CmdEndRenderPass2KHR)            \
  X(CmdBeginRendering)               \
  X(CmdBeginRenderingKHR)            \
  X(CmdEndRendering)                 \
  X(CmdEndRenderingKHR)              \
  X(CmdDrawIndexed)                  \
  X(CreateQueryPool)                 \
  X(DestroyQueryPool)                \
  X(CmdResetQueryPool)               \
  X(CmdWriteTimestamp)               \
  X(GetQueryPoolResults)             \
  X(CmdDrawIndirect)                 \
  X(CmdDrawIndexedIndirect)          \
  X(CmdDrawIndirectCount)            \
  X(CmdDrawIndirectCountKHR)         \
  X(CmdDrawIndexedIndirectCount)     \
  X(CmdDrawIndexedIndirectCountKHR)  \
  X(CmdClearDepthStencilImage)

/// Function pointers of the next layer for one device. A pointer is null when
/// the driver does not expose it (e.g. swapchain functions without
/// VK_KHR_swapchain, GetDeviceQueue2 on Vulkan 1.0).
struct DeviceDispatch {
#define PUPSHADE_DECLARE(name) PFN_vk##name name = nullptr;
  PUPSHADE_DEVICE_FUNCTIONS(PUPSHADE_DECLARE)
#undef PUPSHADE_DECLARE

  void load(PFN_vkGetDeviceProcAddr get_proc_addr, VkDevice device) {
#define PUPSHADE_LOAD(name) name = reinterpret_cast<PFN_vk##name>(get_proc_addr(device, "vk" #name));
    PUPSHADE_DEVICE_FUNCTIONS(PUPSHADE_LOAD)
#undef PUPSHADE_LOAD
  }
};

}  // namespace pupshade
