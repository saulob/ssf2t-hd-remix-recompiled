#pragma once

#include <cstddef>
#include <cstdint>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>
#else
#include <filesystem>
#include <fstream>
#include <iterator>
#include <unistd.h>
#endif

namespace ssf2t::test {

// What the host gives this process: threads, open handles or files, and memory.
struct ProcessResources {
  int64_t threads = 0;
  int64_t handles = 0;
  int64_t bytes = 0;
};

#if defined(_WIN32)
inline ProcessResources MeasureProcess() {
  ProcessResources now;
  DWORD handles = 0;
  if (GetProcessHandleCount(GetCurrentProcess(), &handles)) now.handles = handles;
  PROCESS_MEMORY_COUNTERS_EX memory{};
  if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory))) {
    now.bytes = int64_t(memory.PrivateUsage);
  }
  const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
  if (snapshot != INVALID_HANDLE_VALUE) {
    THREADENTRY32 entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Thread32First(snapshot, &entry); more; more = Thread32Next(snapshot, &entry)) {
      now.threads += entry.th32OwnerProcessID == GetCurrentProcessId();
    }
    CloseHandle(snapshot);
  }
  return now;
}
#else
inline ProcessResources MeasureProcess() {
  namespace fs = std::filesystem;
  ProcessResources now;
  std::error_code ec;
  now.threads = std::distance(fs::directory_iterator("/proc/self/task", ec), fs::directory_iterator());
  now.handles = std::distance(fs::directory_iterator("/proc/self/fd", ec), fs::directory_iterator());
  int64_t size = 0, resident = 0;
  std::ifstream("/proc/self/statm") >> size >> resident;
  now.bytes = resident * sysconf(_SC_PAGESIZE);
  return now;
}
#endif

}  // namespace ssf2t::test
