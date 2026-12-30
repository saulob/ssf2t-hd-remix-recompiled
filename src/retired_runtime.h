#pragma once

#include <filesystem>
#include <map>
#include <string>
#include <system_error>
#include <vector>

#include "updater/sha256.h"

namespace ssf2t {

using RetiredFiles = std::multimap<std::string, std::string>;  // name without ".dll", SHA-256

inline const RetiredFiles& RetiredRuntimeFiles() {
  static const RetiredFiles files = {
      {"rexruntime", "123e41638130a988a30f30e9bd8a7f1f783717095040d37ce12493789af308df"},
      {"rexruntime", "f813b647cc8e87554fb8d6fbd8f2439ec843a5220cb823fec0b8f7412587a59c"},
      {"rexgpu-xenos", "ad3ffcbbaaeb59203683a65f7899facc319b4c41446719911e12f6206d5b41a0"},
      {"rexgpu-xenos", "467d6f9b5235ef66f710b8f63bb0f0216ab0171a6cdc77202eebf330f16b157c"},
  };
  return files;
}

// Deletes the modules of releases up to v0.4.0, which the updater leaves behind. A file with other contents is the player's.
// The full names stay out of the program: package-release.ps1 refuses one that refers to the old runtime.
inline std::vector<std::string> RemoveRetiredRuntime(const std::filesystem::path& folder,
                                                     const RetiredFiles& files = RetiredRuntimeFiles()) {
  std::vector<std::string> removed;
  for (const auto& [stem, hash] : files) {
    std::filesystem::path file = folder / stem;
    file += ".dll";
    std::error_code error;
    if (!std::filesystem::is_regular_file(std::filesystem::symlink_status(file, error))) continue;
    std::string unreadable;
    if (trg::update::Sha256FileHex(file, unreadable) != hash) continue;
    if (std::filesystem::remove(file, error) && !error) removed.push_back(file.filename().string());
  }
  return removed;
}

}  // namespace ssf2t
