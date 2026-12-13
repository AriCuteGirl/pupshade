#include "dispatch.hpp"

namespace pupshade {

// Leaked on purpose: games may destroy Vulkan objects from atexit handlers
// after our static destructors would have run.
Registry<InstanceData>& instances() {
  static auto* registry = new Registry<InstanceData>();
  return *registry;
}

Registry<DeviceData>& devices() {
  static auto* registry = new Registry<DeviceData>();
  return *registry;
}

}  // namespace pupshade
