# PupShade

Post-processing, overlays and an in-game menu for Linux games, as a Vulkan layer.
Works with native Vulkan games and with DirectX 9 to 12 games running under Proton
(through DXVK and VKD3D-Proton).

> **Status: M1, first effect.** One built-in effect, *Clarity* (contrast-adaptive
> sharpening plus vibrance), toggled with the **Home** key. The in-game menu arrives
> in M2. See [Roadmap](#roadmap).

## Requirements

- Linux x86_64 with a Vulkan driver (Mesa RADV/ANV or NVIDIA)
- Meson 1.0+, Ninja, GCC 13+ (C++20 `<format>`)
- Vulkan headers: `vulkan-headers` (Arch), `libvulkan-dev` (Debian/Ubuntu), `vulkan-headers` (Fedora)
- Shader compiler: `glslang` (Arch, Fedora), `glslang-tools` (Debian/Ubuntu)
- For 32-bit games: a 32-bit toolchain: `lib32-gcc-libs` (Arch), `g++-multilib` (Debian/Ubuntu),
  `glibc-devel.i686 libstdc++-devel.i686` (Fedora)

## Install (current user, no root)

```sh
git clone <this repo> pupshade && cd pupshade
./scripts/install-user.sh
```

This builds the 64-bit and 32-bit layers and installs them under `~/.local`:

| File | Purpose |
| --- | --- |
| `~/.local/lib/pupshade/libpupshade_layer.so` | 64-bit layer |
| `~/.local/lib32/pupshade/libpupshade_layer.so` | 32-bit layer |
| `~/.local/share/vulkan/implicit_layer.d/pupshade.{x86_64,i386}.json` | Loader manifests |

The layer is **dormant until you enable it per game**, so installing it changes nothing on its own.
Remove it with `./scripts/uninstall-user.sh`.

## Use with Steam and Proton

In Steam, open the game's **Properties > General > Launch Options** and set:

```sh
PUPSHADE=1 %command%
```

Works with Proton GE and Proton Experimental: the Steam Linux Runtime container
reads layers from `~/.local/share/vulkan/implicit_layer.d`.

| Variable | Effect |
| --- | --- |
| `PUPSHADE=1` | Enable the layer for this process |
| `DISABLE_PUPSHADE=1` | Force it off, even if `PUPSHADE=1` is set |
| `PUPSHADE_LOG=error\|warn\|info\|debug` | Log level (default `info`) |
| `PUPSHADE_LOG_FILE=/path/file.log` | Append the log to a file instead of stderr |
| `PUPSHADE_SHARPEN=0.6` | Sharpening strength, 0 to 1 |
| `PUPSHADE_VIBRANCE=0.3` | Vibrance, -1 (muted) to 1 (vivid) |
| `PUPSHADE_TOGGLE_KEY=Home` | Toggle key, any X11 key name (`F10`, `Scroll_Lock`, ...) |
| `PUPSHADE_START_OFF=1` | Start with effects off until the toggle key is pressed |

The toggle key is read from the game's X server (XWayland or gamescope). With a
pure Wayland window (`PROTON_ENABLE_WAYLAND=1`) there is no toggle yet and effects
stay on. PupShade stays out of helper processes such as gamescope itself and
Wine's `xalia.exe`.

To check it loaded, launch with `PUPSHADE=1 PUPSHADE_LOG_FILE=/tmp/pupshade.log %command%`
and look for a line like:

```
[pupshade info] VK_LAYER_PUPSHADE_pupshade_x86_64 0.0.1 active in 'Game.exe' (app 'Game.exe', engine 'DXVK')
[pupshade info] effect ready: 3 images, 1920x1080
```

Nothing in the log? Run with `VK_LOADER_DEBUG=layer` too and search Steam's output for `PUPSHADE`.

## Build and test (development)

```sh
meson setup build/x86_64
meson compile -C build/x86_64
meson test -C build/x86_64 --print-errorlogs

# 32-bit
meson setup build/i386 --cross-file cross/i386-linux.ini --libdir lib32
meson compile -C build/i386
```

The smoke tests load the freshly built layer through the real Vulkan loader, present
frames to a headless swapchain through the effect pass (Mesa lavapipe is enough,
no GPU needed), and run
under Khronos validation when it is installed. They also check that the layer stays
dormant without `PUPSHADE=1` and that `DISABLE_PUPSHADE=1` wins.

## Layout

```
src/layer.cpp       Loader entry point and Vulkan hooks
src/effect.*        The post-processing pass, pre-recorded per swapchain image
src/shaders/        GLSL sources, compiled to SPIR-V at build time
src/runtime.*       Process-wide state: config, helper-process check, toggle
src/hotkey.*        Toggle key via libX11, loaded at runtime
src/config.*        Settings from the environment
src/process.*       Process identity (game exe under Proton)
src/dispatch.*      Per-instance and per-device state, keyed by dispatch handle
src/vk_dispatch.hpp Next-layer device functions the layer calls
src/log.*           Logging (PUPSHADE_LOG, PUPSHADE_LOG_FILE)
layer/              Manifest template and exported-symbol list
cross/              Meson cross file for the 32-bit build
scripts/            User install and uninstall
tests/              Unit test and loader smoke tests
```

## Roadmap

1. **M0** Pass-through layer, 64 and 32-bit, packaging path. *(done)*
2. **M1** One built-in effect pass, hotkey toggle. *(done)*
3. **M2** In-game menu (Dear ImGui), mouse and keyboard.
4. **M3** Per-game TOML config, hot reload, errors in the menu.
5. **M4** ReShade FX effects.
6. **M5** Depth buffer access (flagged), anti-cheat guard.
7. **M6** Design polish: themes, presets, split-screen compare.

## Anti-cheat

Don't enable PupShade in online games with anti-cheat (EasyAntiCheat, BattlEye)
unless the game explicitly allows post-processing tools. A later milestone will
switch it off automatically in those games.

## Screenshots

Coming with the M2 menu.

## License

[MIT](LICENSE)
