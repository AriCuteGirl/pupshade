# PupShade input helper: a small Windows DLL loaded into Proton games as
# dinput8.dll. Separate Meson project because it targets Windows (MinGW):
#   meson setup build/helper-x86_64 helper --cross-file cross/mingw-x86_64.ini
#   meson setup build/helper-i686 helper --cross-file cross/mingw-i686.ini
project(
  'pupshade-helper',
  'cpp',
  version: '0.0.1',
  license: 'MIT',
  meson_version: '>=1.0',
  default_options: ['cpp_std=c++20', 'warning_level=3', 'buildtype=release', 'b_ndebug=if-release'],
)

if host_machine.system() != 'windows'
  error('The input helper is a Windows DLL: configure it with cross/mingw-x86_64.ini or cross/mingw-i686.ini.')
endif

def_file = meson.current_source_dir() / 'dinput8.def'
link_args = ['-static', '-static-libgcc', '-static-libstdc++', def_file, '-Wl,--kill-at']
if host_machine.cpu_family() == 'x86'
  link_args += '-Wl,--enable-stdcall-fixup'  # dinput8.def names stdcall exports undecorated
endif
shared_library(
  'dinput8',
  'src/main.cpp',
  'src/hooks.cpp',
  name_prefix: '',
  cpp_args: ['-DPSAPI_VERSION=2', '-DWIN32_LEAN_AND_MEAN', '-DUNICODE', '-D_UNICODE', '-fno-exceptions'],
  # Self-contained: no MinGW runtime DLLs to ship next to the game.
  link_args: link_args,
  link_depends: files('dinput8.def'),
  install: true,
  install_tag: 'runtime',
  install_dir: get_option('datadir') / 'pupshade' / 'helper' / host_machine.cpu_family(),
)
