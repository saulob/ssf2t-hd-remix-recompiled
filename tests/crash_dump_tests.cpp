// What a crash leaves behind: the CRASH REPORT in the session's log and, on Windows, one minidump beside it. Every crash
// happens in a child process of this program, without a window or an error dialog, in a temporary folder. A mutant build
// runs one scenario and must fail exactly the checks named for its defect.
// Run: ssf2t_crash_dump_tests

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <dbghelp.h>
#include <sddl.h>
#include <shellapi.h>
#else
#include <signal.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <stdexcept>

#include "crash_dump_writer.h"
#include "crash_report.h"
#include "synthetic_dump.h"

using namespace dump_test;
using picker_test::Check;
using picker_test::TempTree;

namespace {

#if defined(_WIN32)
constexpr uint32_t kAccessViolation = 0xC0000005, kIllegalInstruction = 0xC000001D;
#endif

size_t Count(const std::string& text, std::string_view part) {
  size_t count = 0;
  for (size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + part.size())) ++count;
  return count;
}
bool Has(const std::string& text, std::string_view part) { return Count(text, part) > 0; }

#if defined(_WIN32)
// The rest of the line after `label`.
std::string After(const std::string& text, std::string_view label) {
  const size_t at = text.find(label);
  if (at == std::string::npos) return {};
  const size_t start = at + label.size();
  return text.substr(start, text.find('\n', start) - start);
}
#endif

[[gnu::noinline]] void WriteBadAddress() { *reinterpret_cast<volatile int*>(uintptr_t{0x1234}) = 1; }
[[gnu::noinline]] void RunBadInstruction() { __builtin_trap(); }

std::vector<std::string> DumpFiles(const fs::path& folder) {
  std::vector<std::string> names;
  for (const fs::directory_entry& entry : fs::directory_iterator(folder)) {
    const std::string name = entry.path().filename().string();
    if (name.find(".dmp") != std::string::npos || name.find(".part") != std::string::npos || name.starts_with("core")) names.push_back(name);
  }
  std::sort(names.begin(), names.end());
  return names;
}

#if defined(_WIN32)

constexpr uint32_t kStackOverflow = 0xC00000FD, kCppException = 0xE06D7363, kAbortExit = 3;

// ---- the child ----

[[gnu::noinline]] int OverflowStack(volatile int* depth) {
  volatile char fill[4096];
  fill[0] = char(*depth);
  *depth = *depth + 1;
  return *depth < 0 ? 0 : OverflowStack(depth) + fill[0];
}

// Two threads that fail at the same moment, or the second one `lag` microseconds later.
void CrashTwice(int lag) {
  static std::atomic<int> ready{0};
  const auto fail = [](int wait) {
    ++ready;
    while (ready < 2) {}
    const auto start = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() - start < std::chrono::microseconds(wait)) {}
    WriteBadAddress();
  };
  std::thread first(fail, 0), second(fail, lag);
  first.join();
  second.join();
}

BOOL Fails(HANDLE file, DWORD bytes) {
  const std::string part(bytes, 'x');
  DWORD written = 0;
  WriteFile(file, part.data(), bytes, &written, nullptr);
  SetLastError(ERROR_DISK_FULL);
  return FALSE;
}
BOOL WINAPI WriteNothing(HANDLE, DWORD, HANDLE file, MINIDUMP_TYPE, PMINIDUMP_EXCEPTION_INFORMATION, PMINIDUMP_USER_STREAM_INFORMATION,
                         PMINIDUMP_CALLBACK_INFORMATION) {
  return Fails(file, 0);
}
BOOL WINAPI WritePart(HANDLE, DWORD, HANDLE file, MINIDUMP_TYPE, PMINIDUMP_EXCEPTION_INFORMATION, PMINIDUMP_USER_STREAM_INFORMATION,
                      PMINIDUMP_CALLBACK_INFORMATION) {
  return Fails(file, 100000);
}
BOOL WINAPI CrashWriting(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE, PMINIDUMP_EXCEPTION_INFORMATION, PMINIDUMP_USER_STREAM_INFORMATION,
                         PMINIDUMP_CALLBACK_INFORMATION) {
  WriteBadAddress();
  return TRUE;
}

// As the runtime does for the game's own faults: a handler that takes them and lets the program go on.
LONG WINAPI TakeOurs(EXCEPTION_POINTERS* info) {
  return info->ExceptionRecord->ExceptionCode == 0xE0001234 ? EXCEPTION_CONTINUE_EXECUTION : EXCEPTION_CONTINUE_SEARCH;
}
void HandleFaults() {
  AddVectoredExceptionHandler(1, &TakeOurs);
  RaiseException(0xE0001234, 0, 0, nullptr);
  __try {
    WriteBadAddress();
  } __except (EXCEPTION_EXECUTE_HANDLER) {
  }
}

// Text only this process's memory holds.
std::string HeapMarker() {
  std::string marker = "PRIVATE-";
  for (int i = 0; i < 24; ++i) marker += char('A' + (i * 7 + int(marker.size())) % 26);
  return marker;
}

int RunChildMode(const std::wstring& mode, const std::string& log) {
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
  _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
  static const std::vector<std::string> held(64, HeapMarker());
  if (mode == L"writer-fails") crash_detail::ReplaceDumpFunction(reinterpret_cast<void*>(&WriteNothing));
  if (mode == L"writer-stops") crash_detail::ReplaceDumpFunction(reinterpret_cast<void*>(&WritePart));
  if (mode == L"writer-crashes") crash_detail::ReplaceDumpFunction(reinterpret_cast<void*>(&CrashWriting));
  if (mode != L"before-install") InstallCrashReporting(log.c_str());
  // Another kind of fault than the first, so neither can pass for the other.
  if (mode.starts_with(L"report-crashes")) SetCrashGuestFunctionResolver([](uint64_t, CrashGuestRef*) { RunBadInstruction(); });

  if (mode == L"illegal-instruction") RunBadInstruction();
  if (mode == L"abort" || mode == L"report-crashes-in-abort") std::abort();
  if (mode == L"cpp-exception") throw std::runtime_error("uncaught");
  if (const size_t lag = mode.find(L"two-threads-"); lag != std::wstring::npos) CrashTwice(_wtoi(mode.c_str() + lag + 12));
  if (mode == L"thread") std::thread(WriteBadAddress).join();
  if (mode == L"handled") {
    HandleFaults();
    try {
      throw std::runtime_error("caught");
    } catch (const std::exception&) {
    }
    return 0;
  }
  if (mode == L"normal") return 0;
  if (mode == L"at-exit") {
    std::atexit(WriteBadAddress);
    return 0;
  }
  if (mode == L"stack-overflow") {
    volatile int depth = 0;
    return OverflowStack(&depth);
  }
  WriteBadAddress();
  return 0;
}

// ---- running it ----

std::wstring SelfPath() {
  wchar_t path[1024] = L"";
  GetModuleFileNameW(nullptr, path, DWORD(std::size(path)));
  return path;
}

struct Child {
  PROCESS_INFORMATION process{};
  explicit Child(const wchar_t* mode, const fs::path& log, DWORD flags = 0) {
    std::wstring command = L"\"" + SelfPath() + L"\" --child " + mode + L" \"" + log.wstring() + L"\"";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | flags, nullptr, nullptr, &startup, &process)) process = {};
  }
  ~Child() {
    if (!process.hProcess) return;
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
  }
  Child(const Child&) = delete;
  Child& operator=(const Child&) = delete;
};

// The exit code, or 0xFFFFFFFF when the child did not start or did not end.
uint32_t RunChild(const wchar_t* mode, const fs::path& log) {
  const Child child(mode, log);
  DWORD code = 0xFFFFFFFF;
  if (!child.process.hProcess) return code;
  if (WaitForSingleObject(child.process.hProcess, 90000) == WAIT_OBJECT_0) {
    GetExitCodeProcess(child.process.hProcess, &code);
  } else {
    TerminateProcess(child.process.hProcess, code);
    WaitForSingleObject(child.process.hProcess, 5000);
  }
  return code;
}

// ---- reading a dump ----

struct DumpFacts {
  bool readable = false;
  uint32_t code = 0;
  uint64_t address = 0;
  uint32_t thread = 0;
  uint64_t context_ip = 0;
  bool stack = false;  // the crashed thread's
  size_t threads = 0;
  std::vector<std::string> modules;
  bool full_memory = false;
  uint16_t processor = 0xFFFF;
};

template <class Stream>
const Stream* FindStream(std::string& bytes, ULONG type) {
  MINIDUMP_DIRECTORY* directory = nullptr;
  void* stream = nullptr;
  ULONG size = 0;
  if (!MiniDumpReadDumpStream(bytes.data(), type, &directory, &stream, &size) || size < sizeof(ULONG32)) return nullptr;
  return static_cast<const Stream*>(stream);
}

DumpFacts ReadDump(const fs::path& file) {
  DumpFacts facts;
  std::string bytes = Read(file);
  if (bytes.size() < sizeof(MINIDUMP_HEADER)) return facts;
  const auto* exception = FindStream<MINIDUMP_EXCEPTION_STREAM>(bytes, ExceptionStream);
  const auto* threads = FindStream<MINIDUMP_THREAD_LIST>(bytes, ThreadListStream);
  const auto* modules = FindStream<MINIDUMP_MODULE_LIST>(bytes, ModuleListStream);
  const auto* system = FindStream<MINIDUMP_SYSTEM_INFO>(bytes, SystemInfoStream);
  if (!exception || !threads || !modules || !system) return facts;
  facts.readable = true;
  facts.code = exception->ExceptionRecord.ExceptionCode;
  facts.address = exception->ExceptionRecord.ExceptionAddress;
  facts.thread = exception->ThreadId;
  if (exception->ThreadContext.DataSize >= sizeof(CONTEXT)) {
    CONTEXT context;
    std::memcpy(&context, bytes.data() + exception->ThreadContext.Rva, sizeof(context));
#if defined(_M_X64)
    facts.context_ip = context.Rip;
#endif
  }
  facts.threads = threads->NumberOfThreads;
  for (ULONG32 i = 0; i < threads->NumberOfThreads; ++i) {
    if (threads->Threads[i].ThreadId == facts.thread) facts.stack = threads->Threads[i].Stack.Memory.DataSize > 0;
  }
  for (ULONG32 i = 0; i < modules->NumberOfModules; ++i) {
    const auto* name = reinterpret_cast<const MINIDUMP_STRING*>(bytes.data() + modules->Modules[i].ModuleNameRva);
    facts.modules.push_back(fs::path(std::wstring(name->Buffer, name->Length / sizeof(wchar_t))).string());
  }
  facts.full_memory = FindStream<MINIDUMP_MEMORY64_LIST>(bytes, Memory64ListStream) != nullptr;
  facts.processor = system->ProcessorArchitecture;
  return facts;
}

// ---- crashes ----

struct Crash {
  TempTree tree;
  fs::path log = tree.root() / LogName(7);
  uint32_t code = 0;
  explicit Crash(const wchar_t* mode) { code = RunChild(mode, log); }
  std::string Log() const { return Read(log); }
};

void CheckReported(const Crash& crash, uint32_t exit_code, uint32_t exception, const std::string& name) {
  const std::string text = crash.Log();
  const CrashDump dump = FindCrashDump(crash.log);
  Check(crash.code == exit_code, name + ": the process ends as the crash ends it");
  Check(Count(text, "CRASH REPORT") == 1, name + ": the crash report is written once");
  Check(DumpFiles(crash.tree.root()) == std::vector<std::string>{"ssf2t_hd_remix_007.dmp"}, name + ": one dump is written");
  Check(dump.usable() && Count(text, "Minidump: ") == 1, name + ": the log names its dump");
  if (!dump.usable()) return;
  const DumpFacts facts = ReadDump(dump.file);
  Check(facts.readable && facts.code == exception, name + ": the dump holds the exception");
  Check(std::to_string(facts.thread) == After(text, "Thread ID: "), name + ": the dump names the thread that crashed");
}

void TestAccessViolation() {
  const Crash crash(L"access-violation");
  CheckReported(crash, kAccessViolation, kAccessViolation, "access violation");
  const std::string text = crash.Log();
  Check(Has(text, "Exception code: 0xC0000005 (ACCESS_VIOLATION)") && Has(text, "Stack trace: "), "the crash report keeps its facts");
}

void TestContents() {
  const Crash crash(L"access-violation");
  const fs::path file = crash.tree.root() / "ssf2t_hd_remix_007.dmp";
  const std::string bytes = Read(file);
  const DumpFacts facts = ReadDump(file);
  char address[32];
  std::snprintf(address, sizeof(address), "0x%016llX", static_cast<unsigned long long>(facts.address));
  Check(facts.readable && After(crash.Log(), "Exception address: ").starts_with(address), "the dump and the report agree on the address");
  Check(facts.context_ip == facts.address, "the dump holds the registers of the crash");
  Check(facts.threads >= 2 && facts.stack, "every thread is listed and the crashed one has its stack");
  const std::string self = fs::path(SelfPath()).filename().string();
  const auto lists = [&](const std::string& name) {
    return std::any_of(facts.modules.begin(), facts.modules.end(), [&](const std::string& module) { return _stricmp(module.c_str(), name.c_str()) == 0; });
  };
  Check(lists(self) && lists("ntdll.dll"), "the modules are listed by name");
  Check(std::none_of(facts.modules.begin(), facts.modules.end(), [](const std::string& module) { return module.find('\\') != std::string::npos; }),
        "module names carry no folder");
  Check(!facts.full_memory && bytes.size() <= kMostDumpBytes, "the dump is no copy of the memory");
  Check(!Has(bytes, HeapMarker()), "the heap stays out of the dump");
  const std::string folder = crash.tree.root().filename().string();
  std::string wide;
  for (const char c : folder) wide += {c, '\0'};
  Check(!Has(bytes, folder) && !Has(bytes, wide), "the player's folders stay out of the dump");
#if defined(_M_X64)
  Check(facts.processor == PROCESSOR_ARCHITECTURE_AMD64, "the dump names the architecture");
#endif
  Check(Has(bytes, "SSF2T HD Remix " SSF2T_PORT_VERSION " crash dump"), "the dump names the port version");
}

void TestKinds() {
  CheckReported(Crash(L"illegal-instruction"), kIllegalInstruction, kIllegalInstruction, "illegal instruction");
  CheckReported(Crash(L"stack-overflow"), kStackOverflow, kStackOverflow, "stack overflow");
  CheckReported(Crash(L"abort"), kAbortExit, 0x40000015, "abort");
  CheckReported(Crash(L"cpp-exception"), kCppException, kCppException, "C++ exception");
}

void TestThreads() {
  CheckReported(Crash(L"thread"), kAccessViolation, kAccessViolation, "another thread");
  for (const wchar_t* mode : {L"two-threads-0", L"two-threads-20", L"two-threads-200", L"two-threads-5000"}) {
    CheckReported(Crash(mode), kAccessViolation, kAccessViolation, fs::path(mode).string());
  }
}

void TestMoments() {
  CheckReported(Crash(L"at-exit"), kAccessViolation, kAccessViolation, "while closing");
  const Crash early(L"before-install");
  Check(early.code == kAccessViolation && !fs::exists(early.log) && DumpFiles(early.tree.root()).empty(), "a crash before the log exists writes nothing");
}

void TestNoCrash() {
  for (const wchar_t* mode : {L"normal", L"handled"}) {
    const Crash run(mode);
    const std::string name = fs::path(mode).string();
    Check(run.code == 0, name + ": the program goes on");
    Check(!Has(run.Log(), "CRASH REPORT") && DumpFiles(run.tree.root()).empty(), name + ": no report and no dump");
  }
}

void TestFailingWriter() {
  const struct {
    const wchar_t* mode;
    const char* reason;
  } writers[] = {{L"writer-fails", "not written, the dump writer failed (error 0x00000070)"},
                 {L"writer-stops", "not written, the dump writer failed (error 0x00000070)"},
                 {L"writer-crashes", "not written, the dump writer faulted (error 0xE0000001)"}};
  for (const auto& writer : writers) {
    const Crash crash(writer.mode);
    const std::string text = crash.Log();
    Check(crash.code == kAccessViolation, "a failed dump does not change how the process ends");
    Check(Count(text, "CRASH REPORT") == 1, "a failed dump leaves the crash report whole");
    Check(Count(text, "Minidump: ") == 1 && Has(text, writer.reason), "the log says why there is no dump");
    Check(DumpFiles(crash.tree.root()).empty(), "a failed dump leaves no file");
    Check(FindCrashDump(crash.log).problem == DumpProblem::kNoCrash, "a failed dump is never offered");
  }
}

void TestReportCrashes() {
  const Crash crash(L"report-crashes");
  Check(crash.code == kAccessViolation, "a fault in the report ends the process");
  Check(DumpFiles(crash.tree.root()).size() == 1 && FindCrashDump(crash.log).usable(), "the first fault still has its dump");
  CheckReported(crash, kAccessViolation, kAccessViolation, "a fault in the report");
  const std::string text = crash.Log();
  Check(Has(text, "Exception code: 0xC0000005 (ACCESS_VIOLATION)") && Has(text, "Stack trace: "), "the report keeps what did not fault");
  CheckReported(Crash(L"report-crashes-in-abort"), kAbortExit, 0x40000015, "a fault in the report of an abort");
  CheckReported(Crash(L"report-crashes-two-threads-200"), kAccessViolation, kAccessViolation, "a fault in the report with a second crash");
}

void TestUnicodeFolder() {
  TempTree tree;
  const fs::path log = tree.Folder(fs::path(u8"a\u00e7\u00e3o \u65e5\u672c")) / LogName(7);
  Check(RunChild(L"access-violation", log) == kAccessViolation && FindCrashDump(log).usable(), "a Unicode folder takes the dump");
}

void TestExistingDumps() {
  TempTree tree;
  const fs::path log = tree.root() / LogName(7);
  tree.File("ssf2t_hd_remix_007.dmp", "an earlier dump");
  RunChild(L"access-violation", log);
  Check(Read(tree.root() / "ssf2t_hd_remix_007.dmp") == "an earlier dump", "an earlier dump is never replaced");
  Check(FindCrashDump(log).name == "ssf2t_hd_remix_007_2.dmp" && FindCrashDump(log).usable(), "the new one takes the next name");
  for (int number = 3; number <= kMostDumpNames; ++number) tree.File(CrashDumpName(LogName(7), number), "taken");
  RunChild(L"access-violation", log);
  Check(Has(Read(log), "not written, the file could not be created") && Count(Read(log), "CRASH REPORT") == 2, "with every name taken the report is written alone");
}

// Two games started together: each has its own log.
void TestAtTheSameTime() {
  TempTree tree;
  const fs::path logs[] = {tree.root() / LogName(1), tree.root() / LogName(2)};
  {
    const Child first(L"access-violation", logs[0]), second(L"access-violation", logs[1]);
    const HANDLE both[] = {first.process.hProcess, second.process.hProcess};
    WaitForMultipleObjects(2, both, TRUE, 90000);
  }
  const CrashDump one = FindCrashDump(logs[0]), two = FindCrashDump(logs[1]);
  Check(one.usable() && two.usable() && one.crash != two.crash, "sessions that crash together keep their own dumps");
  fs::copy_file(two.file, one.file, fs::copy_options::overwrite_existing);
  Check(FindCrashDump(logs[0]).problem == DumpProblem::kNotThisLog, "a real dump of another session is refused");
}

bool Permit(const fs::path& folder, const wchar_t* rights) {
  PSECURITY_DESCRIPTOR descriptor = nullptr;
  if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(rights, SDDL_REVISION_1, &descriptor, nullptr)) return false;
  const bool set = SetFileSecurityW(folder.c_str(), DACL_SECURITY_INFORMATION, descriptor);
  LocalFree(descriptor);
  return set;
}

void TestReadOnlyFolder() {
  TempTree tree;
  const fs::path log = tree.File(LogName(7), kGameplay);
  // 0x2 is the right to add files; the log itself stays writable.
  const bool denied = Permit(tree.root(), L"D:P(D;;0x2;;;WD)(A;OICI;FA;;;WD)");
  const uint32_t code = RunChild(L"access-violation", log);
  Permit(tree.root(), L"D:(A;OICI;FA;;;WD)");
  Check(denied && code == kAccessViolation && Count(Read(log), "CRASH REPORT") == 1, "without the right to add files the report is written");
  Check(Has(Read(log), "not written, the file could not be created (error 0x00000005)") && DumpFiles(tree.root()).empty(), "and the log says why there is no dump");
}

// A debugger sees an unhandled fault itself; nothing here takes it first.
void TestDebugger() {
  TempTree tree;
  const fs::path log = tree.root() / LogName(7);
  const Child child(L"access-violation", log, DEBUG_ONLY_THIS_PROCESS);
  bool reached = false, running = child.process.hProcess != nullptr;
  DEBUG_EVENT event{};
  while (running && WaitForDebugEvent(&event, 30000)) {
    DWORD answer = DBG_CONTINUE;
    if (event.dwDebugEventCode == EXCEPTION_DEBUG_EVENT) {
      const EXCEPTION_DEBUG_INFO& fault = event.u.Exception;
      if (fault.ExceptionRecord.ExceptionCode != EXCEPTION_BREAKPOINT) answer = DBG_EXCEPTION_NOT_HANDLED;
      if (fault.ExceptionRecord.ExceptionCode == kAccessViolation && !fault.dwFirstChance) {
        reached = true;
        TerminateProcess(child.process.hProcess, 1);
      }
    }
    if (event.dwDebugEventCode == CREATE_PROCESS_DEBUG_EVENT && event.u.CreateProcessInfo.hFile) CloseHandle(event.u.CreateProcessInfo.hFile);
    if (event.dwDebugEventCode == LOAD_DLL_DEBUG_EVENT && event.u.LoadDll.hFile) CloseHandle(event.u.LoadDll.hFile);
    running = event.dwDebugEventCode != EXIT_PROCESS_DEBUG_EVENT;
    ContinueDebugEvent(event.dwProcessId, event.dwThreadId, answer);
  }
  if (running && child.process.hProcess) TerminateProcess(child.process.hProcess, 1);
  Check(reached, "an attached debugger receives the crash");
  Check(!fs::exists(log) && DumpFiles(tree.root()).empty(), "and nothing is written");
}

#else

// ---- Linux: the CRASH REPORT alone ----

int RunChildMode(const std::string& mode, const std::string& log) {
  // No core file from these tests; the check below reads the limit back.
  const rlimit none{0, 0};
  setrlimit(RLIMIT_CORE, &none);
  if (mode != "before-install") InstallCrashReporting(log.c_str());
  if (mode == "limits") {
    rlimit now{1, 1};
    getrlimit(RLIMIT_CORE, &now);
    return now.rlim_cur == 0 && now.rlim_max == 0 ? 0 : 1;
  }
  if (mode == "illegal-instruction") RunBadInstruction();
  if (mode == "abort") std::abort();
  if (mode == "cpp-exception") throw std::runtime_error("uncaught");
  if (mode == "thread") std::thread(WriteBadAddress).join();
  if (mode == "at-exit") {
    std::atexit(WriteBadAddress);
    return 0;
  }
  if (mode == "normal") return 0;
  WriteBadAddress();
  return 0;
}

int RunChild(const char* mode, const fs::path& log) {
  const pid_t child = fork();
  if (child == 0) {
    alarm(60);
    execl("/proc/self/exe", "ssf2t_crash_dump_tests", "--child", mode, log.c_str(), static_cast<char*>(nullptr));
    _exit(127);
  }
  int status = -1;
  if (child < 0 || waitpid(child, &status, 0) != child) return -1;
  return status;
}

struct Crash {
  TempTree tree;
  fs::path log = tree.root() / LogName(7);
  int status = 0;
  explicit Crash(const char* mode) { status = RunChild(mode, log); }
};

void CheckReported(const char* mode, int signal, const char* code) {
  const Crash crash(mode);
  const std::string text = Read(crash.log), name = mode;
  Check(WIFSIGNALED(crash.status) && WTERMSIG(crash.status) == signal, name + ": the process ends by its own signal");
  Check(Count(text, "CRASH REPORT") == 1, name + ": the crash report is written once");
  Check(Has(text, "Linux fatal signal") && Has(text, code) && Has(text, "Stack trace: ") && Has(text, "Faulting module: "), name + ": it keeps its facts");
  Check(!Has(text, "Minidump") && DumpFiles(crash.tree.root()).empty(), name + ": no file is called a dump");
  Check(FindCrashDump(crash.log).problem == DumpProblem::kNoCrash, name + ": no dump is offered");
}

void TestAccessViolation() { CheckReported("access-violation", SIGSEGV, "(ACCESS_VIOLATION)"); }

void TestKinds() {
  CheckReported("illegal-instruction", SIGILL, "(ILLEGAL_INSTRUCTION)");
  CheckReported("abort", SIGABRT, "(STATUS_FATAL_APP_EXIT)");
  CheckReported("cpp-exception", SIGABRT, "(STATUS_FATAL_APP_EXIT)");
}

void TestThreads() { CheckReported("thread", SIGSEGV, "(ACCESS_VIOLATION)"); }

void TestMoments() {
  CheckReported("at-exit", SIGSEGV, "(ACCESS_VIOLATION)");
  const Crash early("before-install");
  Check(WIFSIGNALED(early.status) && !fs::exists(early.log), "a crash before the log exists writes nothing");
}

void TestNoCrash() {
  const Crash run("normal");
  Check(WIFEXITED(run.status) && WEXITSTATUS(run.status) == 0 && !Has(Read(run.log), "CRASH REPORT"), "a normal run writes no report");
}

void TestSystemSettings() {
  const Crash run("limits");
  Check(WIFEXITED(run.status) && WEXITSTATUS(run.status) == 0, "core files stay as the system has them");
}

void TestUnicodeFolder() {
  TempTree tree;
  const fs::path log = tree.Folder(fs::path(u8"a\u00e7\u00e3o \u65e5\u672c")) / LogName(7);
  RunChild("access-violation", log);
  Check(Count(Read(log), "CRASH REPORT") == 1, "a Unicode folder takes the report");
}

#endif

}  // namespace

int main(int argc, char** argv) {
#if defined(_WIN32)
  (void)argc;
  (void)argv;
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
  int count = 0;
  LPWSTR* arguments = CommandLineToArgvW(GetCommandLineW(), &count);
  if (arguments && count >= 4 && std::wstring_view(arguments[1]) == L"--child") {
    const std::u8string log = fs::path(arguments[3]).u8string();
    return RunChildMode(arguments[2], std::string(log.begin(), log.end()));
  }
  LocalFree(arguments);
#else
  if (argc >= 4 && std::string_view(argv[1]) == "--child") return RunChildMode(argv[2], argv[3]);
#endif
  return picker_test::Run("crash dumps", {
      {"access violation", TestAccessViolation},
      {"kinds", TestKinds},
      {"threads", TestThreads},
      {"moments", TestMoments},
      {"no crash", TestNoCrash},
      {"unicode folder", TestUnicodeFolder},
#if defined(_WIN32)
      {"contents", TestContents},
      {"failing writer", TestFailingWriter},
      {"report crashes", TestReportCrashes},
      {"existing dumps", TestExistingDumps},
      {"at the same time", TestAtTheSameTime},
      {"read-only folder", TestReadOnlyFolder},
      {"debugger", TestDebugger},
#else
      {"system settings", TestSystemSettings},
#endif
  });
}
