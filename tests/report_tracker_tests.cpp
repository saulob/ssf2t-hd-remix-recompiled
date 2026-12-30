// My reports without its window: what the saved history keeps and marks, the calls to a scripted service, the player's
// answers to test requests, removed reports, the v0.4.0 launcher's own code on the same file, and which log a report starts
// with. Headless; nothing is sent. A mutant build runs one scenario and must fail exactly the checks named for its defect.
// Run: ssf2t_report_tracker_tests

#include "report_tracker.h"

#include <chrono>

#include "legacy_report_history/legacy_report_history.h"
#include "localization/active_language.h"
#include "localization/ui_text.h"
#include "picker_test.h"
#include "report_service.h"

using namespace report_test;
using picker_test::Check;
using picker_test::TempTree;
using picker_test::WaitFor;
namespace fs = std::filesystem;

namespace {

constexpr char kA[] = "SSF2-AAAAAA", kB[] = "SSF2-BBBBBB", kC[] = "SSF2-CCCCCC";

// A folder with a saved history, and the tracker the launcher would open on it.
struct Desk {
  explicit Desk(std::initializer_list<TrackedReport> reports) : file(tree.root() / kReportHistoryFile) {
    ReportHistory history(file);
    for (const TrackedReport& report : reports) history.Add(report);
    Restart();
  }
  void Restart() { tracker = std::make_unique<ReportTracker>(file); }
  void Check(bool asked_by_player = false) {
    tracker->Refresh(service->Config(), asked_by_player);
    Finish();
  }
  bool Finish() {
    return WaitFor([&] { return !tracker->Checking() && !tracker->Answering(); }, [&] { tracker->Poll(); });
  }
  const TrackedReport& Of(const std::string& ticket) const {
    static const TrackedReport missing;
    const TrackedReport* found = Find(tracker->history(), ticket);
    return found ? *found : missing;
  }
  void Answer(const std::string& ticket, const char* result) { tracker->Answer(TrackedReport(Of(ticket)), result, service->Config()); }

  TempTree tree;
  fs::path file;
  std::shared_ptr<Service> service = std::make_shared<Service>();
  std::unique_ptr<ReportTracker> tracker;
};

TrackedReport Awaiting(const std::string& ticket, int64_t revision) {
  TrackedReport report = Report(ticket, 1000);
  report.status = kAwaitingPlayerTest;
  report.status_updated_at = revision;
  report.player_message = "Please test 0.4.1";
  return report;
}

std::string Saved(const json::Value& frame) { return ",\"test_feedback\":\"" + frame.Find("result")->AsString() + "\""; }

// ---- what marks a report ----

void TestNewReply() {
  Desk desk({Report(kA, 1000), Report(kB, 2000)});
  desk.service->Statuses(StatusJson(Status(kA, "investigating", 3000, "Which stage was it?")) + "," + StatusJson(Status(kB, "new", 2000)));
  desk.Check();
  Check(desk.Of(kA).message_unseen, "a new message is an unseen reply");
  Check(desk.tracker->HasUpdates() && !desk.Of(kB).unseen, "only the report it belongs to is marked");
}

void TestStatusChange() {
  Desk desk({Report(kA, 1000)});
  desk.service->Statuses(StatusJson(Status(kA, "investigating", 3000)));
  desk.Check();
  Check(desk.Of(kA).unseen, "a status change is an update");
  Check(!desk.tracker->HasNewReply(), "a status change alone is no reply");
}

void TestOpening() {
  Desk desk({Report(kA, 1000), Report(kB, 2000)});
  desk.service->Statuses(StatusJson(Status(kA, "investigating", 3000, "One")) + "," + StatusJson(Status(kB, "investigating", 4000, "Two")));
  desk.Check();
  desk.tracker->Toggle(kA);
  desk.tracker->Viewed(kA);
  Check(!desk.Of(kA).message_unseen && !desk.Of(kA).unseen, "the opened report is seen");
  Check(desk.Of(kB).message_unseen && desk.Of(kB).unseen, "opening a report leaves the others unseen");
  desk.Restart();
  Check(!desk.Of(kA).message_unseen, "what was seen stays seen after a restart");
}

void TestShow() {
  Desk desk({Report(kA, 1000), Report(kB, 2000), Report(kC, 3000)});
  desk.service->Statuses(StatusJson(Status(kA, "investigating", 4000, "One")) + "," + StatusJson(Status(kB, "investigating", 5000, "Two")) +
                         "," + StatusJson(Status(kC, "closed", 9000)));
  desk.Check();
  for (const char* expected : {kB, kA, kC}) {
    Check(desk.tracker->ShowUpdate() && desk.tracker->opened() == expected, std::string("Show leads to ") + expected + ", replies first");
    desk.tracker->Viewed(expected);
    Check(desk.tracker->FreshReply(expected) == (expected != std::string(kC)), "an opened reply stays marked while it is open");
  }
  Check(!desk.tracker->ShowUpdate() && !desk.tracker->HasUpdates(), "nothing is left to show");
  desk.tracker->Toggle(kC);
  Check(desk.tracker->opened().empty(), "an open report closes");
}

// ---- test requests ----

void TestRequest() {
  Desk desk({Report(kA, 1000)});
  desk.service->Statuses(StatusJson(Status(kA, kAwaitingPlayerTest, 2000, "Please test 0.4.1", "pending")));
  desk.Check();
  Check(PlayerTestOf(desk.Of(kA)) == PlayerTest::kAwaitingAnswer, "an open test request asks the player");
  desk.service->Statuses(StatusJson(Status(kA, "fixed", 3000)));
  desk.Check();
  Check(PlayerTestOf(desk.Of(kA)) == PlayerTest::kNone, "a closed test request asks nothing");
}

// As the service words it, so that the 0.4.0 launcher shows the message too.
void TestRequestForEveryLauncher() {
  Desk desk({Report(kA, 1000)});
  desk.service->Statuses("{\"ticket\":\"SSF2-AAAAAA\",\"status\":\"investigating\",\"current_status\":\"awaiting_player_test\","
                         "\"status_updated_at\":2000,\"player_message\":\"Please test 0.50\",\"test_feedback\":\"pending\"}");
  desk.Check();
  Check(PlayerTestOf(desk.Of(kA)) == PlayerTest::kAwaitingAnswer, "the newer status is read behind the older one");
  TempTree tree;
  ReportHistory(tree.root() / kReportHistoryFile).Add(Report(kA, 1000));
  ssf2t_0_4_0::ReportHistory old(tree.root() / kReportHistoryFile);
  old.Load();
  Check(old.Apply({Status(kA, "investigating", 2000, "Please test 0.50")}) && old.reports()[0].player_message == "Please test 0.50",
        "the 0.4.0 launcher shows the message of a test request");
}

void TestAnswers() {
  for (const char* result : {kTestFixed, kTestNotFixed}) {
    const bool fixed = result == std::string(kTestFixed);
    Desk desk({Awaiting(kA, 2000), Awaiting(kB, 2500)});
    desk.service->On("incident.feedback", Saved);
    desk.Answer(kA, result);
    Check(desk.tracker->Answering(kA) && !desk.tracker->Answering(kB), "the answer is shown as on its way");
    desk.Finish();
    Check(PlayerTestOf(desk.Of(kA)) == (fixed ? PlayerTest::kConfirmedFixed : PlayerTest::kStillHappening), std::string("the answer is kept: ") + result);
    Check(desk.Of(kA).status == kAwaitingPlayerTest && PlayerTestOf(desk.Of(kB)) == PlayerTest::kAwaitingAnswer,
          "an answer changes neither the status nor another report");
    Check(!desk.tracker->AnswerNote(kA), "a stored answer needs no note");
    const std::vector<std::string> sent = desk.service->Sent("incident.feedback");
    const std::optional<json::Value> frame = sent.size() == 1 ? json::Parse(sent[0]) : std::nullopt;
    Check(frame && frame->AsObject().size() == 8 && frame->Find("ticket")->AsString() == kA && frame->Find("receipt")->AsString() == kReceipt &&
              frame->Find("revision")->AsInt64() == 2000 && frame->Find("result")->AsString() == result &&
              frame->Find("launcher_version")->AsString() == "0.4.1" && frame->Find("game_build")->AsString() == "tu023",
          "an answer holds the request, the result and the versions, and nothing else");
    Check(desk.service->Sent("hello").empty(), "an answer needs no sign-in");
  }
}

void TestRestart() {
  Desk desk({Awaiting(kA, 2000)});
  desk.service->On("incident.feedback", Saved);
  desk.Answer(kA, kTestFixed);
  desk.Finish();
  Check(PlayerTestOf(desk.Of(kA)) == PlayerTest::kConfirmedFixed, "the answer is kept");
  desk.Restart();
  Check(PlayerTestOf(desk.Of(kA)) == PlayerTest::kConfirmedFixed, "the answer survives a restart");
}

void TestNewRequest() {
  Desk desk({Awaiting(kA, 2000)});
  desk.service->On("incident.feedback", Saved);
  desk.Answer(kA, kTestNotFixed);
  desk.Finish();
  desk.service->Statuses(StatusJson(Status(kA, kAwaitingPlayerTest, 3000, "Please test 0.4.2", "pending")));
  desk.Check();
  Check(PlayerTestOf(desk.Of(kA)) == PlayerTest::kAwaitingAnswer, "a newer request asks again");
}

void TestSecondPress() {
  Desk desk({Awaiting(kA, 2000)});
  desk.service->On("incident.feedback", Saved);
  desk.service->held = true;
  desk.Answer(kA, kTestFixed);
  desk.Answer(kA, kTestNotFixed);
  desk.service->held = false;
  WaitFor([&] { return desk.service->Sent("incident.feedback").size() > 1; }, [] {}, 1);
  desk.Finish();
  Check(desk.service->Sent("incident.feedback").size() == 1, "a second press sends nothing");
}

void TestRefusedAnswers() {
  {
    Desk desk({Awaiting(kA, 2000)});
    desk.service->On("incident.feedback", [](const json::Value&) { return std::string("!stale_request"); });
    desk.service->Statuses(StatusJson(Status(kA, kAwaitingPlayerTest, 3000, "Please test 0.4.2", "pending")));
    desk.Answer(kA, kTestFixed);
    desk.Finish();
    Check(PlayerTestOf(desk.Of(kA)) == PlayerTest::kAwaitingAnswer, "a stale answer is not recorded");
    desk.tracker->RefreshIfWanted(desk.service->Config());
    desk.Finish();
    Check(desk.Of(kA).status_updated_at == 3000 && desk.Of(kA).message_unseen, "a stale answer brings the changed instructions");
    Check(desk.tracker->AnswerNote(kA) == FeedbackNoteText(FeedbackOutcome::kStale) && !desk.tracker->AnswerNote(kB), "the player is told to answer again");
    desk.service->On("incident.feedback", Saved);
    desk.Answer(kA, kTestFixed);
    desk.Finish();
    Check(PlayerTestOf(desk.Of(kA)) == PlayerTest::kConfirmedFixed && !desk.tracker->AnswerNote(kA), "the newer request can be answered");
  }
  {
    Desk desk({Awaiting(kA, 2000)});
    desk.service->On("incident.feedback", [](const json::Value&) { return std::string("!already_answered"); });
    desk.service->Statuses(StatusJson(Status(kA, kAwaitingPlayerTest, 2000, "Please test 0.4.1", kTestFixed)));
    desk.Answer(kA, kTestNotFixed);
    desk.Finish();
    desk.tracker->RefreshIfWanted(desk.service->Config());
    desk.Finish();
    Check(PlayerTestOf(desk.Of(kA)) == PlayerTest::kConfirmedFixed, "the answer the service holds is shown");
    Check(!desk.Of(kA).unseen, "learning of an answer is no update");
  }
}

void TestLostReply() {
  Desk desk({Awaiting(kA, 2000)});
  desk.service->silent = true;
  desk.tracker->Answer(TrackedReport(desk.Of(kA)), kTestFixed, desk.service->Config(100));
  desk.Finish();
  Check(PlayerTestOf(desk.Of(kA)) == PlayerTest::kAwaitingAnswer, "an answer without a reply is not taken for stored");
  Check(desk.tracker->AnswerNote(kA) == FeedbackNoteText(FeedbackOutcome::kUnreachable), "the player is told it was not confirmed");
  desk.service->silent = false;
  desk.service->Statuses(StatusJson(Status(kA, kAwaitingPlayerTest, 2000, "Please test 0.4.1", kTestFixed)));
  desk.tracker->RefreshIfWanted(desk.service->Config());
  desk.Finish();
  Check(PlayerTestOf(desk.Of(kA)) == PlayerTest::kConfirmedFixed && !desk.tracker->AnswerNote(kA), "a check recovers the stored answer");
  desk.Answer(kA, kTestFixed);
  Check(desk.service->Sent("incident.feedback").size() == 1 && !desk.tracker->Answering(), "it is not sent a second time");
}

void TestOldService() {
  Desk desk({Awaiting(kA, 2000)});
  desk.Answer(kA, kTestFixed);
  desk.Finish();
  Check(PlayerTestOf(desk.Of(kA)) == PlayerTest::kAwaitingAnswer, "an answer an old service refused is not recorded");
}

void TestOutcomes() {
  using enum FeedbackOutcome;
  Check(FeedbackOutcomeOf("ok", false, true) == kSaved && FeedbackOutcomeOf("ok", false, false) == kFailed, "only a confirmed answer is saved");
  Check(FeedbackOutcomeOf("bad_request", false, false) == kOldService && FeedbackOutcomeOf("bad_request", true, false) == kFailed,
        "an old service names no field, a new one does");
  Check(FeedbackOutcomeOf("limit", false, false) == kFailed && FeedbackOutcomeOf("not_found", false, false) == kGone &&
            FeedbackOutcomeOf("timeout", false, false) == kUnreachable && FeedbackOutcomeOf("link_lost", false, false) == kUnreachable,
        "each refusal has its outcome");
  localization::SetActiveLanguage("pt-BR");
  for (const FeedbackOutcome outcome : {kStale, kAlreadyAnswered, kOldService, kUnreachable, kFailed}) {
    const char* note = FeedbackNoteText(outcome);
    Check(note && std::string(Tr(note)) != note, "every note is translated");
  }
  Check(ReportStatusLine(Awaiting(kA, 1)) == "Aguardando teste do jogador", "the status is translated");
  localization::SetActiveLanguage("en-US");
  Check(ReportStatusLine(Awaiting(kA, 1)) == "Awaiting player test" && ReportStatusLine(Report(kA, 1)) == "New", "the status is named");
}

// ---- the network ----

void TestFailure() {
  Desk desk({Report(kA, 1000)});
  desk.service->down = true;
  desk.Check(true);
  Check(!desk.Of(kA).removed, "a failed check removes nothing");
  Check(desk.tracker->CheckFailed(), "a failed check the player asked for is named");
}

void TestRefusedCheck() {
  for (const char* code : {"!limit", "!internal", "!bad_request"}) {
    Desk desk({Report(kA, 1000)});
    desk.service->On("incident.status", [code](const json::Value&) { return std::string(code); });
    desk.Check();
    Check(!desk.Of(kA).removed, std::string("a refused check removes nothing: ") + code);
    Check(desk.tracker->ServiceTakesNoReports() == (code == std::string("!bad_request")), std::string("an old service is known by its refusal: ") + code);
  }
}

void TestRemoved() {
  Desk desk({Report(kA, 1000), Report(kB, 2000)});
  desk.service->Statuses(StatusJson(Status(kB, "new", 2000)));
  desk.Check();
  Check(desk.Of(kA).removed && !desk.Of(kB).removed, "a report the service left out is no longer online, the others are");
  Check(desk.Of(kA).receipt == kReceipt && desk.Of(kA).status == "new", "its last known state stays");
  desk.Restart();
  Check(desk.Of(kA).removed, "it is remembered");
  desk.Check();
  Check(desk.service->Sent("incident.status").back().find(kA) == std::string::npos, "it is not asked about again by itself");
  desk.service->Statuses(StatusJson(Status(kA, "new", 1000)) + "," + StatusJson(Status(kB, "new", 2000)));
  desk.Check(true);
  Check(!desk.Of(kA).removed, "the player's own check can find it again");
}

void TestAskedOnce() {
  Desk desk({Report(kA, 1000)});
  desk.service->Statuses(StatusJson(Status(kA, "new", 1000)));
  for (int i = 0; i < 40; ++i) {
    desk.tracker->RefreshIfStale(desk.service->Config());
    desk.tracker->RefreshIfWanted(desk.service->Config());
    desk.Finish();
  }
  Check(desk.service->opened == 1, "an open page asks once");
}

void TestWaiting() {
  Desk desk({Report(kA, 1000)});
  desk.service->held = true;
  const auto started = std::chrono::steady_clock::now();
  desk.tracker->Refresh(desk.service->Config());
  const bool at_once = std::chrono::steady_clock::now() - started < std::chrono::milliseconds(1000);
  desk.service->held = false;
  desk.Finish();
  Check(at_once, "a check does not hold the launcher up");
}

void TestLeaving() {
  auto service = std::make_shared<Service>();
  std::weak_ptr<Service> watched = service;
  {
    Desk desk({Awaiting(kA, 2000)});
    service->held = true;
    desk.tracker->Refresh(service->Config());
    desk.tracker->Answer(TrackedReport(desk.Of(kA)), kTestFixed, service->Config());
    Check(desk.tracker->Checking() && desk.tracker->Answering(), "a check and an answer wait together");
  }
  service->held = false;
  service.reset();
  Check(WaitFor([&] { return watched.expired(); }, [] {}), "calls left behind by the launcher end by themselves");
}

// ---- files of v0.4.0 ----

void TestOldFile() {
  TempTree tree;
  const fs::path file = tree.root() / kReportHistoryFile;
  ssf2t_0_4_0::ReportHistory old(file);
  for (const auto& [ticket, status] : {std::pair{kA, "investigating"}, {kB, "fixed"}}) {
    ssf2t_0_4_0::TrackedReport report;
    report.ticket = ticket;
    report.receipt = kReceipt;
    report.status = status;
    report.submitted_at = report.status_updated_at = ticket == kA ? 1000 : 2000;
    report.description = "Filed by 0.4.0";
    old.Add(report);
  }
  ReportHistory history(file);
  history.Load();
  Check(history.reports().size() == 2, "every report of a 0.4.0 file is kept");
  for (const TrackedReport& report : history.reports()) {
    Check(report.receipt == kReceipt && !report.unseen && !report.removed && report.test_feedback.empty(), "an old report reads as it was");
  }
}

void TestOldLauncher() {
  TempTree tree;
  const fs::path file = tree.root() / kReportHistoryFile;
  {
    ReportHistory history(file);
    TrackedReport report = Awaiting(kA, 2000);
    report.test_feedback = kTestFixed;
    report.test_feedback_revision = 2000;
    history.Add(report);
  }
  ssf2t_0_4_0::ReportHistory old(file);
  old.Load();
  Check(old.reports().size() == 1 && old.reports()[0].receipt == kReceipt, "the 0.4.0 launcher keeps a report that waits for a test");
}

void TestBackFromOldLauncher() {
  TempTree tree;
  const fs::path file = tree.root() / kReportHistoryFile;
  ReportHistory(file).Add(Awaiting(kA, 2000));
  ssf2t_0_4_0::ReportHistory old(file);
  old.Load();
  Check(!old.Apply({Status(kA, kAwaitingPlayerTest, 3000, "New text")}), "0.4.0 leaves a status it does not know alone");
  Check(old.Save(), "0.4.0 saves the file");
  ReportHistory history(file);
  history.Load();
  Check(history.reports().size() == 1 && history.reports()[0].status == "investigating", "0.4.0 saves the status it knows");
  Check(history.Apply({Status(kA, kAwaitingPlayerTest, 2000, "Please test 0.4.1", "pending")}), "the real status comes back");
  Check(PlayerTestOf(history.reports()[0]) == PlayerTest::kAwaitingAnswer && !history.HasUnseen(), "and is no update");
}

void TestUnknownStatus() {
  Desk desk({Report(kA, 1000)});
  desk.service->Statuses("{\"ticket\":\"SSF2-AAAAAA\",\"status\":\"from_the_future\",\"status_updated_at\":5000}");
  desk.Check();
  Check(desk.Of(kA).status == "new" && !desk.Of(kA).removed && !desk.Of(kA).unseen, "a status from the future changes nothing");
  desk.tree.File(kReportHistoryFile, "{\"version\":1,\"reports\":[{\"ticket\":\"SSF2-AAAAAA\",\"receipt\":\"" + kReceipt +
                                         "\",\"status\":\"from_the_future\"},{\"ticket\":\"SSF2-BBBBBB\"},7]}");
  desk.Restart();
  Check(desk.tracker->history().reports().size() == 1 && desk.Of(kA).receipt == kReceipt, "a partial file keeps what can be looked up");
}

// ---- the logs a report starts with ----

const std::string kGameplay = "[2026-12-20 10:00:00.000] [info] [sys] [t2] Guest memory arena mapped\n";
const std::string kCrash =
    "[2026-12-20 10:05:00.000] [error] [core] [t7] CRASH REPORT\n[2026-12-20 10:05:00.000] [error] [core] [t7] Exception code: 0xC0000005\n";

void Age(const fs::path& path, int hours) { fs::last_write_time(path, fs::file_time_type::clock::now() - std::chrono::hours(hours)); }

void TestCrashLabel() {
  TempTree tree;
  Age(tree.File("ssf2t_hd_remix_001.log", kGameplay + kCrash), 3);
  Age(tree.File("ssf2t_hd_remix_002.log", kGameplay), 2);
  Age(tree.File("ssf2t_hd_remix_003.log", kGameplay + "[2026-12-20 10:00:00.000] [info] [core] [t1] no CRASH REPORT here\n"), 1);
  const std::vector<GameLog> logs = FindGameLogs(tree.root(), {});
  Check(logs.size() == 3 && !logs[0].crashed && !logs[1].crashed && logs[2].crashed, "a crash is named on its own log only");
}

void TestLogChoice() {
  TempTree tree;
  Age(tree.File("ssf2t_hd_remix_001.log", kGameplay), 5);
  Age(tree.File("ssf2t_hd_remix_002.log", kGameplay), 4);
  const fs::path running = tree.File("ssf2t_hd_remix_009.log", "[2026-12-20 10:00:00.000] [info] [core] [t1] Launcher shown\n");
  LogChoice choice(tree.root(), running);
  const auto scan = [&](bool newest) {
    choice.Scan(newest);
    bool changed = false;
    WaitFor([&] { return !choice.scanning(); }, [&] { changed = choice.Collect() || changed; });
    return changed;
  };
  Check(!choice.ready() && !choice.Collect(), "nothing is listed yet");
  Check(scan(false) && choice.ready() && choice.logs().size() == 3 && choice.chosen().name == "ssf2t_hd_remix_002.log",
        "the newest gameplay log is chosen, not the running one");
  choice.Choose(2);
  Check(!scan(false) && choice.chosen().name == "ssf2t_hd_remix_001.log", "another list keeps the chosen log");
  Age(tree.File("ssf2t_hd_remix_003.log", kGameplay), 1);
  Check(scan(true) && choice.chosen().name == "ssf2t_hd_remix_003.log", "a new report starts with the newest gameplay log");
}

}  // namespace

int main() {
  localization::SetActiveLanguage("en-US");
  return picker_test::Run("report tracker", {
      {"new reply", TestNewReply},
      {"status change", TestStatusChange},
      {"opening", TestOpening},
      {"show", TestShow},
      {"test request", TestRequest},
      {"request for every launcher", TestRequestForEveryLauncher},
      {"answers", TestAnswers},
      {"restart", TestRestart},
      {"new request", TestNewRequest},
      {"second press", TestSecondPress},
      {"refused answers", TestRefusedAnswers},
      {"lost reply", TestLostReply},
      {"old service", TestOldService},
      {"outcomes", TestOutcomes},
      {"failure", TestFailure},
      {"refused check", TestRefusedCheck},
      {"removed", TestRemoved},
      {"asked once", TestAskedOnce},
      {"waiting", TestWaiting},
      {"leaving", TestLeaving},
      {"0.4.0 file", TestOldFile},
      {"0.4.0 launcher", TestOldLauncher},
      {"back from 0.4.0", TestBackFromOldLauncher},
      {"unknown status", TestUnknownStatus},
      {"crash label", TestCrashLabel},
      {"log choice", TestLogChoice},
  });
}
