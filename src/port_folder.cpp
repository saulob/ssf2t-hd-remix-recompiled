#include "platform.h"

#include <cstdlib>

#include <rex/filesystem.h>

namespace ssf2t {

#if defined(__APPLE__)
std::filesystem::path MacAppBundle(const std::filesystem::path& executable_folder) {
  const auto contents = executable_folder.parent_path();
  const auto bundle = contents.parent_path();
  if (executable_folder.filename() == "MacOS" && contents.filename() == "Contents" && bundle.extension() == ".app") {
    return bundle;
  }
  return {};
}
#endif

std::filesystem::path PortFolder() {
#if defined(__linux__)
  // An AppImage runs from a read-only mount that is gone once it exits.
  if (const char* appimage = std::getenv("APPIMAGE"); appimage && *appimage) {
    return std::filesystem::path(appimage).parent_path();
  }
#endif
  const std::filesystem::path executable_folder = rex::filesystem::GetExecutableFolder();
#if defined(__APPLE__)
  if (const auto bundle = MacAppBundle(executable_folder); !bundle.empty()) {
    return bundle.parent_path();
  }
#endif
  return executable_folder;
}

}  // namespace ssf2t
