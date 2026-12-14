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
pupshade::HelperState* state = nullptr;
/// The first WheelSource that reported a wheel; only it counts after that.
volatile LONG wheel_source = 0;
DWORD next_attempt_ms = 0;
CRITICAL_SECTION map_lock;

/// The game's key in the shared file name: its .exe base name, sanitized the
/// same way the layer does it.
bool exe_key(char* out, DWORD size) {
  wchar_t path[MAX_PATH];
  const DWORD length = GetModuleFileNameW(nullptr, path, MAX_PATH);
  if (length == 0 || length >= MAX_PATH) return false;
  const wchar_t* name = path;
  for (const wchar_t* c = path; *c != 0; ++c) {
    if (*c == L'\\' || *c == L'/') name = c + 1;
  }
  if (WideCharToMultiByte(CP_UTF8, 0, name, -1, out, static_cast<int>(size), nullptr, nullptr) == 0)
    return false;
  pupshade::sanitize_key(out);
  return out[0] != 0;
}

/// Reads /proc/self/status through Wine's \\?\unix prefix. Used only for the
/// uid, which wineserver shares with the game.
bool read_proc_status(char* buffer, DWORD size) {
  HANDLE file = CreateFileW(L"\\\\?\\unix\\proc\\self\\status", GENERIC_READ, FILE_SHARE_READ, nullptr,
                            OPEN_EXISTING, 0, nullptr);
  if (file == INVALID_HANDLE_VALUE) return false;
  DWORD read = 0;
  const BOOL ok = ReadFile(file, buffer, size - 1, &read, nullptr);
  CloseHandle(file);
  buffer[ok ? read : 0] = 0;
  return ok && read > 0;
}

/// The layer's runtime dir: XDG_RUNTIME_DIR if Wine passed it through, else
/// /run/user/<uid> (what it is on systemd desktops).
bool runtime_dir(wchar_t* out, DWORD size) {
  const DWORD length = GetEnvironmentVariableW(L"XDG_RUNTIME_DIR", out, size);
  if (length > 0 && length < size && out[0] == L'/') return true;
  char status[2048];
  if (!read_proc_status(status, sizeof(status))) return false;
  const char* uid = std::strstr(status, "\nUid:");
  if (uid == nullptr) return false;
  std::swprintf(out, size, L"/run/user/%lu", std::strtoul(uid + 5, nullptr, 10));
  return true;
}

/// Logs `what` the first time it happens, so a retry loop stays quiet.
void log_once(LONG* flag, const char* level, const char* what) {
  if (InterlockedExchange(flag, 1) == 0) log_line(level, "%s", what);
}

/// Maps the layer's state page, if the layer has created it yet.
void try_map_state() {
  static LONG no_dir = 0, no_key = 0, no_file = 0;
  wchar_t dir[512];
  if (!runtime_dir(dir, 512)) {
    log_once(&no_dir, "error", "cannot find the runtime dir (XDG_RUNTIME_DIR); cannot reach the layer");
    return;
  }
  char key[160];
  if (!exe_key(key, sizeof(key))) {
    log_once(&no_key, "error", "cannot get the game's .exe name; cannot reach the layer");
    return;
  }

  wchar_t path[600];
  std::swprintf(path, 600, L"\\\\?\\unix%ls/pupshade-%hs.state", dir, key);
  for (wchar_t* c = path + 8; *c != 0; ++c) {
    if (*c == L'/') *c = L'\\';
  }
  HANDLE file =
      CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                  nullptr, OPEN_EXISTING, 0, nullptr);
  if (file == INVALID_HANDLE_VALUE) {
    // Normal until the layer's first frame; logged once in case it never appears.
    if (InterlockedExchange(&no_file, 1) == 0) {
      log_line("info", "waiting for %ls/pupshade-%s.state (error %lu)", dir, key, GetLastError());
    }
    return;
  }
  HANDLE mapping =
      CreateFileMappingW(file, nullptr, PAGE_READWRITE, 0, sizeof(pupshade::HelperState), nullptr);
  CloseHandle(file);
  if (mapping == nullptr) return;
  void* view = MapViewOfFile(mapping, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(pupshade::HelperState));
  CloseHandle(mapping);
  if (view == nullptr) return;
  auto* mapped = static_cast<pupshade::HelperState*>(view);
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

void add_wheel(WheelSource source, int delta) {
  if (delta == 0 || state_ready == 0) return;
  const LONG id = static_cast<LONG>(source);
  // A game can read the same wheel turn as a message, raw input and DirectInput;
  // counting only the first kind seen keeps one notch one notch.
  const LONG first = InterlockedCompareExchange(&wheel_source, id, 0);
  if (first != 0 && first != id) return;
  if (first == 0) {
    static const char* const kNames[] = {"", "window messages", "raw input", "DirectInput"};
    log_line("info", "menu wheel: reading it from %s", kNames[id >= 1 && id <= 3 ? id : 0]);
  }
  static_assert(sizeof(LONG) == sizeof(state->wheel));
  InterlockedExchangeAdd(reinterpret_cast<volatile LONG*>(&state->wheel), delta);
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
