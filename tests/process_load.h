#pragma once

// What this process holds: threads, handles (file descriptors on Linux) and memory of its own.

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// psapi.h and tlhelp32.h need windows.h first.
#include <psapi.h>
#include <tlhelp32.h>
#endif

namespace ssf2t::test {

struct ProcessLoad {
  int threads = 0, handles = 0;
  int64_t memory = 0;  // bytes
};

inline ProcessLoad ThisProcess() {
  ProcessLoad load;
#if defined(_WIN32)
  DWORD handles = 0;
  GetProcessHandleCount(GetCurrentProcess(), &handles);
  load.handles = int(handles);
  const HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
  THREADENTRY32 entry{};
  entry.dwSize = sizeof entry;
  for (BOOL more = Thread32First(all, &entry); more; more = Thread32Next(all, &entry)) load.threads += entry.th32OwnerProcessID == GetCurrentProcessId();
  CloseHandle(all);
  PROCESS_MEMORY_COUNTERS_EX memory{};
  K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof memory);
  load.memory = int64_t(memory.PrivateUsage);
#else
  const auto count = [](const char* folder) { return int(std::distance(std::filesystem::directory_iterator(folder), {})); };
  load.threads = count("/proc/self/task");
  load.handles = count("/proc/self/fd");
  std::ifstream status("/proc/self/status");
  for (std::string field; status >> field;) {
    if (field != "RssAnon:") continue;
    status >> load.memory;
    load.memory *= 1024;
  }
#endif
  return load;
}

}  // namespace ssf2t::test
