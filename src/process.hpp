#pragma once

#include <string>
#include <string_view>

/// Who we are running inside. Under Proton the interesting name is the
/// Windows .exe, which shows up in argv[0] with backslashes, so every name is
/// reduced with base_name().
namespace pupshade::process {

struct Identity {
  std::string argv0;  // base name of argv[0]
  std::string comm;   // /proc/self/comm (kernel-truncated to 15 chars)
  std::string exe;    // base name of /proc/self/exe (wine64-preloader under Proton)
};

/// Reads the identity of the current process from /proc.
Identity current();

/// Last path component, splitting on both '/' and '\\'.
std::string_view base_name(std::string_view path);

/// True for compositor and Wine helper processes that present frames but are
/// not the game (gamescope, xalia.exe, explorer.exe, ...).
bool is_helper(const Identity& identity);

/// Best human-readable name for logs: argv0, then comm, then exe.
std::string_view label(const Identity& identity);

}  // namespace pupshade::process
