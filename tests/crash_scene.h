#pragma once

// The scenario a test was in when it crashed, printed next to the runtime's own crash report.

#include <algorithm>
#include <array>
#include <cstring>
#include <string_view>

#if defined(_WIN32)
#include <windows.h>
#else
#include <signal.h>
#include <unistd.h>
#endif

namespace ssf2t::test {

inline std::array<char, 512> g_crash_scene{};
inline size_t g_crash_scene_length = 0;

inline void SetCrashScene(std::string_view scene) {
  g_crash_scene_length = std::min(scene.size(), g_crash_scene.size() - 1);
  std::memcpy(g_crash_scene.data(), scene.data(), g_crash_scene_length);
  g_crash_scene[g_crash_scene_length++] = '\n';
}

inline void WriteCrashScene() {
  constexpr std::string_view kTitle = "crashed in: ";
#if defined(_WIN32)
  const HANDLE out = GetStdHandle(STD_ERROR_HANDLE);
  DWORD written = 0;
  WriteFile(out, kTitle.data(), DWORD(kTitle.size()), &written, nullptr);
  WriteFile(out, g_crash_scene.data(), DWORD(g_crash_scene_length), &written, nullptr);
#else
  [[maybe_unused]] ssize_t written = write(STDERR_FILENO, kTitle.data(), kTitle.size());
  written = write(STDERR_FILENO, g_crash_scene.data(), g_crash_scene_length);
#endif
}

// Before the runtime starts: its crash reporter hands a crash on to the handler it finds.
inline void KeepCrashScene() {
#if defined(_WIN32)
  SetUnhandledExceptionFilter([](EXCEPTION_POINTERS*) -> LONG {
    WriteCrashScene();
    return EXCEPTION_CONTINUE_SEARCH;
  });
#else
  struct sigaction action{};
  action.sa_handler = [](int) { WriteCrashScene(); };
  action.sa_flags = SA_RESETHAND | SA_ONSTACK;  // the fault comes again, for the report and the exit code
  sigemptyset(&action.sa_mask);
  for (const int signal_number : {SIGSEGV, SIGBUS, SIGILL, SIGFPE}) sigaction(signal_number, &action, nullptr);
#endif
}

}  // namespace ssf2t::test
