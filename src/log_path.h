#pragma once

#include <filesystem>
#include <optional>
#include <string_view>

namespace ssf2t {

// A file of session `session`: <name>_NNN.log, its crash dump <name>_NNN.dmp or <name>_NNN_<2 to 19>.dmp, or such a dump
// with .part while it is written.
struct SessionFile {
  enum class Kind { kLog, kDump, kPartialDump };
  Kind kind = Kind::kLog;
  int session = 0;
  int number = 1;
};
std::optional<SessionFile> ReadSessionFileName(std::string_view file, std::string_view name);

// The next free <name>_NNN.log in `folder`, which is created. Empty when it cannot be created. A session whose log is gone
// but whose dump is not still holds its number, so a new log never meets an old dump.
std::filesystem::path NextLogFile(const std::filesystem::path& folder, std::string_view name);

// The folder holding the logs users send: the active log's folder, or <port folder>/logs with the
// AppImage fallback to <user data>/logs.
std::filesystem::path LogsFolder(const std::filesystem::path& port_folder,
                                 const std::filesystem::path& user_data_root,
                                 const std::filesystem::path& active_log, bool appimage);

}  // namespace ssf2t
