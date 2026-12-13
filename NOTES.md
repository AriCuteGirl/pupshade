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
- M2 verified in Dying Light (owner, 2026-12-13): menu, drag, Delete toggle; with the
  dinput8 helper the game ignores mouse/keys while the menu is open and recovers on close.
- M3 done, verified in Dying Light by the owner 2026-12-13 (rebind + settings kept after restart).
  Per-game TOML settings (toml++ vendored, owner approved), autosave 1 s
  after the last change, hot reload (stat every 1 s), errors as a pink banner, Controls
  card with click-to-rebind (combos, Esc cancels, conflict notice). Verified on Xvfb:
  rebind to Ctrl+F9 saved; F9 alone ignored, Ctrl+F9 closes; bad file shows banner,
  fixed file clears it. Unit tests cover parse/save/reload on 64 and 32-bit.

- M4 in progress (owner approved 2026-12-13: vendored ReShadeFX v6.8.0 + SPIRV-Headers,
  shaders from ~/.local/share/pupshade/shaders + game-dir reshade-shaders, left sidebar menu,
  color-only, depth in M5). Step 1 done: src/fx_compiler compiles .fx to SPIR-V; unit tests
  on 64/32-bit. All .fx in reshade-shaders slim, SweetFX, prod80, qUINT compile; their SPIR-V
  passes spirv-val --target-env vulkan1.1 (208 modules).
- M4 step 2 done in container: src/fx_uniforms (uniform block, ui_* annotations, source
  values), src/fx_runtime (FxEffect GPU objects, FxChain back/color images, worker-thread
  load). stb_image vendored (owner approved 2026-12-13). PUPSHADE_FX=a.fx:b.fx loads files
  (temporary until step 3). Verified on Xvfb + lavapipe under validation (0 errors):
  SweetFX Technicolor2/Vignette/Cartoon, SMAA (visibly smoother edges), prod80 Bloom, LUT
  (neutral LUT = identical output); FX smoke test covers 4 effects + a broken one.

## Next
- M4 step 3: shader discovery (~/.local/share/pupshade/{shaders,textures}, game-dir
  reshade-shaders/{Shaders,Textures}; every Shaders dir is an include path), per-game effect
  order/enabled/uniform values in the game TOML, presets. Then 4: sidebar menu.
- Plan doc still needs: key rebinding (done in M3), anti-cheat safe mode (M5).
- M5 idea (owner interested): anti-cheat safe mode (no helper, no input filter, no depth
  online, badge in menu). Helper must not be used in EAC games (e.g. DBD).
- Polish ideas: real backdrop blur behind the glass (we already copy the frame),
  open/close animation, gamepad navigation.

## Gotchas
- ReShadeFX SPIR-V is version 1.3: needs a Vulkan 1.1 device (DXVK/VKD3D need 1.3 anyway).
  Bindings: set 0 binding 0 = uniform block, set 1 = combined samplers, set 2 = storage images;
  per-entry-point binding numbers are in pass.texture_bindings[].entry_point_binding.
- Strip a UTF-8 BOM before preprocessing (DisplayDepth.fx has one).
- FX shaders use D3D clip space: pass viewports have negative height (like ReShade's Vulkan
  backend). Without it the picture is upside down.
- Clarity is the output stage (chain color image -> swapchain), so it runs after all FX.
  Its default sharpen means "layer on, no FX" is not bit-exact; PUPSHADE_SHARPEN=0
  PUPSHADE_VIBRANCE=0 is (checked on Xvfb).
- Packs keep textures in a separate Textures dir; a missing `source` texture fails the
  effect with a message (a black LUT screen otherwise).
- Chain images are shared by all swapchain images: correct only because every submit is
  on the present queue and begins with an ALL_COMMANDS barrier.
- i386 x87: a float literal compares with extended precision (FLT_EVAL_METHOD 2); compare
  against a stored float in tests.
- ImGui asserts if SetCursorPos extends a window with no item after it: add a Dummy.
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
