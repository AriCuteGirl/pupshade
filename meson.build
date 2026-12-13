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

layer_sources = files(
  'src/dispatch.cpp',
  'src/layer.cpp',
  'src/log.cpp',
)

exports_map = files('layer/exports.map')  # tracked so edits relink

layer = shared_library(
  'pupshade_layer',
  layer_sources,
  cpp_args: [
    '-DPUPSHADE_LAYER_NAME="' + layer_name + '"',
    '-DPUPSHADE_VERSION="' + meson.project_version() + '"',
  ],
  gnu_symbol_visibility: 'hidden',
  # Games run inside the Steam Linux Runtime container, whose libstdc++ may be
  # older or newer than ours. Linking the C++ runtime statically (and keeping
  # its symbols private) removes that mismatch.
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
