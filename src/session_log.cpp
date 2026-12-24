#include "session_log.h"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <sys/types.h>
#include <unistd.h>
#endif

#include <rex/logging/log_category.h>
#include <rex/logging/logger.h>

#include "active_log.h"
#include "log_filter.h"
#include "relaunch.h"

namespace ssf2t {
namespace {

#if defined(_WIN32)
constexpr wchar_t kSessionLogVariable[] = L"SSF2T_SESSION_LOG";
constexpr wchar_t kSessionParentVariable[] = L"SSF2T_SESSION_PARENT";
#else
constexpr char kSessionLogVariable[] = "SSF2T_SESSION_LOG";
constexpr char kSessionParentVariable[] = "SSF2T_SESSION_PARENT";
#endif

constexpr char kDiscardSuffix[] = ".discard";

std::atomic<bool> g_handed_off{false};

bool LogContainsCrashReport(const std::filesystem::path& file) {
  std::ifstream in(file, std::ios::binary);
  if (!in) {
    return false;
  }
  constexpr size_t kNeedle = sizeof("CRASH REPORT") - 1;
  std::string window;
  char buffer[4096];
  while (in) {
    in.read(buffer, sizeof(buffer));
    window.append(buffer, static_cast<size_t>(in.gcount()));
    if (window.find("CRASH REPORT") != std::string::npos) {
      return true;
    }
    if (window.size() > kNeedle) {
      window.erase(0, window.size() - kNeedle);
    }
  }
  return false;
}

constexpr int kPreviousProcessLimitMs = 30000;

// False when the process was still running at the limit.
bool WaitForPreviousProcess(ProcessId pid) {
#if defined(_WIN32)
  HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(pid));
  if (process == nullptr) {
    return true;
  }
  const DWORD result = WaitForSingleObject(process, kPreviousProcessLimitMs);
  CloseHandle(process);
  return result != WAIT_TIMEOUT;
#else
  if (pid == 0) {
    return true;
  }
  for (int waited = 0; waited < kPreviousProcessLimitMs; waited += 10) {
    if (kill(static_cast<pid_t>(pid), 0) != 0 && errno == ESRCH) {
      return true;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  return false;
#endif
}

void ContinuePreviousProcess(ProcessId pid) {
  const auto start = std::chrono::steady_clock::now();
  const bool ended = WaitForPreviousProcess(pid);
  const auto waited =
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
  if (ended) {
    REXLOG_INFO("Process {} continues process {}, which ended after {} ms", CurrentProcessId(), pid, waited);
  } else {
    REXLOG_WARN("Process {} continues process {}, which is still running after {} ms", CurrentProcessId(), pid, waited);
  }
}

bool IsSessionLogName(std::string_view name) {
  constexpr std::string_view kPrefix = "ssf2t_hd_remix_";
  constexpr std::string_view kSuffix = ".log";
  if (!name.starts_with(kPrefix) || !name.ends_with(kSuffix)) {
    return false;
  }
  const std::string_view number = name.substr(kPrefix.size(), name.size() - kPrefix.size() - kSuffix.size());
  if (number.empty() || number.size() > 9) {
    return false;
  }
  for (const char c : number) {
    if (c < '0' || c > '9') {
      return false;
    }
  }
  return true;
}

bool IsAllowedSessionLog(const std::filesystem::path& file,
                         const std::vector<std::filesystem::path>& allowed_folders) {
  if (!IsSessionLogName(file.filename().string())) {
    return false;
  }
  std::error_code ec;
  const std::filesystem::path parent = std::filesystem::weakly_canonical(file.parent_path(), ec);
  if (ec) {
    return false;
  }
  for (const std::filesystem::path& folder : allowed_folders) {
    std::error_code folder_ec;
    const std::filesystem::path allowed = std::filesystem::weakly_canonical(folder, folder_ec);
    if (!folder_ec && parent == allowed) {
      return true;
    }
  }
  return false;
}

void ClearInheritedSession() {
#if defined(_WIN32)
  SetEnvironmentVariableW(kSessionLogVariable, nullptr);
  SetEnvironmentVariableW(kSessionParentVariable, nullptr);
#else
  unsetenv(kSessionLogVariable);
  unsetenv(kSessionParentVariable);
#endif
}

std::filesystem::path DiscardableSessionLog() {
  if (g_handed_off.load(std::memory_order_acquire) || DetailedLoggingEnabled()) {
    return {};
  }
  const std::filesystem::path file = ActiveLogFile();
  if (file.empty()) {
    return {};
  }
  REX_LOGGER().Flush();
  std::error_code ec;
  if (!std::filesystem::exists(file, ec) || ec || LogContainsCrashReport(file)) {
    return {};
  }
  return file;
}

std::filesystem::path DiscardMarker(const std::filesystem::path& file) {
  std::filesystem::path marker = file;
  marker += kDiscardSuffix;
  return marker;
}

void DeleteSessionLog(const std::filesystem::path& file) {
  std::error_code ec;
  std::filesystem::remove(file, ec);
  if (ec) {
    std::ofstream(DiscardMarker(file), std::ios::binary | std::ios::trunc);
  }
}

}  // namespace

void InstallSessionLogCleanup() {
  static bool installed = false;
  if (installed) {
    return;
  }
  installed = true;
  std::atexit(FinalizeSessionLog);
}

void FinalizeSessionLog() {
  const std::filesystem::path file = DiscardableSessionLog();
  if (file.empty()) {
    return;
  }
  CloseLogFile();
  DeleteSessionLog(file);
}

void DiscardSessionLogBeforeHardExit() {
  const std::filesystem::path file = DiscardableSessionLog();
  if (file.empty()) {
    return;
  }
  CloseLogFile();
  DeleteSessionLog(file);
}

void RemoveDiscardedSessionLogs() {
  const std::filesystem::path active = ActiveLogFile();
  if (active.empty()) {
    return;
  }
  std::error_code ec;
  for (std::filesystem::directory_iterator it(active.parent_path(), ec), end; !ec && it != end; it.increment(ec)) {
    const std::filesystem::path marker = it->path();
    if (marker.extension() != kDiscardSuffix) {
      continue;
    }
    std::filesystem::path file = marker;
    file.replace_extension();
    std::error_code remove_ec;
    if (file != active && IsSessionLogName(file.filename().string()) && !LogContainsCrashReport(file)) {
      std::filesystem::remove(file, remove_ec);
    }
    std::filesystem::remove(marker, remove_ec);
  }
}

void PrepareHardExit() {
  REX_LOGGER().Flush();
}

void HardExit(int code) {
  PrepareHardExit();
#if defined(_WIN32)
  TerminateProcess(GetCurrentProcess(), static_cast<UINT>(code));
#endif
  std::_Exit(code);
}

void BeginSessionLogHandoff() {
  const std::filesystem::path file = ActiveLogFile();
  if (file.empty()) {
    return;
  }

  REX_LOGGER().Flush();
  g_handed_off.store(true, std::memory_order_release);
#if defined(_WIN32)
  const std::wstring path = file.wstring();
  const std::wstring parent = std::to_wstring(GetCurrentProcessId());
  SetEnvironmentVariableW(kSessionLogVariable, path.c_str());
  SetEnvironmentVariableW(kSessionParentVariable, parent.c_str());
#else
  const std::string path = file.string();
  const std::string parent = std::to_string(getpid());
  setenv(kSessionLogVariable, path.c_str(), 1);
  setenv(kSessionParentVariable, parent.c_str(), 1);
#endif
}

void CancelSessionLogHandoff() {
  g_handed_off.store(false, std::memory_order_release);
  ClearInheritedSession();
}

std::optional<std::filesystem::path> TakeInheritedSessionLog(
    const std::vector<std::filesystem::path>& allowed_folders) {
  std::filesystem::path file;
  ProcessId parent = 0;

#if defined(_WIN32)
  wchar_t path[32768];
  const DWORD path_length = GetEnvironmentVariableW(kSessionLogVariable, path, 32768);
  wchar_t pid[32];
  const DWORD pid_length = GetEnvironmentVariableW(kSessionParentVariable, pid, 32);
  ClearInheritedSession();
  if (path_length == 0 || path_length >= 32768) {
    return std::nullopt;
  }
  file = std::filesystem::path(std::wstring(path, path_length));
  if (pid_length > 0 && pid_length < 32) {
    parent = std::wcstoul(std::wstring(pid, pid_length).c_str(), nullptr, 10);
  }
#else
  const char* path = std::getenv(kSessionLogVariable);
  const char* pid = std::getenv(kSessionParentVariable);
  if (path == nullptr || *path == '\0') {
    ClearInheritedSession();
    return std::nullopt;
  }
  file = std::filesystem::path(path);
  if (pid != nullptr) {
    parent = std::strtoul(pid, nullptr, 10);
  }
  ClearInheritedSession();
#endif

  if (!IsAllowedSessionLog(file, allowed_folders)) {
    return std::nullopt;
  }
  ContinuePreviousProcess(parent);
  return file;
}

}  // namespace ssf2t
