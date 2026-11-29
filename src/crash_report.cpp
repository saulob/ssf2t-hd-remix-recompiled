#include "crash_report.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#include <execinfo.h>
#include <fcntl.h>
#include <signal.h>
#if defined(__APPLE__)
#include <pthread.h>
#include <sys/ucontext.h>
#else
#include <sys/syscall.h>
#include <ucontext.h>
#endif
#include <time.h>
#include <unistd.h>
#endif

#if defined(SSF2T_PORT_VERSION)
#define SSF2T_CRASH_GAME_VERSION SSF2T_PORT_VERSION
#else
#define SSF2T_CRASH_GAME_VERSION "unknown"
#endif

#if defined(SSF2T_BUILD_CONFIG)
#define SSF2T_CRASH_BUILD_CONFIG SSF2T_BUILD_CONFIG
#else
#define SSF2T_CRASH_BUILD_CONFIG "unknown"
#endif

namespace ssf2t {
namespace {

constexpr size_t kReportBufferBytes = 16384;
constexpr size_t kLogPathChars = 1024;
constexpr int kSeparatorWidth = 60;
constexpr char kHexDigits[] = "0123456789ABCDEF";
constexpr const char* kProduct = "Super Street Fighter II Turbo HD Remix";
constexpr const char* kBuildConfig = SSF2T_CRASH_BUILD_CONFIG;

char g_runtime_gpu[96] = {};
char g_runtime_display[96] = {};
char g_runtime_timing[128] = {};
char g_runtime_renderer[160] = {};
std::atomic<CrashGuestFunctionResolver> g_guest_resolver{nullptr};

void CopyText(char* out, size_t size, const char* text) {
  if (out == nullptr || size == 0) {
    return;
  }
  if (text == nullptr) {
    out[0] = '\0';
    return;
  }
  size_t i = 0;
  for (; i + 1 < size && text[i] != '\0'; ++i) {
    out[i] = text[i];
  }
  out[i] = '\0';
}

void FillRuntimeState(CrashReport& report) {
  CopyText(report.runtime_gpu, sizeof(report.runtime_gpu), g_runtime_gpu);
  CopyText(report.runtime_display, sizeof(report.runtime_display), g_runtime_display);
  CopyText(report.runtime_timing, sizeof(report.runtime_timing), g_runtime_timing);
  CopyText(report.runtime_renderer, sizeof(report.runtime_renderer), g_runtime_renderer);
}

#if defined(_WIN32)
constexpr const char* kArchitecture =
#if defined(_M_ARM64)
    "arm64";
#elif defined(_M_X64)
    "x86-64";
#elif defined(_M_IX86)
    "x86";
#else
    "unknown";
#endif
constexpr const char* kGameVersion = SSF2T_CRASH_GAME_VERSION;

wchar_t g_log_path[kLogPathChars];
char g_report_buffer[kReportBufferBytes];
CrashReport g_report;
volatile LONG g_filter_installed = 0;
uint64_t g_process_start_tick = 0;
#endif

#if defined(_WIN32)
using CrashGuard = volatile LONG;
#else
using CrashGuard = volatile int;
#endif

CrashGuard g_crash_write = 0;

class CrashWriter {
 public:
  CrashWriter(char* buffer, size_t size) : buffer_(buffer), size_(size) {}

  void Char(char value) {
    if (used_ + 1 < size_) {
      buffer_[used_] = value;
      ++used_;
    }
  }

  void Text(const char* text) {
    while (*text != '\0') {
      Char(*text++);
    }
  }

  void Hex(uint64_t value, int digits) {
    Char('0');
    Char('x');
    for (int digit = digits - 1; digit >= 0; --digit) {
      Char(kHexDigits[(value >> (digit * 4)) & 0xF]);
    }
  }

  void Dec(uint64_t value) {
    char digits[20];
    int count = 0;
    do {
      digits[count++] = char('0' + value % 10);
      value /= 10;
    } while (value != 0);
    while (count > 0) {
      Char(digits[--count]);
    }
  }

  void DecPadded(uint64_t value, int width) {
    char digits[20];
    int count = 0;
    do {
      digits[count++] = char('0' + value % 10);
      value /= 10;
    } while (value != 0);
    for (int pad = count; pad < width; ++pad) {
      Char('0');
    }
    while (count > 0) {
      Char(digits[--count]);
    }
  }

  void Duration(uint64_t milliseconds) {
    const uint64_t seconds = milliseconds / 1000;
    DecPadded(seconds / 3600, 2);
    Char(':');
    DecPadded((seconds / 60) % 60, 2);
    Char(':');
    DecPadded(seconds % 60, 2);
  }

  size_t Finish() {
    if (size_ > 0) {
      buffer_[used_] = '\0';
    }
    return used_;
  }

 private:
  char* buffer_;
  size_t size_;
  size_t used_ = 0;
};

void Prefix(CrashWriter& writer, const CrashReport& report) {
  writer.Char('[');
  writer.DecPadded(report.time.year, 4);
  writer.Char('-');
  writer.DecPadded(report.time.month, 2);
  writer.Char('-');
  writer.DecPadded(report.time.day, 2);
  writer.Char(' ');
  writer.DecPadded(report.time.hour, 2);
  writer.Char(':');
  writer.DecPadded(report.time.minute, 2);
  writer.Char(':');
  writer.DecPadded(report.time.second, 2);
  writer.Char('.');
  writer.DecPadded(report.time.millis, 3);
  writer.Text("] [error] [core] [t");
  writer.Dec(report.thread_id);
  writer.Text("] ");
}

void Separator(CrashWriter& writer, const CrashReport& report) {
  Prefix(writer, report);
  for (int i = 0; i < kSeparatorWidth; ++i) {
    writer.Char('=');
  }
  writer.Char('\n');
}

uint64_t ModuleOffset(uint64_t address, uint64_t base) {
  return address >= base ? address - base : 0;
}

uint32_t BoundedParameters(const CrashReport& report) {
  return report.parameter_count < kCrashReportMaxParameters ? report.parameter_count
                                                            : static_cast<uint32_t>(kCrashReportMaxParameters);
}

const char* AccessKind(const CrashReport& report) {
  if (report.code != 0xC0000005u || report.parameter_count < 1) {
    return nullptr;
  }
  switch (report.parameters[0]) {
    case 0:
      return "read";
    case 1:
      return "write";
    case 8:
      return "execute";
    default:
      return nullptr;
  }
}

#if defined(_WIN32)
void NarrowModuleName(char* out, size_t size, const wchar_t* name) {
  if (WideCharToMultiByte(CP_UTF8, 0, name, -1, out, static_cast<int>(size), nullptr, nullptr) > 0) {
    return;
  }
  size_t i = 0;
  while (name[i] != L'\0' && i + 1 < size) {
    out[i] = name[i] < 0x80 ? char(name[i]) : '?';
    ++i;
  }
  out[i] = '\0';
}

void FillModule(CrashModuleRef& module, const void* address) {
  HMODULE handle = nullptr;
  if (address == nullptr ||
      !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          static_cast<LPCWSTR>(address), &handle) ||
      handle == nullptr) {
    return;
  }
  wchar_t path[MAX_PATH] = L"";
  const DWORD length = GetModuleFileNameW(handle, path, MAX_PATH);
  const wchar_t* name = path;
  for (DWORD i = 0; i < length; ++i) {
    if (path[i] == L'\\' || path[i] == L'/') {
      name = path + i + 1;
    }
  }
  module.known = true;
  module.base = reinterpret_cast<uint64_t>(handle);
  NarrowModuleName(module.name, sizeof(module.name), name);
}

void FillContext(CrashReport& report, const CONTEXT* context) {
  if (context == nullptr) {
    return;
  }
#if defined(_M_X64)
  report.has_context = true;
  report.instruction_pointer = context->Rip;
  report.stack_pointer = context->Rsp;
  report.frame_pointer = context->Rbp;
#elif defined(_M_IX86)
  report.has_context = true;
  report.instruction_pointer = context->Eip;
  report.stack_pointer = context->Esp;
  report.frame_pointer = context->Ebp;
#elif defined(_M_ARM64)
  report.has_context = true;
  report.instruction_pointer = context->Pc;
  report.stack_pointer = context->Sp;
  report.frame_pointer = context->Fp;
#endif
}

void FillFrames(CrashReport& report) {
  void* addresses[kCrashReportMaxFrames] = {};
  const USHORT count = RtlCaptureStackBackTrace(0, kCrashReportMaxFrames, addresses, nullptr);
  report.frame_count = count < kCrashReportMaxFrames ? count : static_cast<uint32_t>(kCrashReportMaxFrames);
  for (uint32_t i = 0; i < report.frame_count; ++i) {
    report.frames[i].address = reinterpret_cast<uint64_t>(addresses[i]);
    FillModule(report.frames[i].module, addresses[i]);
  }
}

void FillReport(CrashReport& report, const EXCEPTION_POINTERS* info) {
  const EXCEPTION_RECORD& record = *info->ExceptionRecord;
  SYSTEMTIME now{};
  GetLocalTime(&now);
  report.time = {now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond, now.wMilliseconds};
  report.code = record.ExceptionCode;
  report.flags = record.ExceptionFlags;
  report.address = reinterpret_cast<uint64_t>(record.ExceptionAddress);
  report.parameter_count = record.NumberParameters < kCrashReportMaxParameters
                               ? record.NumberParameters
                               : static_cast<uint32_t>(kCrashReportMaxParameters);
  for (uint32_t i = 0; i < report.parameter_count; ++i) {
    report.parameters[i] = record.ExceptionInformation[i];
  }
  report.thread_id = GetCurrentThreadId();
  report.process_id = GetCurrentProcessId();
  report.product = kProduct;
  report.architecture = kArchitecture;
  report.game_version = kGameVersion;
  report.build_config = kBuildConfig;
  report.uptime_ms = g_process_start_tick != 0 ? GetTickCount64() - g_process_start_tick : 0;
  FillModule(report.faulting_module, record.ExceptionAddress);
  FillContext(report, info->ContextRecord);
  FillFrames(report);
  if (const CrashGuestFunctionResolver resolver = g_guest_resolver.load(std::memory_order_acquire);
      resolver != nullptr) {
    resolver(report.address, &report.guest_function);
  }
  FillRuntimeState(report);
}

void WriteReport(const EXCEPTION_POINTERS* info) {
  g_report = CrashReport{};
  FillReport(g_report, info);
  const size_t length = FormatCrashReport(g_report, g_report_buffer, sizeof(g_report_buffer));
  if (length == 0) {
    return;
  }
  const HANDLE file = CreateFileW(g_log_path, FILE_APPEND_DATA,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) {
    return;
  }
  size_t offset = 0;
  while (offset < length) {
    const size_t remaining = length - offset;
    const DWORD chunk = static_cast<DWORD>(remaining < (1u << 20) ? remaining : (1u << 20));
    DWORD written = 0;
    if (!WriteFile(file, g_report_buffer + offset, chunk, &written, nullptr) || written == 0) {
      break;
    }
    offset += written;
  }
  FlushFileBuffers(file);
  CloseHandle(file);
}

LONG WINAPI HandleUnhandledException(EXCEPTION_POINTERS* info) {
  if (!crash_detail::EnterCrashWrite()) {
    return EXCEPTION_CONTINUE_SEARCH;
  }
  if (g_log_path[0] != L'\0') {
    WriteReport(info);
  }
  return EXCEPTION_EXECUTE_HANDLER;
}

void CacheLogFile(const char* utf8_log_file) {
  g_log_path[0] = L'\0';
  if (utf8_log_file == nullptr || *utf8_log_file == '\0') {
    return;
  }
  wchar_t path[kLogPathChars];
  int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8_log_file, -1, path,
                                   static_cast<int>(kLogPathChars));
  if (length <= 0) {
    length = MultiByteToWideChar(CP_ACP, 0, utf8_log_file, -1, path, static_cast<int>(kLogPathChars));
  }
  if (length <= 0) {
    return;
  }
  for (int i = 0; i < length; ++i) {
    g_log_path[i] = path[i];
  }
}
#else
constexpr const char* kArchitecture =
#if defined(__aarch64__)
    "arm64";
#else
    "x86-64";
#endif
constexpr const char* kGameVersion = SSF2T_CRASH_GAME_VERSION;
constexpr int kFatalSignals[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT};

char g_log_path[kLogPathChars];
char g_report_buffer[kReportBufferBytes];
CrashReport g_report;
volatile int g_filter_installed = 0;
uint64_t g_process_start_ms = 0;
alignas(16) char g_signal_stack[1 << 16];

uint64_t MonotonicMs() {
  timespec now{};
  clock_gettime(CLOCK_MONOTONIC, &now);
  return uint64_t(now.tv_sec) * 1000 + uint64_t(now.tv_nsec) / 1000000;
}

void FillModule(CrashModuleRef& module, const void* address) {
  Dl_info info{};
  if (address == nullptr || dladdr(address, &info) == 0 || info.dli_fname == nullptr) {
    return;
  }
  const char* name = info.dli_fname;
  for (const char* c = info.dli_fname; *c != '\0'; ++c) {
    if (*c == '/') {
      name = c + 1;
    }
  }
  module.known = true;
  module.base = reinterpret_cast<uint64_t>(info.dli_fbase);
  CopyText(module.name, sizeof(module.name), name);
}

// The Windows exception code each fatal signal is reported as, so one report format serves both platforms.
uint32_t CodeForSignal(int signal, int si_code) {
  switch (signal) {
    case SIGSEGV:
      return 0xC0000005u;
    case SIGBUS:
      return 0xC0000006u;
    case SIGILL:
      return 0xC000001Du;
    case SIGFPE:
      return si_code == FPE_INTOVF ? 0xC0000095u : 0xC0000094u;
    default:
      return 0x40000015u;
  }
}

void FillReport(CrashReport& report, int signal, const siginfo_t* info, const void* context) {
  timespec wall{};
  clock_gettime(CLOCK_REALTIME, &wall);
  tm local{};
  localtime_r(&wall.tv_sec, &local);
  report.time = {local.tm_year + 1900, local.tm_mon + 1, local.tm_mday, local.tm_hour,
                 local.tm_min,         local.tm_sec,     int(wall.tv_nsec / 1000000)};
  report.signal_number = signal;
  report.code = CodeForSignal(signal, info->si_code);
  report.address = reinterpret_cast<uint64_t>(info->si_addr);
#if defined(__APPLE__)
  report.thread_id = pthread_mach_thread_np(pthread_self());
#else
  report.thread_id = static_cast<uint32_t>(syscall(SYS_gettid));
#endif
  report.process_id = static_cast<uint32_t>(getpid());
  report.product = kProduct;
  report.architecture = kArchitecture;
  report.game_version = kGameVersion;
  report.build_config = kBuildConfig;
  report.uptime_ms = g_process_start_ms != 0 ? MonotonicMs() - g_process_start_ms : 0;
#if defined(__APPLE__) && defined(__aarch64__)
  if (const auto* user = static_cast<const ucontext_t*>(context); user && user->uc_mcontext) {
    const auto& registers = user->uc_mcontext->__ss;
    report.has_context = true;
    report.instruction_pointer = __darwin_arm_thread_state64_get_pc(registers);
    report.stack_pointer = __darwin_arm_thread_state64_get_sp(registers);
    report.frame_pointer = __darwin_arm_thread_state64_get_fp(registers);
    report.address = report.instruction_pointer;
    if (signal == SIGSEGV) {
      const uint32_t syndrome = user->uc_mcontext->__es.__esr;
      const uint32_t exception_class = (syndrome >> 26) & 0x3E;
      constexpr uint32_t kInstructionAbort = 0x20;
      constexpr uint32_t kDataAbort = 0x24;
      constexpr uint32_t kWrite = 1 << 6;
      if (exception_class == kInstructionAbort || exception_class == kDataAbort) {
        report.parameter_count = 2;
        report.parameters[0] = exception_class == kInstructionAbort ? 8 : ((syndrome & kWrite) != 0 ? 1 : 0);
        report.parameters[1] = reinterpret_cast<uint64_t>(info->si_addr);
      }
    }
  }
#elif defined(__x86_64__) && !defined(__APPLE__)
  if (const auto* user = static_cast<const ucontext_t*>(context); user != nullptr) {
    const auto& registers = user->uc_mcontext.gregs;
    report.has_context = true;
    report.instruction_pointer = uint64_t(registers[REG_RIP]);
    report.stack_pointer = uint64_t(registers[REG_RSP]);
    report.frame_pointer = uint64_t(registers[REG_RBP]);
    if (signal == SIGSEGV) {
      const uint64_t error = uint64_t(registers[REG_ERR]);
      report.parameter_count = 2;
      report.parameters[0] = (error & 0x10) != 0 ? 8 : ((error & 0x2) != 0 ? 1 : 0);
      report.parameters[1] = reinterpret_cast<uint64_t>(info->si_addr);
    }
    report.address = report.instruction_pointer;
  }
#else
  (void)context;
#endif
  FillModule(report.faulting_module, reinterpret_cast<const void*>(report.address));
  void* addresses[kCrashReportMaxFrames] = {};
  const int count = backtrace(addresses, int(kCrashReportMaxFrames));
  report.frame_count = count > 0 ? uint32_t(count) : 0;
  for (uint32_t i = 0; i < report.frame_count; ++i) {
    report.frames[i].address = reinterpret_cast<uint64_t>(addresses[i]);
    FillModule(report.frames[i].module, addresses[i]);
  }
  if (const CrashGuestFunctionResolver resolver = g_guest_resolver.load(std::memory_order_acquire);
      resolver != nullptr) {
    resolver(report.address, &report.guest_function);
  }
  FillRuntimeState(report);
}

void WriteReport(int signal, const siginfo_t* info, const void* context) {
  g_report = CrashReport{};
  FillReport(g_report, signal, info, context);
  const size_t length = FormatCrashReport(g_report, g_report_buffer, sizeof(g_report_buffer));
  const int file = open(g_log_path, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0644);
  if (length == 0 || file < 0) {
    return;
  }
  size_t offset = 0;
  while (offset < length) {
    const ssize_t written = write(file, g_report_buffer + offset, length - offset);
    if (written <= 0) {
      break;
    }
    offset += size_t(written);
  }
  fsync(file);
  close(file);
}

// SA_RESETHAND restores the default action, so the signal raised here ends the process as it would have, core dump
// included, once this handler returns.
void HandleFatalSignal(int signal, siginfo_t* info, void* context) {
  if (crash_detail::EnterCrashWrite() && g_log_path[0] != '\0') {
    WriteReport(signal, info, context);
  }
  raise(signal);
}

void InstallPosixHandlers(const char* utf8_log_file) {
  CopyText(g_log_path, sizeof(g_log_path), utf8_log_file);
  if (g_log_path[0] == '\0') {
    return;
  }
  if (g_process_start_ms == 0) {
    g_process_start_ms = MonotonicMs();
  }
  if (__atomic_exchange_n(&g_filter_installed, 1, __ATOMIC_ACQ_REL) != 0) {
    return;
  }
  void* backtrace_warmup[1];
  backtrace(backtrace_warmup, 1);
  stack_t stack{};
  stack.ss_sp = g_signal_stack;
  stack.ss_size = sizeof(g_signal_stack);
  sigaltstack(&stack, nullptr);
  struct sigaction action {};
  action.sa_sigaction = &HandleFatalSignal;
  action.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_RESETHAND;
  sigemptyset(&action.sa_mask);
  for (const int signal : kFatalSignals) {
    sigaction(signal, &action, nullptr);
  }
}
#endif

}  // namespace

const char* ExceptionCodeName(uint32_t code) {
  switch (code) {
    case 0xC0000005u:
      return "ACCESS_VIOLATION";
    case 0xC0000006u:
      return "IN_PAGE_ERROR";
    case 0xC0000017u:
      return "STATUS_NO_MEMORY";
    case 0xC000001Du:
      return "ILLEGAL_INSTRUCTION";
    case 0xC0000025u:
      return "STATUS_NONCONTINUABLE_EXCEPTION";
    case 0xC0000094u:
      return "INTEGER_DIVIDE_BY_ZERO";
    case 0xC0000095u:
      return "INTEGER_OVERFLOW";
    case 0xC0000096u:
      return "PRIVILEGED_INSTRUCTION";
    case 0xC00000FDu:
      return "STATUS_STACK_OVERFLOW";
    case 0xC000013Au:
      return "STATUS_CONTROL_C_EXIT";
    case 0x40000015u:
      return "STATUS_FATAL_APP_EXIT";
    case 0xC0000374u:
      return "STATUS_HEAP_CORRUPTION";
    case 0xC0000409u:
      return "STATUS_STACK_BUFFER_OVERRUN";
    case 0xE06D7363u:
      return "C++ EXCEPTION";
    default:
      return nullptr;
  }
}

size_t FormatCrashReport(const CrashReport& report, char* buffer, size_t size) {
  CrashWriter writer(buffer, size);
  const uint32_t parameters = BoundedParameters(report);

  Separator(writer, report);
  Prefix(writer, report);
  writer.Text("CRASH REPORT\n");
  Separator(writer, report);

  Prefix(writer, report);
#if defined(__APPLE__)
  constexpr const char* kSignalHeader = "macOS fatal signal\n";
#else
  constexpr const char* kSignalHeader = "Linux fatal signal\n";
#endif
  writer.Text(report.signal_number != 0 ? kSignalHeader : "Windows unhandled exception\n");
  if (report.signal_number != 0) {
    Prefix(writer, report);
    writer.Text("Signal: ");
    writer.Dec(uint64_t(report.signal_number));
    writer.Char('\n');
  }

  if (report.product != nullptr) {
    Prefix(writer, report);
    writer.Text("Product: ");
    writer.Text(report.product);
    writer.Char('\n');
  }
  if (report.game_version != nullptr) {
    Prefix(writer, report);
    writer.Text("Version: ");
    writer.Text(report.game_version);
    writer.Char('\n');
  }
  if (report.build_config != nullptr) {
    Prefix(writer, report);
    writer.Text("Build: ");
    writer.Text(report.build_config);
    if (report.architecture != nullptr) {
      writer.Char(' ');
      writer.Text(report.architecture);
    }
    writer.Char('\n');
  }
  Prefix(writer, report);
  writer.Text("Uptime: ");
  writer.Duration(report.uptime_ms);
  writer.Char('\n');

  Prefix(writer, report);
  writer.Text("Exception code: ");
  writer.Hex(report.code, 8);
  if (const char* name = ExceptionCodeName(report.code); name != nullptr) {
    writer.Text(" (");
    writer.Text(name);
    writer.Char(')');
  }
  writer.Char('\n');

  Prefix(writer, report);
  writer.Text("Exception address: ");
  writer.Hex(report.address, 16);
  writer.Char('\n');

  Prefix(writer, report);
  writer.Text("Exception flags: ");
  writer.Hex(report.flags, 8);
  writer.Char('\n');

  Prefix(writer, report);
  writer.Text("Exception parameters: ");
  writer.Dec(parameters);
  writer.Char('\n');
  for (uint32_t i = 0; i < parameters; ++i) {
    Prefix(writer, report);
    writer.Text("  parameter[");
    writer.Dec(i);
    writer.Text("]: ");
    writer.Hex(report.parameters[i], 16);
    writer.Char('\n');
  }

  if (const char* access = AccessKind(report); access != nullptr) {
    Prefix(writer, report);
    writer.Text("Memory access: ");
    writer.Text(access);
    writer.Char('\n');
    if (parameters >= 2) {
      Prefix(writer, report);
      writer.Text("Referenced address: ");
      writer.Hex(report.parameters[1], 16);
      writer.Char('\n');
    }
  }

  Prefix(writer, report);
  writer.Text("Faulting module: ");
  if (report.faulting_module.known && report.faulting_module.name[0] != '\0') {
    writer.Text(report.faulting_module.name);
    writer.Text(" (base ");
    writer.Hex(report.faulting_module.base, 16);
    writer.Text(", offset ");
    writer.Hex(ModuleOffset(report.address, report.faulting_module.base), 16);
    writer.Char(')');
  } else {
    writer.Text("unknown");
  }
  writer.Char('\n');

  Prefix(writer, report);
  writer.Text("Thread ID: ");
  writer.Dec(report.thread_id);
  writer.Char('\n');

  Prefix(writer, report);
  writer.Text("Process ID: ");
  writer.Dec(report.process_id);
  writer.Char('\n');

  if (report.guest_function.known) {
    Prefix(writer, report);
    writer.Text("Guest function: ");
    writer.Text(report.guest_function.name[0] != '\0' ? report.guest_function.name : "unknown");
    writer.Char('\n');
    Prefix(writer, report);
    writer.Text("Guest address: ");
    writer.Hex(report.guest_function.address, 8);
    writer.Char('\n');
  }

  if (report.has_context) {
    Prefix(writer, report);
    writer.Text("Instruction pointer: ");
    writer.Hex(report.instruction_pointer, 16);
    writer.Char('\n');
    Prefix(writer, report);
    writer.Text("Stack pointer: ");
    writer.Hex(report.stack_pointer, 16);
    writer.Char('\n');
    if (report.frame_pointer != 0) {
      Prefix(writer, report);
      writer.Text("Frame pointer: ");
      writer.Hex(report.frame_pointer, 16);
      writer.Char('\n');
    }
  }

  if (report.frame_count == 0) {
    Prefix(writer, report);
    writer.Text("Stack trace: unavailable\n");
  } else {
    Prefix(writer, report);
    writer.Text("Stack trace: ");
    writer.Dec(report.frame_count);
    writer.Text(" frames\n");
    for (uint32_t i = 0; i < report.frame_count && i < kCrashReportMaxFrames; ++i) {
      const CrashFrame& frame = report.frames[i];
      Prefix(writer, report);
      writer.Text("  #");
      if (i < 10) {
        writer.Char('0');
      }
      writer.Dec(i);
      writer.Char(' ');
      writer.Hex(frame.address, 16);
      if (frame.module.known && frame.module.name[0] != '\0') {
        writer.Char(' ');
        writer.Text(frame.module.name);
        writer.Text(" + ");
        writer.Hex(ModuleOffset(frame.address, frame.module.base), 16);
      } else {
        writer.Text(" [unknown module]");
      }
      writer.Char('\n');
    }
  }

  const bool has_runtime_state =
      report.runtime_gpu[0] != '\0' || report.runtime_display[0] != '\0' || report.runtime_timing[0] != '\0' ||
      report.runtime_renderer[0] != '\0';
  if (has_runtime_state) {
    Prefix(writer, report);
    writer.Text("Last runtime state:\n");
    const auto field = [&](const char* name, const char* value) {
      if (value[0] == '\0') {
        return;
      }
      Prefix(writer, report);
      writer.Text("  ");
      writer.Text(name);
      writer.Char('=');
      writer.Text(value);
      writer.Char('\n');
    };
    field("gpu", report.runtime_gpu);
    field("display", report.runtime_display);
    field("timing", report.runtime_timing);
    field("renderer", report.runtime_renderer);
  }

  Separator(writer, report);
  return writer.Finish();
}

void InstallCrashReporting(const char* utf8_log_file) {
#if defined(_WIN32)
  CacheLogFile(utf8_log_file);
  if (g_log_path[0] == L'\0') {
    return;
  }
  if (g_process_start_tick == 0) {
    g_process_start_tick = GetTickCount64();
  }
  if (InterlockedCompareExchange(&g_filter_installed, 1, 0) == 0) {
    SetUnhandledExceptionFilter(&HandleUnhandledException);
  }
#else
  InstallPosixHandlers(utf8_log_file);
#endif
}

void SetCrashRuntimeState(const char* gpu, const char* display, const char* timing, const char* renderer) {
  CopyText(g_runtime_gpu, sizeof(g_runtime_gpu), gpu);
  CopyText(g_runtime_display, sizeof(g_runtime_display), display);
  CopyText(g_runtime_timing, sizeof(g_runtime_timing), timing);
  CopyText(g_runtime_renderer, sizeof(g_runtime_renderer), renderer);
}

void SetCrashGuestFunctionResolver(CrashGuestFunctionResolver resolver) {
  g_guest_resolver.store(resolver, std::memory_order_release);
}

bool CrashReportingInstalled() {
  return g_filter_installed != 0;
}

namespace crash_detail {

bool EnterCrashWrite() {
#if defined(_WIN32)
  return InterlockedExchange(&g_crash_write, 1) == 0;
#else
  return __atomic_exchange_n(&g_crash_write, 1, __ATOMIC_ACQ_REL) == 0;
#endif
}

bool CrashWriteActive() {
  return g_crash_write != 0;
}

void ResetCrashWrite() {
  g_crash_write = 0;
}

}  // namespace crash_detail

}  // namespace ssf2t
