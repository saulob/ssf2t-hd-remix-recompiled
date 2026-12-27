// The Bug Report page's work without a window: the logs it offers, the report it builds and what the service's answers mean.
//
// A report is built into a BugReportPackage, whether or not the player previews it. The preview and the request both read
// that package's fields, so what the player can read is what goes out.
#pragma once

#include <atomic>
#include <cstdint>
#include <ctime>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "crash_dump_file.h"
#include "log_scrubber.h"
#include "online/protocol.h"
#include "report_history.h"

namespace ssf2t {

inline constexpr size_t kMostGameLogs = 5;
inline constexpr size_t kFewestDescriptionCharacters = 10;
inline constexpr size_t kMostDescriptionCharacters = 500;
inline constexpr size_t kMostMetadataCharacters = 64;
// Matches INCIDENT.logBytes in server/ssf2t-lobby/src/incidents.js: the service refuses more.
inline constexpr size_t kMostLogBytes = 64 * 1024;

// kGameplay: the session started the game, or was refused while it did. kLauncher: it never left the launcher.
enum class LogActivity { kLauncher, kGameplay };

enum class LogRole { kNone, kCurrent, kLastGameplay, kGameplay, kLauncherOnly };

struct GameLog {
  std::filesystem::path path;
  std::string name;
  std::time_t written = 0;
  uintmax_t bytes = 0;
  LogActivity activity = LogActivity::kLauncher;
  LogRole role = LogRole::kNone;
  bool crashed = false;  // the port wrote its crash report into this log
  CrashDump dump = {};
};

// True for ssf2t_hd_remix_<3 to 9 digits>.log, the only names the port writes.
bool IsGameLogName(std::string_view name);

// The logs in `folder`: `running_log` (this launcher's own session) first, then newest first. Left out: other files, empty
// files and sessions that closed in the launcher without starting the game. The last gameplay session is always among them.
std::vector<GameLog> FindGameLogs(const std::filesystem::path& folder, const std::filesystem::path& running_log,
                                  size_t most = kMostGameLogs);

// The log a report is most likely about: the newest gameplay session, else the newest log that is not the running one, else
// the first. The running log is a gameplay session when the game went back to the launcher, which goes on in the same log.
size_t DefaultGameLog(const std::vector<GameLog>& logs);

// The logs the page offers and the one chosen. They are listed on a thread of their own: a folder can hold many.
class LogChoice {
 public:
  LogChoice(std::filesystem::path folder, std::filesystem::path running_log)
      : folder_(std::move(folder)), running_log_(std::move(running_log)) {}

  // Lists the logs again. `newest` chooses the default log, else the chosen one stays while it exists.
  void Scan(bool newest);
  // Takes in a finished list. True when another log than before is chosen now.
  bool Collect();
  // False until the first list arrived.
  bool ready() const { return ready_; }
  bool scanning() const { return scan_ != nullptr; }
  const std::vector<GameLog>& logs() const { return logs_; }
  size_t selected() const { return selected_; }
  const GameLog& chosen() const { return logs_[selected_]; }
  void Choose(size_t index) { selected_ = index; }

 private:
  // Shared with the thread, which may outlive the launcher window.
  struct Listing {
    std::atomic<bool> done{false};
    bool newest = false;
    std::vector<GameLog> logs;
  };

  std::filesystem::path folder_;
  std::filesystem::path running_log_;
  std::shared_ptr<Listing> scan_;
  std::vector<GameLog> logs_;
  size_t selected_ = 0;
  bool ready_ = false;
};

// English, for Tr; nullptr for kNone.
const char* LogRoleText(LogRole role);
const char* PreviewButtonText(bool preview_open);

// "Nov 5, 2026 03:51", or "05/11/2026 03:51" in Portuguese; local time.
std::string LogDateText(std::time_t written, bool portuguese);
// "184 KB", "1.2 MB".
std::string LogSizeText(uintmax_t bytes);

// The bytes of `text` that hold its first `most` UTF-8 characters.
size_t BytesOfCharacters(std::string_view text, size_t most);
size_t CountCharacters(std::string_view text);

enum class DraftProblem { kNone, kDescriptionTooShort, kNoLog };
// Spaces around the description do not count toward its length.
DraftProblem CheckDraft(std::string_view description, bool has_log);

// The fields of this port and PC that go with every report.
struct ReportFacts {
  std::string launcher_version;
  std::string guest;  // base013 or tu023
  std::string platform;
  std::string operating_system;
  std::string runtime;
};

struct BugReportField {
  std::string_view key;    // the request's member
  std::string_view label;  // English; the preview translates it
  std::string value;
};

struct BugReportPackage {
  std::vector<BugReportField> fields;
  // Only with the player's consent: sent as a file of its own, never part of `fields`.
  std::optional<CrashDump> crash_dump;
  // The log has a dump the player did not include.
  bool dump_left_out = false;
  const std::string& Value(std::string_view key) const;
};

// The end of `text`, at most `most` bytes, starting on a whole line.
std::string LastBytes(std::string_view text, size_t most);

enum class BuildFailure { kNone, kLogUnreadable, kDescriptionTooShort };

struct BuildResult {
  std::optional<BugReportPackage> package;
  BuildFailure failure = BuildFailure::kNone;
};

// Scrubs the log's text and bounds it; a shortened log keeps what its start said about the GPU. Nothing when the log cannot
// be read or holds nothing, or when the description is too short once private details are taken out of it.
BuildResult BuildBugReport(std::string_view description, const GameLog& log, const ReportFacts& facts,
                           const PrivateFacts& private_facts, bool include_dump = false);

// English, for Tr: why a log's dump cannot be offered; nullptr for kNone.
const char* DumpProblemText(DumpProblem problem);

std::string BugReportPreviewText(const BugReportPackage& package);
online::IncidentFields BugReportRequestFields(const BugReportPackage& package);
// The stored report as the same fields a preview shows.
BugReportPackage SentReportOf(const std::map<std::string, std::string>& report);

enum class BugReportOutcome { kSent, kRecentLimit, kDailyLimit, kUnreachable, kRefused, kServiceError, kNotSupported };

// What a service answer code means for the page.
BugReportOutcome BugReportOutcomeOf(const std::string& code);

// kOldService: a service from before test requests. kGone: it no longer holds the report.
enum class FeedbackOutcome { kSaved, kStale, kAlreadyAnswered, kGone, kOldService, kUnreachable, kFailed };
// `confirmed`: the answer that was given is the one the service says it holds.
FeedbackOutcome FeedbackOutcomeOf(const std::string& code, bool has_detail, bool confirmed);
// Whether the newest statuses are needed to show what the service holds after such an outcome.
bool RefreshAfterFeedback(FeedbackOutcome outcome);
// English, for Tr; nullptr when the page already says it all.
const char* FeedbackNoteText(FeedbackOutcome outcome);

// English, for Tr; nullptr unless `outcome` is one of the two limits.
const char* BugReportLimitTitle(BugReportOutcome outcome);

bool IsTicket(std::string_view text);
bool IsReceipt(std::string_view text);

// What became of a report's crash dump. kNone: its log had none. kNotTaken: the service takes none, or none more today.
// kUnusable: the file changed after the player chose it.
enum class DumpDelivery { kNone, kLeftOut, kPending, kSent, kFailed, kNotTaken, kUnusable };
// English, for Tr; nullptr for kNone.
const char* DumpDeliveryText(DumpDelivery delivery);

struct BugReportReceipt {
  BugReportOutcome outcome = BugReportOutcome::kServiceError;
  DumpDelivery dump = DumpDelivery::kNone;
  std::string ticket;
  // Proves ownership of this one report. Never logged.
  std::string credential;
  int64_t submitted_at = 0;
};

// What My reports keeps of a sent report.
TrackedReport TrackedReportOf(const BugReportPackage& package, const BugReportReceipt& receipt);

}  // namespace ssf2t
