#include "fx_catalog.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <set>

#include "log.hpp"

namespace pupshade::fx {
namespace {

constexpr int kMaxDepth = 6;
constexpr size_t kMaxFiles = 4096;

std::string lower(std::string text) {
  for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return text;
}

std::filesystem::path data_dir() {
  // Only absolute XDG paths count (XDG Base Directory spec).
  if (const char* xdg = std::getenv("XDG_DATA_HOME"); xdg != nullptr && xdg[0] == '/') {
    return std::filesystem::path(xdg) / "pupshade";
  }
  if (const char* home = std::getenv("HOME"); home != nullptr && home[0] == '/') {
    return std::filesystem::path(home) / ".local" / "share" / "pupshade";
  }
  return {};
}

/// Collects every directory under `root` (itself first) and, when `files` is
/// given, the .fx files with names relative to `root`.
void walk(const std::filesystem::path& root, std::vector<std::filesystem::path>& dirs,
          std::vector<CatalogFile>* files, std::set<std::string>& seen_names,
          std::set<std::filesystem::path>& seen_dirs) {
  std::error_code ec;
  if (!std::filesystem::is_directory(root, ec)) return;
  const std::filesystem::path canonical_root = std::filesystem::canonical(root, ec);
  if (ec || !seen_dirs.insert(canonical_root).second) return;
  dirs.push_back(root);
  const auto options = std::filesystem::directory_options::follow_directory_symlink |
                       std::filesystem::directory_options::skip_permission_denied;
  std::filesystem::recursive_directory_iterator it(root, options, ec);
  for (const std::filesystem::recursive_directory_iterator end; !ec && it != end; it.increment(ec)) {
    if (it.depth() >= kMaxDepth) {
      it.disable_recursion_pending();
      continue;
    }
    const std::filesystem::path& path = it->path();
    if (it->is_directory(ec)) {
      // A symlink loop or a folder reachable twice is walked once.
      const std::filesystem::path canonical = std::filesystem::canonical(path, ec);
      if (ec || !seen_dirs.insert(canonical).second) {
        it.disable_recursion_pending();
        ec.clear();
        continue;
      }
      dirs.push_back(path);
      continue;
    }
    if (files == nullptr || lower(path.extension().string()) != ".fx" || !it->is_regular_file(ec)) continue;
    if (files->size() >= kMaxFiles) {
      log::warn("fx: more than {} shader files; the rest are ignored", kMaxFiles);
      return;
    }
    std::string name = path.lexically_relative(root).generic_string();
    if (seen_names.insert(lower(name)).second) files->push_back({std::move(name), path});
  }
  if (ec) log::warn("fx: cannot read {}: {}", root.string(), ec.message());
}

}  // namespace

ShaderRoots default_roots(const std::filesystem::path& game_dir) {
  ShaderRoots roots;
  if (!game_dir.empty()) {
    roots.shaders.push_back(game_dir / "reshade-shaders" / "Shaders");
    roots.textures.push_back(game_dir / "reshade-shaders" / "Textures");
  }
  if (const std::filesystem::path data = data_dir(); !data.empty()) {
    roots.shaders.push_back(data / "shaders");
    roots.textures.push_back(data / "textures");
  }
  return roots;
}

Catalog scan(const ShaderRoots& roots) {
  Catalog catalog;
  std::set<std::string> seen_names;
  std::set<std::filesystem::path> seen_dirs;
  for (const auto& root : roots.shaders)
    walk(root, catalog.include_dirs, &catalog.files, seen_names, seen_dirs);
  // Packs often keep textures beside their shaders, so shader folders count too.
  catalog.texture_dirs = catalog.include_dirs;
  std::set<std::filesystem::path> seen_texture_dirs;
  for (const auto& dir : catalog.texture_dirs) {
    std::error_code ec;
    seen_texture_dirs.insert(std::filesystem::canonical(dir, ec));
  }
  std::vector<std::filesystem::path> texture_dirs;
  for (const auto& root : roots.textures) walk(root, texture_dirs, nullptr, seen_names, seen_texture_dirs);
  catalog.texture_dirs.insert(catalog.texture_dirs.begin(), texture_dirs.begin(), texture_dirs.end());
  std::sort(catalog.files.begin(), catalog.files.end(),
            [](const CatalogFile& a, const CatalogFile& b) { return lower(a.name) < lower(b.name); });
  return catalog;
}

std::optional<std::filesystem::path> Catalog::resolve(const std::string& name) const {
  const std::string wanted = lower(name);
  for (const CatalogFile& file : files) {
    if (lower(file.name) == wanted) return file.path;
  }
  const std::filesystem::path path(name);
  std::error_code ec;
  if (path.is_absolute() && lower(path.extension().string()) == ".fx" &&
      std::filesystem::is_regular_file(path, ec)) {
    return path;
  }
  return std::nullopt;
}

}  // namespace pupshade::fx
