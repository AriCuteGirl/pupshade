#include "gpu_timer.hpp"

#include "dispatch.hpp"
#include "log.hpp"

namespace pupshade {
namespace {

/// Exponential average: steady numbers that still follow a change in about a second.
float smooth(float average, float sample) {
  return average == 0.0f ? sample : average + (sample - average) * 0.05f;
}

}  // namespace

std::unique_ptr<GpuTimer> GpuTimer::create(DeviceData& device, uint32_t queue_family, size_t slots) {
  const uint32_t bits = queue_family < device.queue_families.size()
                            ? device.queue_families[queue_family].timestampValidBits
                            : 0;
  if (bits == 0 || device.properties.limits.timestampPeriod <= 0.0f) {
    log::info("gpu timer: the queue has no timestamps; shader costs are not shown");
    return nullptr;
  }
  std::unique_ptr<GpuTimer> timer(new GpuTimer(device));
  timer->ns_per_tick_ = device.properties.limits.timestampPeriod;
  timer->mask_ = bits >= 64 ? ~0ull : (1ull << bits) - 1;
  timer->slots_.resize(slots);
  const VkQueryPoolCreateInfo info{
      VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, nullptr, 0, VK_QUERY_TYPE_TIMESTAMP, kQueries, 0};
  for (Slot& slot : timer->slots_) {
    if (const VkResult result = device.vk.CreateQueryPool(device.device, &info, nullptr, &slot.pool);
        result != VK_SUCCESS) {
      log::error("gpu timer: create query pool failed (VkResult {})", static_cast<int>(result));
      return nullptr;
    }
  }
  return timer;
}

GpuTimer::~GpuTimer() {
  for (Slot& slot : slots_) {
    if (slot.pool) device_.vk.DestroyQueryPool(device_.device, slot.pool, nullptr);
  }
}

void GpuTimer::write(VkCommandBuffer cmd, Slot& slot) {
  if (slot.written >= kQueries) return;
  device_.vk.CmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, slot.pool, slot.written++);
}

void GpuTimer::begin(VkCommandBuffer cmd, size_t index, std::string label) {
  Slot& slot = slots_.at(index);
  device_.vk.CmdResetQueryPool(cmd, slot.pool, 0, kQueries);
  slot.labels.clear();
  slot.written = 0;
  slot.ended = false;
  slot.labels.push_back(std::move(label));
  write(cmd, slot);
}

void GpuTimer::mark(VkCommandBuffer cmd, size_t index, std::string label) {
  Slot& slot = slots_.at(index);
  if (slot.written + 1 >= kQueries) return;  // keep a query for end()
  slot.labels.push_back(std::move(label));
  write(cmd, slot);
}

void GpuTimer::end(VkCommandBuffer cmd, size_t index) {
  Slot& slot = slots_.at(index);
  write(cmd, slot);
  slot.ended = true;
}

void GpuTimer::collect(size_t index) {
  Slot& slot = slots_.at(index);
  if (!slot.ended || slot.written < 2) return;
  std::vector<uint64_t> ticks(slot.written);
  const VkResult result = device_.vk.GetQueryPoolResults(device_.device, slot.pool, 0, slot.written,
                                                         ticks.size() * sizeof(uint64_t), ticks.data(),
                                                         sizeof(uint64_t), VK_QUERY_RESULT_64_BIT);
  slot.ended = false;  // read once
  if (result == VK_NOT_READY) return;
  if (result != VK_SUCCESS) {
    log::error("gpu timer: reading timestamps failed (VkResult {})", static_cast<int>(result));
    return;
  }
  auto ms = [&](size_t from, size_t to) {
    const uint64_t delta = ((ticks[to] & mask_) - (ticks[from] & mask_)) & mask_;
    return static_cast<float>(static_cast<double>(delta) * ns_per_tick_ / 1e6);
  };
  std::map<std::string, float> frame;
  for (size_t i = 0; i + 1 < slot.written && i < slot.labels.size(); ++i) {
    if (!slot.labels[i].empty()) frame[slot.labels[i]] += ms(i, i + 1);
  }
  for (auto it = average_.begin(); it != average_.end();) {
    it = frame.contains(it->first) ? std::next(it) : average_.erase(it);  // removed effects drop out
  }
  for (const auto& [label, value] : frame) average_[label] = smooth(average_[label], value);
  total_ = smooth(total_, ms(0, slot.written - 1));
}

GpuTimings GpuTimer::timings() const { return {average_, total_}; }

}  // namespace pupshade
