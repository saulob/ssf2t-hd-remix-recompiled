// The crash dump on the Bug Report page of a headless launcher: offered with its size and what it holds, never chosen for the
// player, forgotten with its report or session, and never in the way of the log. A mutant build runs one scenario and must
// fail exactly the checks named for its defect.
// Run: ssf2t_dump_page_tests

#include "dump_service.h"
#include "report_screen.h"

using namespace dump_test;
using namespace report_test;
using picker_test::Check;
using picker_test::WaitFor;
namespace fs = std::filesystem;

namespace {

constexpr char kChoice[] = "Include the crash dump", kOff[] = "[ ] Include the crash dump", kOn[] = "[x] Include the crash dump";
constexpr char kLogOnly[] = "The crash dump was not sent.", kSent[] = "The crash dump was sent with it.";
constexpr char kUploading[] = "The report was sent. Uploading the crash dump...";
constexpr char kFailed[] = "The report was sent, but its crash dump could not be uploaded.", kRetry[] = "Retry crash dump upload";

// The page over logs whose newest sessions crashed. Log 0 of the list is the launcher's own, 1 the newest crash.
struct Desk {
  explicit Desk(std::initializer_list<TrackedReport> reports = {}, float scale = 1.0f) : screen(reports, scale) {
    shelf->Open(*screen.service);
    Session(3, 2, kCrash1);
  }
  fs::path Folder() const { return screen.tree.root() / "logs"; }
  void Session(int number, int hours, const std::string& crash, size_t bytes = 4096) {
    Age(CrashedSession(Folder(), number, crash, bytes), std::chrono::minutes(60 * hours));
  }
  bool Ready() { return screen.Until(Tr("1. Report the problem")); }
  bool Shows(std::string_view text) { return report_test::Has(screen.Text(), text); }
  bool Choose() { return screen.Activate(kChoice) && Shows("[x]"); }
  bool ChooseOnce() { return Shows(kOn) || (screen.Activate(kChoice) && Shows(kOn)); }
  void Send() {
    if (!Shows(" 32 / 500")) screen.Describe("It crashed after the first round");
    screen.Activate("Send report", -1, "Send report");
  }
  std::string Filed() const {
    const std::vector<std::string> sent = screen.service->Sent("incident.file");
    return sent.size() == 1 ? sent[0] : std::string();
  }
  bool NothingOfTheDump() const {
    return !Filed().empty() && !report_test::Has(Filed(), "\"dump_") && screen.service->Sent("incident.dump").empty() && shelf->parts == 0;
  }

  std::shared_ptr<DumpShelf> shelf = std::make_shared<DumpShelf>();
  Screen screen;
};

void TestOffer() {
  Desk desk;
  Check(desk.Ready() && desk.Shows(kChoice), "the dump of the chosen log is offered");
  Check(desk.Shows(kOff), "the dump is offered, not chosen");
  Check(desk.Shows("ssf2t_hd_remix_003.dmp") && desk.Shows("4 KB"), "with its name and size");
  Check(desk.Shows("what each thread of the game was doing") && desk.Shows("the privacy filter cannot check"), "what it is for and what it could hold");
  desk.Send();
  Check(desk.screen.Until("Report sent successfully"), "the report goes out");
  Check(desk.NothingOfTheDump() && desk.Shows(kLogOnly), "without the player's choice only the log goes out");
}

void TestChosen() {
  Desk desk;
  Check(desk.Ready(), "the page opens");
  desk.screen.Describe("It crashed after the first round");
  Check(desk.screen.Activate("Open preview", -1, "Preview") && desk.Shows("Close preview"), "the preview opens");
  Check(desk.Choose(), "the keyboard chooses the dump");
  Check(desk.Shows("Open preview"), "a preview without the dump is not kept");
  desk.Send();
  Check(desk.screen.Until(kSent), "the page says the dump was sent");
  Check(desk.shelf->complete && desk.shelf->bytes == Read(desk.Folder() / "ssf2t_hd_remix_003.dmp"), "the service holds the file");
  Check(desk.Shows(kOff), "the next report starts without the dump");
  Check(desk.screen.Activate("View details", 0) && desk.Shows("Crash dump") && desk.Shows("Sent"), "My reports says it was sent");
}

void TestController() {
  Desk desk;
  Check(desk.Ready() && desk.screen.Focus(kChoice), "the controller reaches the choice");
  desk.screen.Press(ImGuiKey_GamepadFaceDown);
  Check(desk.Shows(kOn), "a button chooses the dump");
  desk.screen.Press(ImGuiKey_GamepadFaceDown);
  Check(desk.Shows(kOff), "and takes it back");
  desk.Send();
  Check(desk.screen.Until("Report sent successfully") && desk.NothingOfTheDump(), "a dump taken back stays on the PC");
}

void TestAnotherLog() {
  Desk desk;
  desk.Session(4, 1, kCrash2);
  Check(desk.Ready() && desk.Shows("ssf2t_hd_remix_004.dmp") && desk.Choose(), "the newest crash is chosen");
  Check(desk.screen.Activate("Send this log", 2) && desk.Shows("ssf2t_hd_remix_003.dmp"), "the dump of another log is offered in its place");
  Check(desk.Shows(kOff), "another log starts without its dump");
  desk.screen.Activate("Send this log", 1);
  Check(desk.Shows("ssf2t_hd_remix_004.dmp") && desk.Shows(kOff), "coming back does not choose it again");
  desk.screen.Activate("Send this log", 3);
  Check(!desk.Shows(kChoice), "a session without a crash offers none");

  desk.screen.Activate("Send this log", 1);
  desk.screen.Describe("It crashed after the first round");
  Check(desk.ChooseOnce(), "the player can choose it once more");
  Check(desk.screen.Activate("Open preview", -1, "Preview") && desk.Shows("Close preview"), "the preview opens");
  desk.screen.LeaveAndReturn();
  Check(desk.Shows("ssf2t_hd_remix_004.dmp") && desk.Shows(kOff) && desk.Shows("Open preview"), "reopening the page does not choose it again");
  Check(desk.ChooseOnce() && desk.screen.Activate(kChoice) && desk.Shows(kOff), "the player can take it back");
  desk.screen.LeaveAndReturn();
  Check(desk.Shows(kOff), "what was taken back stays out");
  Check(desk.screen.settings.stored.empty(), "the choice is stored nowhere");
  desk.screen.settings.ResetToDefaults();
  desk.screen.LeaveAndReturn();
  Check(desk.Shows(kOff), "resetting the settings does not choose it");
  Check(desk.ChooseOnce(), "chosen before the launcher closes");
  desk.screen.Restart();
  Check(desk.Ready() && desk.Shows("ssf2t_hd_remix_004.dmp") && desk.Shows(kOff), "a restart does not choose it again");
  desk.Session(5, 0, kCrash3);
  desk.screen.Restart();
  Check(desk.Ready() && desk.Shows("ssf2t_hd_remix_005.dmp") && desk.Shows(kOff), "nor does a newer session");
  desk.Send();
  Check(desk.screen.Until("Report sent successfully") && desk.NothingOfTheDump(), "and then only the log goes out");
}

void TestNewSession() {
  Desk desk({Report("SSF2-AAAAAA", 1000)});
  desk.screen.service->Statuses(StatusJson(Status("SSF2-AAAAAA", kAwaitingPlayerTest, 2000, "Please test 0.4.1", kTestNotFixed)));
  Check(desk.screen.Show() && desk.Choose(), "the dump of the first session is chosen");
  desk.Session(5, 1, kCrash2);
  desk.screen.Activate("Send a new report", 0);
  Check(desk.screen.Until("ssf2t_hd_remix_005.dmp"), "a new report starts with the newest session");
  Check(desk.Shows(kOff), "the choice does not pass to another session");
}

void TestUnusable() {
  const auto with = [](const std::function<void(Desk&)>& change, DumpProblem problem, const std::string& name) {
    Desk desk;
    change(desk);
    Check(desk.Ready() && desk.Shows(DumpProblemText(problem)) && !desk.Shows(kChoice), name + ": the page says why no dump is offered");
    desk.Send();
    Check(desk.screen.Until("Report sent successfully") && desk.NothingOfTheDump(), name + ": the log is sent alone");
  };
  const auto dump = [](Desk& desk) { return desk.Folder() / "ssf2t_hd_remix_003.dmp"; };
  with([&](Desk& desk) { picker_test::Remove(dump(desk)); }, DumpProblem::kMissing, "missing");
  with([&](Desk& desk) { Write(dump(desk), Read(dump(desk)).substr(0, 900)); }, DumpProblem::kIncomplete, "cut short");
  with([&](Desk& desk) { Write(dump(desk), "not a dump, whatever its name says"); }, DumpProblem::kNotADump, "invalid");
  with([&](Desk& desk) { Write(dump(desk), DumpBytes(DumpComment(kCrash2, LogName(3)))); }, DumpProblem::kNotThisLog, "of another session");
  with([](Desk& desk) { desk.Session(3, 2, kCrash1, kMostDumpBytes + 1); }, DumpProblem::kTooLarge, "too large");
  with([&](Desk& desk) {
    const fs::path log = desk.Folder() / LogName(3);
    Write(log, kGameplay + kCrashBlock);
    Age(log, std::chrono::minutes(60));
  }, DumpProblem::kNoCrash, "never written");
}

void TestOldService() {
  {
    Desk desk;
    desk.screen.takes_dumps = false;
    desk.shelf->takes_dumps = false;
    Check(desk.Ready() && desk.Shows("The online service cannot take crash dumps yet, so only the log is sent."), "an old service is named as the reason");
    desk.screen.Focus(kChoice);
    desk.screen.Press(ImGuiKey_Enter);
    Check(desk.Shows(kOff), "the dump cannot be chosen");
    desk.Send();
    Check(desk.screen.Until("Report sent successfully") && desk.NothingOfTheDump(), "the report still goes out");
  }
  Desk desk;
  desk.shelf->takes_dumps = false;
  Check(desk.Ready() && desk.Choose(), "before the service has answered the dump can be chosen");
  desk.Send();
  Check(desk.screen.Until(DumpDeliveryText(DumpDelivery::kNotTaken)) && desk.NothingOfTheDump(), "the page then says it could not be taken");
}

void TestFailure() {
  Desk desk;
  desk.screen.service->On("incident.dump", [](const json::Value&) { return std::string("!internal"); });
  Check(desk.Ready() && desk.Choose(), "the dump is chosen");
  desk.Send();
  Check(desk.screen.Until(kFailed), "a failed upload is told apart from a failed report");
  Check(desk.Shows("Report sent successfully") && desk.Shows("View details"), "the report was sent all the same");
  desk.shelf->Open(*desk.screen.service);
  Check(desk.screen.Activate(kRetry) && desk.screen.Until(kSent), "the page sends the dump again on request");
  Check(!desk.Filed().empty() && !desk.Shows(kRetry), "with no second report");
}

void TestWaiting() {
  Desk desk;
  const std::shared_ptr<Service> service = desk.screen.service;
  desk.shelf->Open(*service);
  service->On("incident.file", [service](const json::Value& frame) {
    service->held = true;
    return std::string(",\"ticket\":\"") + kFiled + "\",\"receipt\":\"" + kReceipt + "\",\"submitted_at\":5000" +
           (frame.Find("dump_bytes") ? ",\"dump\":\"expected\"" : "");
  });
  desk.shelf->expected = 4096;
  Check(desk.Ready() && desk.Choose(), "the dump is chosen");
  desk.Send();
  Check(desk.screen.Until(kUploading) && desk.Shows("Report sent successfully"), "the report is confirmed while its dump goes out");
  desk.screen.Frames(30);
  desk.screen.Activate("Send report", -1, "Send report");
  Check(!desk.Filed().empty(), "the page goes on and sends nothing twice");
  service->held = false;
  Check(desk.screen.Until(kSent), "the upload ends");
}

void TestLayout() {
  for (const char* language : {"en-US", "pt-BR"}) {
    localization::SetActiveLanguage(language);
    const bool translated = std::string_view(language) == "pt-BR";
    for (const float scale : {1.0f, 1.5f, 2.25f}) {
      const std::string where = std::string(" (") + language + ", " + std::to_string(int(scale * 100)) + "%)";
      Desk desk({}, scale);
      Check(desk.Ready() && desk.Choose(), "the dump is chosen" + where);
      desk.screen.Frames(3);
      Check(desk.Shows(Tr(kChoice)) && (!translated || (!desk.Shows(kChoice) && !desk.Shows("privacy filter"))), "the choice is in the player's language" + where);
      Check(desk.screen.overflow <= 1.0f, "the choice fits the page" + where);
      desk.Send();
      Check(desk.screen.Until(Tr(kSent)) && (!translated || !desk.Shows(kSent)), "the result is in the player's language" + where);
      Check(desk.screen.overflow <= 1.0f, "the result fits the page" + where);
    }
  }
  localization::SetActiveLanguage("en-US");
}

}  // namespace

int main() {
  localization::SetActiveLanguage("en-US");
  return picker_test::Run("dump page", {
      {"offer", TestOffer},
      {"chosen", TestChosen},
      {"controller", TestController},
      {"another log", TestAnotherLog},
      {"new session", TestNewSession},
      {"unusable", TestUnusable},
      {"old service", TestOldService},
      {"failure", TestFailure},
      {"waiting", TestWaiting},
      {"layout", TestLayout},
  });
}
