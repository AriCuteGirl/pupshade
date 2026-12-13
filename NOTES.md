# Notes

## Status
- M0 verified on owner's PC: Dying Light (DX11, DXVK, Proton, inside gamescope).
- M1 done in container: Clarity effect (CAS-style sharpen + vibrance), Home toggle via
  runtime-loaded libX11, helper processes skipped (gamescope, xalia.exe, Wine services).
  Tests: unit + 3 loader smoke tests pass under Khronos validation (64-bit); 32-bit runs
  the effect (no 32-bit validation here); toggle verified on Xvfb with an XTest key hold.
- NOT yet verified on a real GPU/game: owner to test in Dying Light.

## Next
- Owner: rebuild, run Dying Light, press Home to compare, send log.
- M2: Dear ImGui menu (ask owner about visual direction first).

## Gotchas
- Loader 1.3.275 ignores VK_IMPLICIT_LAYER_PATH; tests use a private XDG_DATA_HOME instead.
- VK_NULL_HANDLE is `0ULL` on 32-bit: never pass it where a dispatchable handle type is deduced.
- GCC warns on designated initializers that skip members; tests pass -Wno-missing-field-initializers.
- Static libstdc++ built on a new distro pulls new glibc symbols (2.38 here). Fine for local
  builds (pressure-vessel uses the newer host glibc); release builds should use the Steam
  Runtime SDK image.
- Under Proton, program_invocation_short_name can be empty; use process::label().
- Command buffers the layer allocates need vkSetDeviceLoaderData.
- Effect command buffers are pre-recorded per image with SIMULTANEOUS_USE; settings changes
  (M3 hot reload) must re-record them.
- xdotool keydown does not hold keys on Xvfb (released on exit); hold via an XTest client.
