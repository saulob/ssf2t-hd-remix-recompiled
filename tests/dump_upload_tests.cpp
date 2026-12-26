// A crash dump on its way from a report to a scripted service: only with the player's choice, never at the report's expense,
// going on after a lost connection, and what My reports keeps of it. Headless; nothing is sent. A mutant build runs one
// scenario and must fail exactly the checks named for its defect.
// Run: ssf2t_dump_upload_tests

#include <chrono>

#include "dump_service.h"
#include "legacy_report_history/legacy_report_history.h"
#include "localization/active_language.h"
#include "localization/ui_text.h"
#include "online/identity.h"
#include "report_tracker.h"

using namespace dump_test;
using namespace report_test;
using picker_test::Check;
using picker_test::TempTree;
using picker_test::WaitFor;
namespace fs = std::filesystem;

namespace {

constexpr size_t kLarge = 300000;  // five parts

// A crashed session, the report about it and the tracker that keeps it.
struct Desk {
  explicit Desk(size_t bytes = 4096) {
    log = CrashedSession(tree.Folder("logs"), 7, kCrash1, bytes);
    file = tree.root() / "logs" / "ssf2t_hd_remix_007.dmp";
    dump = Read(file);
    shelf->Open(*service);
    Restart();
  }
  ~Desk() { tracker.reset(); }
  void Restart() { tracker = std::make_unique<ReportTracker>(tree.root() / kReportHistoryFile); }

  BugReportPackage Package(bool include_dump) {
    const std::vector<GameLog> logs = FindGameLogs(log.parent_path(), {});
    if (logs.size() != 1) return {};
    return BuildBugReport("It crashed after the first round", logs[0], {"0.4.1", "tu023", "Windows", "Windows 11", "0.16.0"}, {}, include_dump).package.value_or(BugReportPackage{});
  }
  // As the page does once the player pressed Send.
  BugReportReceipt File(const BugReportPackage& package, int timeout_ms = 5000) {
    const online::IncidentServiceConfig config = service->Config(timeout_ms);
    const BugReportReceipt receipt = online::FileBugReport(config, online::LoadOrCreateIdentity(tree.Folder("user")), package);
    if (receipt.outcome == BugReportOutcome::kSent) tracker->Remember(package, receipt);
    if (receipt.dump == DumpDelivery::kPending) tracker->UploadDump(receipt, *package.crash_dump, config);
    return receipt;
  }
  bool Finish() {
    return WaitFor([&] { return !tracker->UploadingDump(); }, [&] { tracker->Poll(); }, 30);
  }
  std::string State() const {
    const TrackedReport* report = Find(tracker->history(), kFiled);
    return report ? report->crash_dump : "no report";
  }
  std::string Filed() const {
    const std::vector<std::string> sent = service->Sent("incident.file");
    return sent.size() == 1 ? sent[0] : std::string();
  }

  TempTree tree;
  fs::path log, file;
  std::string dump;
  std::shared_ptr<DumpShelf> shelf = std::make_shared<DumpShelf>();
  std::shared_ptr<Service> service = std::make_shared<Service>();
  std::unique_ptr<ReportTracker> tracker;
};

bool Has(const std::string& text, std::string_view part) { return text.find(part) != std::string::npos; }

void TestWholeUpload() {
  Desk desk(kLarge);
  Check(Has(BugReportPreviewText(desk.Package(true)), "Crash dump: ssf2t_hd_remix_007.dmp (293 KB, sent as a file, not shown here)"), "the preview names the dump");
  const BugReportReceipt receipt = desk.File(desk.Package(true));
  Check(receipt.outcome == BugReportOutcome::kSent && receipt.dump == DumpDelivery::kPending, "the report is accepted before its dump goes out");
  Check(desk.Finish() && desk.shelf->complete, "the dump arrives");
  Check(desk.shelf->bytes == desk.dump && Read(desk.file) == desk.dump, "the service holds the file as it is");
  Check(desk.State() == kDumpSent && desk.tracker->DumpUploadOf(kFiled) == DumpDelivery::kSent, "My reports says it was sent");
  Check(desk.shelf->file == "ssf2t_hd_remix_007.dmp" && desk.shelf->expected == int64_t(kLarge), "the report names its dump and the size");
  Check(desk.service->Sent("incident.file").size() == 1 && desk.service->Sent("hello").size() == 1, "one report, one sign-in");
  desk.Restart();
  Check(desk.State() == kDumpSent, "the state survives a restart");
}

void TestLogOnly() {
  Desk desk;
  const BugReportPackage package = desk.Package(false);
  const std::string preview = BugReportPreviewText(package);
  Check(Has(preview, "Crash dump: not included"), "the preview says the dump stays out");
  Check(Has(preview, "Crash dump: ssf2t_hd_remix_007.dmp (") == package.crash_dump.has_value(), "the preview never differs from the report it shows");
  const BugReportReceipt receipt = desk.File(package);
  desk.Finish();
  Check(receipt.outcome == BugReportOutcome::kSent && !desk.Filed().empty(), "the report goes out with its log alone");
  Check(!Has(desk.Filed(), "\"dump_") && desk.service->Sent("incident.dump").empty() && desk.shelf->received == 0, "without the player's choice nothing of the dump leaves the PC");
  Check(desk.State().empty(), "My reports says nothing of a dump that was not chosen");
}

void TestOldService() {
  Desk desk;
  desk.shelf->takes_dumps = false;
  const BugReportReceipt receipt = desk.File(desk.Package(true));
  Check(receipt.outcome == BugReportOutcome::kSent && receipt.dump == DumpDelivery::kNotTaken, "an old service takes the report");
  Check(!Has(desk.Filed(), "\"dump_") && desk.shelf->parts == 0, "and is told nothing it does not know");
  Check(desk.State() == kDumpNotSent, "the dump is shown as not sent");
}

void TestRefusedDump() {
  Desk desk;
  desk.shelf->refuses = true;
  const BugReportReceipt receipt = desk.File(desk.Package(true));
  Check(receipt.outcome == BugReportOutcome::kSent && receipt.ticket == kFiled, "the report stands when its dump is refused");
  Check(receipt.dump != DumpDelivery::kPending && desk.shelf->parts == 0, "a refused dump is not uploaded");
}

void TestLostConnection() {
  Desk desk(kLarge);
  desk.shelf->lost_after = 2;
  desk.File(desk.Package(true));
  Check(desk.Finish() && desk.shelf->complete, "an upload goes on after a lost connection");
  Check(desk.shelf->received == kLarge, "what arrived is not sent again");
  Check(desk.service->Sent("incident.dump").size() == 2 && desk.service->Sent("incident.file").size() == 1, "the report is not filed again");
}

void TestLostAnswer() {
  Desk desk;
  desk.shelf->end_unanswered = true;
  desk.File(desk.Package(true), 300);
  Check(desk.Finish() && desk.State() == kDumpSent && desk.shelf->received == desk.dump.size(), "a finished upload whose answer was lost is not repeated");
}

void TestRetry() {
  Desk desk;
  const BugReportPackage package = desk.Package(true);
  desk.service->On("incident.dump", [](const json::Value&) { return std::string("!internal"); });
  desk.File(package);
  desk.Finish();
  Check(desk.State() == kDumpNotSent && desk.tracker->DumpUploadOf(kFiled) == DumpDelivery::kFailed, "a failed upload is shown as one");
  Check(!desk.Filed().empty() && Find(desk.tracker->history(), kFiled)->receipt == kReceipt, "the report and its receipt stay");
  desk.shelf->Open(*desk.service);
  desk.tracker->RetryDump(desk.service->Config());
  Check(desk.Finish() && desk.shelf->bytes == desk.dump && desk.State() == kDumpSent, "a retry sends the dump");
  Check(desk.service->Sent("incident.file").size() == 1 && desk.tracker->history().reports().size() == 1, "a retry makes no second report");
  const size_t asked = desk.service->Sent("incident.dump").size();
  desk.tracker->RetryDump(desk.service->Config());
  Check(!desk.tracker->UploadingDump() && desk.service->Sent("incident.dump").size() == asked, "a dump that was sent is not sent again");
}

void TestIncomplete() {
  Desk desk;
  desk.shelf->always_incomplete = true;
  desk.File(desk.Package(true));
  desk.Finish();
  Check(desk.State() == kDumpNotSent && desk.tracker->DumpUploadOf(kFiled) == DumpDelivery::kFailed, "an incomplete dump is never shown as sent");
}

void TestUnknownReceipt() {
  Desk desk;
  desk.shelf->expected = 4096;
  const BugReportPackage package = desk.Package(true);
  const std::atomic<bool> stop{false};
  const DumpDelivery outcome = online::UploadCrashDump(desk.service->Config(), {kFiled, std::string(64, 'c')}, *package.crash_dump, stop);
  Check(outcome == DumpDelivery::kFailed && desk.shelf->parts == 0, "nothing is sent for a report the receipt does not open");
  Check(desk.service->Sent("incident.dump").size() == 1, "and it is not asked again");
}

void TestChangedFile() {
  {
    Desk desk;
    const BugReportPackage package = desk.Package(true);
    Age(desk.file, std::chrono::minutes(1));
    const BugReportReceipt receipt = desk.File(package);
    Check(receipt.outcome == BugReportOutcome::kSent && receipt.dump == DumpDelivery::kUnusable, "a dump changed before sending stays behind, the report does not");
    Check(!Has(desk.Filed(), "\"dump_") && desk.State() == kDumpNotSent, "and is not announced");
  }
  Desk desk;
  const BugReportPackage package = desk.Package(true);
  desk.service->On("incident.dump", [](const json::Value&) { return std::string("!internal"); });
  desk.File(package);
  desk.Finish();
  picker_test::Remove(desk.file);
  desk.shelf->Open(*desk.service);
  desk.tracker->RetryDump(desk.service->Config());
  desk.Finish();
  Check(desk.shelf->parts == 0 && desk.State() == kDumpNotSent, "a dump removed after the report is not sent");
}

void TestLeaving() {
  Desk desk(kLarge);
  desk.service->On("incident.dump", [&, shelf = desk.shelf](const json::Value&) {
    return ",\"stored\":0,\"bytes\":" + std::to_string(shelf->expected) + ",\"complete\":false";
  });
  const BugReportPackage package = desk.Package(true);
  const BugReportReceipt receipt = [&] {
    const BugReportReceipt filed = online::FileBugReport(desk.service->Config(), online::LoadOrCreateIdentity(desk.tree.Folder("user")), package);
    desk.tracker->Remember(package, filed);
    return filed;
  }();
  desk.service->held = true;
  const auto started = std::chrono::steady_clock::now();
  desk.tracker->UploadDump(receipt, *package.crash_dump, desk.service->Config());
  desk.tracker->Poll();
  Check(desk.tracker->UploadingDump(kFiled) && std::string(ReportDumpText(*Find(desk.tracker->history(), kFiled), true)) == "Uploading...", "the upload is shown while it waits");
  desk.tracker.reset();
  Check(std::chrono::steady_clock::now() - started < std::chrono::seconds(2), "closing the launcher does not wait for the upload");
  desk.service->held = false;
  WaitFor([&] { return !desk.service->Sent("incident.dump").empty(); }, [] {});
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  Check(desk.shelf->parts == 0, "and ends it");
  desk.Restart();
  Check(desk.State() == kDumpPending && std::string(ReportDumpText(*Find(desk.tracker->history(), kFiled), false)) == "The upload did not finish", "the next start says it did not finish");
}

void TestFeedback() {
  Desk desk;
  desk.File(desk.Package(true));
  desk.Finish();
  desk.service->Statuses(StatusJson(Status(kFiled, kAwaitingPlayerTest, 9000, "Please test 0.4.2", "pending")));
  desk.service->On("incident.feedback", [](const json::Value& frame) { return ",\"test_feedback\":\"" + frame.Find("result")->AsString() + "\""; });
  desk.tracker->Refresh(desk.service->Config());
  WaitFor([&] { return !desk.tracker->Checking(); }, [&] { desk.tracker->Poll(); });
  const size_t asked = desk.service->Sent("incident.dump").size();
  const int parts = desk.shelf->parts;
  desk.tracker->Answer(TrackedReport(*Find(desk.tracker->history(), kFiled)), kTestNotFixed, desk.service->Config());
  WaitFor([&] { return !desk.tracker->Answering() && !desk.tracker->UploadingDump(); }, [&] { desk.tracker->Poll(); });
  const std::vector<std::string> answers = desk.service->Sent("incident.feedback");
  Check(answers.size() == 1 && !Has(answers[0], "dump"), "an answer says nothing of the dump");
  Check(desk.service->Sent("incident.dump").size() == asked && desk.shelf->parts == parts, "an answer sends no dump");
  Check(desk.State() == kDumpSent, "the state of the dump stays");
}

void TestOldLauncher() {
  Desk desk;
  desk.File(desk.Package(true));
  desk.Finish();
  ssf2t_0_4_0::ReportHistory old(desk.tree.root() / kReportHistoryFile);
  old.Load();
  Check(old.reports().size() == 1 && old.reports()[0].receipt == kReceipt, "the 0.4.0 launcher keeps a report with a dump");
  old.Save();
  desk.Restart();
  Check(desk.State().empty(), "and one it saved again reads without a dump state");
}

void TestTexts() {
  std::vector<std::string> texts = {"Include the crash dump", "Crash dump", "Retry crash dump upload", "sent as a file, not shown here", "not included",
                                    "Sent", "Not sent", "Uploading...", "The upload did not finish",
                                    "The online service cannot take crash dumps yet, so only the log is sent."};
  std::set<std::string> deliveries;
  for (const DumpDelivery delivery : {DumpDelivery::kLeftOut, DumpDelivery::kPending, DumpDelivery::kSent, DumpDelivery::kFailed, DumpDelivery::kNotTaken,
                                      DumpDelivery::kUnusable}) {
    deliveries.insert(DumpDeliveryText(delivery));
    texts.push_back(DumpDeliveryText(delivery));
  }
  Check(deliveries.size() == 6 && !DumpDeliveryText(DumpDelivery::kNone), "each outcome of a dump has words of its own");
  for (const DumpProblem problem : {DumpProblem::kNoCrash, DumpProblem::kMissing, DumpProblem::kNotThisLog, DumpProblem::kNotAFile, DumpProblem::kNotADump,
                                    DumpProblem::kIncomplete, DumpProblem::kTooLarge, DumpProblem::kChanged}) {
    texts.push_back(DumpProblemText(problem));
  }
  localization::SetActiveLanguage("pt-BR");
  for (const std::string& text : texts) Check(std::string(Tr(text)) != text, "translated: " + text);
  localization::SetActiveLanguage("en-US");
}

}  // namespace

int main() {
  localization::SetActiveLanguage("en-US");
  return picker_test::Run("dump upload", {
      {"whole upload", TestWholeUpload},
      {"log only", TestLogOnly},
      {"old service", TestOldService},
      {"refused dump", TestRefusedDump},
      {"lost connection", TestLostConnection},
      {"lost answer", TestLostAnswer},
      {"retry", TestRetry},
      {"incomplete", TestIncomplete},
      {"unknown receipt", TestUnknownReceipt},
      {"changed file", TestChangedFile},
      {"leaving", TestLeaving},
      {"feedback", TestFeedback},
      {"0.4.0 launcher", TestOldLauncher},
      {"texts", TestTexts},
  });
}
