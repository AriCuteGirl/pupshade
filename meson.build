project(
  'pupshade',
  'cpp',
  version: '0.0.1',
  license: 'MIT',
  license_files: 'LICENSE',
  meson_version: '>=1.0',
  default_options: [
    'cpp_std=c++20',
    'warning_level=3',
    'buildtype=debugoptimized',
    'b_ndebug=if-release',
  ],
)

cpp = meson.get_compiler('cpp')
if not cpp.has_header('vulkan/vk_layer.h')
  error('Vulkan headers not found: install libvulkan-dev (Debian/Ubuntu) or vulkan-headers (Arch).')
endif

# The loader picks the manifest whose library matches the game's bitness, so
# each architecture gets its own layer name, library dir and manifest.
layer_arch = host_machine.cpu_family() == 'x86' ? 'i386' : host_machine.cpu_family()
layer_name = 'VK_LAYER_PUPSHADE_pupshade_' + layer_arch
layer_install_dir = get_option('prefix') / get_option('libdir') / 'pupshade'

# Shaders are compiled to SPIR-V at build time and embedded as C arrays.
glslang = find_program('glslangValidator', required: true)
shader_headers = []
foreach shader : [
  ['src/shaders/fullscreen.vert', 'fullscreen_vert.h', 'kFullscreenVert'],
  ['src/shaders/clarity.frag', 'clarity_frag.h', 'kClarityFrag'],
  ['src/shaders/depth.frag', 'depth_frag.h', 'kDepthFrag'],
]
  shader_headers += custom_target(
    shader[1],
    input: shader[0],
    output: shader[1],
    command: [glslang, '-V', '--target-env', 'vulkan1.0', '--vn', shader[2], '-o', '@OUTPUT@', '@INPUT@'],
  )
endforeach

# Pure logic, shared with the unit tests.
core_sources = files(
  'src/anticheat.cpp',
  'src/config.cpp',
  'src/cursor_theme.cpp',
  'src/fx_catalog.cpp',
  'src/fx_compiler.cpp',
  'src/fx_uniforms.cpp',
  'src/keybind.cpp',
  'src/log.cpp',
  'src/process.cpp',
  'src/settings.cpp',
  'src/shader_maker.cpp',
)
# toml++ (MIT, vendored single header at v3.5.1) reads the settings files.
# ReShadeFX (BSD-3, vendored from ReShade v6.8.0) compiles .fx effects to
# SPIR-V; it needs spirv.hpp and GLSL.std.450.h from SPIRV-Headers (MIT).
core_inc = include_directories('third_party/tomlplusplus', 'third_party/reshadefx',
                               'third_party/spirv-headers', 'third_party/stb', is_system: true)
reshadefx = static_library(
  'reshadefx',
  files(
    'third_party/reshadefx/effect_codegen_spirv.cpp',
    'third_party/reshadefx/effect_expression.cpp',
    'third_party/reshadefx/effect_lexer.cpp',
    'third_party/reshadefx/effect_parser_exp.cpp',
    'third_party/reshadefx/effect_parser_stmt.cpp',
    'third_party/reshadefx/effect_preprocessor.cpp',
    'third_party/reshadefx/effect_symbol_table.cpp',
  ),
  include_directories: core_inc,
  gnu_symbol_visibility: 'hidden',
  pic: true,
  override_options: ['warning_level=0', 'werror=false'],
)

layer_sources = core_sources + files(
  'src/depth.cpp',
  'src/depth_input.cpp',
  'src/gpu_timer.cpp',
  'src/dispatch.cpp',
  'src/effect.cpp',
  'src/fonts.cpp',
  'src/fx_runtime.cpp',
  'src/input.cpp',
  'src/helper_channel.cpp',
  'src/input_filter.cpp',
  'src/layer.cpp',
  'src/overlay.cpp',
  'src/runtime.cpp',
  'src/ui.cpp',
) + shader_headers

# Dear ImGui (MIT, vendored at v1.93.1) draws the in-game menu. Its Vulkan
# backend resolves every function through our dispatch, never the loader.
imgui_args = ['-DIMGUI_IMPL_VULKAN_NO_PROTOTYPES', '-DIMGUI_DISABLE_OBSOLETE_FUNCTIONS']
imgui_inc = include_directories('third_party/imgui', 'third_party/imgui/backends', is_system: true)
imgui = static_library(
  'imgui',
  files(
    'third_party/imgui/imgui.cpp',
    'third_party/imgui/imgui_draw.cpp',
    'third_party/imgui/imgui_tables.cpp',
    'third_party/imgui/imgui_widgets.cpp',
    'third_party/imgui/backends/imgui_impl_vulkan.cpp',
  ),
  cpp_args: imgui_args,
  include_directories: imgui_inc,
  gnu_symbol_visibility: 'hidden',
  pic: true,
  override_options: ['warning_level=0', 'werror=false'],
)

exports_map = files('layer/exports.map')  # tracked so edits relink

layer = shared_library(
  'pupshade_layer',
  layer_sources,
  cpp_args: [
    '-DPUPSHADE_LAYER_NAME="' + layer_name + '"',
    '-DPUPSHADE_VERSION="' + meson.project_version() + '"',
    # Inter (SIL OFL 1.1) is embedded with .incbin; see src/fonts.cpp.
    '-DPUPSHADE_FONT_DIR="' + meson.current_source_dir() / 'assets' / 'fonts' + '"',
  ] + imgui_args,
  include_directories: [imgui_inc, core_inc],
  link_with: [imgui, reshadefx],
  gnu_symbol_visibility: 'hidden',
  # Games run inside the Steam Linux Runtime container, whose libstdc++ may be
  # older or newer than ours. Linking the C++ runtime statically (and keeping
  # its symbols private) removes that mismatch.
  dependencies: cpp.find_library('dl', required: false),
  link_args: [
    '-Wl,-z,defs',
    '-static-libstdc++',
    '-static-libgcc',
    '-Wl,--exclude-libs,ALL',
    '-Wl,--version-script,' + meson.current_source_dir() / 'layer' / 'exports.map',
  ],
  link_depends: exports_map,
  install: true,
  install_dir: layer_install_dir,
)

manifest_data = configuration_data({
  'LAYER_NAME': layer_name,
  'VERSION': meson.project_version(),
  'LIBRARY_PATH': layer_install_dir / 'libpupshade_layer.so',
})
configure_file(
  input: 'layer/pupshade.json.in',
  output: 'pupshade.' + layer_arch + '.json',
  configuration: manifest_data,
  install: true,
  install_dir: get_option('datadir') / 'vulkan' / 'implicit_layer.d',
)

subdir('tests')

# PupShade's own shaders (original, MIT): installed into the user shader folder,
# where the menu's Add shaders list finds them under PupShade/.
install_subdir('shaders/PupShade', install_dir: get_option('datadir') / 'pupshade' / 'shaders')
