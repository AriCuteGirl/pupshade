# PupShade

Post-processing, overlays and an in-game menu for Linux games, as a Vulkan layer.
Works with native Vulkan games and with DirectX 9 to 12 games running under Proton
(through DXVK and VKD3D-Proton).

> **Status: M6, design polish.** Runs ReShade `.fx` shaders (optionally with the game's depth),
> the built-in *Clarity*, presets, HUD boxes, split-screen compare, a GPU cost meter, menu
> themes, an on-screen status/FPS pill, and a shader maker with blocks or nodes. Press **Home**
> for the menu, **Delete** to toggle effects. See [Roadmap](#roadmap).

![PupShade menu over Dying Light: the Effects tab with Horror on](docs/screenshots/menu.jpg)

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

### Settings

The menu saves what you change, per game, about a second after you change it:

```
~/.config/pupshade/games/<game>.exe.toml   saved by the menu (one per game)
~/.config/pupshade/pupshade.toml           your defaults for every game (never written)
```

```toml
[effects]
enabled = true

[clarity]
sharpen = 0.6    # 0 to 1
vibrance = 0.3   # -1 to 1

[depth]                # how the game stores depth (Settings > Depth)
reversed = true
upside_down = false
logarithmic = false
far_plane = 1000.0

[hud]                  # boxes effects leave alone (Effects > Keep the HUD clean)
enabled = true
boxes = [[0.0, 0.85, 0.25, 1.0]]   # left, top, right, bottom in 0..1 of the screen

[keys]
menu = "Home"          # X11 key names, optionally with Ctrl+, Shift+, Alt+, Super+
effects = "Delete"     # e.g. "Ctrl+F10"
```

Edit a file while the game runs and the change applies within a second. If a file has a
mistake, the menu shows a pink note with the line number and keeps the values it had.
To rebind a key in game, open **Controls** in the menu, click the key and press the new
one (or a combo like Ctrl+F10). Esc cancels.

### ReShade shaders

PupShade runs ReShade FX (`.fx`) shaders. Put shader packs in either place:

```
<game folder>/reshade-shaders/Shaders and /Textures   just this game (the ReShade layout)
~/.local/share/pupshade/shaders and /textures         every game
```

Pick and order them in the menu's **Effects** tab, or in the game's file:

```toml
[fx]
chain = [
  { file = "SweetFX/Vibrance.fx", technique = "", enabled = true },  # "" = every technique
  { file = "SMAA.fx", technique = "SMAA", enabled = true },
]

[fx.values."SweetFX/Vibrance.fx"]
Vibrance = 0.25
```

In the menu, drag a row's grip to reorder, click its name for its settings, and use
**Add shaders** at the bottom of the tab to search the shader folders. **Settings** shows
the folders and looks again for new files.

PupShade also installs its own retro pack into `~/.local/share/pupshade/shaders/PupShade`
(original, MIT): **PS1** (240 lines, 15-bit colour, the PS1 dither), **N64** (smeared
low-res, 16-bit colour), **Blocky** (chunky blocks with bevels and outlines) and
**Handheld** (four dithered shades, four palettes). They change the picture, not the
geometry, so the PS1's wobbly polygons are out of reach. **Horror** turns any game cold, drained
and dark, with fog that swallows the distance (needs depth), grain and a flickering light;
**Depth View** shows the game's depth for checking Settings > Depth.

The installer also adds ready-made presets (it never overwrites one you changed):
**Dying Light Horror** is Horror tuned to stay playable, with readable shadows, fog past
melee range and no flicker.

Save the current list as a preset in the **Presets** tab. Presets are the same `[fx]`
table in `~/.config/pupshade/presets/<name>.toml`, so they can be shared.

### Depth

Depth is **off by default**: watching every draw, and making the game's depth buffers
copyable, can cost frames in some games. Turn on *Read the game's depth* in **Settings >
Depth** (or launch with `PUPSHADE_DEPTH=1`) and restart the game. Even then the copy only
happens on frames where an enabled shader reads depth.

Shaders that use depth (depth of field, MXAO, fog, outlines) get the game's own depth
buffer: PupShade watches the game draw, picks the full-size depth buffer with the most
draws (like ReShade) and copies it before the game clears it. **Settings > Depth** shows
which one it found. To check it, add **Depth View** from the PupShade pack: near things
should be dark and far things bright. If it looks inverted or flipped, switch
*Reversed* or *Upside down* (these are ReShade's `RESHADE_DEPTH_INPUT_*` settings).

### Menu colours

**Settings > Menu colours** switches the menu between Pink, Midnight, Mint and Mono. The
choice is shared by every game (`~/.config/pupshade/menu.toml`). The Effects tab also shows
what each shader costs on the GPU, and PupShade's total.

### Make your own shader

The **Create** tab builds a shader from blocks, no code needed. Name it, click *Create*,
then add blocks like Tint, Vignette, Glow or Pixelate. They run top to bottom; drag the
grip to reorder, the switch to bypass one, the X to remove. Changes show in game as you
make them. *Delete* in Your shaders removes one (it asks first). Each shader is a normal ReShade `.fx` file in
`~/.local/share/pupshade/shaders/My Shaders/`, so you can share it or keep editing it later.

For more control, click **Node editor**. It opens full screen over the game, so you
see every change live. Your blocks become nodes wired from **Game** to **Screen**. Drag
from a dot to wire it, and drag empty space to look around. **Add node** puts the new node
after the selected one. **Mix** blends two pictures (normal, add, screen, multiply,
overlay, soft light) through a mask. The masks pick bright or dark parts, a distance
range, edges, the centre of the screen or one colour, and you can invert or combine
them. For example, pixelate only the middle of the screen, or glow only on the
brightest parts. A shader that is still one straight line goes back to the block list.

### On-screen status and FPS

**Settings > On-screen status** shows a small pill in game that says whether effects are
on: only when you press the effects key (the default), always, or never. It can also show
your FPS, and it sits in any corner or at the top or bottom centre. Shared by every game
(`~/.config/pupshade/menu.toml`).

### Compare

Flip **Compare** at the bottom of the menu's sidebar to split the screen: the game's own
picture on the left, your effects on the right. Drag the round grip to move the line. It
only shows while the menu is open, so it never gets in the way while you play.

### Keep the HUD clean

Effects normally run over the whole picture, HUD included. In **Effects > Keep the HUD
clean**, click *Draw boxes* and drag boxes over the health bar, minimap or chat: inside
them the game's picture shows without effects, so text stays sharp. Drag a box to move
it, a corner to resize, the X to remove. Up to 7 boxes, saved per game.

### Environment variables

Launch options override the files for that session (they are written back only once
you change something in the menu).

| Variable | Effect |
| --- | --- |
| `PUPSHADE=1` | Enable the layer for this process |
| `DISABLE_PUPSHADE=1` | Force it off, even if `PUPSHADE=1` is set |
| `PUPSHADE_LOG=error\|warn\|info\|debug` | Log level (default `info`) |
| `PUPSHADE_LOG_FILE=/path/file.log` | Append the log to a file instead of stderr |
| `PUPSHADE_SHARPEN=0.6` | Sharpening strength, 0 to 1 |
| `PUPSHADE_VIBRANCE=0.3` | Vibrance, -1 (muted) to 1 (vivid) |
| `PUPSHADE_MENU_KEY=Home` | Menu key: an X11 key name (`F10`, `Insert`, ...), combos like `Ctrl+F10` |
| `PUPSHADE_TOGGLE_KEY=Delete` | Effects on/off key, same format |
| `PUPSHADE_START_OFF=1` | Start with effects off until the toggle key is pressed |
| `PUPSHADE_MENU_OPEN=1` | Start with the menu open |
| `PUPSHADE_DEPTH=1` | Read the game's depth, same as Settings > Depth (costs some speed) |
| `PUPSHADE_ALLOW_ANTICHEAT=1` | Override the anti-cheat guard: run even in games that ship EasyAntiCheat or BattlEye. **Ban risk**, see below |
| `PUPSHADE_INPUT_FILTER=0` | Don't hide input from Proton games while the menu is open |
| `PUPSHADE_FX=/a/Vibrance.fx:/b/SMAA.fx` | Load these ReShade FX files, every technique on (preview; the menu replaces it) |

> **About `PUPSHADE_ALLOW_ANTICHEAT=1`:** PupShade normally switches itself off when it finds
> EasyAntiCheat or BattlEye in a game. This variable overrides that. Anti-cheat may see any
> graphics layer as cheating, so playing online with it **can get your account banned**. Only
> use it offline, or in games whose developers say post-processing tools are allowed, and never
> add the input helper (dinput8.dll) to those games.

In the menu: mouse, or arrow keys, Tab, Space and Enter. Esc or the menu key closes it.
While it is open the menu takes the keyboard and mouse, so the game does not see
them. Under Proton this works by filtering Wine's X11 input inside the game process
(off automatically when an EasyAntiCheat or BattlEye module is loaded).

Many Proton games (DirectInput, raw input) get the mouse outside X, so they also
need the small **input helper**, a Windows DLL installed into the game's folder:

```sh
scripts/install-helper.sh "/path/to/steamapps/common/Dying Light"
```

then add `WINEDLLOVERRIDES=dinput8=n,b` to the front of the launch options. It
forwards everything to Wine's own dinput8 and only hides input while the menu
is open; the mouse wheel goes to the menu then, so it scrolls. Remove it with `--uninstall`. Building it needs MinGW (Arch:
`mingw-w64-gcc`, Debian/Ubuntu: `mingw-w64`); `install-user.sh` builds it when
MinGW is installed. Don't use it in games with anti-cheat.

Keys and the pointer are read from the game's X server (XWayland or gamescope).
Under gamescope, pass your display size (`gamescope -w 1920 -h 1080 -W 1920 -H 1080 ...`):
without `-w/-h` the game gets a 1280x720 X screen and the menu pointer moves 1.5x faster.
With a pure Wayland window (`PROTON_ENABLE_WAYLAND=1`) there are no hotkeys or menu
yet and effects stay on. PupShade stays out of helper processes such as gamescope itself and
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
frames to a headless swapchain through the effect pass and the menu (Mesa lavapipe
is enough, no GPU needed), and run
under Khronos validation when it is installed. They also check that the layer stays
dormant without `PUPSHADE=1` and that `DISABLE_PUPSHADE=1` wins.

## Layout

```
src/layer.cpp       Loader entry point and Vulkan hooks
src/effect.*        Per-present work: effect pass, then the menu on top
src/overlay.*       Menu renderer: Dear ImGui context and Vulkan backend
src/ui.*            Menu design: theme tokens, widgets, layout
src/fonts.*         Inter, embedded into the library at build time
src/fx_compiler.*   ReShade FX (.fx) to SPIR-V, via the vendored ReShadeFX compiler
src/fx_uniforms.*   FX uniform block: UI annotations, user values, timer/frame/mouse sources
src/anticheat.*     Spots EasyAntiCheat / BattlEye next to the game
src/cursor_theme.*  Reads the desktop's Xcursor theme for the menu's pointer
src/fx_catalog.*    Shader folders, file names, the effect state the menu shows
src/fx_runtime.*    FX on the GPU: textures, passes, the effect chain, background loading
src/shaders/        GLSL sources, compiled to SPIR-V at build time
src/runtime.*       Process-wide state: config, hotkeys, live settings, frame timing
src/input.*         Keyboard and pointer via libX11, loaded at runtime
src/input_filter.*  Hides input from Wine while the menu is open (winex11 import hooks)
src/helper_channel.* Shared "menu open" flag for the Windows input helper
helper/             Windows input helper DLL (MinGW, separate Meson project)
src/settings.*      Per-game TOML settings: load, atomic save, change detection
src/keybind.*       Hotkey names and combos ("Ctrl+F10")
src/config.*        Start-up settings: files, then environment overrides
src/process.*       Process identity (game exe under Proton)
src/dispatch.*      Per-instance and per-device state, keyed by dispatch handle
src/vk_dispatch.hpp Next-layer device functions the layer calls
src/log.*           Logging (PUPSHADE_LOG, PUPSHADE_LOG_FILE)
layer/              Manifest template and exported-symbol list
cross/              Meson cross file for the 32-bit build
scripts/            User install and uninstall
tests/              Unit test and loader smoke tests
third_party/imgui/  Dear ImGui v1.93.1 (MIT), unmodified
third_party/tomlplusplus/  toml++ v3.5.1 (MIT), single header, unmodified
third_party/reshadefx/  ReShadeFX compiler from ReShade v6.8.0 (BSD-3), SPIR-V backend only, unmodified
third_party/stb/    stb_image.h v2.34 (public domain / MIT), unmodified
third_party/spirv-headers/  spirv.hpp + GLSL.std.450.h from SPIRV-Headers 7845730 (MIT), unmodified
assets/fonts/       Inter (SIL OFL 1.1)
```

## Roadmap

1. **M0** Pass-through layer, 64 and 32-bit, packaging path. *(done)*
2. **M1** One built-in effect pass, hotkey toggle. *(done)*
3. **M2** In-game menu (Dear ImGui), mouse and keyboard. *(done)*
4. **M3** Per-game TOML config, hot reload, errors in the menu, key rebinding. *(done)*
5. **M4** ReShade FX effects, tabbed menu, presets. *(done)*
6. **M5** Depth buffer access, HUD boxes, anti-cheat guard. *(done, testing)*
7. **M6** Design polish: themes, split-screen compare, cost meter, shader maker. *(in progress)*

## Anti-cheat

PupShade switches itself off in games that ship EasyAntiCheat or BattlEye (it looks for
their files in the game's folder, up to the game's root), and logs why. Anti-cheat can
treat a graphics layer as cheating. If a game explicitly allows post-processing tools,
`PUPSHADE_ALLOW_ANTICHEAT=1` in its launch options runs PupShade anyway, at your own risk.
Never put the input helper (dinput8.dll) into such a game.

## License

PupShade is [MIT](LICENSE). Bundled: [Dear ImGui](third_party/imgui/LICENSE.txt) (MIT),
[toml++](third_party/tomlplusplus/LICENSE) (MIT), the
[ReShadeFX compiler](third_party/reshadefx/LICENSE.md) (BSD-3-Clause),
[SPIRV-Headers](third_party/spirv-headers/LICENSE) (MIT),
[stb_image](third_party/stb/LICENSE) (public domain / MIT) and the [Inter](assets/fonts/OFL.txt) typeface (SIL Open Font License 1.1).
