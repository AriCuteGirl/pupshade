#include "helper_channel.hpp"

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <format>
#include <string>

#include "log.hpp"

namespace pupshade::helper_channel {
namespace {

HelperState* state = nullptr;
std::string path;

void remove_file() {
  if (!path.empty()) unlink(path.c_str());
}

bool open_once(std::string_view exe_name) {
  // The per-user runtime dir is private (0700) and shared with the Steam
  // Runtime container, unlike a predictable name in /tmp.
  const char* runtime_dir = std::getenv("XDG_RUNTIME_DIR");
  if (runtime_dir == nullptr || runtime_dir[0] != '/') {
    log::warn("XDG_RUNTIME_DIR unset: the Windows input helper cannot be reached");
    return false;
  }
  std::string key(exe_name.substr(0, 128));
  sanitize_key(key.data());
  if (key.empty()) {
    log::warn("no game name for the input helper channel");
    return false;
  }
  path = std::format("{}/pupshade-{}.state", runtime_dir, key);
  const int fd = ::open(path.c_str(), O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
  if (fd < 0) {
    log::error("cannot create {}: {}", path, std::strerror(errno));
    return false;
  }
  struct stat info {};
  if (fstat(fd, &info) != 0 || info.st_uid != getuid() || !S_ISREG(info.st_mode) ||
      ftruncate(fd, sizeof(HelperState)) != 0) {
    log::error("{} is not a private regular file; Windows input helper disabled", path);
    close(fd);
    return false;
  }
  void* memory = mmap(nullptr, sizeof(HelperState), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  close(fd);
  if (memory == MAP_FAILED) {
    log::error("cannot map {}: {}", path, std::strerror(errno));
    return false;
  }
  state = static_cast<HelperState*>(memory);
  state->block_input = 0;
  state->wheel = 0;
  state->version = HelperState::kVersion;
  __atomic_store_n(&state->magic, HelperState::kMagic, __ATOMIC_RELEASE);
  std::atexit(remove_file);
  log::debug("input helper channel at {}", path);
  return true;
}

}  // namespace

bool open(std::string_view exe_name) {
  static const bool opened = open_once(exe_name);
  return opened;
}

void set_block_input(bool block) {
  if (state != nullptr) __atomic_store_n(&state->block_input, block ? 1u : 0u, __ATOMIC_RELEASE);
}

float take_wheel() {
  static int32_t last = 0;
  if (state == nullptr) return 0.0f;
  const int32_t total = __atomic_load_n(&state->wheel, __ATOMIC_ACQUIRE);
  // Unsigned subtraction: the total wraps, the difference stays right.
  const auto delta = static_cast<int32_t>(static_cast<uint32_t>(total) - static_cast<uint32_t>(last));
  last = total;
  return static_cast<float>(delta) / 120.0f;
}

}  // namespace pupshade::helper_channel
