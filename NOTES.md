# Notes

## Status
- M0 done: pass-through layer, 64 + 32-bit, user install script, CI workflow.
- Verified in container (Ubuntu 24.04, loader 1.3.275, lavapipe): 4/4 tests pass with
  Khronos validation; 32-bit layer loads and sees swapchain + presents (no 32-bit validation);
  mixed install (both manifests) loads only the matching arch.
- NOT yet verified on real games / Proton. Owner to run `PUPSHADE=1 %command%`.

## Next
- Owner: test M0 in one DXVK game (Proton GE + Experimental) and one native Vulkan game.
- M1: copy swapchain image, one built-in pass, hotkey toggle.

## Gotchas
- Loader 1.3.275 ignores VK_IMPLICIT_LAYER_PATH; tests use a private XDG_DATA_HOME instead.
- VK_NULL_HANDLE is `0ULL` on 32-bit: never pass it where a dispatchable handle type is deduced.
- GCC warns on designated initializers that skip members; tests pass -Wno-missing-field-initializers.
- Static libstdc++ built on a new distro pulls new glibc symbols (2.38 here). Fine for local
  builds (pressure-vessel uses the newer host glibc); release builds should use the Steam
  Runtime SDK image.
- License not chosen yet.
