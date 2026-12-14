# Unit tests run everywhere; the smoke tests need a Vulkan loader and a
# driver with VK_EXT_headless_surface (Mesa lavapipe works in CI).
unit_test = executable('unit_test', 'unit_test.cpp', core_sources,
  include_directories: [include_directories('../src'), core_inc], link_with: reshadefx,
  cpp_args: ['-DPUPSHADE_TEST_FX_DIR="' + meson.current_source_dir() / 'fx' + '"',
             '-DPUPSHADE_SOURCE_DIR="' + meson.project_source_root() + '"'])
test('unit', unit_test)

vulkan_dep = dependency('vulkan', required: false)
if not vulkan_dep.found() or meson.is_cross_build()
  subdir_done()
endif

# A manifest pointing at the freshly built library. The smoke test installs it
# into a private XDG_DATA_HOME before the loader starts, so a PupShade the user
# installed in ~/.local is never picked up instead.
configure_file(
  input: '../layer/pupshade.json.in',
  output: 'pupshade.test.json',
  configuration: configuration_data({
    'LAYER_NAME': layer_name,
    'VERSION': meson.project_version(),
    'LIBRARY_PATH': layer.full_path(),
  }),
)
# Designated initializers leave unnamed members zeroed, which is what Vulkan
# create-infos want; GCC warns about it anyway.
# fullscreen_vert.h: the layer's own vertex shader doubles as the "game" geometry.
smoke = executable('smoke_test', 'smoke_test.cpp', shader_headers[0], dependencies: vulkan_dep,
  cpp_args: ['-Wno-missing-field-initializers'])

here = meson.current_build_dir()
manifest = here / 'pupshade.test.json'
# A private config dir: tests never read or write the user's real settings.
base_env = {'PUPSHADE_LOG': 'debug', 'XDG_CONFIG_HOME': here / 'config'}

test('layer active with PUPSHADE=1', smoke,
  args: [layer_name, manifest, here / 'active', 'active'],
  env: base_env + {'PUPSHADE': '1', 'PUPSHADE_LOG_FILE': here / 'active' / 'pupshade.log'},
  depends: layer, is_parallel: false)
test('menu open draws over the effect', smoke,
  args: [layer_name, manifest, here / 'menu', 'menu'],
  env: base_env + {'PUPSHADE': '1', 'PUPSHADE_MENU_OPEN': '1', 'PUPSHADE_LOG_FILE': here / 'menu' / 'pupshade.log'},
  depends: layer, is_parallel: false)
test('menu open with effects off', smoke,
  args: [layer_name, manifest, here / 'menu-only', 'menu'],
  env: base_env + {'PUPSHADE': '1', 'PUPSHADE_MENU_OPEN': '1', 'PUPSHADE_START_OFF': '1',
                   'PUPSHADE_LOG_FILE': here / 'menu-only' / 'pupshade.log'},
  depends: layer, is_parallel: false)
fx_dir = meson.current_source_dir() / 'fx'
test('ReShade FX effects run', smoke,
  args: [layer_name, manifest, here / 'fx', 'fx'],
  env: base_env + {'PUPSHADE': '1', 'PUPSHADE_DEPTH': '1', 'PUPSHADE_LOG_FILE': here / 'fx' / 'pupshade.log',
                   'PUPSHADE_FX': ':'.join([fx_dir / 'two_pass.fx', fx_dir / 'uniforms.fx', fx_dir / 'depth.fx',
                                            fx_dir / 'textured.fx', fx_dir / 'broken.fx'])},
  depends: layer, is_parallel: false, timeout: 60)
test('layer dormant without PUPSHADE', smoke,
  args: [layer_name, manifest, here / 'dormant', 'dormant'],
  env: base_env + {'PUPSHADE_LOG_FILE': here / 'dormant' / 'pupshade.log'},
  depends: layer, is_parallel: false)
test('DISABLE_PUPSHADE wins over PUPSHADE', smoke,
  args: [layer_name, manifest, here / 'disabled', 'dormant'],
  env: base_env + {'PUPSHADE': '1', 'DISABLE_PUPSHADE': '1', 'PUPSHADE_LOG_FILE': here / 'disabled' / 'pupshade.log'},
  depends: layer, is_parallel: false)
