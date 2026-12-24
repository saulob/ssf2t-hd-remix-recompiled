#pragma once

#include <chrono>
#include <optional>
#include <string_view>

namespace ssf2t {

using ProcessId = unsigned long;

ProcessId CurrentProcessId();

// Starts a new instance with this run's command line plus `extra_args`. Its process id, or nothing when the system did
// not start it.
std::optional<ProcessId> RelaunchSelf(std::wstring_view extra_args);

// Ends this process if it is still running after `limit`: the new instance waits for it.
void LimitShutdown(std::chrono::milliseconds limit);

}  // namespace ssf2t
