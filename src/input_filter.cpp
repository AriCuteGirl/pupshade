#include "input_filter.hpp"

#include <dlfcn.h>
#include <link.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <format>
#include <mutex>
#include <string>
#include <string_view>

#include "log.hpp"

namespace pupshade::input_filter {
namespace {

// Just enough of Xlib to read event types, without X11 headers.
using Display = void;
using Window = unsigned long;
using Bool = int;
using Predicate = Bool (*)(Display*, void* event, char* arg);

constexpr int kKeyPress = 2;
constexpr int kButtonPress = 4;
constexpr int kMotionNotify = 6;
constexpr int kGenericEvent = 35;
constexpr int kButtonMask = 0x1f00;  // Button1Mask..Button5Mask

/// Leading members of XGenericEvent; enough to tell an XInput2 event.
struct GenericEvent {
  int type;
  unsigned long serial;
  Bool send_event;
  Display* display;
  int extension;
  int evtype;
};

using CheckIfEvent = Bool (*)(Display*, void*, Predicate, char*);
using WarpPointer = int (*)(Display*, Window, Window, int, int, unsigned, unsigned, int, int);
using QueryPointer = Bool (*)(Display*, Window, Window*, Window*, int*, int*, int*, int*, unsigned*);
using QueryExtension = Bool (*)(Display*, const char*, int*, int*, int*);

CheckIfEvent real_check_if_event = nullptr;
WarpPointer real_warp_pointer = nullptr;
QueryPointer real_query_pointer = nullptr;
QueryExtension real_query_extension = nullptr;

std::atomic<bool> blocking{false};
std::atomic<bool> installed_ok{false};

// Diagnostics for one menu opening, logged when it closes.
std::atomic<uint32_t> hook_calls{0};
std::atomic<uint32_t> dropped{0};
std::array<std::atomic<uint32_t>, 64> passed_core{};    // by core event type
std::array<std::atomic<uint32_t>, 32> passed_xinput{};  // by XI2 evtype
std::atomic<uint32_t> passed_other_generic{0};
std::atomic<int> xinput_opcode{-1};  // -2 when the display has no XInput

/// Pointer state seen when blocking started; what the game keeps seeing.
struct PointerSnapshot {
  bool valid = false;
  Window root = 0, child = 0;
  int root_x = 0, root_y = 0, win_x = 0, win_y = 0;
  unsigned mask = 0;
};
std::mutex snapshot_mutex;
PointerSnapshot snapshot;

int xinput_opcode_for(Display* display) {
  int opcode = xinput_opcode.load();
  if (opcode == -1) {
    int event = 0, error = 0;
    opcode = real_query_extension != nullptr &&
                     real_query_extension(display, "XInputExtension", &opcode, &event, &error)
                 ? opcode
                 : -2;
    xinput_opcode = opcode;
  }
  return opcode;
}

/// Presses and motion are dropped. Releases still reach the game, so a key
/// held while opening the menu does not stay stuck down after it closes.
bool should_drop(Display* display, void* event) {
  const int type = *static_cast<int*>(event);
  if (type == kKeyPress || type == kButtonPress || type == kMotionNotify) return true;
  if (type != kGenericEvent) return false;
  const auto* generic = static_cast<GenericEvent*>(event);
  if (generic->extension != xinput_opcode_for(display)) return false;
  switch (generic->evtype) {
    case 2:   // XI_KeyPress
    case 4:   // XI_ButtonPress
    case 6:   // XI_Motion
    case 13:  // XI_RawKeyPress
    case 15:  // XI_RawButtonPress
    case 17:  // XI_RawMotion
    case 18:  // XI_TouchBegin
    case 19:  // XI_TouchUpdate
    case 22:  // XI_RawTouchBegin
    case 23:  // XI_RawTouchUpdate
      return true;
    default:  // releases, touch ends, device and hierarchy changes
      return false;
  }
}

void count_passed(Display* display, void* event) {
  const int type = *static_cast<int*>(event);
  if (type != kGenericEvent) {
    if (type >= 0 && type < static_cast<int>(passed_core.size())) ++passed_core[type];
    return;
  }
  const auto* generic = static_cast<GenericEvent*>(event);
  if (generic->extension == xinput_opcode_for(display) && generic->evtype >= 0 &&
      generic->evtype < static_cast<int>(passed_xinput.size())) {
    ++passed_xinput[generic->evtype];
  } else {
    ++passed_other_generic;
  }
}

Bool hook_check_if_event(Display* display, void* event, Predicate predicate, char* arg) {
  for (;;) {
    const Bool found = real_check_if_event(display, event, predicate, arg);
    if (!found || !blocking.load(std::memory_order_relaxed)) return found;
    ++hook_calls;
    if (!should_drop(display, event)) {
      count_passed(display, event);
      return found;
    }
    ++dropped;  // consumed: the game never sees it
  }
}

void log_and_reset_stats() {
  std::string passed;
  for (size_t i = 0; i < passed_core.size(); ++i) {
    if (const uint32_t n = passed_core[i].exchange(0)) passed += std::format(" core{}={}", i, n);
  }
  for (size_t i = 0; i < passed_xinput.size(); ++i) {
    if (const uint32_t n = passed_xinput[i].exchange(0)) passed += std::format(" xi{}={}", i, n);
  }
  if (const uint32_t n = passed_other_generic.exchange(0)) passed += std::format(" generic={}", n);
  log::info("input filter: menu closed; {} events seen, {} dropped, passed:{}", hook_calls.exchange(0),
            dropped.exchange(0), passed.empty() ? " none" : passed);
}

int hook_warp_pointer(Display* display, Window src, Window dst, int src_x, int src_y, unsigned width,
                      unsigned height, int dst_x, int dst_y) {
  if (blocking.load(std::memory_order_relaxed)) return 1;  // what XWarpPointer returns
  return real_warp_pointer(display, src, dst, src_x, src_y, width, height, dst_x, dst_y);
}

Bool hook_query_pointer(Display* display, Window window, Window* root, Window* child, int* root_x,
                        int* root_y, int* win_x, int* win_y, unsigned* mask) {
  if (!blocking.load(std::memory_order_relaxed)) {
    return real_query_pointer(display, window, root, child, root_x, root_y, win_x, win_y, mask);
  }
  std::lock_guard lock(snapshot_mutex);
  if (!snapshot.valid) {
    PointerSnapshot fresh;
    if (!real_query_pointer(display, window, &fresh.root, &fresh.child, &fresh.root_x, &fresh.root_y,
                            &fresh.win_x, &fresh.win_y, &fresh.mask)) {
      return 0;
    }
    fresh.mask &= ~static_cast<unsigned>(kButtonMask);  // buttons used in the menu stay ours
    fresh.valid = true;
    snapshot = fresh;
  }
  *root = snapshot.root;
  *child = snapshot.child;
  *root_x = snapshot.root_x;
  *root_y = snapshot.root_y;
  *win_x = snapshot.win_x;
  *win_y = snapshot.win_y;
  *mask = snapshot.mask;
  return 1;
}

bool contains_ignore_case(std::string_view haystack, std::string_view needle) {
  return std::search(haystack.begin(), haystack.end(), needle.begin(), needle.end(), [](char a, char b) {
           return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
         }) != haystack.end();
}

/// Anti-cheat runtimes Proton loads as native modules.
constexpr std::string_view kAnticheatModules[] = {"easyanticheat", "battleye", "beclient"};

#if INTPTR_MAX == INT64_MAX
using Rel = ElfW(Rela);
constexpr ElfW(Sxword) kRelTag = DT_RELA;
constexpr ElfW(Sxword) kRelSizeTag = DT_RELASZ;
inline uint32_t rel_symbol(const Rel& rel) { return ELF64_R_SYM(rel.r_info); }
#else
using Rel = ElfW(Rel);
constexpr ElfW(Sxword) kRelTag = DT_REL;
constexpr ElfW(Sxword) kRelSizeTag = DT_RELSZ;
inline uint32_t rel_symbol(const Rel& rel) { return ELF32_R_SYM(rel.r_info); }
#endif

struct Target {
  const char* name;
  void* hook;
  int patched = 0;
};

/// Points the GOT slots of `module` for the target symbols at our hooks.
/// Returns false (after logging) if memory protection could not be changed.
bool patch_module(const dl_phdr_info& module, Target* targets, size_t target_count) {
  const ElfW(Addr) base = module.dlpi_addr;
  const ElfW(Dyn)* dynamic = nullptr;
  ElfW(Addr) relro_start = 0, relro_end = 0;
  for (int i = 0; i < module.dlpi_phnum; ++i) {
    const ElfW(Phdr)& ph = module.dlpi_phdr[i];
    if (ph.p_type == PT_DYNAMIC) dynamic = reinterpret_cast<const ElfW(Dyn)*>(base + ph.p_vaddr);
    if (ph.p_type == PT_GNU_RELRO) {
      relro_start = base + ph.p_vaddr;
      relro_end = relro_start + ph.p_memsz;
    }
  }
  if (dynamic == nullptr) {
    log::error("input filter: winex11.so has no dynamic section");
    return false;
  }

  // glibc rewrites these entries to absolute addresses; other loaders may not.
  auto address = [base](ElfW(Addr) value) { return value < base ? value + base : value; };
  const char* strtab = nullptr;
  const ElfW(Sym)* symtab = nullptr;
  const Rel* tables[2] = {nullptr, nullptr};
  size_t sizes[2] = {0, 0};
  for (const ElfW(Dyn)* d = dynamic; d->d_tag != DT_NULL; ++d) {
    switch (d->d_tag) {
      case DT_STRTAB:
        strtab = reinterpret_cast<const char*>(address(d->d_un.d_ptr));
        break;
      case DT_SYMTAB:
        symtab = reinterpret_cast<const ElfW(Sym)*>(address(d->d_un.d_ptr));
        break;
      case DT_JMPREL:
        tables[0] = reinterpret_cast<const Rel*>(address(d->d_un.d_ptr));
        break;
      case DT_PLTRELSZ:
        sizes[0] = d->d_un.d_val;
        break;
      default:
        if (d->d_tag == kRelTag) tables[1] = reinterpret_cast<const Rel*>(address(d->d_un.d_ptr));
        if (d->d_tag == kRelSizeTag) sizes[1] = d->d_un.d_val;
    }
  }
  if (strtab == nullptr || symtab == nullptr) {
    log::error("input filter: winex11.so has no symbol table");
    return false;
  }

  const uintptr_t page = static_cast<uintptr_t>(sysconf(_SC_PAGESIZE));
  for (int t = 0; t < 2; ++t) {
    if (tables[t] == nullptr) continue;
    for (size_t i = 0; i < sizes[t] / sizeof(Rel); ++i) {
      const Rel& rel = tables[t][i];
      const char* name = strtab + symtab[rel_symbol(rel)].st_name;
      for (size_t k = 0; k < target_count; ++k) {
        if (std::strcmp(name, targets[k].name) != 0) continue;
        auto* slot = reinterpret_cast<void**>(base + rel.r_offset);
        const auto slot_page = reinterpret_cast<uintptr_t>(slot) & ~(page - 1);
        const bool in_relro = reinterpret_cast<ElfW(Addr)>(slot) >= relro_start &&
                              reinterpret_cast<ElfW(Addr)>(slot) < relro_end;
        if (in_relro && mprotect(reinterpret_cast<void*>(slot_page), page, PROT_READ | PROT_WRITE) != 0) {
          log::error("input filter: cannot unprotect winex11.so's import table");
          return false;
        }
        __atomic_store_n(slot, targets[k].hook, __ATOMIC_SEQ_CST);
        if (in_relro) mprotect(reinterpret_cast<void*>(slot_page), page, PROT_READ);
        ++targets[k].patched;
      }
    }
  }
  return true;
}

bool install_once() {
  const char* setting = std::getenv("PUPSHADE_INPUT_FILTER");
  if (setting != nullptr && std::string_view(setting) == "0") {
    log::info("input filter off (PUPSHADE_INPUT_FILTER=0)");
    return false;
  }

  // Originals come from the libX11 already in the process, the one
  // winex11.so is bound to (it is usually in a local scope, so RTLD_DEFAULT
  // would not find it). The handle is kept for the life of the process.
  void* x11 = dlopen("libX11.so.6", RTLD_NOW | RTLD_NOLOAD);
  if (x11 == nullptr) {
    log::debug("input filter: libX11 not loaded; not an X11 game");
    return false;
  }
  real_check_if_event = reinterpret_cast<CheckIfEvent>(dlsym(x11, "XCheckIfEvent"));
  real_warp_pointer = reinterpret_cast<WarpPointer>(dlsym(x11, "XWarpPointer"));
  real_query_pointer = reinterpret_cast<QueryPointer>(dlsym(x11, "XQueryPointer"));
  real_query_extension = reinterpret_cast<QueryExtension>(dlsym(x11, "XQueryExtension"));
  if (real_check_if_event == nullptr || real_warp_pointer == nullptr || real_query_pointer == nullptr) {
    log::error("input filter: libX11 lacks XCheckIfEvent/XWarpPointer/XQueryPointer");
    return false;
  }

  Target targets[] = {
      {"XCheckIfEvent", reinterpret_cast<void*>(&hook_check_if_event)},
      {"XWarpPointer", reinterpret_cast<void*>(&hook_warp_pointer)},
      {"XQueryPointer", reinterpret_cast<void*>(&hook_query_pointer)},
  };
  struct Context {
    Target* targets;
    size_t count;
    bool found = false;
    bool ok = false;
    std::string anticheat;
  } context{targets, std::size(targets), false, false, {}};

  // First pass: refuse if any anti-cheat module is loaded.
  dl_iterate_phdr(
      [](dl_phdr_info* info, size_t, void* data) {
        auto& ctx = *static_cast<Context*>(data);
        const std::string_view name = info->dlpi_name != nullptr ? info->dlpi_name : "";
        for (std::string_view module : kAnticheatModules) {
          if (contains_ignore_case(name, module)) {
            ctx.anticheat = name;
            return 1;
          }
        }
        return 0;
      },
      &context);
  if (!context.anticheat.empty()) {
    log::warn("input filter off: anti-cheat module loaded ({})", context.anticheat);
    return false;
  }

  dl_iterate_phdr(
      [](dl_phdr_info* info, size_t, void* data) {
        auto& ctx = *static_cast<Context*>(data);
        const std::string_view name = info->dlpi_name != nullptr ? info->dlpi_name : "";
        if (!name.ends_with("/winex11.so")) return 0;
        ctx.found = true;
        ctx.ok = patch_module(*info, ctx.targets, ctx.count);
        return 1;
      },
      &context);
  if (!context.found) {
    log::debug("input filter: no winex11.so in this process");
    return false;
  }
  if (!context.ok || targets[0].patched == 0) {
    log::warn("input filter: could not hook winex11.so; the game may still see input under the menu");
    return false;
  }
  log::info("input filter ready (XCheckIfEvent {}, XWarpPointer {}, XQueryPointer {} slots)",
            targets[0].patched, targets[1].patched, targets[2].patched);
  return true;
}

}  // namespace

bool install() {
  static const bool installed = install_once();
  installed_ok = installed;
  return installed;
}

void set_blocking(bool on) {
  if (on == blocking.load()) return;
  blocking = on;
  if (!on) {
    {
      std::lock_guard lock(snapshot_mutex);
      snapshot.valid = false;
    }
    if (installed_ok.load()) log_and_reset_stats();
  }
}

}  // namespace pupshade::input_filter
