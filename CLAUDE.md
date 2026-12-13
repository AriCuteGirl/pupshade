# PupShade

Vulkan layer for Linux games: post-processing effects, overlays, and an in-game menu.
Better-than-ReShade goals: Linux-first, Proton-aware, polished UI, creator-friendly packs.

## Decisions (owner approved)
- C++20, Meson. Own minimal dispatch (no vkroots yet). Dear ImGui for the menu (M2).
- Effects: ReShade FX first (vendored BSD-3 ReShadeFX compiler, M4), native Slang `.pfx` later.
- Vulkan only for now (covers DX9-12 via DXVK/VKD3D-Proton). OpenGL later.
- Targets: Proton GE latest + Proton Experimental, Mesa and NVIDIA, x86_64 + i386.
- Ask the owner before: new deps, visual style, anti-cheat behaviour changes.

## Conventions
- Google C++ style via .clang-format, 110 columns, snake_case functions/vars.
- Errors: never swallow; log with `log::error` and return a Vulkan error code.
- Only `vkNegotiateLoaderLayerInterfaceVersion` is exported (layer/exports.map); keep it that way.
- Hooks only intercept functions the next layer exposes (see GetDeviceProcAddr).

## Commands
- Build/test: `meson setup build/x86_64 && meson test -C build/x86_64 --print-errorlogs`
- 32-bit: `meson setup build/i386 --cross-file cross/i386-linux.ini --libdir lib32`
- Install for user: `./scripts/install-user.sh`
- Tests need a Vulkan loader + lavapipe (`mesa-vulkan-drivers`); validation used if installed.
- Build needs `glslangValidator` (shaders are compiled to SPIR-V headers at build time).
- Windows input helper: `meson setup build/helper-x86_64 helper --cross-file cross/mingw-x86_64.ini` (needs MinGW).
- third_party/imgui (v1.93.1), tomlplusplus (v3.5.1), reshadefx (ReShade v6.8.0, SPIR-V backend files only),
  stb (stb_image v2.34, 2186693) and spirv-headers (7845730, ReShade's submodule pin) are vendored unmodified; don't edit them, wrap them in src/.
- Settings: ~/.config/pupshade/games/<exe>.toml (saved by the menu), pupshade.toml (defaults); env overrides at start. Tests set XDG_CONFIG_HOME to a private dir.

## Plan
Architecture plan doc: https://claude.ai/artifact/VqCCdKPADbBXk6jP8MVNfH
