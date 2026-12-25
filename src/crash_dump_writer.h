// Writes the minidump of a crashed process beside its log. Windows only: Linux keeps the CRASH REPORT text alone.
#pragma once

#if defined(_WIN32)

#include <cstdint>

struct _EXCEPTION_POINTERS;

namespace ssf2t {

struct CrashDumpResult {
  bool written = false;
  char name[128] = {};  // the file's own name, UTF-8
  uint64_t bytes = 0;
  const char* problem = nullptr;  // why nothing was written
  uint32_t error = 0;
};

// Loads dbghelp and starts the thread that will write the dump, while the process is healthy.
void PrepareCrashDumps();

// One dump per process, written from the prepared thread; the crashed thread waits for it, for a limited time.
void WriteCrashDump(const wchar_t* log_path, _EXCEPTION_POINTERS* exception, uint32_t thread_id, CrashDumpResult& result);

// The random name of this process's crash, which its log line and its dump share.
const char* CrashId();

namespace crash_detail {

// Tests: a stand-in for MiniDumpWriteDump, with its signature.
void ReplaceDumpFunction(void* function);

}  // namespace crash_detail

}  // namespace ssf2t

#endif
