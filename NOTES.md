# Notes

## Status
- M0 verified on owner's PC: Dying Light (DX11, DXVK, Proton, inside gamescope).
- M1 done in container: Clarity effect (CAS-style sharpen + vibrance), Home toggle via
  runtime-loaded libX11, helper processes skipped (gamescope, xalia.exe, Wine services).
  Tests: unit + 3 loader smoke tests pass under Khronos validation (64-bit); 32-bit runs
  the effect (no 32-bit validation here); toggle verified on Xvfb with an XTest key hold.
- M1 verified in Dying Light (owner log: effect ready 1920x1080, End/Home toggles).
- M2 done in container: Dear ImGui menu, "soft glass, pink accent", macOS title-bar dots,
  paw switch, own cursor. Home = menu, Delete = effects (owner has a 60% keyboard, no End). 6 tests pass
  under validation incl. 2 menu tests; 32-bit smoke with menu open passes; Xvfb + XTest:
  Home opens, clicking the switch turns effects off, End on, Esc closes.
- NOT yet verified on a real GPU/game: owner to test M2 in Dying Light.

## Next
- Owner: rebuild, press Home in Dying Light, try sliders, send log + screenshot.
- M3: per-game TOML config (save slider values), hot reload, errors shown in the menu.
- Polish ideas: real backdrop blur behind the glass (we already copy the frame),
  open/close animation, gamepad navigation.

## Gotchas
- Dying Light under gamescope gets mouse input via DirectInput from another Wine process
  (no X input reaches the game's own connection), so the X filter cannot block it.
  helper/ (dinput8.dll proxy, owner approved 2026-12-13, MinGW dep) hides DirectInput,
  input messages, raw input buffers, cursor and key state while
  $XDG_RUNTIME_DIR/pupshade-<exe>.state says block (keyed by exe name: /proc/self from Windows code is wineserver). Tested on Wine 9 in the container
  (wine64 crashes unless run with `env -i`); not yet in Proton.
- Under Wine the game can own the X pointer grab (ClipCursor), so our XGrabPointer fails.
  input_filter rebinds winex11.so's XCheckIfEvent/XWarpPointer/XQueryPointer GOT slots
  (owner approved 2026-12-13): drops presses/motion, keeps releases (no stuck keys),
  blocks warps, freezes the game's cursor. Off with anti-cheat modules loaded or
  PUPSHADE_INPUT_FILTER=0. Tested on Xvfb with a fake winex11.so (64/32-bit, lazy and
  full RELRO); not yet in a real Proton game.
- Loader 1.3.275 ignores VK_IMPLICIT_LAYER_PATH; tests use a private XDG_DATA_HOME instead.
- VK_NULL_HANDLE is `0ULL` on 32-bit: never pass it where a dispatchable handle type is deduced.
- GCC warns on designated initializers that skip members; tests pass -Wno-missing-field-initializers.
- Static libstdc++ built on a new distro pulls new glibc symbols (2.38 here). Fine for local
  builds (pressure-vessel uses the newer host glibc); release builds should use the Steam
  Runtime SDK image.
- Under Proton, program_invocation_short_name can be empty; use process::label().
- Command buffers the layer allocates need vkSetDeviceLoaderData.
- Effect + menu command buffers are re-recorded every present (one per image, guarded by a
  fence). The effect and menu render passes must stay compatible: both use
  present_pass_dependency() (validation flags differing dependencies).
- ImGui is vendored at v1.93.1: GetWindowContentRegionMax and ImDrawFlags_RoundCorners* are
  gone; AddPolyline takes (thickness, flags). Cards are auto-height child windows.
- ImGui's software cursor did not show; ui::draw_cursor draws our own.
- Menu preview for screenshots: an Xlib + Vulkan test app on Xvfb (not in the repo).
- xdotool keydown does not hold keys on Xvfb (released on exit); hold via an XTest client.
