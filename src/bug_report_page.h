#pragma once

#include <atomic>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "bug_report.h"
#include "online/incident_client.h"
#include "report_tracker.h"
#include "trg/launcher.h"

namespace ssf2t {

// What the page needs from the launcher each frame.
struct BugReportContext {
  ReportFacts facts;
  online::IncidentServiceConfig service;
  std::string online_name;
  std::vector<std::string> local_player_names;
  // From the Online connection when it has announced the service's capabilities; empty before that.
  std::optional<bool> service_takes_reports;
  std::optional<bool> service_takes_dumps;
};

// The My reports section, drawn from a ReportTracker.
class MyReports {
 public:
  explicit MyReports(std::filesystem::path history_file) : tracker_(std::move(history_file)) {}

  void Draw(trg::Ui& ui, const BugReportContext& context);
  void Poll();
  ReportTracker& tracker() { return tracker_; }
  const ReportTracker& tracker() const { return tracker_; }
  void ShowUpdate();
  // "Send a new report" was pressed since the last call.
  bool TakeNewReportRequest() { return std::exchange(new_report_requested_, false); }

 private:
  // Shared with the reading thread, which may outlive the launcher window.
  struct Read {
    std::atomic<bool> done{false};
    std::string ticket;
    online::SentReportRead result;
  };

  void Toggle(const std::string& ticket);
  void ForgetSentReport();
  void ReadSentReport(const TrackedReport& report, const BugReportContext& context);
  void DrawHeader(trg::Ui& ui, const BugReportContext& context);
  void DrawReports(trg::Ui& ui, const BugReportContext& context);
  void DrawRow(trg::Ui& ui, const TrackedReport& report, size_t index, std::string& toggled);
  void DrawDetails(trg::Ui& ui, const TrackedReport& report, size_t index, const BugReportContext& context,
                   std::string& toggled, std::string& removed);
  void DrawPlayerTest(trg::Ui& ui, const TrackedReport& report, const BugReportContext& context);
  void DrawActions(trg::Ui& ui, const TrackedReport& report, const BugReportContext& context, std::string& removed);
  void DrawSentReport(trg::Ui& ui);
  bool ConfirmRemoval(trg::Ui& ui);

  ReportTracker tracker_;
  bool bring_detail_into_view_ = false;
  bool new_report_requested_ = false;
  std::shared_ptr<Read> reading_;
  std::string sent_ticket_;
  std::string sent_text_;
  bool sent_gone_ = false;
  bool sent_failed_ = false;
};

// The launcher's Bug Report page: describe the problem, choose one game log, preview what goes out if wanted, send it.
class BugReportPage {
 public:
  struct Places {
    std::filesystem::path logs_dir;
    std::filesystem::path running_log;
    std::filesystem::path user_dir;
    std::vector<std::filesystem::path> install_folders;
  };

  explicit BugReportPage(Places places);

  void Draw(trg::Ui& ui, const BugReportContext& context);
  // Starts a status check of My reports and returns at once.
  void CheckReports(const BugReportContext& context) { my_reports_.tracker().Refresh(context.service); }
  bool HasReportUpdates() { return my_reports_.tracker().HasUpdates(); }
  // Takes in finished work while another page is shown, so a sent report still reaches My reports.
  void Poll();

 private:
  // Shared with the sending thread, which may outlive the launcher window.
  struct Delivery {
    std::atomic<bool> done{false};
    BugReportReceipt receipt;
    std::shared_ptr<const BugReportPackage> package;
    online::IncidentServiceConfig service;
  };

  bool ServiceTakesNoReports(const BugReportContext& context) const;
  void CollectDelivery();
  void CollectLogs();
  void ForgetPreview();
  void LeaveDumpOut();
  bool AcceptDraft();
  std::shared_ptr<const BugReportPackage> Build(const BugReportContext& context);
  void TogglePreview(const BugReportContext& context);
  void Send(const BugReportContext& context);
  void DrawDescription(trg::Ui& ui, bool sending);
  void DrawLogs(trg::Ui& ui, bool sending);
  void DrawCrashDump(trg::Ui& ui, const BugReportContext& context, bool sending);
  void DrawPreview(trg::Ui& ui, const BugReportContext& context, bool sending);
  void DrawSend(trg::Ui& ui, const BugReportContext& context, bool sending);
  void DrawResult(trg::Ui& ui, const BugReportContext& context);
  void DrawDumpResult(trg::Ui& ui, const BugReportContext& context);
  bool IncludesDump() const;

  Places places_;
  char description_[kMostDescriptionCharacters * 4 + 1] = {};
  LogChoice logs_;
  // The crash whose dump the player chose to include. Never set by the launcher, and dropped with the log or the report.
  std::string included_crash_;
  DraftProblem problem_ = DraftProblem::kNone;
  bool bring_problem_into_view_ = false;
  double problem_time_ = 0.0;
  std::shared_ptr<const BugReportPackage> previewed_;
  std::string preview_text_;
  BuildFailure build_failure_ = BuildFailure::kNone;
  std::shared_ptr<Delivery> delivery_;
  std::optional<BugReportReceipt> result_;
  bool bring_result_into_view_ = false;
  bool sent_report_remembered_ = true;
  bool service_takes_no_reports_ = false;
  MyReports my_reports_;
  float form_top_ = 0.0f;
  bool bring_form_into_view_ = false;
  int last_drawn_frame_ = -2;
};

}  // namespace ssf2t
