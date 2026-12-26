#pragma once

#include <cstddef>
#include <cstdint>

namespace ssf2t {

// An unhandled exception or abort() on Windows, or a fatal signal on Linux, appends one CRASH REPORT block to
// the current run's log. Windows then writes a minidump beside that log and names it in the line after the
// block. Linux signals are reported under the matching Windows exception code, with the signal number beside it.

struct CrashLogTime {
  int year = 0;
  int month = 0;
  int day = 0;
  int hour = 0;
  int minute = 0;
  int second = 0;
  int millis = 0;
};

struct CrashModuleRef {
  char name[64] = {};
  uint64_t base = 0;
  bool known = false;
};

constexpr size_t kCrashReportMaxParameters = 15;
constexpr size_t kCrashReportMaxFrames = 16;

struct CrashFrame {
  uint64_t address = 0;
  CrashModuleRef module;
};

struct CrashGuestRef {
  uint32_t address = 0;
  char name[32] = {};
  bool known = false;
};

struct CrashReport {
  CrashLogTime time;
  int signal_number = 0;
  uint32_t code = 0;
  uint32_t flags = 0;
  uint64_t address = 0;
  uint32_t parameter_count = 0;
  uint64_t parameters[kCrashReportMaxParameters] = {};
  CrashModuleRef faulting_module;
  uint32_t thread_id = 0;
  uint32_t process_id = 0;
  const char* product = nullptr;
  const char* architecture = nullptr;
  const char* game_version = nullptr;
  const char* build_config = nullptr;
  uint64_t uptime_ms = 0;
  CrashGuestRef guest_function;
  bool has_context = false;
  uint64_t instruction_pointer = 0;
  uint64_t stack_pointer = 0;
  uint64_t frame_pointer = 0;
  uint32_t frame_count = 0;
  CrashFrame frames[kCrashReportMaxFrames];
  char runtime_gpu[96] = {};
  char runtime_display[96] = {};
  char runtime_timing[128] = {};
  char runtime_renderer[160] = {};
  char runtime_audio[96] = {};
  char runtime_fight_area[224] = {};
};

// Last runtime state shown in the crash report. Written once the startup diagnostics are logged.
void SetCrashRuntimeState(const char* gpu, const char* display, const char* timing, const char* renderer);

// Resolves a native instruction address to a recompiled guest function. Installed by the guest-function lookup.
using CrashGuestFunctionResolver = void (*)(uint64_t host_address, CrashGuestRef* out);
void SetCrashGuestFunctionResolver(CrashGuestFunctionResolver resolver);

// Symbolic name of a common Windows exception code ("STATUS_HEAP_CORRUPTION" for 0xC0000374), or
// nullptr for codes outside the short table.
const char* ExceptionCodeName(uint32_t code);

// Writes the CRASH REPORT block. `buffer` is NUL-terminated when `size` is not zero; returns the
// number of characters written.
size_t FormatCrashReport(const CrashReport& report, char* buffer, size_t size);

// Caches `utf8_log_file` as the target of crash reports and installs the unhandled exception filter and
// abort handler (Windows) or the fatal signal handlers (Linux) once. An empty path disables crash reporting.
void InstallCrashReporting(const char* utf8_log_file);

// True once the crash handlers are installed.
bool CrashReportingInstalled();

namespace crash_detail {

// Only the first caller enters: one crash is reported per process.
bool EnterCrashWrite();
bool CrashWriteActive();
void ResetCrashWrite();

}  // namespace crash_detail

}  // namespace ssf2t
