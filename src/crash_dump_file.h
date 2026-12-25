// The minidump beside a session log: its name, whether it is this log's own and whole, and which old ones are kept.
//
// The crashed process names its dump and gives it a random crash id in the log, and writes both names into the dump. A dump
// belongs to a log only when all of that agrees; times are never compared between files.
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace ssf2t {

// Matches INCIDENT in server/ssf2t-lobby/src/incidents.js.
inline constexpr uint64_t kMostDumpBytes = 8 * 1024 * 1024;
inline constexpr size_t kDumpChunkBytes = 64 * 1024;

inline constexpr int kMostDumpNames = 19;
inline constexpr size_t kCrashIdDigits = 16;
inline constexpr size_t kMostKeptDumps = 10;
inline constexpr char kPartialDumpSuffix[] = ".part";
// "Minidump: <name> (<bytes> bytes, crash <id>)" after the log's own line prefix.
inline constexpr char kDumpLineStart[] = "Minidump: ";
inline constexpr char kDumpLineBytes[] = " bytes, crash ";
// The dump's comment stream: "... crash <id>, log <name>".
inline constexpr char kDumpCommentCrash[] = "crash ";
inline constexpr char kDumpCommentLog[] = ", log ";

// ssf2t_hd_remix_012.log: ssf2t_hd_remix_012.dmp, then ssf2t_hd_remix_012_2.dmp up to _19. Empty for another extension.
std::string CrashDumpName(std::string_view log_name, int number = 1);

struct DumpRecord {
  std::string name;
  uint64_t bytes = 0;
  std::string crash;
};
// The last dump a log's text says was written.
std::optional<DumpRecord> ReadDumpRecord(std::string_view log_text);

enum class DumpProblem {
  kNone,
  kNoCrash,     // the log names no dump
  kMissing,     // it does, and the file is gone
  kNotThisLog,  // the file is another session's
  kNotAFile,    // a folder, a link or a file that cannot be read
  kNotADump,
  kIncomplete,
  kTooLarge,  // over what the service takes
  kChanged,   // no longer the file that was checked
};

struct CrashDump {
  std::filesystem::path file;
  std::string name;
  uint64_t bytes = 0;
  std::filesystem::file_time_type written;
  std::string crash;
  std::string log;
  DumpProblem problem = DumpProblem::kNoCrash;

  bool usable() const { return problem == DumpProblem::kNone; }
};

// The dump of the session `log` holds. Reads the end of the log and the dump's directory, never the whole dump.
CrashDump FindCrashDump(const std::filesystem::path& log);
// The same questions again for a dump that was found usable, before its bytes leave the PC.
DumpProblem RecheckCrashDump(const CrashDump& dump);

// Keeps the newest dumps in `folder` and removes dumps a crash or a full disk left unfinished. Touches only regular files
// with this port's own dump names.
void TidyCrashDumps(const std::filesystem::path& folder, size_t keep = kMostKeptDumps);

}  // namespace ssf2t
