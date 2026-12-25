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

struct CrashText {
  std::array<char, 512> text{};
  size_t length = 0;

  void Set(std::string_view line) {
    length = std::min(line.size(), text.size() - 1);
    std::memcpy(text.data(), line.data(), length);
    text[length++] = '\n';
  }
};
inline CrashText g_crash_scene, g_crash_state;

inline void SetCrashScene(std::string_view scene) { g_crash_scene.Set(scene); }
inline void SetCrashState(std::string_view state) { g_crash_state.Set(state); }

inline void WriteCrashScene() {
  constexpr std::string_view kTitle = "crashed in: ";
#if defined(_WIN32)
  const HANDLE out = GetStdHandle(STD_ERROR_HANDLE);
  DWORD written = 0;
  WriteFile(out, kTitle.data(), DWORD(kTitle.size()), &written, nullptr);
  WriteFile(out, g_crash_scene.text.data(), DWORD(g_crash_scene.length), &written, nullptr);
  WriteFile(out, g_crash_state.text.data(), DWORD(g_crash_state.length), &written, nullptr);
#else
  [[maybe_unused]] ssize_t written = write(STDERR_FILENO, kTitle.data(), kTitle.size());
  written = write(STDERR_FILENO, g_crash_scene.text.data(), g_crash_scene.length);
  written = write(STDERR_FILENO, g_crash_state.text.data(), g_crash_state.length);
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
