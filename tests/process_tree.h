#pragma once

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <csignal>
#include <spawn.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

#include "relaunch.h"

// Suites that start themselves again as helper processes.
namespace ssf2t::test {

inline bool WaitUntil(const std::function<bool()>& done, std::chrono::milliseconds limit) {
  const auto end = std::chrono::steady_clock::now() + limit;
  while (!done()) {
    if (std::chrono::steady_clock::now() >= end) return done();
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  return true;
}

inline std::string ReadText(const std::filesystem::path& file) {
  std::ifstream in(file, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// Written under another name first, so a reader never sees half of it.
inline void WriteText(const std::filesystem::path& file, const std::string& text) {
  std::filesystem::path partial = file;
  partial += ".part";
  std::ofstream(partial, std::ios::binary) << text;
  std::filesystem::rename(partial, file);
}

// Lines of name=number.
inline std::map<std::string, long long> ReadFacts(const std::filesystem::path& file) {
  std::map<std::string, long long> facts;
  std::ifstream in(file);
  for (std::string line; std::getline(in, line);) {
    if (const size_t equals = line.find('='); equals != std::string::npos) {
      facts[line.substr(0, equals)] = std::atoll(line.c_str() + equals + 1);
    }
  }
  return facts;
}

// A helper process and everything it starts. All of them end with this object.
class ProcessTree {
 public:
  explicit ProcessTree(const std::vector<std::string>& arguments) {
#if defined(_WIN32)
    job_ = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job_, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring command = L"\"" + std::wstring(exe) + L"\"";
    for (const std::string& argument : arguments) command += L" \"" + std::filesystem::path(argument).wstring() + L"\"";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    if (CreateProcessW(exe, command.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED | CREATE_NO_WINDOW, nullptr,
                       nullptr, &startup, &process_)) {
      if (AssignProcessToJobObject(job_, process_.hProcess)) {
        ResumeThread(process_.hThread);
        started_ = true;
      } else {
        TerminateProcess(process_.hProcess, 98);
      }
    }
#else
    std::vector<std::string> all{std::filesystem::read_symlink("/proc/self/exe").string()};
    all.insert(all.end(), arguments.begin(), arguments.end());
    std::vector<char*> argv;
    for (std::string& argument : all) argv.push_back(argument.data());
    argv.push_back(nullptr);
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP);
    posix_spawnattr_setpgroup(&attributes, 0);
    started_ = posix_spawn(&pid_, argv[0], nullptr, &attributes, argv.data(), environ) == 0;
    posix_spawnattr_destroy(&attributes);
#endif
  }

  ~ProcessTree() {
#if defined(_WIN32)
    CloseHandle(job_);
    for (const auto& [pid, process] : watched_) CloseHandle(process);
    if (process_.hProcess) {
      CloseHandle(process_.hThread);
      CloseHandle(process_.hProcess);
    }
#else
    if (!started_) return;
    kill(-pid_, SIGKILL);
    while (waitpid(-pid_, nullptr, 0) > 0) {
    }
#endif
  }

  ProcessTree(const ProcessTree&) = delete;
  ProcessTree& operator=(const ProcessTree&) = delete;

  bool started() const { return started_; }
  ProcessId first() const {
#if defined(_WIN32)
    return process_.dwProcessId;
#else
    return ProcessId(pid_);
#endif
  }

  // The exit code of the first process, or nothing while it runs. The processes it started do not count.
  std::optional<int> Ended() {
    if (code_ || !started_) return code_;
#if defined(_WIN32)
    DWORD code = 0;
    if (WaitForSingleObject(process_.hProcess, 0) == WAIT_OBJECT_0 && GetExitCodeProcess(process_.hProcess, &code)) {
      code_ = int(code);
    }
#else
    int status = 0;
    if (waitpid(pid_, &status, WNOHANG) == pid_) code_ = ExitCode(status);
#endif
    return code_;
  }

  // Keeps the exit code of a process of the tree. Call it while the process runs.
  void Watch(ProcessId pid) {
#if defined(_WIN32)
    if (watched_.contains(pid)) return;
    if (const HANDLE process = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
      watched_[pid] = process;
    }
#else
    (void)pid;  // this test reaps every process of the tree
#endif
  }

  // Nothing while the process runs, or when it could not be watched.
  std::optional<int> CodeOf(ProcessId pid) {
#if defined(_WIN32)
    DWORD code = 0;
    const auto found = watched_.find(pid);
    if (found == watched_.end() || WaitForSingleObject(found->second, 0) != WAIT_OBJECT_0 ||
        !GetExitCodeProcess(found->second, &code)) {
      return std::nullopt;
    }
    return int(code);
#else
    if (pid_t(pid) == pid_) return Ended();
    int status = 0;
    if (waitpid(pid_t(pid), &status, WNOHANG) == pid_t(pid)) codes_[pid] = ExitCode(status);
    const auto found = codes_.find(pid);
    return found == codes_.end() ? std::nullopt : std::optional<int>(found->second);
#endif
  }

  // The running processes of the tree that are this program. Windows also has a console host for each of them.
  std::vector<ProcessId> Helpers() {
    std::vector<ProcessId> helpers;
#if defined(_WIN32)
    struct {
      JOBOBJECT_BASIC_PROCESS_ID_LIST list;
      ULONG_PTR more[63];
    } ids{};
    QueryInformationJobObject(job_, JobObjectBasicProcessIdList, &ids, sizeof(ids), nullptr);
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    for (DWORD i = 0; i < ids.list.NumberOfProcessIdsInList; ++i) {
      const DWORD pid = DWORD(ids.list.ProcessIdList[i]);
      const HANDLE process = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
      if (!process) continue;
      wchar_t exe[MAX_PATH];
      DWORD length = MAX_PATH;
      if (WaitForSingleObject(process, 0) == WAIT_TIMEOUT && QueryFullProcessImageNameW(process, 0, exe, &length) &&
          lstrcmpiW(exe, self) == 0) {
        helpers.push_back(pid);
      }
      CloseHandle(process);
    }
#else
    std::error_code ec;
    const std::filesystem::path self = std::filesystem::read_symlink("/proc/self/exe", ec);
    for (const ProcessId pid : Members()) {
      if (std::filesystem::read_symlink("/proc/" + std::to_string(pid) + "/exe", ec) == self) helpers.push_back(pid);
    }
#endif
    std::sort(helpers.begin(), helpers.end());
    return helpers;
  }

  // Processes of the tree that still run, the first one included.
  int Running() {
#if defined(_WIN32)
    JOBOBJECT_BASIC_ACCOUNTING_INFORMATION info{};
    QueryInformationJobObject(job_, JobObjectBasicAccountingInformation, &info, sizeof(info), nullptr);
    return int(info.ActiveProcesses);
#else
    return int(Members().size());
#endif
  }

 private:
#if !defined(_WIN32)
  static int ExitCode(int status) { return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status); }

  std::vector<ProcessId> Members() {
    Ended();
    std::vector<ProcessId> members;
    for (const auto& entry : std::filesystem::directory_iterator("/proc")) {
      const pid_t pid = pid_t(std::atoi(entry.path().filename().c_str()));
      if (pid <= 0 || getpgid(pid) != pid_) continue;
      const std::string stat = ReadText(entry.path() / "stat");
      const size_t state = stat.rfind(") ");
      if (state != std::string::npos && stat[state + 2] == 'Z') {
        CodeOf(ProcessId(pid));
        continue;
      }
      members.push_back(ProcessId(pid));
    }
    return members;
  }

  pid_t pid_ = 0;
  std::map<ProcessId, int> codes_;
#else
  HANDLE job_ = nullptr;
  PROCESS_INFORMATION process_{};
  std::map<ProcessId, HANDLE> watched_;
#endif
  bool started_ = false;
  std::optional<int> code_;
};

}  // namespace ssf2t::test
