#pragma once

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace ssf2t::test {

inline std::string ReadUnixText(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  std::ostringstream text;
  text << in.rdbuf();
  std::string out = text.str();
  std::erase(out, '\r');
  return out;
}

inline std::string BaselineValue(const std::filesystem::path& root, const std::string& key) {
  std::istringstream lines(ReadUnixText(root / "patches/rexglue-sdk/baseline.env"));
  for (std::string line; std::getline(lines, line);) {
    if (line.starts_with(key + "=")) return line.substr(key.size() + 1);
  }
  return {};
}

// The patched source of the pinned ReXGlue release, in the folder tools/build-patched-rexruntime uses; empty when no
// build has fetched it on this machine.
inline std::filesystem::path SdkSource(const std::filesystem::path& root) {
  const std::string name = "rexglue-sdk-" + BaselineValue(root, "SDK_VERSION") + "-" +
                           BaselineValue(root, "SDK_COMMIT").substr(0, 12);
  std::vector<std::filesystem::path> folders;
  if (const char* chosen = std::getenv("SSF2T_SDK_SOURCE")) folders.emplace_back(chosen);
  if (const char* cache = std::getenv("UB_PROJECT_CACHE")) folders.push_back(std::filesystem::path(cache) / name);
#ifdef _WIN32
  folders.push_back(root / "out" / name);
#else
  folders.push_back(root / "out" / (name + "-linux"));
#endif
  std::error_code ec;
  for (const std::filesystem::path& folder : folders) {
    if (std::filesystem::exists(folder / "include/rex/chrono.h", ec)) return folder;
  }
  return {};
}

}  // namespace ssf2t::test
