#include "bug_report.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <system_error>
#include <thread>

#include "localization/ui_text.h"

namespace ssf2t {
namespace fs = std::filesystem;
namespace {

constexpr std::string_view kLogPrefix = "ssf2t_hd_remix_";
constexpr std::string_view kLogSuffix = ".log";
constexpr size_t kFewestLogDigits = 3, kMostLogDigits = 9;
constexpr size_t kLogsLookedAt = 200;
constexpr size_t kSessionHeadBytes = 128 * 1024;
// More than the report keeps, so that scrubbing cannot leave it short.
constexpr size_t kLogTailBytes = 256 * 1024;

// Only a session that starts the game writes one of these: the port's own lines, which Minimal logging keeps, and the one
// of ReXGlue before 0.15. The launcher writes the other when it closes.
constexpr std::string_view kGameplayMarks[] = {"Game license:", "Runtime configuration:", "Guest memory arena mapped"};
constexpr std::string_view kLauncherClosedMark = "Launcher closed";
// The header of the block src/crash_report.cpp adds to the log of the session that crashed.
constexpr std::string_view kCrashPrefix = "[error] [core] [t";
constexpr std::string_view kCrashHeader = "] CRASH REPORT";

// What the log says once about the game's files, the GPU, how it shows frames, the processor, the sound, the fight area and
// how the last Online Match ended. A shortened log would lose it.
constexpr std::string_view kGraphicsMarks[] = {
    "Build:",          "Runtime build:",    "DXGI adapter:",     "Vulkan device:", "Swap chain:",   "Runtime GPU:",  "Runtime display:",
    "Runtime timing:", "Runtime renderer:", "Runtime CPU:",   "Audio output:", "Audio engine:",
    "Launcher Display:", "Launcher Gameplay:", "Runtime fight area:", "Runtime arena:",
    "Game files:",     "Game license:",     "online_match refused", "online_match ended"};
// These change while the game runs, so an old line would pass for the last one.
constexpr std::string_view kChangingMarks[] = {"Runtime fight area:", "Runtime arena:", "online_match refused",
                                               "online_match ended"};
constexpr std::string_view kDeviceLostMark = "GPU device lost:";
constexpr std::string_view kSummaryTitle =
    "Game, GPU, processor, sound, fight area and Online Match, the last lines of the part of this log that was left out:";
constexpr size_t kMostSummaryLine = 512, kMostSummaryBytes = 10 * 1024;
constexpr uintmax_t kMostSearchedBytes = 16 * 1024 * 1024;

constexpr char kDescriptionKey[] = "description";
constexpr char kLogTextKey[] = "log_text";
constexpr size_t kReceiptHexDigits = 64;
constexpr size_t kTicketLength = 11;

struct FieldName {
  std::string_view key;
  std::string_view label;
};
constexpr FieldName kFieldNames[] = {
    {kDescriptionKey, "Description"},
    {"launcher_version", "Port version"},
    {"guest", "Game image"},
    {"platform", "Platform"},
    {"operating_system", "Operating system"},
    {"runtime", "Runtime"},
    {"log_file", "Selected log"},
    {"log_clipped", "Log shortened to its end"},
    {kLogTextKey, "Log after privacy filtering"},
};

constexpr const char* kMonths[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

std::string ReadPart(const fs::path& file, uintmax_t offset, size_t size) {
  std::ifstream in(file, std::ios::binary);
  std::string text(size, '\0');
  in.seekg(std::streamoff(offset));
  in.read(text.data(), std::streamsize(size));
  text.resize(size_t(std::max<std::streamsize>(in.gcount(), 0)));
  return text;
}

struct Session {
  LogActivity activity = LogActivity::kLauncher;
  bool closed_in_launcher = false;
};

Session ReadSession(const fs::path& file) {
  const std::string head = ReadPart(file, 0, kSessionHeadBytes);
  const auto holds = [&](std::string_view mark) { return head.find(mark) != std::string::npos; };
  if (std::ranges::any_of(kGameplayMarks, holds)) return {LogActivity::kGameplay, false};
  return {LogActivity::kLauncher, holds(kLauncherClosedMark)};
}

bool HoldsCrashReport(std::string_view text) {
  for (size_t at = text.find(kCrashHeader); at != std::string_view::npos; at = text.find(kCrashHeader, at + 1)) {
    const size_t end = at + kCrashHeader.size();
    if (end < text.size() && text[end] != '\n' && text[end] != '\r') continue;
    size_t digits = at;
    while (digits > 0 && text[digits - 1] >= '0' && text[digits - 1] <= '9') --digits;
    if (digits < at && text.substr(0, digits).ends_with(kCrashPrefix)) return true;
  }
  return false;
}

// Whether `text` ends in the thread's column: "[info] [core] [t42] " before ReXGlue 0.15, "I core       t42 " since then.
bool EndsInThreadColumn(std::string_view text) {
  if (text.ends_with("] ")) return true;
  if (!text.ends_with(' ')) return false;
  text.remove_suffix(1);
  const size_t last = text.find_last_not_of("0123456789");
  return last != std::string_view::npos && last + 1 < text.size() && text.substr(0, last + 1).ends_with(" t");
}

// Where the message that starts with `mark` begins in a line of the log.
size_t MessageAt(std::string_view line, std::string_view mark) {
  const size_t at = line.find(mark);
  return at != std::string_view::npos && EndsInThreadColumn(line.substr(0, at)) ? at : std::string_view::npos;
}

using GraphicsLines = std::array<std::string, std::size(kGraphicsMarks)>;

void FindGraphicsLines(std::string_view text, GraphicsLines& found) {
  for (size_t start = 0, end; (end = text.find('\n', start)) != std::string_view::npos; start = end + 1) {
    const std::string_view line = text.substr(start, end - start);
    if (line.size() > kMostSummaryLine) continue;
    for (size_t i = 0; i < std::size(kGraphicsMarks); ++i) {
      if (const size_t at = MessageAt(line, kGraphicsMarks[i]); at != std::string_view::npos) found[i] = line.substr(at);
    }
  }
}

// The last line of each mark in the log that `kept`, its end, does not have.
std::string GraphicsSummary(const fs::path& log, uintmax_t size, std::string_view kept) {
  GraphicsLines found;
  FindGraphicsLines(ReadPart(log, 0, kSessionHeadBytes), found);
  if (size > kSessionHeadBytes) {
    const uintmax_t from = std::max<uintmax_t>(kSessionHeadBytes, size > kMostSearchedBytes ? size - kMostSearchedBytes : 0);
    if (from > kSessionHeadBytes) {
      for (size_t i = 0; i < std::size(kGraphicsMarks); ++i) {
        if (std::ranges::find(kChangingMarks, kGraphicsMarks[i]) != std::end(kChangingMarks)) found[i].clear();
      }
    }
    // One line further back, which may be cut in two at the end of the head.
    const uintmax_t start = from - kMostSummaryLine;
    FindGraphicsLines(ReadPart(log, start, size_t(size - start)), found);
  }
  GraphicsLines shown;
  FindGraphicsLines(kept, shown);
  std::string summary;
  for (size_t i = 0; i < std::size(kGraphicsMarks); ++i) {
    if (found[i].empty() || !shown[i].empty()) continue;
    summary += "  " + found[i] + "\n";
  }
  return summary.empty() ? summary : std::string(kSummaryTitle) + "\n" + summary;
}

// The line that starts the end of the story: the lost device or the crash, else the first one.
size_t FinalDiagnosticAt(std::string_view text) {
  for (size_t start = 0; start < text.size();) {
    const size_t end = std::min(text.find('\n', start), text.size());
    const std::string_view line = text.substr(start, end - start);
    if (MessageAt(line, kDeviceLostMark) != std::string_view::npos || HoldsCrashReport(line)) return start;
    start = end + 1;
  }
  return 0;
}

bool EndsInCrashReport(const fs::path& file, uintmax_t bytes) {
  const uintmax_t offset = bytes > kLogTailBytes ? bytes - kLogTailBytes : 0;
  return HoldsCrashReport(ReadPart(file, offset, size_t(bytes - offset)));
}

std::time_t SystemTimeOf(fs::file_time_type written) {
  const auto system = std::chrono::system_clock::now() +
                      std::chrono::duration_cast<std::chrono::system_clock::duration>(written - fs::file_time_type::clock::now());
  return std::chrono::system_clock::to_time_t(system);
}

struct Candidate {
  fs::path path;
  std::string name;
  fs::file_time_type written;
  uintmax_t bytes = 0;
  bool running = false;
};

std::string NameOf(const fs::path& path) {
  const std::u8string text = path.filename().u8string();
  return std::string(text.begin(), text.end());
}

bool IsRunningLog(const fs::path& file, const fs::path& running_log) {
  std::error_code ec;
  return !running_log.empty() && (file == running_log || fs::equivalent(file, running_log, ec));
}

// A directory listing lags behind a file that is still open, so the running log is asked for its own size and time.
std::vector<Candidate> LogCandidates(const fs::path& folder, const fs::path& running_log) {
  std::vector<Candidate> found;
  std::error_code ec;
  for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
    std::error_code entry;
    const std::string name = NameOf(it->path());
    if (!IsGameLogName(name) || !it->is_regular_file(entry) || it->is_symlink(entry)) continue;
    const bool running = IsRunningLog(it->path(), running_log);
    const uintmax_t bytes = running ? fs::file_size(it->path(), entry) : it->file_size(entry);
    const fs::file_time_type written = running ? fs::last_write_time(it->path(), entry) : it->last_write_time(entry);
    if (entry || (bytes == 0 && !running)) continue;
    found.push_back({it->path(), name, written, bytes, running});
  }
  std::sort(found.begin(), found.end(), [](const Candidate& a, const Candidate& b) {
    if (a.running != b.running) return a.running;
    return a.written != b.written ? a.written > b.written : a.name > b.name;
  });
  return found;
}

void MarkRoles(std::vector<GameLog>& logs) {
  const auto played = [](const GameLog& log) { return log.activity == LogActivity::kGameplay && log.role == LogRole::kNone; };
  const auto last = std::find_if(logs.begin(), logs.end(), played);
  if (last != logs.end()) last->role = LogRole::kLastGameplay;
  for (GameLog& log : logs) {
    if (log.role != LogRole::kNone) continue;
    log.role = log.activity == LogActivity::kGameplay ? LogRole::kGameplay : LogRole::kLauncherOnly;
  }
}

std::string TrimmedDescription(std::string_view text) {
  constexpr std::string_view kSpace = " \t\r\n";
  const size_t first = text.find_first_not_of(kSpace);
  if (first == std::string_view::npos) return {};
  return std::string(text.substr(first, text.find_last_not_of(kSpace) - first + 1));
}

// A metadata field the service accepts: no more than its limit, no spaces at either end.
std::string Clamped(std::string text) {
  text.resize(BytesOfCharacters(text, kMostMetadataCharacters));
  return TrimmedDescription(text);
}

}  // namespace

bool IsGameLogName(std::string_view name) {
  if (!name.starts_with(kLogPrefix) || !name.ends_with(kLogSuffix)) return false;
  name.remove_prefix(kLogPrefix.size());
  name.remove_suffix(kLogSuffix.size());
  return name.size() >= kFewestLogDigits && name.size() <= kMostLogDigits &&
         std::all_of(name.begin(), name.end(), [](char c) { return c >= '0' && c <= '9'; });
}

std::vector<GameLog> FindGameLogs(const fs::path& folder, const fs::path& running_log, size_t most) {
  std::vector<GameLog> logs;
  std::vector<Candidate> candidates = LogCandidates(folder, running_log);
  if (candidates.size() > kLogsLookedAt) candidates.resize(kLogsLookedAt);
  bool played = false;
  for (const Candidate& candidate : candidates) {
    const bool full = logs.size() == most;
    // Launcher sessions never crowd out the last gameplay session, which takes the place of the oldest of them.
    if (full && (played || logs.empty() || logs.back().role == LogRole::kCurrent)) break;
    const Session session = ReadSession(candidate.path);
    if (full && session.activity != LogActivity::kGameplay) continue;
    if (full) logs.pop_back();
    played = played || (session.activity == LogActivity::kGameplay && !candidate.running);
    // A session that ended without closing the launcher stays: that is what a launcher crash leaves.
    if (session.closed_in_launcher && !candidate.running) continue;
    logs.push_back({candidate.path, candidate.name, SystemTimeOf(candidate.written), candidate.bytes, session.activity,
                    candidate.running ? LogRole::kCurrent : LogRole::kNone, EndsInCrashReport(candidate.path, candidate.bytes),
                    FindCrashDump(candidate.path)});
  }
  MarkRoles(logs);
  return logs;
}

size_t DefaultGameLog(const std::vector<GameLog>& logs) {
  const auto played = std::find_if(logs.begin(), logs.end(), [](const GameLog& log) { return log.activity == LogActivity::kGameplay; });
  if (played != logs.end()) return size_t(played - logs.begin());
  const auto earlier = std::find_if(logs.begin(), logs.end(), [](const GameLog& log) { return log.role != LogRole::kCurrent; });
  return earlier == logs.end() ? 0 : size_t(earlier - logs.begin());
}

void LogChoice::Scan(bool newest) {
  if (scan_) {
    scan_->newest = scan_->newest || newest;
    return;
  }
  scan_ = std::make_shared<Listing>();
  scan_->newest = newest || !ready_;
  std::thread([scan = scan_, folder = folder_, running_log = running_log_] {
    scan->logs = FindGameLogs(folder, running_log);
    scan->done = true;
  }).detach();
}

bool LogChoice::Collect() {
  if (!scan_ || !scan_->done) return false;
  const std::shared_ptr<Listing> scan = std::move(scan_);
  const fs::path before = logs_.empty() ? fs::path() : chosen().path;
  logs_ = std::move(scan->logs);
  ready_ = true;
  const auto kept = std::find_if(logs_.begin(), logs_.end(), [&](const GameLog& log) { return log.path == before; });
  selected_ = !scan->newest && kept != logs_.end() ? size_t(kept - logs_.begin()) : DefaultGameLog(logs_);
  return logs_.empty() || chosen().path != before;
}

const char* LogRoleText(LogRole role) {
  switch (role) {
    case LogRole::kCurrent: return "Current session";
    case LogRole::kLastGameplay: return "Last gameplay";
    case LogRole::kGameplay: return "Gameplay session";
    case LogRole::kLauncherOnly: return "Launcher only";
    case LogRole::kNone: break;
  }
  return nullptr;
}

const char* PreviewButtonText(bool preview_open) { return preview_open ? "Close preview" : "Open preview"; }

std::string LogDateText(std::time_t written, bool portuguese) {
  const std::tm* shown = std::localtime(&written);
  if (!shown) return {};
  const std::tm local = *shown;
  char text[40];
  if (portuguese) {
    std::snprintf(text, sizeof(text), "%02d/%02d/%04d %02d:%02d", local.tm_mday, local.tm_mon + 1, local.tm_year + 1900,
                  local.tm_hour, local.tm_min);
  } else {
    std::snprintf(text, sizeof(text), "%s %d, %04d %02d:%02d", kMonths[std::clamp(local.tm_mon, 0, 11)], local.tm_mday,
                  local.tm_year + 1900, local.tm_hour, local.tm_min);
  }
  return text;
}

std::string LogSizeText(uintmax_t bytes) {
  constexpr uintmax_t kKilobyte = 1024, kMegabyte = kKilobyte * 1024;
  char text[32];
  if (bytes < kMegabyte) {
    std::snprintf(text, sizeof(text), "%llu KB", static_cast<unsigned long long>(std::max<uintmax_t>(1, (bytes + kKilobyte / 2) / kKilobyte)));
  } else {
    std::snprintf(text, sizeof(text), "%.1f MB", double(bytes) / double(kMegabyte));
  }
  return text;
}

size_t BytesOfCharacters(std::string_view text, size_t most) {
  size_t characters = 0;
  for (size_t i = 0; i < text.size(); ++i) {
    if ((static_cast<unsigned char>(text[i]) & 0xC0) == 0x80) continue;
    if (characters == most) return i;
    ++characters;
  }
  return text.size();
}

size_t CountCharacters(std::string_view text) {
  return size_t(std::count_if(text.begin(), text.end(), [](char c) { return (static_cast<unsigned char>(c) & 0xC0) != 0x80; }));
}

DraftProblem CheckDraft(std::string_view description, bool has_log) {
  if (CountCharacters(TrimmedDescription(description)) < kFewestDescriptionCharacters) return DraftProblem::kDescriptionTooShort;
  return has_log ? DraftProblem::kNone : DraftProblem::kNoLog;
}

const std::string& BugReportPackage::Value(std::string_view key) const {
  static const std::string missing;
  const auto found = std::find_if(fields.begin(), fields.end(), [&](const BugReportField& field) { return field.key == key; });
  return found == fields.end() ? missing : found->value;
}

std::string LastBytes(std::string_view text, size_t most) {
  if (text.size() <= most) return std::string(text);
  std::string_view tail = text.substr(text.size() - most);
  const size_t line = tail.find('\n');
  if (line != std::string_view::npos && line + 1 < tail.size()) tail.remove_prefix(line + 1);
  return std::string(tail);
}

BuildResult BuildBugReport(std::string_view description, const GameLog& log, const ReportFacts& facts,
                           const PrivateFacts& private_facts, bool include_dump) {
  std::error_code ec;
  const uintmax_t size = fs::file_size(log.path, ec);
  if (ec || size == 0) return {std::nullopt, BuildFailure::kLogUnreadable};
  const uintmax_t offset = size > kLogTailBytes ? size - kLogTailBytes : 0;
  std::string raw = ReadPart(log.path, offset, size_t(size - offset));
  if (raw.empty()) return {std::nullopt, BuildFailure::kLogUnreadable};
  if (offset > 0) {
    const size_t line = raw.find('\n');
    if (line != std::string::npos) raw.erase(0, line + 1);
  }
  const std::string scrubbed = ScrubText(raw, private_facts);
  std::string text = LastBytes(scrubbed, kMostLogBytes);
  if (text.find_first_not_of(" \t\n") == std::string::npos) return {std::nullopt, BuildFailure::kLogUnreadable};
  const bool clipped = offset > 0 || text.size() < scrubbed.size();
  if (clipped) {
    std::string kept = LastBytes(scrubbed, kMostLogBytes - kMostSummaryBytes);
    const std::string gpu = ScrubText(GraphicsSummary(log.path, size, kept), private_facts);
    if (!gpu.empty() && gpu.size() <= kMostSummaryBytes) text = kept.insert(FinalDiagnosticAt(kept), gpu);
  }

  std::string summary = TrimmedDescription(ScrubText(TrimmedDescription(description), private_facts));
  summary.resize(BytesOfCharacters(summary, kMostDescriptionCharacters));
  summary = TrimmedDescription(summary);
  if (CountCharacters(summary) < kFewestDescriptionCharacters) return {std::nullopt, BuildFailure::kDescriptionTooShort};

  std::string values[] = {std::move(summary),
                          Clamped(facts.launcher_version),
                          Clamped(facts.guest),
                          Clamped(facts.platform),
                          Clamped(facts.operating_system),
                          Clamped(facts.runtime),
                          log.name,
                          clipped ? "yes" : "no",
                          std::move(text)};
  BugReportPackage package;
  for (size_t i = 0; i < std::size(kFieldNames); ++i) package.fields.push_back({kFieldNames[i].key, kFieldNames[i].label, std::move(values[i])});
  if (log.dump.usable()) {
    if (include_dump) package.crash_dump = log.dump;
    package.dump_left_out = !include_dump;
  }
  return {std::move(package), BuildFailure::kNone};
}

const char* DumpProblemText(DumpProblem problem) {
  switch (problem) {
    case DumpProblem::kNone:
      break;
    case DumpProblem::kNoCrash:
#if defined(_WIN32)
      return "No crash dump was written for this crash, so only the log is sent.";
#else
      return "Crash dumps exist only on Windows, so only the log is sent.";
#endif
    case DumpProblem::kMissing:
      return "The crash dump of this session is no longer in the logs folder, so only the log is sent.";
    case DumpProblem::kNotThisLog:
    case DumpProblem::kChanged:
      return "The crash dump beside this log is not the one this session wrote, so only the log is sent.";
    case DumpProblem::kNotAFile:
      return "The crash dump of this session cannot be read, so only the log is sent.";
    case DumpProblem::kNotADump:
    case DumpProblem::kIncomplete:
      return "The crash dump of this session is damaged or incomplete, so only the log is sent.";
    case DumpProblem::kTooLarge:
      return "The crash dump of this session is larger than 8 MB and cannot be sent, so only the log is.";
  }
  return nullptr;
}

const char* DumpDeliveryText(DumpDelivery delivery) {
  switch (delivery) {
    case DumpDelivery::kNone:
      break;
    case DumpDelivery::kLeftOut:
      return "The crash dump was not sent.";
    case DumpDelivery::kPending:
      return "The report was sent. Uploading the crash dump...";
    case DumpDelivery::kSent:
      return "The crash dump was sent with it.";
    case DumpDelivery::kFailed:
      return "The report was sent, but its crash dump could not be uploaded.";
    case DumpDelivery::kNotTaken:
      return "The report was sent without the crash dump: the online service cannot take one now.";
    case DumpDelivery::kUnusable:
      return "The report was sent without the crash dump: the file changed or was removed.";
  }
  return nullptr;
}

BugReportPackage SentReportOf(const std::map<std::string, std::string>& report) {
  BugReportPackage package;
  for (const FieldName& name : kFieldNames) {
    const auto found = report.find(std::string(name.key));
    package.fields.push_back({name.key, name.label, found == report.end() ? std::string() : found->second});
  }
  return package;
}

std::string BugReportPreviewText(const BugReportPackage& package) {
  std::string out;
  for (const BugReportField& field : package.fields) {
    const std::string label = Tr(std::string(field.label));
    if (field.key == kDescriptionKey || field.key == kLogTextKey) {
      out += (out.empty() ? "" : "\n") + label + ":\n" + field.value + "\n";
      if (field.key == kDescriptionKey) out += "\n";
    } else {
      out += label + ": " + (field.value.empty() ? "-" : field.value) + "\n";
    }
    if (field.key != "log_clipped") continue;
    if (package.crash_dump) {
      out += std::string(Tr("Crash dump")) + ": " + package.crash_dump->name + " (" + LogSizeText(package.crash_dump->bytes) +
             ", " + Tr("sent as a file, not shown here") + ")\n";
    } else if (package.dump_left_out) {
      out += std::string(Tr("Crash dump")) + ": " + Tr("not included") + "\n";
    }
  }
  return out;
}

online::IncidentFields BugReportRequestFields(const BugReportPackage& package) {
  online::IncidentFields fields;
  for (const BugReportField& field : package.fields) fields.emplace_back(std::string(field.key), field.value);
  return fields;
}

BugReportOutcome BugReportOutcomeOf(const std::string& code) {
  if (code == "ok") return BugReportOutcome::kSent;
  if (code == "incident_hourly_limit" || code == "limit") return BugReportOutcome::kRecentLimit;
  if (code == "incident_daily_limit") return BugReportOutcome::kDailyLimit;
  if (code == "bad_request" || code == "too_large") return BugReportOutcome::kRefused;
  if (code == "link_lost" || code == "unreachable" || code == "timeout") return BugReportOutcome::kUnreachable;
  return BugReportOutcome::kServiceError;
}

FeedbackOutcome FeedbackOutcomeOf(const std::string& code, bool has_detail, bool confirmed) {
  if (code == "ok") return confirmed ? FeedbackOutcome::kSaved : FeedbackOutcome::kFailed;
  if (code == "stale_request") return FeedbackOutcome::kStale;
  if (code == "already_answered") return FeedbackOutcome::kAlreadyAnswered;
  if (code == "not_found") return FeedbackOutcome::kGone;
  // A service from before test requests refuses the operation itself and names no field; a newer one always names it.
  if (code == "bad_request" && !has_detail) return FeedbackOutcome::kOldService;
  if (code == "link_lost" || code == "unreachable" || code == "timeout") return FeedbackOutcome::kUnreachable;
  return FeedbackOutcome::kFailed;
}

bool RefreshAfterFeedback(FeedbackOutcome outcome) {
  return outcome == FeedbackOutcome::kStale || outcome == FeedbackOutcome::kAlreadyAnswered ||
         outcome == FeedbackOutcome::kGone || outcome == FeedbackOutcome::kUnreachable;
}

const char* FeedbackNoteText(FeedbackOutcome outcome) {
  switch (outcome) {
    case FeedbackOutcome::kSaved:
    case FeedbackOutcome::kGone:
      return nullptr;
    case FeedbackOutcome::kStale:
      return "The developer changed this request. Read the latest instructions and answer again.";
    case FeedbackOutcome::kAlreadyAnswered:
      return "This request was already answered. The answer the developer received is shown.";
    case FeedbackOutcome::kOldService:
      return "The online service cannot take answers yet. Try again later.";
    case FeedbackOutcome::kUnreachable:
      return "Could not reach the online service. Your answer was not confirmed; try again.";
    case FeedbackOutcome::kFailed:
      break;
  }
  return "Your answer could not be sent. Try again later.";
}

const char* BugReportLimitTitle(BugReportOutcome outcome) {
  if (outcome == BugReportOutcome::kRecentLimit) return "Too many reports were sent recently";
  if (outcome == BugReportOutcome::kDailyLimit) return "Daily report limit reached";
  return nullptr;
}

TrackedReport TrackedReportOf(const BugReportPackage& package, const BugReportReceipt& receipt) {
  TrackedReport report;
  report.ticket = receipt.ticket;
  report.receipt = receipt.credential;
  report.submitted_at = receipt.submitted_at;
  report.status_updated_at = receipt.submitted_at;
  report.description = package.Value(kDescriptionKey);
  report.log_file = package.Value("log_file");
  report.launcher_version = package.Value("launcher_version");
  report.guest = package.Value("guest");
  report.platform = package.Value("platform");
  report.operating_system = package.Value("operating_system");
  if (receipt.dump == DumpDelivery::kPending) report.crash_dump = kDumpPending;
  if (receipt.dump == DumpDelivery::kNotTaken || receipt.dump == DumpDelivery::kUnusable) report.crash_dump = kDumpNotSent;
  return report;
}

bool IsTicket(std::string_view text) {
  constexpr std::string_view kAlphabet = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
  if (text.size() != kTicketLength || !text.starts_with("SSF2-")) return false;
  return std::all_of(text.begin() + 5, text.end(), [&](char c) { return kAlphabet.find(c) != std::string_view::npos; });
}

bool IsReceipt(std::string_view text) {
  return text.size() == kReceiptHexDigits &&
         std::all_of(text.begin(), text.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

}  // namespace ssf2t
