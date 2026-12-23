#pragma once

#include <chrono>
#include <string>
#include <thread>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace ssf2t::test {

struct ChildResult {
  enum class State { kExited, kHung, kCrashed, kNotStarted };
  State state = State::kNotStarted;
  int code = -1;

  bool Exited(int expected) const { return state == State::kExited && code == expected; }

  std::string Describe() const {
    switch (state) {
      case State::kExited:
        return "exit code " + std::to_string(code);
      case State::kHung:
        return "HANG (killed)";
      case State::kCrashed:
        return "CRASH";
      default:
        return "NOT STARTED";
    }
  }
};

// Runs this test program again in `mode` and kills it once the limit has passed.
#if defined(_WIN32)
inline ChildResult RunChildProcess(const char* self, const char* mode, std::chrono::milliseconds limit) {
  std::string command = std::string("\"") + self + "\" " + mode;
  STARTUPINFOA startup{};
  startup.cb = sizeof(startup);
  PROCESS_INFORMATION process{};
  if (!CreateProcessA(nullptr, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process)) {
    return {};
  }
  CloseHandle(process.hThread);
  ChildResult result;
  if (WaitForSingleObject(process.hProcess, DWORD(limit.count())) == WAIT_TIMEOUT) {
    TerminateProcess(process.hProcess, 1);
    WaitForSingleObject(process.hProcess, INFINITE);
    result.state = ChildResult::State::kHung;
  } else {
    DWORD code = 1;
    GetExitCodeProcess(process.hProcess, &code);
    result.state = code >= 0xC0000000 ? ChildResult::State::kCrashed : ChildResult::State::kExited;
    result.code = int(code);
  }
  CloseHandle(process.hProcess);
  return result;
}
#else
inline ChildResult RunChildProcess(const char* self, const char* mode, std::chrono::milliseconds limit) {
  char* argv[] = {const_cast<char*>(self), const_cast<char*>(mode), nullptr};
  pid_t pid = 0;
  if (posix_spawn(&pid, self, nullptr, nullptr, argv, environ) != 0) {
    return {};
  }
  const auto deadline = std::chrono::steady_clock::now() + limit;
  int status = 0;
  while (waitpid(pid, &status, WNOHANG) == 0) {
    if (std::chrono::steady_clock::now() >= deadline) {
      kill(pid, SIGKILL);
      waitpid(pid, &status, 0);
      return {ChildResult::State::kHung, -1};
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  if (WIFSIGNALED(status)) {
    return {ChildResult::State::kCrashed, -1};
  }
  return {ChildResult::State::kExited, WEXITSTATUS(status)};
}
#endif

}  // namespace ssf2t::test
