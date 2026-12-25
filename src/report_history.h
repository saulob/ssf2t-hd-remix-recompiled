// My reports: the reports this PC sent, kept in the user folder. This file is the only link between a player and their
// reports; the online service holds no list of them. Each entry's receipt proves ownership of that one report.
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "online/protocol.h"

namespace ssf2t {

// Matches INCIDENT.statusBatch in server/ssf2t-lobby/src/incidents.js.
inline constexpr size_t kMostTrackedReports = 30;
inline constexpr char kReportHistoryFile[] = "bug_reports.json";
inline constexpr char kAwaitingPlayerTest[] = "awaiting_player_test";
inline constexpr char kTestFixed[] = "fixed";
inline constexpr char kTestNotFixed[] = "not_fixed";
inline constexpr char kDumpPending[] = "pending";
inline constexpr char kDumpSent[] = "sent";
inline constexpr char kDumpNotSent[] = "not_sent";

struct TrackedReport {
  std::string ticket;
  std::string receipt;
  int64_t submitted_at = 0;
  std::string description;
  std::string log_file;
  std::string launcher_version;
  std::string guest;
  std::string platform;
  std::string operating_system;
  std::string status = "new";
  int64_t status_updated_at = 0;
  std::string fixed_version;
  std::string player_message;
  bool unseen = false;
  // The developer message appeared or changed and the report has not been opened since.
  bool message_unseen = false;
  // The player's answer and the test request (its status_updated_at) it answered; an answer to an older request is not an
  // answer to the current one.
  std::string test_feedback;
  int64_t test_feedback_revision = 0;
  // How the upload of the crash dump the player included went; empty for a report without one.
  std::string crash_dump;
  // A check answered without this report, so it was deleted online. Its last known state stays.
  bool removed = false;
};

enum class PlayerTest { kNone, kAwaitingAnswer, kConfirmedFixed, kStillHappening };
PlayerTest PlayerTestOf(const TrackedReport& report);

// English, for Tr; nullptr for a status this launcher does not know.
const char* ReportStatusText(std::string_view status);
// English, for Tr; nullptr for a report without a crash dump.
const char* ReportDumpText(const TrackedReport& report, bool uploading);
// "Investigating", or "Fixed in version 0.4.1"; translated.
std::string ReportStatusLine(const TrackedReport& report);
// The start of the description on one line.
std::string ReportPreview(std::string_view description);

class ReportHistory {
 public:
  explicit ReportHistory(std::filesystem::path file) : file_(std::move(file)) {}

  // A damaged file is set aside, not overwritten, and the history starts empty.
  void Load();
  // Written to a new file and moved into place, so an interrupted save leaves the previous history.
  bool Save() const;

  const std::vector<TrackedReport>& reports() const { return reports_; }
  bool HasUnseen() const;
  bool HasUnseenMessage() const;
  // The report to show first: an unseen developer message before a status change only, the most recently updated first.
  // Empty when nothing is unseen.
  std::string NextUnseen() const;

  // The history changes in memory even when saving fails; false says it was not saved.
  bool Add(TrackedReport report);
  // Newer facts for the reports held here; a difference marks the report unseen, and a new or changed developer message
  // also marks its message unseen. A report in `asked` that the answer leaves out is marked removed. False when nothing
  // changed.
  bool Apply(const std::vector<online::IncidentStatus>& statuses, const std::vector<std::string>& asked = {});
  // The service took `result` for the test request `revision`; false unless that request is still the report's open one.
  bool RecordTestFeedback(std::string_view ticket, int64_t revision, std::string_view result);
  // False when nothing changed.
  bool RecordCrashDump(std::string_view ticket, std::string_view state);
  bool MarkSeen(std::string_view ticket);
  bool Remove(std::string_view ticket);

  // The saved text of the history; the receipts are in it.
  std::string Dump() const;

 private:
  std::filesystem::path file_;
  std::vector<TrackedReport> reports_;
};

}  // namespace ssf2t
