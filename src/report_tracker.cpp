#include "report_tracker.h"

#include <algorithm>
#include <thread>
#include <utility>
#include <vector>

namespace ssf2t {
namespace {

constexpr auto kFreshCheck = std::chrono::seconds(30);

}  // namespace

ReportTracker::ReportTracker(std::filesystem::path history_file) : history_(std::move(history_file)) { history_.Load(); }

ReportTracker::~ReportTracker() {
  if (upload_) upload_->stop = true;
}

void ReportTracker::Poll() {
  CollectFeedback();
  CollectUpload();
  if (!check_ || !check_->done) return;
  const online::StatusCheck& result = check_->result;
  check_failed_ = asked_by_player_ && !result.reached;
  no_support_ = result.reached && !result.supported;
  if (result.reached && history_.Apply(result.statuses, result.asked)) history_.Save();
  check_.reset();
}

void ReportTracker::Refresh(const online::IncidentServiceConfig& service, bool asked_by_player) {
  Poll();
  if (check_) return;
  std::vector<TrackedReport> reports;
  for (const TrackedReport& report : history_.reports()) {
    if (!report.removed || asked_by_player) reports.push_back(report);
  }
  if (reports.empty()) return;
  check_ = std::make_shared<Check>();
  last_check_ = std::chrono::steady_clock::now();
  asked_by_player_ = asked_by_player;
  std::thread([check = check_, service, reports = std::move(reports)] {
    check->result = online::FetchReportStatuses(service, reports);
    check->done = true;
  }).detach();
}

void ReportTracker::RefreshIfStale(const online::IncidentServiceConfig& service) {
  if (!last_check_ || std::chrono::steady_clock::now() - *last_check_ >= kFreshCheck) Refresh(service);
}

void ReportTracker::RefreshIfWanted(const online::IncidentServiceConfig& service) {
  if (check_ || !std::exchange(refresh_wanted_, false)) return;
  Refresh(service);
}

bool ReportTracker::Remember(const BugReportPackage& package, const BugReportReceipt& receipt) {
  return !receipt.credential.empty() && history_.Add(TrackedReportOf(package, receipt));
}

void ReportTracker::Remove(const std::string& ticket) {
  if (ticket == opened_) Toggle(ticket);
  if (history_.Remove(ticket)) history_.Save();
}

void ReportTracker::Answer(const TrackedReport& report, const std::string& result, const online::IncidentServiceConfig& service) {
  if (feedback_ || PlayerTestOf(report) != PlayerTest::kAwaitingAnswer) return;
  answered_ticket_.clear();
  feedback_ = std::make_shared<Feedback>();
  feedback_->ticket = report.ticket;
  feedback_->revision = report.status_updated_at;
  feedback_->result = result;
  std::thread([feedback = feedback_, service, report] {
    feedback->outcome = online::SendTestFeedback(service, report, feedback->result);
    feedback->done = true;
  }).detach();
}

void ReportTracker::UploadDump(const BugReportReceipt& receipt, const CrashDump& dump, const online::IncidentServiceConfig& service) {
  if (!UploadingDump()) StartUpload({receipt.ticket, receipt.credential}, dump, service);
}

void ReportTracker::RetryDump(const online::IncidentServiceConfig& service) {
  if (upload_ && upload_ended_ && upload_->outcome == DumpDelivery::kFailed) StartUpload(upload_->claim, upload_->dump, service);
}

void ReportTracker::StartUpload(const online::IncidentClaim& claim, const CrashDump& dump, const online::IncidentServiceConfig& service) {
  const auto upload = std::make_shared<Upload>();
  upload->claim = claim;
  upload->dump = dump;
  upload_ = upload;
  upload_ended_ = false;
  if (history_.RecordCrashDump(claim.ticket, kDumpPending)) history_.Save();
  std::thread([upload, service] {
    upload->outcome = online::UploadCrashDump(service, upload->claim, upload->dump, upload->stop);
    upload->done = true;
  }).detach();
}

void ReportTracker::CollectUpload() {
  if (!UploadingDump() || !upload_->done) return;
  upload_ended_ = true;
  const bool sent = upload_->outcome == DumpDelivery::kSent;
  if (history_.RecordCrashDump(upload_->claim.ticket, sent ? kDumpSent : kDumpNotSent)) history_.Save();
}

DumpDelivery ReportTracker::DumpUploadOf(const std::string& ticket) const {
  if (!upload_ || upload_->claim.ticket != ticket) return DumpDelivery::kNone;
  return upload_ended_ ? upload_->outcome : DumpDelivery::kPending;
}

void ReportTracker::CollectFeedback() {
  if (!feedback_ || !feedback_->done) return;
  const std::shared_ptr<Feedback> sent = std::move(feedback_);
  answered_ticket_ = sent->ticket;
  answer_outcome_ = sent->outcome;
  bool refresh = RefreshAfterFeedback(sent->outcome);
  if (sent->outcome == FeedbackOutcome::kSaved) {
    if (history_.RecordTestFeedback(sent->ticket, sent->revision, sent->result)) {
      history_.Save();
    } else {
      refresh = true;
    }
  }
  refresh_wanted_ = refresh_wanted_ || refresh;
}

const char* ReportTracker::AnswerNote(const std::string& ticket) const {
  if (feedback_ || answered_ticket_ != ticket) return nullptr;
  // A check can find the answer the service took although its reply was lost; "try again" is then no longer true.
  const bool settled = std::any_of(history_.reports().begin(), history_.reports().end(), [&](const TrackedReport& report) {
    return report.ticket == ticket && PlayerTestOf(report) != PlayerTest::kAwaitingAnswer;
  });
  return settled && answer_outcome_ != FeedbackOutcome::kAlreadyAnswered ? nullptr : FeedbackNoteText(answer_outcome_);
}

void ReportTracker::Toggle(const std::string& ticket) {
  opened_ = opened_ == ticket ? std::string() : ticket;
  fresh_reply_.clear();
}

bool ReportTracker::ShowUpdate() {
  const std::string ticket = history_.NextUnseen();
  if (ticket.empty()) return false;
  if (opened_ != ticket) Toggle(ticket);
  return true;
}

void ReportTracker::Viewed(const std::string& ticket) {
  for (const TrackedReport& report : history_.reports()) {
    if (report.ticket == ticket && report.message_unseen) fresh_reply_ = ticket;
  }
  if (history_.MarkSeen(ticket)) history_.Save();
}

}  // namespace ssf2t
