#pragma once

#include <filesystem>
#include <string_view>

#include <rex/logging/log_category.h>

namespace ssf2t {

// Minimal mode keeps warnings, errors and the first-line startup diagnostics; it drops the ordinary
// runtime chatter.
bool ShouldLogInMinimalMode(rex::log::Level level, std::string_view category, std::string_view message);

// The `detailed_logging` setting in effect now: true unless it is explicitly off.
bool DetailedLoggingEnabled();

// Opens `file` as this run's session log, appending to it, and replays the lines logged so far. False when a session
// log is already attached or the file cannot be opened.
bool AttachSessionLog(const std::filesystem::path& file);

// Adds the Minimal filter to the session log, or removes it, to match the setting.
void ApplyDetailedLogging();

bool MinimalLogFilterInstalled();

// Closes the session log's file, while every logger stays valid for threads that still log. False when no session log
// is attached. Never call it from a log sink.
bool CloseLogFile();

// The attached session log's file, empty when there is none.
std::filesystem::path SessionLogFile();

}  // namespace ssf2t
