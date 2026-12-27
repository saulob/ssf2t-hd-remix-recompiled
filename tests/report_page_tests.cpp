// The Bug Report page itself in a headless launcher: test requests answered with keyboard and controller, what each state
// shows in both languages, the layout at every display scale, and that nothing goes out before Send. The service is
// scripted; no window, no network. A mutant build runs one scenario and must fail exactly the checks named for its defect.
// Run: ssf2t_report_page_tests

#include "report_screen.h"
#include "synthetic_dump.h"

using namespace report_test;
using picker_test::Check;
using picker_test::WaitFor;

namespace {

constexpr char kA[] = "SSF2-AAAAAA", kB[] = "SSF2-BBBBBB";
constexpr char kQuestion[] = "Did this fix the issue?", kYes[] = "Yes, fixed", kNo[] = "No, still happening";

std::string Awaiting(const std::string& ticket, int64_t at, const std::string& feedback = "pending") {
  return StatusJson(Status(ticket, kAwaitingPlayerTest, at, "Please test 0.4.1", feedback));
}

std::string Saved(const json::Value& frame) { return ",\"test_feedback\":\"" + frame.Find("result")->AsString() + "\""; }

std::string ResultOf(const std::vector<std::string>& sent) {
  const std::optional<json::Value> frame = sent.size() == 1 ? json::Parse(sent[0]) : std::nullopt;
  return frame ? frame->Find("result")->AsString() : std::string();
}

void TestRequest() {
  Screen screen({Report(kA, 1000)});
  screen.service->Statuses(Awaiting(kA, 2000));
  Check(screen.Until("A report has a new reply"), "a new reply is announced on the page");
  Check(!Has(screen.Text(), kQuestion), "a closed report asks nothing");
  Check(screen.Show() && Has(screen.Text(), "Awaiting player test"), "Show opens the report");
  const std::string text = screen.Text();
  Check(Has(text, kQuestion) && Has(text, kYes) && Has(text, kNo), "the open report asks for the answer");
  Check(!Has(text, "A report has a new reply"), "a read reply is no longer announced");
}

void TestKeyboard() {
  Screen screen({Report(kA, 1000)});
  screen.service->Statuses(Awaiting(kA, 2000));
  screen.service->On("incident.feedback", Saved);
  Check(screen.Show(), "the report opens");
  screen.service->held = true;
  Check(screen.Activate(kYes, 0), "the keyboard reaches Yes");
  Check(Has(screen.Text(), "Sending your answer..."), "the answer is shown as on its way");
  screen.Press(ImGuiKey_Enter);
  screen.Activate(kNo, 0);
  screen.service->held = false;
  Check(screen.Until("You confirmed that this issue is fixed"), "the answer is confirmed on the page");
  Check(ResultOf(screen.service->Sent("incident.feedback")) == kTestFixed, "one answer goes out");
  Check(!Has(screen.Text(), kYes) && !Has(screen.Text(), "Send a new report"), "an answered request asks nothing more");
}

void TestController() {
  Screen screen({Report(kA, 1000)});
  screen.service->Statuses(Awaiting(kA, 2000));
  screen.service->On("incident.feedback", Saved);
  Check(screen.Show() && screen.Focus(kYes, 0), "the controller reaches the question");
  screen.Press(ImGuiKey_GamepadDpadRight);
  screen.Press(ImGuiKey_GamepadFaceDown);
  Check(screen.Until("You reported that the issue is still happening"), "the controller answers No");
  Check(ResultOf(screen.service->Sent("incident.feedback")) == kTestNotFixed, "No is what goes out");
}

void TestNewReport() {
  Screen screen({Report(kA, 1000)});
  screen.service->Statuses(Awaiting(kA, 2000, kTestNotFixed));
  screen.service->On("hello", [](const json::Value&) { return std::string("!internal"); });
  dump_test::Age(dump_test::CrashedSession(screen.tree.root() / "logs", 4), std::chrono::minutes(120));
  Check(screen.Show() && screen.Focus("Send a new report", 0), "the report opens");
  Check(screen.Reach("##description", ImGuiKey_UpArrow), "the keyboard goes from the reply to the description");
  screen.Press(ImGuiKey_Enter);
  screen.Type("It still freezes at the title");
  screen.StopTyping();
  Check(Has(screen.Text(), "29 / 500"), "the description takes text");

  constexpr char kDump[] = "Include the crash dump";
  Check(screen.Activate(kDump) && Has(screen.Text(), "[x] Include"), "the dump is chosen");
  Check(screen.Activate(kDump) && Has(screen.Text(), "[ ] Include"), "and taken back");
  Check(screen.Activate("Send this log", 2) && screen.Activate("Send this log", 1) && Has(screen.Text(), "[ ] Include"), "another log is chosen and the first again");
  Check(screen.Activate("Open preview", -1, "Preview") && Has(screen.Text(), "Close preview") && screen.Activate("Close preview", -1, "Preview"),
        "the preview opens and closes");
  for (const ImGuiKey key : {ImGuiKey_DownArrow, ImGuiKey_Tab, ImGuiKey_GamepadDpadDown, ImGuiKey_GamepadDpadUp}) screen.Press(key);
  Check(screen.Activate("Remove from this PC", 0) && Has(screen.Text(), "Remove this report from this PC?"), "removing a report asks first");
  screen.Press(ImGuiKey_Escape);
  Check(!Has(screen.Text(), "Remove this report from this PC?") && Has(screen.Text(), "29 / 500"), "cancelling changes nothing");
  screen.Log(3, 1);
  Check(screen.Activate("Send a new report", 0), "a problem that remains offers a new report");
  Check(WaitFor([&] { return Count(screen.Text(), "ssf2t_hd_remix_003.log") == 2; }, [] {}), "the logs are read again and the newest is chosen");
  Check(Has(screen.Text(), "29 / 500"), "the typed text stays");
  screen.UntilSent("hello", 1, 1);
  Check(screen.service->Sent("hello").empty() && screen.service->Sent("incident.file").empty() && screen.service->Sent("incident.dump").empty(),
        "nothing goes out before Send");

  screen.service->On("hello", [](const json::Value&) {
    return std::string(",\"capabilities\":{\"protocol_version\":3,\"bug_reports\":true}");
  });
  screen.service->On("incident.file", [](const json::Value&) {
    return ",\"ticket\":\"SSF2-CCCCCC\",\"receipt\":\"" + kReceipt + "\",\"submitted_at\":9000";
  });
  Check(screen.Activate("Send report", -1, "Send report") && screen.Until("Report sent successfully"), "Send sends it");
  Check(screen.service->Sent("incident.file").size() == 1 && Has(screen.Text(), "View details"), "once, and it joins My reports");
}

// The description at the top of the page, from an open report below it.
void TestTyping() {
  for (const char* language : {"en-US", "pt-BR"}) {
    localization::SetActiveLanguage(language);
    for (const float scale : {1.0f, 1.5f, 2.25f}) {
      const std::string where = std::string(" (") + language + ", " + std::to_string(int(scale * 100)) + "%)";
      Screen screen({Report(kA, 1000)}, scale);
      screen.service->Statuses(Awaiting(kA, 2000, kTestNotFixed));
      Check(screen.Show() && screen.Focus("Send a new report", 0) && screen.Reach("##description", ImGuiKey_GamepadDpadUp),
            "the controller goes up to the description" + where);
      screen.Press(ImGuiKey_GamepadFaceUp);
      Check(screen.Typing(), "the controller's text button starts typing" + where);
      screen.Type("It still freezes");
      screen.StopTyping();
      Check(Has(screen.Text(), "16 / 500"), "the text is taken" + where);
      Check(screen.Focus("Send a new report", 0) && screen.Activate("Send a new report", 0), "a new report is started" + where);
      Check(screen.ClickDescription(), "the mouse reaches the description" + where);
      screen.Press(ImGuiKey_End);
      screen.Type(" at the title");
      screen.StopTyping();
      Check(Has(screen.Text(), "29 / 500"), "the mouse goes on with the text" + where);
      Check(screen.service->Sent("hello").empty(), "typing sends nothing" + where);
    }
  }
  localization::SetActiveLanguage("en-US");
}

void TestOpeningOne() {
  Screen screen({Report(kA, 1000), Report(kB, 2000)});
  screen.service->Statuses(Awaiting(kA, 3000) + "," + Awaiting(kB, 4000));
  Check(screen.Until("A report has a new reply"), "the replies are announced");
  Check(Count(screen.Text(), "New reply") == 2, "each unread reply is marked on its row");
  Check(screen.Show(), "the newest reply opens");
  Check(Count(screen.Text(), "New reply") == 1, "the other reply stays marked");
  Check(Has(screen.Text(), "A report has a new reply"), "and announced");
}

void TestSlowCheck() {
  Screen screen({Report(kA, 1000)});
  screen.service->held = true;
  screen.service->Statuses(Awaiting(kA, 2000));
  std::thread answers([&screen] {
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    screen.service->held = false;
  });
  Check(screen.Show(), "a report opens however late the service answers");
  answers.join();
}

void TestStatusOnly() {
  Screen screen({Report(kA, 1000)});
  screen.service->Statuses(StatusJson(Status(kA, "investigating", 3000)));
  Check(screen.Until("A report has an update"), "a status change is announced as an update");
  Check(Has(screen.Text(), "\xC2\xB7 Updated") && !Has(screen.Text(), "New reply"), "its row says Updated, not New reply");
}

void TestRemoved() {
  Screen screen({Report(kA, 1000)});
  screen.service->Statuses("");
  Check(screen.Until("No longer available"), "a removed report says so");
  Check(screen.Activate("View details", 0) && screen.Until("This report was removed from the online service."), "and is explained when opened");
  Check(!Has(screen.Text(), kQuestion), "it asks nothing");
}

void TestNoConnection() {
  Screen screen({Report(kA, 1000)});
  screen.service->down = true;
  Check(screen.Until("1. Report the problem"), "the page opens without a connection");
  WaitFor([&] { return screen.service->opened >= 1; }, [&] { screen.Frames(1); });
  Check(!Has(screen.Text(), "No longer available") && !Has(screen.Text(), "Could not check for updates."), "its own check fails quietly");
  Check(screen.Activate("Refresh") && screen.Until("Could not check for updates."), "a check the player asked for says it failed");
}

void TestOldService() {
  Screen screen({Report(kA, 1000)});
  screen.UntilSent("incident.status", 1);
  screen.Until("cannot update report statuses yet", 2);
  Check(Has(screen.Text(), "1. Report the problem") && Has(screen.Text(), "View details"), "an old service leaves the page usable");
}

void TestWaiting() {
  Screen screen({Report(kA, 1000)});
  screen.service->held = true;
  Check(screen.Until("Checking..."), "the page is drawn while a check waits");
  screen.service->held = false;
  screen.service->Statuses(StatusJson(Status(kA, "new", 1000)));
  Check(screen.Until("Refresh"), "and goes on when it ends");
  screen.Frames(120);
  Check(screen.service->opened == 1, "drawing the page asks nothing more");
}

void TestLayout() {
  const std::string advice(300, 'm');
  for (const char* language : {"en-US", "pt-BR"}) {
    localization::SetActiveLanguage(language);
    const bool translated = std::string_view(language) == "pt-BR";
    for (const float scale : {1.0f, 1.5f, 2.25f}) {
      const std::string where = std::string(" (") + language + ", " + std::to_string(int(scale * 100)) + "%)";
      for (const char* feedback : {"pending", kTestFixed, kTestNotFixed}) {
        Screen screen({Report(kA, 1000)}, scale);
        screen.service->Statuses(StatusJson(Status(kA, kAwaitingPlayerTest, 2000, advice + " " + advice, feedback)));
        if (!WaitFor([&] { return Has(screen.Text(), Tr("A report has a new reply")); }, [] {}) ||
            !screen.Activate("Show", -1, "A report has a new reply")) {
          Check(false, "the report opens" + where);
          continue;
        }
        screen.Frames(3);
        const std::string text = screen.Text();
        const char* expected = feedback == std::string_view("pending") ? kQuestion
                               : feedback == std::string_view(kTestFixed) ? "You confirmed that this issue is fixed"
                                                                         : "You reported that the issue is still happening";
        Check(Has(text, Tr(expected)) && Has(text, Tr("Awaiting player test")), std::string("each state is shown: ") + feedback + where);
        Check(!translated || (!Has(text, expected) && !Has(text, "Awaiting player test")), std::string("each state is translated: ") + feedback + where);
        Check(screen.overflow <= 1.0f, std::string("the page fits its width: ") + feedback + where);
      }
    }
  }
  localization::SetActiveLanguage("en-US");
}

}  // namespace

int main() {
  localization::SetActiveLanguage("en-US");
  return picker_test::Run("report page", {
      {"test request", TestRequest},
      {"keyboard", TestKeyboard},
      {"controller", TestController},
      {"new report", TestNewReport},
      {"typing", TestTyping},
      {"opening one", TestOpeningOne},
      {"slow check", TestSlowCheck},
      {"status only", TestStatusOnly},
      {"removed", TestRemoved},
      {"no connection", TestNoConnection},
      {"old service", TestOldService},
      {"waiting", TestWaiting},
      {"layout", TestLayout},
  });
}
