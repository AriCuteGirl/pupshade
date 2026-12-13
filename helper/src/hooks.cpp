// Import-table hooks on user32 and vtable hooks on DirectInput devices.
//
// Only the game's own modules are patched (never system DLLs), and every hook
// calls straight through unless the menu is open. While it is open:
// - input messages (presses, motion, WM_INPUT) are removed from the queue;
//   releases still arrive, so nothing stays stuck down afterwards
// - DirectInput device state reads as idle and buffered data comes back empty
// - raw input buffers come back empty
// - wheel turns hidden this way go to the menu instead (see add_wheel)
// - the cursor reads as frozen where it was, and the game cannot move it
// - key state functions report every key up

#define DIRECTINPUT_VERSION 0x0800
#include <windows.h>
// windows.h first
#include <dinput.h>
#include <psapi.h>

#include <cstring>
#include <cwchar>

#include "helper.hpp"

namespace pupshade::helper {
namespace {

// ---- user32 replacements ------------------------------------------------

using PeekMessageFn = BOOL(WINAPI*)(LPMSG, HWND, UINT, UINT, UINT);
using GetMessageFn = BOOL(WINAPI*)(LPMSG, HWND, UINT, UINT);
using GetRawInputBufferFn = UINT(WINAPI*)(PRAWINPUT, PUINT, UINT);
using GetCursorPosFn = BOOL(WINAPI*)(LPPOINT);
using SetCursorPosFn = BOOL(WINAPI*)(int, int);
using GetKeyStateFn = SHORT(WINAPI*)(int);
using GetKeyboardStateFn = BOOL(WINAPI*)(PBYTE);
using GetRawInputDataFn = UINT(WINAPI*)(HRAWINPUT, UINT, LPVOID, PUINT, UINT);

struct User32 {
  PeekMessageFn peek_a, peek_w;
  GetMessageFn get_a, get_w;
  GetRawInputBufferFn raw_buffer;
  GetCursorPosFn get_cursor;
  SetCursorPosFn set_cursor;
  GetKeyStateFn async_key, key;
  GetKeyboardStateFn keyboard;
  GetRawInputDataFn raw_data;  // not hooked; optional, only to read the wheel
} user32{};

/// Logs once which ways the game reads input, so a missing wheel can be traced.
void note_path(volatile LONG* seen, const char* what) {
  if (InterlockedExchange(seen, 1) == 0)
    log_line("info", "hiding %s from the game while the menu is open", what);
}
volatile LONG seen_messages = 0, seen_raw_buffer = 0, seen_di_state = 0, seen_di_data = 0, seen_wm_wheel = 0;

// ---- wheel ---------------------------------------------------------------
// Hidden input is dropped, but the menu still wants the wheel, which the Linux
// layer cannot see by polling X. These pass hidden wheel turns to it.

/// Wheel delta in one raw input record, or 0.
int raw_wheel(const RAWINPUT& input) {
  if (input.header.dwType != RIM_TYPEMOUSE) return 0;
  if ((input.data.mouse.usButtonFlags & RI_MOUSE_WHEEL) == 0) return 0;
  return static_cast<SHORT>(input.data.mouse.usButtonData);
}

/// Called for a message that is being hidden from the game.
void forward_wheel(const MSG& msg) {
  note_path(&seen_messages, "window messages");
  if (msg.message == WM_MOUSEWHEEL) {
    note_path(&seen_wm_wheel, "WM_MOUSEWHEEL");
    add_wheel(WheelSource::Message, GET_WHEEL_DELTA_WPARAM(msg.wParam));
  } else if (msg.message == WM_INPUT && user32.raw_data != nullptr) {
    RAWINPUT input{};
    UINT size = sizeof(input);
    const UINT read = user32.raw_data(reinterpret_cast<HRAWINPUT>(msg.lParam), RID_INPUT, &input, &size,
                                      sizeof(RAWINPUTHEADER));
    if (read != static_cast<UINT>(-1) && read >= sizeof(RAWINPUTHEADER)) {
      add_wheel(WheelSource::RawInput, raw_wheel(input));
    }
  }
}

/// Messages hidden from the game while the menu is open. Releases are kept.
bool is_blocked_message(UINT message) {
  switch (message) {
    case WM_INPUT:
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
    case WM_CHAR:
    case WM_SYSCHAR:
    case WM_DEADCHAR:
    case WM_SYSDEADCHAR:
    case WM_MOUSEMOVE:
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
    case WM_RBUTTONDOWN:
    case WM_RBUTTONDBLCLK:
    case WM_MBUTTONDOWN:
    case WM_MBUTTONDBLCLK:
    case WM_XBUTTONDOWN:
    case WM_XBUTTONDBLCLK:
    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL:
    case WM_NCMOUSEMOVE:
    case WM_NCLBUTTONDOWN:
    case WM_NCLBUTTONDBLCLK:
    case WM_NCRBUTTONDOWN:
    case WM_NCRBUTTONDBLCLK:
    case WM_NCMBUTTONDOWN:
    case WM_NCMBUTTONDBLCLK:
    case WM_NCXBUTTONDOWN:
    case WM_NCXBUTTONDBLCLK:
      return true;
    default:
      return false;
  }
}

BOOL peek_filtered(PeekMessageFn real, LPMSG msg, HWND hwnd, UINT min, UINT max, UINT remove) {
  for (;;) {
    const BOOL found = real(msg, hwnd, min, max, remove);
    if (!found || !is_blocked_message(msg->message) || !input_blocked()) return found;
    forward_wheel(*msg);
    // Hidden: take it off the queue (if PM_NOREMOVE left it there) and look again.
    if ((remove & PM_REMOVE) == 0) {
      MSG discard;
      real(&discard, hwnd, msg->message, msg->message, PM_REMOVE | (remove & ~PM_REMOVE & ~PM_NOYIELD));
    }
  }
}

BOOL WINAPI hook_peek_a(LPMSG msg, HWND hwnd, UINT min, UINT max, UINT remove) {
  return peek_filtered(user32.peek_a, msg, hwnd, min, max, remove);
}
BOOL WINAPI hook_peek_w(LPMSG msg, HWND hwnd, UINT min, UINT max, UINT remove) {
  return peek_filtered(user32.peek_w, msg, hwnd, min, max, remove);
}

BOOL get_filtered(GetMessageFn real, LPMSG msg, HWND hwnd, UINT min, UINT max) {
  for (;;) {
    const BOOL result = real(msg, hwnd, min, max);
    if (result <= 0 || !is_blocked_message(msg->message) || !input_blocked()) return result;
    forward_wheel(*msg);
  }
}

BOOL WINAPI hook_get_a(LPMSG msg, HWND hwnd, UINT min, UINT max) {
  return get_filtered(user32.get_a, msg, hwnd, min, max);
}
BOOL WINAPI hook_get_w(LPMSG msg, HWND hwnd, UINT min, UINT max) {
  return get_filtered(user32.get_w, msg, hwnd, min, max);
}

UINT WINAPI hook_raw_buffer(PRAWINPUT data, PUINT size, UINT header_size) {
  const UINT count = user32.raw_buffer(data, size, header_size);
  // Size queries (null buffer) and errors pass through; data is drained and dropped.
  if (data == nullptr || count == static_cast<UINT>(-1) || !input_blocked()) return count;
  note_path(&seen_raw_buffer, "the raw input buffer");
#ifdef _WIN64
  // 32-bit games get WOW64-shaped records here; not worth parsing for a wheel.
  const RAWINPUT* record = data;
  for (UINT i = 0; i < count; ++i) {
    add_wheel(WheelSource::RawInput, raw_wheel(*record));
    // NEXTRAWINPUTBLOCK, spelled out: records are 8-byte aligned on 64-bit.
    const auto next = reinterpret_cast<ULONG_PTR>(record) + record->header.dwSize;
    record = reinterpret_cast<const RAWINPUT*>((next + 7) & ~static_cast<ULONG_PTR>(7));
  }
#endif
  return 0;
}

/// Cursor position the game keeps seeing while the menu is open.
POINT frozen_cursor{};
volatile LONG cursor_frozen = 0;

BOOL WINAPI hook_get_cursor(LPPOINT point) {
  if (!input_blocked()) {
    InterlockedExchange(&cursor_frozen, 0);
    return user32.get_cursor(point);
  }
  if (InterlockedCompareExchange(&cursor_frozen, 1, 0) == 0) user32.get_cursor(&frozen_cursor);
  if (point == nullptr) return FALSE;
  *point = frozen_cursor;
  return TRUE;
}

BOOL WINAPI hook_set_cursor(int x, int y) {
  if (input_blocked()) return TRUE;  // the menu owns the pointer
  return user32.set_cursor(x, y);
}

SHORT WINAPI hook_async_key(int key) { return input_blocked() ? 0 : user32.async_key(key); }
SHORT WINAPI hook_key(int key) { return input_blocked() ? 0 : user32.key(key); }

BOOL WINAPI hook_keyboard(PBYTE keys) {
  const BOOL ok = user32.keyboard(keys);
  if (ok && keys != nullptr && input_blocked()) ZeroMemory(keys, 256);
  return ok;
}

struct ImportHook {
  const char* name;
  void* hook;
};

const ImportHook kUser32Hooks[] = {
    {"PeekMessageA", reinterpret_cast<void*>(&hook_peek_a)},
    {"PeekMessageW", reinterpret_cast<void*>(&hook_peek_w)},
    {"GetMessageA", reinterpret_cast<void*>(&hook_get_a)},
    {"GetMessageW", reinterpret_cast<void*>(&hook_get_w)},
    {"GetRawInputBuffer", reinterpret_cast<void*>(&hook_raw_buffer)},
    {"GetCursorPos", reinterpret_cast<void*>(&hook_get_cursor)},
    {"SetCursorPos", reinterpret_cast<void*>(&hook_set_cursor)},
    {"GetAsyncKeyState", reinterpret_cast<void*>(&hook_async_key)},
    {"GetKeyState", reinterpret_cast<void*>(&hook_key)},
    {"GetKeyboardState", reinterpret_cast<void*>(&hook_keyboard)},
};

bool load_user32() {
  HMODULE module = GetModuleHandleW(L"user32.dll");
  if (module == nullptr) module = LoadLibraryW(L"user32.dll");
  if (module == nullptr) return false;
  // Through void(*)(): the one cast GCC accepts between unrelated function types.
  auto get = [module](const char* name) {
    return reinterpret_cast<void (*)()>(GetProcAddress(module, name));
  };
  user32.peek_a = reinterpret_cast<PeekMessageFn>(get("PeekMessageA"));
  user32.peek_w = reinterpret_cast<PeekMessageFn>(get("PeekMessageW"));
  user32.get_a = reinterpret_cast<GetMessageFn>(get("GetMessageA"));
  user32.get_w = reinterpret_cast<GetMessageFn>(get("GetMessageW"));
  user32.raw_buffer = reinterpret_cast<GetRawInputBufferFn>(get("GetRawInputBuffer"));
  user32.get_cursor = reinterpret_cast<GetCursorPosFn>(get("GetCursorPos"));
  user32.set_cursor = reinterpret_cast<SetCursorPosFn>(get("SetCursorPos"));
  user32.async_key = reinterpret_cast<GetKeyStateFn>(get("GetAsyncKeyState"));
  user32.key = reinterpret_cast<GetKeyStateFn>(get("GetKeyState"));
  user32.keyboard = reinterpret_cast<GetKeyboardStateFn>(get("GetKeyboardState"));
  user32.raw_data = reinterpret_cast<GetRawInputDataFn>(get("GetRawInputData"));
  return user32.peek_a && user32.peek_w && user32.get_a && user32.get_w && user32.raw_buffer &&
         user32.get_cursor && user32.set_cursor && user32.async_key && user32.key && user32.keyboard;
}

// ---- patching -----------------------------------------------------------

bool write_pointer(void** slot, void* value) {
  DWORD old_protect = 0;
  if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old_protect)) return false;
  InterlockedExchangePointer(slot, value);
  VirtualProtect(slot, sizeof(void*), old_protect, &old_protect);
  return true;
}

/// True for modules under the Windows directory (user32, dinput8, ...).
bool is_system_module(HMODULE module) {
  wchar_t module_path[MAX_PATH];
  wchar_t windows_dir[MAX_PATH];
  const DWORD length = GetModuleFileNameW(module, module_path, MAX_PATH);
  const UINT windows_length = GetWindowsDirectoryW(windows_dir, MAX_PATH);
  if (length == 0 || length >= MAX_PATH || windows_length == 0 || windows_length >= MAX_PATH) return true;
  return _wcsnicmp(module_path, windows_dir, windows_length) == 0;
}

/// Points `module`'s user32 imports at our hooks. Returns how many changed.
int patch_imports(HMODULE module) {
  auto* base = reinterpret_cast<BYTE*>(module);
  const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
  if (dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
  const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
  if (nt->Signature != IMAGE_NT_SIGNATURE) return 0;
  const IMAGE_DATA_DIRECTORY& directory = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
  if (directory.VirtualAddress == 0) return 0;

  int patched = 0;
  for (auto* entry = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + directory.VirtualAddress);
       entry->Name != 0; ++entry) {
    if (_stricmp(reinterpret_cast<const char*>(base + entry->Name), "user32.dll") != 0) continue;
    if (entry->OriginalFirstThunk == 0) continue;  // no names to match against
    auto* names = reinterpret_cast<IMAGE_THUNK_DATA*>(base + entry->OriginalFirstThunk);
    auto* slots = reinterpret_cast<IMAGE_THUNK_DATA*>(base + entry->FirstThunk);
    for (; names->u1.AddressOfData != 0; ++names, ++slots) {
      if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
      const auto* by_name = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData);
      for (const ImportHook& hook : kUser32Hooks) {
        if (std::strcmp(reinterpret_cast<const char*>(by_name->Name), hook.name) != 0) continue;
        auto** slot = reinterpret_cast<void**>(&slots->u1.Function);
        if (*slot != hook.hook && write_pointer(slot, hook.hook)) ++patched;
      }
    }
  }
  return patched;
}

// ---- DirectInput --------------------------------------------------------

// COM vtable slots (dinput.h order).
constexpr int kCreateDevice = 3;    // IDirectInput8
constexpr int kGetDeviceState = 9;  // IDirectInputDevice8
constexpr int kGetDeviceData = 10;

using CreateDeviceFn = HRESULT(STDMETHODCALLTYPE*)(void*, REFGUID, void**, IUnknown*);
using GetDeviceStateFn = HRESULT(STDMETHODCALLTYPE*)(void*, DWORD, void*);
using GetDeviceDataFn = HRESULT(STDMETHODCALLTYPE*)(void*, DWORD, void*, DWORD*, DWORD);

/// Original method per patched vtable. ANSI and wide interfaces, and Wine's
/// device kinds, each have their own vtable; a handful is plenty.
struct VtableOriginal {
  void** vtable;
  void* original;
};
constexpr int kMaxVtables = 16;
VtableOriginal create_device_originals[kMaxVtables];
VtableOriginal state_originals[kMaxVtables];
VtableOriginal data_originals[kMaxVtables];
CRITICAL_SECTION vtable_lock;
INIT_ONCE vtable_lock_once = INIT_ONCE_STATIC_INIT;

BOOL CALLBACK init_vtable_lock(INIT_ONCE*, void*, void**) {
  InitializeCriticalSection(&vtable_lock);
  return TRUE;
}

void* original_for(VtableOriginal* table, void* object) {
  void** vtable = *static_cast<void***>(object);
  for (int i = 0; i < kMaxVtables; ++i) {
    if (table[i].vtable == vtable) return table[i].original;
  }
  return nullptr;
}

/// Replaces `object`'s vtable entry `index` with `hook`, once per vtable.
void hook_method(VtableOriginal* table, void* object, int index, void* hook) {
  InitOnceExecuteOnce(&vtable_lock_once, init_vtable_lock, nullptr, nullptr);
  EnterCriticalSection(&vtable_lock);
  void** vtable = *static_cast<void***>(object);
  bool known = false;
  int free_slot = -1;
  for (int i = 0; i < kMaxVtables; ++i) {
    if (table[i].vtable == vtable) known = true;
    if (table[i].vtable == nullptr && free_slot < 0) free_slot = i;
  }
  if (!known && free_slot >= 0 && vtable[index] != hook) {
    table[free_slot] = {vtable, vtable[index]};
    if (!write_pointer(&vtable[index], hook)) table[free_slot] = {};
  }
  LeaveCriticalSection(&vtable_lock);
}

HRESULT STDMETHODCALLTYPE hook_get_device_state(void* self, DWORD size, void* data) {
  auto real = reinterpret_cast<GetDeviceStateFn>(original_for(state_originals, self));
  if (real == nullptr) return E_FAIL;
  const HRESULT result = real(self, size, data);
  if (SUCCEEDED(result) && data != nullptr && input_blocked()) {
    note_path(&seen_di_state, "DirectInput device state");
    // A mouse in the default relative mode reports wheel turns since the last read in lZ.
    if (size == sizeof(DIMOUSESTATE) || size == sizeof(DIMOUSESTATE2)) {
      add_wheel(WheelSource::DirectInput, static_cast<int>(static_cast<const DIMOUSESTATE*>(data)->lZ));
    }
    ZeroMemory(data, size);
    // Joystick POVs read 0 as "up"; centred is 0xFFFFFFFF. DIJOYSTATE puts the
    // four POVs right after 8 LONG axes.
    if (size == sizeof(DIJOYSTATE) || size == sizeof(DIJOYSTATE2)) {
      auto* pov = reinterpret_cast<DWORD*>(static_cast<BYTE*>(data) + 8 * sizeof(LONG));
      for (int i = 0; i < 4; ++i) pov[i] = 0xFFFFFFFF;
    }
  }
  return result;
}

/// Mouse devices the game created, so buffered data can be read as mouse data
/// (offset 8 is the wheel only in the mouse formats).
void* volatile mouse_devices[kMaxVtables];

void remember_mouse(void* device) {
  for (auto& slot : mouse_devices) {
    if (InterlockedCompareExchangePointer(&slot, device, nullptr) == nullptr) return;
  }
}

bool is_mouse(void* device) {
  for (void* slot : mouse_devices) {
    if (slot == device) return true;
  }
  return false;
}

bool is_mouse_guid(REFGUID guid) {
  // GUID_SysMouse, GUID_SysMouseEm and GUID_SysMouseEm2, spelled out to avoid dxguid.
  static const GUID kMice[] = {
      {0x6F1D2B60, 0xD5A0, 0x11CF, {0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00}},
      {0x6F1D2B80, 0xD5A0, 0x11CF, {0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00}},
      {0x6F1D2B81, 0xD5A0, 0x11CF, {0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00}},
  };
  for (const GUID& mouse : kMice) {
    if (std::memcmp(&guid, &mouse, sizeof(GUID)) == 0) return true;
  }
  return false;
}

HRESULT STDMETHODCALLTYPE hook_get_device_data(void* self, DWORD object_size, void* data, DWORD* count,
                                               DWORD flags) {
  auto real = reinterpret_cast<GetDeviceDataFn>(original_for(data_originals, self));
  if (real == nullptr) return E_FAIL;
  const HRESULT result = real(self, object_size, data, count, flags);
  // The buffer is drained as usual, then reported empty.
  if (SUCCEEDED(result) && count != nullptr && input_blocked()) {
    note_path(&seen_di_data,
              is_mouse(self) ? "DirectInput buffered mouse data" : "DirectInput buffered data");
    // Peeking (DIGDD_PEEK) leaves the data queued; count it when it is taken.
    if (data != nullptr && (flags & DIGDD_PEEK) == 0 && object_size >= sizeof(DIDEVICEOBJECTDATA_DX3) &&
        is_mouse(self)) {
      for (DWORD i = 0; i < *count; ++i) {
        const auto* item =
            reinterpret_cast<const DIDEVICEOBJECTDATA_DX3*>(static_cast<const BYTE*>(data) + i * object_size);
        if (item->dwOfs == DIMOFS_Z) add_wheel(WheelSource::DirectInput, static_cast<LONG>(item->dwData));
      }
    }
    *count = 0;
  }
  return result;
}

HRESULT STDMETHODCALLTYPE hook_create_device(void* self, REFGUID guid, void** device, IUnknown* outer) {
  auto real = reinterpret_cast<CreateDeviceFn>(original_for(create_device_originals, self));
  if (real == nullptr) return E_FAIL;
  const HRESULT result = real(self, guid, device, outer);
  if (SUCCEEDED(result) && device != nullptr && *device != nullptr) {
    if (is_mouse_guid(guid)) remember_mouse(*device);
    hook_method(state_originals, *device, kGetDeviceState, reinterpret_cast<void*>(&hook_get_device_state));
    hook_method(data_originals, *device, kGetDeviceData, reinterpret_cast<void*>(&hook_get_device_data));
  }
  return result;
}

bool user32_ready = false;

}  // namespace

void hook_direct_input(void* direct_input) {
  hook_method(create_device_originals, direct_input, kCreateDevice,
              reinterpret_cast<void*>(&hook_create_device));
}

void install_import_hooks() {
  static bool logged_failure = false;
  if (!user32_ready) user32_ready = load_user32();
  if (!user32_ready) {
    if (!logged_failure) log_line("error", "user32 functions missing; window input is not hidden");
    logged_failure = true;
    return;
  }

  HMODULE modules[1024];
  DWORD needed = 0;
  if (!K32EnumProcessModules(GetCurrentProcess(), modules, sizeof(modules), &needed)) return;
  const DWORD count = needed / sizeof(HMODULE) < 1024 ? needed / sizeof(HMODULE) : 1024;
  HMODULE self = nullptr;
  GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                     reinterpret_cast<LPCWSTR>(&install_import_hooks), &self);
  int patched = 0;
  for (DWORD i = 0; i < count; ++i) {
    if (modules[i] == self || is_system_module(modules[i])) continue;
    patched += patch_imports(modules[i]);
  }
  if (patched > 0) log_line("info", "hooked %d window-input imports", patched);
}

}  // namespace pupshade::helper
