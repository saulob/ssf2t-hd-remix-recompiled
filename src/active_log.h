#pragma once

#include <filesystem>

namespace ssf2t {

// The log file this run is writing: the session log attached by AttachSessionLog. Empty when file logging is not
// active.
std::filesystem::path ActiveLogFile();

}  // namespace ssf2t
