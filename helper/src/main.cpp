// DLL entry, dinput8 proxy exports, shared state and logging.

#include <windows.h>
// windows.h first
#include <unknwn.h>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>

#include "../../src/helper_channel.hpp"
#include "helper.hpp"

// Lets scripts/install-helper.sh recognise its own file before replacing it.
extern "C" __attribute__((used)) const char pupshade_helper_marker[] = "PupShade input helper v1";

namespace pupshade::helper {
namespace {

HMODULE real_module = nullptr;
volatile LONG state_ready = 0;
const pupshade::HelperState* state = nullptr;
DWORD next_attempt_ms = 0;
CRITICAL_SECTION map_lock;

/// Reads this process's Linux pid from /proc/self/stat through Wine's \\?\unix
/// path prefix. Returns 0 when not running under Wine.
unsigned long unix_pid() {
  HANDLE file = CreateFileW(L"\\\\?\\unix\\proc\\self\\stat", GENERIC_READ, FILE_SHARE_READ, nullptr,
                            OPEN_EXISTING, 0, nullptr);
  if (file == INVALID_HANDLE_VALUE) return 0;
  char buffer[32] = {};
  DWORD read = 0;
  const BOOL ok = ReadFile(file, buffer, sizeof(buffer) - 1, &read, nullptr);
  CloseHandle(file);
  return ok ? std::strtoul(buffer, nullptr, 10) : 0;
}

/// Maps the layer's state page, if the layer has created it yet.
void try_map_state() {
  wchar_t runtime_dir[512];
  const DWORD length = GetEnvironmentVariableW(L"XDG_RUNTIME_DIR", runtime_dir, 512);
  const unsigned long pid = unix_pid();
  if (length == 0 || length >= 512 || runtime_dir[0] != L'/' || pid == 0) return;

  wchar_t path[600];
  std::swprintf(path, 600, L"\\\\?\\unix%ls/pupshade-%lu.state", runtime_dir, pid);
  for (wchar_t* c = path + 8; *c != 0; ++c) {
    if (*c == L'/') *c = L'\\';
  }
  HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            nullptr, OPEN_EXISTING, 0, nullptr);
  if (file == INVALID_HANDLE_VALUE) return;  // layer not up yet (or not loaded)
  HANDLE mapping =
      CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, sizeof(pupshade::HelperState), nullptr);
  CloseHandle(file);
  if (mapping == nullptr) return;
  void* view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, sizeof(pupshade::HelperState));
  CloseHandle(mapping);
  if (view == nullptr) return;
  const auto* mapped = static_cast<const pupshade::HelperState*>(view);
  if (mapped->magic != pupshade::HelperState::kMagic || mapped->version != pupshade::HelperState::kVersion) {
    log_line("error", "state file has an unexpected format; is the layer the same version as the helper?");
    UnmapViewOfFile(view);
    return;
  }
  state = mapped;
  InterlockedExchange(&state_ready, 1);
  log_line("info", "input helper connected to the layer");
}

}  // namespace

bool input_blocked() {
  if (state_ready == 0) {
    const DWORD now = GetTickCount();
    if (static_cast<LONG>(now - next_attempt_ms) < 0) return false;
    EnterCriticalSection(&map_lock);
    if (state_ready == 0 && static_cast<LONG>(now - next_attempt_ms) >= 0) {
      next_attempt_ms = now + 1000;
      try_map_state();
    }
    LeaveCriticalSection(&map_lock);
    if (state_ready == 0) return false;
  }
  return state->block_input != 0;
}

void log_line(const char* level, const char* format, ...) {
  wchar_t log_path[512];
  const DWORD length = GetEnvironmentVariableW(L"PUPSHADE_LOG_FILE", log_path, 512);
  if (length == 0 || length >= 512 || log_path[0] != L'/') return;
  wchar_t path[600];
  std::swprintf(path, 600, L"\\\\?\\unix%ls", log_path);
  for (wchar_t* c = path + 8; *c != 0; ++c) {
    if (*c == L'/') *c = L'\\';
  }

  char message[512];
  int used = std::snprintf(message, sizeof(message), "[pupshade %s] helper: ", level);
  va_list args;
  va_start(args, format);
  used += std::vsnprintf(message + used, sizeof(message) - used - 1, format, args);
  va_end(args);
  if (used > static_cast<int>(sizeof(message)) - 2) used = sizeof(message) - 2;
  message[used++] = '\n';

  HANDLE file = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                            0, nullptr);
  if (file == INVALID_HANDLE_VALUE) return;
  DWORD written = 0;
  WriteFile(file, message, static_cast<DWORD>(used), &written, nullptr);
  CloseHandle(file);
}

HMODULE real_dinput8() { return real_module; }

}  // namespace pupshade::helper

namespace {

using namespace pupshade::helper;

template <typename Fn>
Fn real_export(const char* name) {
  if (real_dinput8() == nullptr) return nullptr;
  return reinterpret_cast<Fn>(reinterpret_cast<void (*)()>(GetProcAddress(real_dinput8(), name)));
}

DWORD WINAPI watch_thread(void*) {
  // Outside the loader lock: safe to walk modules and patch imports. Patch now,
  // then again each time the menu opens to catch modules loaded since.
  install_import_hooks();
  bool was_blocked = false;
  for (;;) {
    const bool blocked = input_blocked();
    if (blocked && !was_blocked) install_import_hooks();
    was_blocked = blocked;
    Sleep(250);
  }
}

}  // namespace

extern "C" {

// Proxy exports, named in dinput8.def.
HRESULT WINAPI pupshade_DirectInput8Create(HINSTANCE instance, DWORD version, REFIID riid, void** out,
                                           IUnknown* outer) {
  using Fn = HRESULT(WINAPI*)(HINSTANCE, DWORD, REFIID, void**, IUnknown*);
  static const Fn real = real_export<Fn>("DirectInput8Create");
  if (real == nullptr) return E_FAIL;
  const HRESULT result = real(instance, version, riid, out, outer);
  if (SUCCEEDED(result) && out != nullptr && *out != nullptr) hook_direct_input(*out);
  return result;
}

HRESULT WINAPI pupshade_DllCanUnloadNow() {
  using Fn = HRESULT(WINAPI*)();
  static const Fn real = real_export<Fn>("DllCanUnloadNow");
  return real != nullptr ? real() : S_FALSE;
}

HRESULT WINAPI pupshade_DllGetClassObject(REFCLSID clsid, REFIID riid, void** out) {
  using Fn = HRESULT(WINAPI*)(REFCLSID, REFIID, void**);
  static const Fn real = real_export<Fn>("DllGetClassObject");
  return real != nullptr ? real(clsid, riid, out) : CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT WINAPI pupshade_DllRegisterServer() { return E_NOTIMPL; }
HRESULT WINAPI pupshade_DllUnregisterServer() { return E_NOTIMPL; }

BOOL WINAPI DllMain(HINSTANCE self, DWORD reason, void*) {
  if (reason != DLL_PROCESS_ATTACH) return TRUE;
  DisableThreadLibraryCalls(self);
  InitializeCriticalSection(&pupshade::helper::map_lock);

  wchar_t system_dir[MAX_PATH];
  const UINT length = GetSystemDirectoryW(system_dir, MAX_PATH);
  if (length > 0 && length < MAX_PATH - 16) {
    std::wcscat(system_dir, L"\\dinput8.dll");
    pupshade::helper::real_module = LoadLibraryW(system_dir);
  }
  if (pupshade::helper::real_module == nullptr || pupshade::helper::real_module == self) {
    pupshade::helper::real_module = nullptr;
    log_line("error", "cannot load the system dinput8.dll; DirectInput will not work");
  }
  log_line("info", "input helper loaded");
  if (HANDLE thread = CreateThread(nullptr, 0, watch_thread, nullptr, 0, nullptr)) CloseHandle(thread);
  return TRUE;
}

}  // extern "C"
