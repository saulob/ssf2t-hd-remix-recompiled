#include "crash_dump_writer.h"

#if defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <dbghelp.h>

#include "crash_dump_file.h"
#include "crash_text.h"

#if defined(SSF2T_PORT_VERSION)
#define SSF2T_DUMP_GAME_VERSION SSF2T_PORT_VERSION
#else
#define SSF2T_DUMP_GAME_VERSION "unknown"
#endif

namespace ssf2t {
namespace {

constexpr DWORD kDumpTimeoutMs = 60000;
constexpr SIZE_T kDumpStackBytes = 256 * 1024;
constexpr size_t kPathChars = 1100;
constexpr DWORD kFault = 0xE0000001;

// Stacks reduced to what a call stack needs and module paths without the player's folders; no heap, no environment, no
// game memory.
constexpr auto kDumpType =
    static_cast<MINIDUMP_TYPE>(MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules | MiniDumpWithFullMemoryInfo |
                               MiniDumpFilterMemory | MiniDumpFilterModulePaths);

using DumpFunction = decltype(&MiniDumpWriteDump);

struct DumpJob {
  const wchar_t* log_path = nullptr;
  EXCEPTION_POINTERS* exception = nullptr;
  DWORD thread = 0;
  CrashDumpResult result;
};

DumpFunction g_write_dump = nullptr;
HANDLE g_dump_thread = nullptr;
HANDLE g_requested = nullptr;
HANDLE g_finished = nullptr;
volatile LONG g_used = 0;
DumpJob g_job;
wchar_t g_dump_path[kPathChars];
wchar_t g_partial_path[kPathChars];
char g_comment[512];
char g_crash_id[kCrashIdDigits + 1] = {};

void MakeCrashId() {
  LARGE_INTEGER counter{};
  FILETIME time{};
  QueryPerformanceCounter(&counter);
  GetSystemTimePreciseAsFileTime(&time);
  uint64_t mix = (uint64_t(time.dwHighDateTime) << 32 | time.dwLowDateTime) ^ (uint64_t(counter.QuadPart) << 17) ^
                 (uint64_t(GetCurrentProcessId()) << 40);
  mix = (mix ^ (mix >> 30)) * 0xBF58476D1CE4E5B9ull;
  mix = (mix ^ (mix >> 27)) * 0x94D049BB133111EBull;
  mix ^= mix >> 31;
  for (size_t i = 0; i < kCrashIdDigits; ++i) g_crash_id[i] = "0123456789ABCDEF"[(mix >> (60 - 4 * i)) & 0xF];
}

const wchar_t* FileName(const wchar_t* path) {
  const wchar_t* name = path;
  for (const wchar_t* c = path; *c != L'\0'; ++c) {
    if (*c == L'\\' || *c == L'/') name = c + 1;
  }
  return name;
}

void Narrow(char* out, size_t size, const wchar_t* text) {
  if (WideCharToMultiByte(CP_UTF8, 0, text, -1, out, int(size), nullptr, nullptr) <= 0) out[0] = '\0';
}

bool Append(wchar_t* out, size_t& used, const wchar_t* text, size_t length) {
  if (used + length + 1 > kPathChars) return false;
  for (size_t i = 0; i < length; ++i) out[used++] = text[i];
  out[used] = L'\0';
  return true;
}

// <log without .log>.dmp, _2.dmp and so on, and the same with .part.
bool MakePaths(const wchar_t* log_path, int number) {
  size_t length = size_t(lstrlenW(log_path));
  if (length <= 4 || lstrcmpiW(log_path + length - 4, L".log") != 0) return false;
  length -= 4;
  size_t used = 0;
  wchar_t suffix[8] = L"";
  size_t digits = 0;
  if (number > 1) {
    suffix[digits++] = L'_';
    if (number >= 10) suffix[digits++] = wchar_t(L'0' + number / 10);
    suffix[digits++] = wchar_t(L'0' + number % 10);
  }
  if (!Append(g_dump_path, used, log_path, length) || !Append(g_dump_path, used, suffix, digits) ||
      !Append(g_dump_path, used, L".dmp", 4)) {
    return false;
  }
  size_t partial = 0;
  return Append(g_partial_path, partial, g_dump_path, used) && Append(g_partial_path, partial, L".part", 5);
}

void Fail(CrashDumpResult& result, const char* problem, DWORD error) {
  result.problem = problem;
  result.error = error;
}

HANDLE OpenPartialFile(const DumpJob& job, int& number, DWORD& error) {
  for (; number <= kMostDumpNames; ++number) {
    if (!MakePaths(job.log_path, number)) {
      error = ERROR_BAD_PATHNAME;
      return INVALID_HANDLE_VALUE;
    }
    if (GetFileAttributesW(g_dump_path) != INVALID_FILE_ATTRIBUTES) continue;
    const HANDLE file = CreateFileW(g_partial_path, GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE) return file;
    error = GetLastError();
    if (error != ERROR_FILE_EXISTS && error != ERROR_SHARING_VIOLATION) return INVALID_HANDLE_VALUE;
  }
  error = ERROR_FILE_EXISTS;
  return INVALID_HANDLE_VALUE;
}

void MakeComment(const DumpJob& job) {
  char log_name[128];
  Narrow(log_name, sizeof(log_name), FileName(job.log_path));
  CrashWriter comment(g_comment, sizeof(g_comment));
  comment.Text("SSF2T HD Remix " SSF2T_DUMP_GAME_VERSION " crash dump, exception ");
  comment.Hex(job.exception != nullptr ? job.exception->ExceptionRecord->ExceptionCode : 0, 8);
  comment.Text(" on thread ");
  comment.Dec(job.thread);
  comment.Text(", ");
  comment.Text(kDumpCommentCrash);
  comment.Text(g_crash_id);
  comment.Text(kDumpCommentLog);
  comment.Text(log_name);
  comment.Finish();
}

// 0, or the error. A fault inside dbghelp ends the attempt, not the process's own crash handling.
DWORD CallDumpFunction(HANDLE file, const DumpJob& job) {
  MINIDUMP_USER_STREAM stream = {CommentStreamA, ULONG(lstrlenA(g_comment) + 1), g_comment};
  MINIDUMP_USER_STREAM_INFORMATION streams = {1, &stream};
  MINIDUMP_EXCEPTION_INFORMATION exception = {job.thread, job.exception, FALSE};
  __try {
    if (g_write_dump(GetCurrentProcess(), GetCurrentProcessId(), file, kDumpType,
                     job.exception != nullptr ? &exception : nullptr, &streams, nullptr)) {
      return 0;
    }
    const DWORD error = GetLastError();
    return error != 0 ? error : ERROR_GEN_FAILURE;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return kFault;
  }
}

void WriteDumpFile(DumpJob& job) {
  int number = 1;
  DWORD error = 0;
  const HANDLE file = OpenPartialFile(job, number, error);
  if (file == INVALID_HANDLE_VALUE) {
    Fail(job.result, "the file could not be created", error);
    return;
  }
  MakeComment(job);
  error = CallDumpFunction(file, job);
  LARGE_INTEGER size{};
  if (error == 0 && (!FlushFileBuffers(file) || !GetFileSizeEx(file, &size))) error = GetLastError();
  CloseHandle(file);
  if (error != 0) {
    DeleteFileW(g_partial_path);
    Fail(job.result, error == kFault ? "the dump writer faulted" : "the dump writer failed", error);
    return;
  }
  // The finished name never holds an unfinished dump, and never replaces another one.
  while (!MoveFileExW(g_partial_path, g_dump_path, 0)) {
    error = GetLastError();
    wchar_t written[kPathChars];
    lstrcpynW(written, g_partial_path, int(kPathChars));
    if ((error != ERROR_ALREADY_EXISTS && error != ERROR_FILE_EXISTS) || ++number > kMostDumpNames ||
        !MakePaths(job.log_path, number)) {
      DeleteFileW(written);
      Fail(job.result, "the file could not be named", error);
      return;
    }
    lstrcpynW(g_partial_path, written, int(kPathChars));
  }
  Narrow(job.result.name, sizeof(job.result.name), FileName(g_dump_path));
  job.result.bytes = uint64_t(size.QuadPart);
  job.result.written = true;
}

DWORD WINAPI DumpThread(void*) {
  WaitForSingleObject(g_requested, INFINITE);
  WriteDumpFile(g_job);
  SetEvent(g_finished);
  return 0;
}

}  // namespace

void PrepareCrashDumps() {
  if (g_dump_thread != nullptr) return;
  MakeCrashId();
  const HMODULE dbghelp = LoadLibraryExW(L"dbghelp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
  if (g_write_dump == nullptr && dbghelp != nullptr) {
    g_write_dump = reinterpret_cast<DumpFunction>(reinterpret_cast<void*>(GetProcAddress(dbghelp, "MiniDumpWriteDump")));
  }
  g_requested = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  g_finished = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (g_write_dump == nullptr || g_requested == nullptr || g_finished == nullptr) return;
  g_dump_thread = CreateThread(nullptr, kDumpStackBytes, &DumpThread, nullptr, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
}

void WriteCrashDump(const wchar_t* log_path, _EXCEPTION_POINTERS* exception, uint32_t thread_id, CrashDumpResult& result) {
  if (InterlockedExchange(&g_used, 1) != 0) {
    Fail(result, "this process already tried", 0);
    return;
  }
  if (g_dump_thread == nullptr) {
    Fail(result, "dbghelp could not be loaded", 0);
    return;
  }
  g_job.log_path = log_path;
  g_job.exception = exception;
  g_job.thread = thread_id;
  SetEvent(g_requested);
  if (WaitForSingleObject(g_finished, kDumpTimeoutMs) != WAIT_OBJECT_0) {
    Fail(result, "not finished in time", WAIT_TIMEOUT);
    return;
  }
  result = g_job.result;
}

const char* CrashId() { return g_crash_id; }

namespace crash_detail {

void ReplaceDumpFunction(void* function) { g_write_dump = reinterpret_cast<DumpFunction>(function); }

}  // namespace crash_detail

}  // namespace ssf2t

#endif
