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

- M4 step 3 done in container: src/fx_catalog (shader folders: <cwd>/reshade-shaders/{Shaders,
  Textures} then $XDG_DATA_HOME/pupshade/{shaders,textures}; all subfolders are include and
  texture paths), [fx] in the TOML (chain of {file, technique, enabled}, fx.values per file,
  preset name), presets in ~/.config/pupshade/presets/<name>.toml. Effect::sync_fx follows
  the runtime's FX settings by version: loads only new files, keeps loaded ones, sets draw
  steps and uniform values, publishes fx::Status for the menu. Verified on Xvfb: game-folder
  SweetFX pack from a TOML chain, values applied, hot edit swaps effects with no reload of
  kept ones; validation 0 errors.

- M4 step 4 done in container: menu is a fixed 680x600 window with a left sidebar
  (Effects, Presets, Controls, Settings; master Effects switch at the bottom). Effects tab:
  chain rows (grip drag-drop onto any row, expand for uniforms, tags Didn't load / Loading /
  Needs depth, paw switch), Clarity card, Add shaders list with search. Presets: save with a
  typed name (X11 keymap polling gives text), list, load, Active chip. Settings: FPS/frame
  time, shader folders, rescan. Verified on Xvfb: toggle, reorder, add, type + save + load a
  preset, rescan all autosave to the game TOML; validation 0 errors.

- M5 decisions (owner, 2026-12-13, "all recommended"): depth = ReShade-style (full-size
  depth buffer with most draws, copied before clears); HUD = run effects when the game stops
  drawing 3D (per-game switch off); anti-cheat = PupShade off when EAC/BattlEye files are
  found, PUPSHADE_ALLOW_ANTICHEAT=1 overrides.
- M5 step 1 done: src/anticheat (game dir up to steamapps/common/<game>, 4 levels).
- HUD changed (owner picked "HUD boxes you draw in menu", 2026-12-13): DXVK draws HUD and
  3D in one render pass, so there is no clean cut point. Instead [hud] boxes (max 7, push
  constants); the Clarity/output pass loads the game frame and discards inside boxes.
- M5 depth done: src/depth (tracker, hooks, copy at end of pass), src/depth_input (copy ->
  chain R32F at chain size, rebind waits all frame fences), [depth] -> RESHADE_DEPTH_* macros
  (reload on change), Settings > Depth card, PupShade/DepthView.fx. Smoke test draws a D32
  pass; Xvfb app (/tmp/xapp, XAPP_DEPTH=1) showed 0.1..0.9 depth slope read back right.
- Test manifest for Xvfb runs: build/x86_64/tests/pupshade.test.json (the root one is the
  install manifest after a reconfigure).
- Shader maker (owner picked "stack building blocks"; nodes later): src/shader_maker (15 blocks,
  generate -> normal .fx with the recipe as `//@ ` TOML lines, parse reads it back), Create tab
  in ui.cpp, overlay apply_maker. Structure changes save + Runtime::request_fx_reload so the
  chain recompiles that file (ChainRequest::rebuild); value changes save after 800ms.
  Verified on Xvfb: create, add Tint/Pixelate (multi-pass), slider saves, reopen via Edit.

## Next
- Node editor (owner picked "blocks plus mix and masks", own canvas, no deps): Recipe.graph
  with game/output nodes and Block.inputs (ids, -1 unlinked) and pos; recipe version 2 only
  for graphs. GraphWriter: nodes inline as n<id> locals; the input of any Sample node gets a
  pass into an RGBA16F Tex<id>. Loops are cut, off nodes pass through. UI: node_editor in
  ui.cpp (full screen like the HUD editor), add_node splices after the selection.
  Verified on Xvfb: Game > Pixelate > Mix(centre mask) > Screen pixelates only the middle.
- Next for nodes: zoom (no native wheel), keyboard delete, undo.
- M5 test in Dying Light: Depth View near-dark/far-bright, Settings > Depth status, HUD boxes
  over the HUD. Untested on real DXVK: depth choice heuristics, D24S8 copies, NVIDIA.
- Possible: skip the depth conversion pass when no enabled effect uses depth (done: only
  loaded effects with uses_depth trigger it).
- Mouse wheel (owner picked "helper forwards wheel", 2026-12-13): the dinput8 helper adds
  hidden wheel turns (WM_MOUSEWHEEL, WM_INPUT, raw input buffer on 64-bit, DIMOUSESTATE lZ;
  first source seen wins) to HelperState::wheel; the layer feeds the delta to ImGui. Layer
  side verified on Xvfb by writing the page; helper compile-checked only (zig c++, both
  targets). Native Linux games have no wheel (would need libXi). Verify in Dying Light.

## Gotchas
- Depth is opt-in ([depth] enabled, PUPSHADE_DEPTH=1; read at vkCreateDevice) after the
  owner saw lag in Dying Light even with effects off. Likely cost: TRANSFER_SRC on depth
  images (can disable depth compression) and per-draw hooks. Copies now happen only when
  Effect::sync_depth calls want_copy() (consumed in end_frame). Not yet confirmed as the cause.
- X11 typing is keymap polling: xdotool `type` drops letters (press+release inside one
  frame). Real typing is fine; in tests hold each key (keydown, sleep, keyup).
- Don't wait on all frame fences after this frame's fence was reset (deadlock): sync_depth
  runs before the per-frame wait/reset in Effect::submit.
- Our own Cmd* calls go through device_.vk (next layer), so the depth tracker never counts them.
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
- A file chain entry with technique "" = every non-hidden technique of the file.
- Settings reload layers files over live values: deleting an fx value line by hand keeps
  the live value until restart.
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
- xdotool clicks on Xvfb need mousedown, sleep 0.3, mouseup: input is polled per frame and
  lavapipe frames are slow. Same for typed keys (keydown, sleep 0.12, keyup).
- Menu cursor = desktop theme (owner asked, 2026-12-13): src/cursor_theme parses Xcursor
  files (XCURSOR_THEME / kcminputrc / default index.theme, Inherits=, /run/host/usr under
  pressure-vessel); arrow, hand, text, move as ImGui user textures. Built-in pink arrow if
  none found.
- Clarity is off by default (owner asked, 2026-12-13): [clarity] enabled, added from Add
  shaders, removed with its X. Off = pass runs with 0/0 (bit-exact copy). Every chain row has
  an X to remove it; the expanded row keeps only Reset.
- Retro pack (owner asked, 2026-12-13): shaders/PupShade/{PS1,N64,Blocky,Handheld}.fx +
  Retro.fxh, self-contained (no ReShade.fxh), installed by meson to
  <datadir>/pupshade/shaders/PupShade. All compile and run on lavapipe, 0 errors.
- gamescope without -w/-h: X screen 1280x720 but the game window can be 1080p; the X
  pointer stops at the screen edge, so input maps the pointer over min(window, screen).
- ReShade.fxh declares a depth texture for every shader: "needs depth" = a pass samples it.
- xdotool keydown does not hold keys on Xvfb (released on exit); hold via an XTest client.
