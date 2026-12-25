// Made-up minidumps and the session logs that name them. Never a real dump.
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

#include "crash_dump_file.h"
#include "picker_test.h"

namespace dump_test {

namespace fs = std::filesystem;
using namespace ssf2t;

inline const std::string kGameplay = "[2026-12-20 10:00:00.000] [info] [sys] [t2] Guest memory arena mapped\n";
inline const std::string kCrashBlock =
    "[2026-12-20 10:05:00.000] [error] [core] [t7] CRASH REPORT\n"
    "[2026-12-20 10:05:00.000] [error] [core] [t7] Exception code: 0xC0000005 (ACCESS_VIOLATION)\n";
inline const std::string kCrash1 = "00000000000000A1", kCrash2 = "00000000000000B2", kCrash3 = "00000000000000C3";

inline void Append32(std::string& out, uint32_t value) {
  for (int i = 0; i < 4; ++i) out += char(value >> (8 * i) & 0xFF);
}

inline std::string DumpComment(const std::string& crash, const std::string& log) {
  return "SSF2T HD Remix 0.4.1 crash dump, exception 0xC0000005 on thread 7, crash " + crash + ", log " + log;
}

// A header, a directory, the comment and a stream that fills the file up to `bytes`.
inline std::string DumpBytes(const std::string& comment, size_t bytes = 4096) {
  constexpr uint32_t kStreams = 2, kDirectory = 32, kCommentAt = kDirectory + kStreams * 12;
  const uint32_t comment_bytes = uint32_t(comment.size() + 1), filler_at = kCommentAt + comment_bytes;
  std::string out = "MDMP";
  for (const uint32_t value : {0xA793u, kStreams, kDirectory, 0u, 0u, 0u, 0u}) Append32(out, value);
  for (const uint32_t value : {10u, comment_bytes, kCommentAt, 0x10001u, uint32_t(bytes) - filler_at, filler_at}) Append32(out, value);
  out += comment;
  out += '\0';
  for (uint32_t at = 0; out.size() < bytes; ++at) out += char((at * 2654435761u) >> 24);
  return out;
}

inline std::string DumpLine(const std::string& name, uint64_t bytes, const std::string& crash) {
  return "[2026-12-20 10:05:00.100] [error] [core] [t7] Minidump: " + name + " (" + std::to_string(bytes) + " bytes, crash " + crash + ")\n";
}

inline void Write(const fs::path& file, const std::string& bytes) { std::ofstream(file, std::ios::binary | std::ios::trunc) << bytes; }

inline std::string Read(const fs::path& file) {
  std::ifstream in(file, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

inline std::string LogName(int session) {
  char name[40];
  std::snprintf(name, sizeof(name), "ssf2t_hd_remix_%03d.log", session);
  return name;
}

// A session that crashed: its log and its dump of `bytes`. Returns the log.
inline fs::path CrashedSession(const fs::path& folder, int session, const std::string& crash = kCrash1, size_t bytes = 4096) {
  const fs::path log = folder / LogName(session);
  const std::string dump = CrashDumpName(LogName(session));
  Write(folder / dump, DumpBytes(DumpComment(crash, LogName(session)), bytes));
  Write(log, kGameplay + kCrashBlock + DumpLine(dump, bytes, crash));
  return log;
}

inline void Age(const fs::path& path, std::chrono::minutes age) { fs::last_write_time(path, fs::file_time_type::clock::now() - age); }

}  // namespace dump_test
