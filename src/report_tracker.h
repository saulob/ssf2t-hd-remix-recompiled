// My reports without its window: the saved history, the calls that keep it up to date and which report is open. Every call
// runs on a thread of its own and is taken in by Poll, so nothing here waits for the network.
#pragma once

#include <atomic>
#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>

#include "bug_report.h"
#include "online/incident_client.h"
#include "report_history.h"

namespace ssf2t {

class ReportTracker {
 public:
  explicit ReportTracker(std::filesystem::path history_file);
  // Ends a running dump upload: the service keeps what arrived for a day, and the game never shares the connection with it.
  ~ReportTracker();
  ReportTracker(const ReportTracker&) = delete;
  ReportTracker& operator=(const ReportTracker&) = delete;

  // Takes in whatever finished. Cheap, and safe while another page or nothing is drawn.
  void Poll();
  // Asks for the newest statuses unless a check is running. A failed check keeps the last known statuses. A report already
  // found deleted online is asked about again only when the player asks.
  void Refresh(const online::IncidentServiceConfig& service, bool asked_by_player = false);
  void RefreshIfStale(const online::IncidentServiceConfig& service);
  // The check an answer made necessary, once.
  void RefreshIfWanted(const online::IncidentServiceConfig& service);

  // False when the report could not be added to the saved history; the report itself was sent.
  bool Remember(const BugReportPackage& package, const BugReportReceipt& receipt);
  void Remove(const std::string& ticket);

  // Nothing while another answer is on its way, or without an open test request on `report`.
  void Answer(const TrackedReport& report, const std::string& result, const online::IncidentServiceConfig& service);
  bool Answering() const { return feedback_ != nullptr; }
  bool Answering(const std::string& ticket) const { return feedback_ && feedback_->ticket == ticket; }
  // What the last answer to this report came to, when the player should know; English, for Tr, or nullptr.
  const char* AnswerNote(const std::string& ticket) const;

  // Sends the crash dump a filed report announced. One upload at a time.
  void UploadDump(const BugReportReceipt& receipt, const CrashDump& dump, const online::IncidentServiceConfig& service);
  // The same upload again after it failed, from where it stopped.
  void RetryDump(const online::IncidentServiceConfig& service);
  bool UploadingDump() const { return upload_ && !upload_ended_; }
  bool UploadingDump(const std::string& ticket) const { return UploadingDump() && upload_->claim.ticket == ticket; }
  // What this launcher's own upload for `ticket` came to so far; kNone when it made none.
  DumpDelivery DumpUploadOf(const std::string& ticket) const;

  const ReportHistory& history() const { return history_; }
  bool HasUpdates() const { return history_.HasUnseen() || history_.HasUnseenMessage(); }
  bool HasNewReply() const { return history_.HasUnseenMessage(); }
  bool Checking() const { return check_ != nullptr; }
  bool CheckFailed() const { return check_failed_; }
  bool ServiceTakesNoReports() const { return no_support_; }

  // The report shown in full; opening it is what marks it, and it alone, as seen.
  const std::string& opened() const { return opened_; }
  void Toggle(const std::string& ticket);
  // Opens the report the page's notice is about: a reply first, then the most recently updated.
  bool ShowUpdate();
  void Viewed(const std::string& ticket);
  // The open report's developer message was unseen when it opened.
  bool FreshReply(const std::string& ticket) const { return !fresh_reply_.empty() && fresh_reply_ == ticket; }

 private:
  // Shared with threads that may outlive the launcher window.
  struct Check {
    std::atomic<bool> done{false};
    online::StatusCheck result;
  };
  struct Feedback {
    std::atomic<bool> done{false};
    std::string ticket;
    int64_t revision = 0;
    std::string result;
    FeedbackOutcome outcome = FeedbackOutcome::kFailed;
  };

  struct Upload {
    std::atomic<bool> done{false};
    std::atomic<bool> stop{false};
    online::IncidentClaim claim;
    CrashDump dump;
    DumpDelivery outcome = DumpDelivery::kFailed;
  };

  void CollectFeedback();
  void CollectUpload();
  void StartUpload(const online::IncidentClaim& claim, const CrashDump& dump, const online::IncidentServiceConfig& service);

  ReportHistory history_;
  std::shared_ptr<Check> check_;
  std::shared_ptr<Upload> upload_;
  bool upload_ended_ = false;
  std::optional<std::chrono::steady_clock::time_point> last_check_;
  bool asked_by_player_ = false;
  bool check_failed_ = false;
  bool no_support_ = false;
  bool refresh_wanted_ = false;
  std::shared_ptr<Feedback> feedback_;
  std::string answered_ticket_;
  FeedbackOutcome answer_outcome_ = FeedbackOutcome::kSaved;
  std::string opened_;
  std::string fresh_reply_;
};

}  // namespace ssf2t
