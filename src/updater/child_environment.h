#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace trg::update {

// The environment of a program that outlives this AppImage's mount: LD_LIBRARY_PATH must not go on naming that folder,
// which anyone can make again once it is gone.
inline std::vector<std::string> EnvironmentOutsideMount(const char* const* environment, const char* app_dir) {
  constexpr std::string_view kName = "LD_LIBRARY_PATH=";
  const std::string_view mount = app_dir ? app_dir : "";
  std::vector<std::string> result;
  for (; environment && *environment; ++environment) {
    const std::string_view entry(*environment);
    if (mount.empty() || !entry.starts_with(kName)) {
      result.emplace_back(entry);
      continue;
    }
    std::string kept;
    for (std::string_view rest = entry.substr(kName.size()); !rest.empty();) {
      const std::string_view folder = rest.substr(0, rest.find(':'));
      rest.remove_prefix(folder.size() == rest.size() ? rest.size() : folder.size() + 1);
      const bool inside = folder.starts_with(mount) && (folder.size() == mount.size() || folder[mount.size()] == '/');
      if (!folder.empty() && !inside) kept += (kept.empty() ? "" : ":") + std::string(folder);
    }
    if (!kept.empty()) result.push_back(std::string(kName) + kept);
  }
  return result;
}

}  // namespace trg::update
