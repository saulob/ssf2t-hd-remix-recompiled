#include "crash_dump_file.h"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <system_error>
#include <vector>

#include "log_path.h"

namespace ssf2t {
namespace fs = std::filesystem;
namespace {

constexpr std::string_view kLogSuffix = ".log";
constexpr std::string_view kDigits = "0123456789";
constexpr size_t kMostSizeDigits = 12;
constexpr uintmax_t kLogTailBytes = 1024 * 1024;
// MINIDUMP_HEADER, MINIDUMP_DIRECTORY and CommentStreamA of dbghelp's format.
constexpr size_t kHeaderBytes = 32, kEntryBytes = 12;
constexpr std::string_view kSignature = "MDMP";
constexpr uint32_t kFormatVersion = 0xA793;
constexpr uint32_t kMostStreams = 1024;
constexpr uint32_t kCommentStream = 10;
constexpr uint32_t kMostCommentBytes = 1024;
// A dump another running process is still writing is younger than this.
constexpr auto kAbandonedAfter = std::chrono::minutes(10);

std::string NameOf(const fs::path& path) {
  const std::u8string text = path.filename().u8string();
  return std::string(text.begin(), text.end());
}

bool IsCrashId(std::string_view text) {
  return text.size() == kCrashIdDigits && std::all_of(text.begin(), text.end(), [](char c) {
           return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'F');
         });
}

std::string ReadPart(std::ifstream& in, uintmax_t offset, size_t size) {
  std::string text(size, '\0');
  in.clear();
  in.seekg(std::streamoff(offset));
  in.read(text.data(), std::streamsize(size));
  text.resize(size_t(std::max<std::streamsize>(in.gcount(), 0)));
  return text;
}

uint32_t LittleEndian32(std::string_view bytes, size_t at) {
  uint32_t value = 0;
  for (size_t i = 0; i < 4; ++i) value |= uint32_t(static_cast<unsigned char>(bytes[at + i])) << (8 * i);
  return value;
}

// A dump cut short, or still being written, has streams past its end.
DumpProblem ReadLayout(std::ifstream& in, uint64_t size, std::string& comment) {
  const std::string header = ReadPart(in, 0, kHeaderBytes);
  if (header.size() < kHeaderBytes || !header.starts_with(kSignature) ||
      (LittleEndian32(header, 4) & 0xFFFF) != kFormatVersion) {
    return DumpProblem::kNotADump;
  }
  const uint32_t streams = LittleEndian32(header, 8), directory = LittleEndian32(header, 12);
  if (streams == 0 || streams > kMostStreams) return DumpProblem::kNotADump;
  const size_t length = size_t(streams) * kEntryBytes;
  if (uint64_t(directory) + length > size) return DumpProblem::kIncomplete;
  const std::string entries = ReadPart(in, directory, length);
  if (entries.size() < length) return DumpProblem::kIncomplete;
  for (size_t at = 0; at < length; at += kEntryBytes) {
    const uint32_t bytes = LittleEndian32(entries, at + 4), start = LittleEndian32(entries, at + 8);
    if (bytes > 0 && uint64_t(start) + bytes > size) return DumpProblem::kIncomplete;
    if (LittleEndian32(entries, at) == kCommentStream && bytes <= kMostCommentBytes) {
      comment = ReadPart(in, start, bytes);
      while (!comment.empty() && comment.back() == '\0') comment.pop_back();
    }
  }
  return DumpProblem::kNone;
}

DumpProblem CheckCrashDump(CrashDump& dump) {
  std::error_code ec;
  const fs::file_status status = fs::symlink_status(dump.file, ec);
  if (status.type() == fs::file_type::not_found) return DumpProblem::kMissing;
  if (ec || status.type() != fs::file_type::regular) return DumpProblem::kNotAFile;
  const uintmax_t size = fs::file_size(dump.file, ec);
  if (ec) return DumpProblem::kNotAFile;
  dump.written = fs::last_write_time(dump.file, ec);
  if (ec) return DumpProblem::kNotAFile;
  std::ifstream in(dump.file, std::ios::binary);
  if (!in) return DumpProblem::kNotAFile;
  std::string comment;
  if (const DumpProblem problem = ReadLayout(in, size, comment); problem != DumpProblem::kNone) return problem;
  if (!comment.ends_with(kDumpCommentCrash + dump.crash + kDumpCommentLog + dump.log)) return DumpProblem::kNotThisLog;
  if (size != dump.bytes) return size < dump.bytes ? DumpProblem::kIncomplete : DumpProblem::kChanged;
  return size > kMostDumpBytes ? DumpProblem::kTooLarge : DumpProblem::kNone;
}

bool TakePrefix(std::string_view& text, std::string_view prefix) {
  if (!text.starts_with(prefix)) return false;
  text.remove_prefix(prefix.size());
  return true;
}

// The whole prefix the crash report writes is required, so no message that quotes such a line passes for one.
std::optional<DumpRecord> ParseDumpLine(std::string_view line) {
  constexpr size_t kTimeLength = std::string_view("[2026-01-01 00:00:00.000").size();
  if (line.ends_with('\r')) line.remove_suffix(1);
  if (!line.starts_with('[') || line.size() <= kTimeLength) return std::nullopt;
  line.remove_prefix(kTimeLength);
  if (!TakePrefix(line, "] [error] [core] [t")) return std::nullopt;
  line.remove_prefix(std::min(line.find_first_not_of(kDigits), line.size()));
  if (!TakePrefix(line, "] ") || !TakePrefix(line, kDumpLineStart) || !line.ends_with(')')) return std::nullopt;
  line.remove_suffix(1);
  const size_t bytes_end = line.rfind(kDumpLineBytes);
  const size_t open = line.rfind(" (", bytes_end);
  if (bytes_end == std::string_view::npos || open == std::string_view::npos || open == 0) return std::nullopt;
  const std::string_view bytes = line.substr(open + 2, bytes_end - open - 2);
  const std::string_view crash = line.substr(bytes_end + std::string_view(kDumpLineBytes).size());
  if (bytes.empty() || bytes.size() > kMostSizeDigits || bytes.find_first_not_of(kDigits) != std::string_view::npos ||
      !IsCrashId(crash)) {
    return std::nullopt;
  }
  return DumpRecord{std::string(line.substr(0, open)), std::stoull(std::string(bytes)), std::string(crash)};
}

bool NamesADumpOf(std::string_view log_name, std::string_view dump_name) {
  for (int number = 1; number <= kMostDumpNames; ++number) {
    if (CrashDumpName(log_name, number) == dump_name) return true;
  }
  return false;
}

}  // namespace

std::string CrashDumpName(std::string_view log_name, int number) {
  if (log_name.size() <= kLogSuffix.size() || !log_name.ends_with(kLogSuffix) || number < 1 || number > kMostDumpNames) return {};
  log_name.remove_suffix(kLogSuffix.size());
  return std::string(log_name) + (number > 1 ? "_" + std::to_string(number) : std::string()) + ".dmp";
}

std::optional<DumpRecord> ReadDumpRecord(std::string_view log_text) {
  while (!log_text.empty()) {
    const size_t start = log_text.rfind('\n') + 1;
    if (std::optional<DumpRecord> record = ParseDumpLine(log_text.substr(start))) return record;
    if (start == 0) break;
    log_text = log_text.substr(0, start - 1);
  }
  return std::nullopt;
}

CrashDump FindCrashDump(const fs::path& log) {
  CrashDump dump;
  dump.log = NameOf(log);
  std::error_code ec;
  const uintmax_t size = fs::file_size(log, ec);
  std::ifstream in(log, std::ios::binary);
  if (ec || !in) return dump;
  const uintmax_t offset = size > kLogTailBytes ? size - kLogTailBytes : 0;
  const std::optional<DumpRecord> record = ReadDumpRecord(ReadPart(in, offset, size_t(size - offset)));
  if (!record) return dump;
  dump.name = record->name;
  dump.bytes = record->bytes;
  dump.crash = record->crash;
  if (!NamesADumpOf(dump.log, dump.name)) {
    dump.problem = DumpProblem::kNotThisLog;
    return dump;
  }
  dump.file = log.parent_path() / fs::path(std::u8string(dump.name.begin(), dump.name.end()));
  dump.problem = CheckCrashDump(dump);
  return dump;
}

DumpProblem RecheckCrashDump(const CrashDump& dump) {
  CrashDump now = dump;
  const DumpProblem problem = CheckCrashDump(now);
  if (problem != DumpProblem::kNone) return problem;
  return now.written == dump.written ? DumpProblem::kNone : DumpProblem::kChanged;
}

void TidyCrashDumps(const fs::path& folder, size_t keep) {
  struct Kept {
    int session;
    int number;
    fs::path file;
  };
  std::vector<Kept> dumps;
  std::error_code ec;
  for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
    const std::optional<SessionFile> found = ReadSessionFileName(NameOf(it->path()), "ssf2t_hd_remix");
    std::error_code entry;
    if (!found || found->kind == SessionFile::Kind::kLog || it->is_symlink(entry) || !it->is_regular_file(entry)) continue;
    if (found->kind == SessionFile::Kind::kDump) {
      dumps.push_back({found->session, found->number, it->path()});
      continue;
    }
    const fs::file_time_type written = it->last_write_time(entry);
    if (!entry && fs::file_time_type::clock::now() - written > kAbandonedAfter) fs::remove(it->path(), entry);
  }
  if (ec || dumps.size() <= keep) return;
  std::sort(dumps.begin(), dumps.end(), [](const Kept& a, const Kept& b) {
    return a.session != b.session ? a.session > b.session : a.number > b.number;
  });
  for (size_t i = keep; i < dumps.size(); ++i) fs::remove(dumps[i].file, ec);
}

}  // namespace ssf2t
