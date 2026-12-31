#include "relaunch.h"

#include <thread>

#if defined(_WIN32)
#include <windows.h>

#include <string>
#else
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

#include <spawn.h>
#include <unistd.h>

#include "relaunch_command.h"
#include "updater/child_environment.h"
#endif

#include <rex/logging/log_category.h>

#include "session_log.h"

namespace ssf2t {

#if defined(_WIN32)

ProcessId CurrentProcessId() { return GetCurrentProcessId(); }

std::optional<ProcessId> RelaunchSelf(std::wstring_view extra_args) {
  BeginSessionLogHandoff();
  std::wstring command_line = GetCommandLineW();
  command_line += L' ';
  command_line += extra_args;
  wchar_t exe[MAX_PATH];
  if (!GetModuleFileNameW(nullptr, exe, MAX_PATH)) {
    CancelSessionLogHandoff();
    return std::nullopt;
  }
  STARTUPINFOW startup{};
  startup.cb = sizeof(startup);
  PROCESS_INFORMATION process{};
  if (!CreateProcessW(exe, command_line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup,
                      &process)) {
    REXLOG_ERROR("Relaunch failed ({})", GetLastError());
    CancelSessionLogHandoff();
    return std::nullopt;
  }
  CloseHandle(process.hThread);
  CloseHandle(process.hProcess);
  return process.dwProcessId;
}

#else

ProcessId CurrentProcessId() { return ProcessId(getpid()); }

std::optional<ProcessId> RelaunchSelf(std::wstring_view extra_args) {
  BeginSessionLogHandoff();
  std::vector<std::string> args;
  std::ifstream cmdline("/proc/self/cmdline", std::ios::binary);
  for (std::string arg; std::getline(cmdline, arg, '\0');) {
    args.push_back(arg);
  }
  std::string extra;
  for (const wchar_t c : extra_args) {
    extra += char(c);  // ASCII flags
  }
  std::error_code ec;
  const std::string self = std::filesystem::read_symlink("/proc/self/exe", ec).string();
  std::optional<RelaunchCommand> command = MakeRelaunchCommand(std::move(args), std::getenv("APPIMAGE"), self, extra);
  if (!command) {
    REXLOG_ERROR("Relaunch failed: cannot read this process's command line");
    CancelSessionLogHandoff();
    return std::nullopt;
  }
  std::vector<char*> argv;
  for (std::string& arg : command->argv) {
    argv.push_back(arg.data());
  }
  argv.push_back(nullptr);
  std::vector<std::string> environment = trg::update::EnvironmentOutsideMount(environ, std::getenv("APPDIR"));
  std::vector<char*> envp;
  for (std::string& entry : environment) {
    envp.push_back(entry.data());
  }
  envp.push_back(nullptr);
  pid_t pid = 0;
  if (const int error = posix_spawn(&pid, command->executable.c_str(), nullptr, nullptr, argv.data(), envp.data());
      error != 0) {
    REXLOG_ERROR("Relaunch failed ({})", error);
    CancelSessionLogHandoff();
    return std::nullopt;
  }
  return ProcessId(pid);
}

#endif

void LimitShutdown(std::chrono::milliseconds limit) {
  std::thread([limit] {
    std::this_thread::sleep_for(limit);
    REXLOG_ERROR("Restart: process {} did not shut down within {} ms and is ended", CurrentProcessId(), limit.count());
    HardExit(1);
  }).detach();
}

}  // namespace ssf2t
