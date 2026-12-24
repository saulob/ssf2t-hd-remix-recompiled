// The desktop's file dialogs as a chain of backends. On Linux the real backends run: the portal on a private bus with
// a stand-in service, zenity and kdialog as scripts. No dialog is ever shown.
// Run: ssf2t_file_dialog_tests

#include <atomic>
#include <functional>
#include <string>
#include <vector>

#include "picker_test.h"
#include "trg/file_dialog.h"

#if defined(__linux__)
#include <cstdlib>
#if defined(SSF2T_TEST_PORTAL)
#include "fake_portal.h"
#endif
#endif

namespace {

using namespace trg::dialog;
using namespace picker_test;

Backend Fake(const char* name, Outcome outcome, const std::string& path, int& calls) {
  return {name, [=, &calls] {
            ++calls;
            return Result{outcome, path, {}};
          }};
}

void TestUris() {
  Check(PathFromFileUri("file:///home/me/game.iso") == "/home/me/game.iso", "plain file URI");
  Check(PathFromFileUri("file://localhost/tmp/a") == "/tmp/a", "localhost host is local");
  Check(PathFromFileUri("file:///home/me/My%20Games/a%2Bb.iso") == "/home/me/My Games/a+b.iso", "percent-decoded spaces");
  Check(PathFromFileUri("file:///home/me/%C3%A9%E3%83%86.bin") == "/home/me/\xC3\xA9\xE3\x83\x86.bin", "UTF-8 bytes");
  Check(PathFromFileUri("file:///a%2").empty(), "truncated escape rejected");
  Check(PathFromFileUri("file:///a%zz").empty(), "bad escape rejected");
  Check(PathFromFileUri("file:///a%00b").empty(), "encoded NUL rejected");
  Check(PathFromFileUri("http://example.com/a").empty(), "non-file scheme rejected");
  Check(PathFromFileUri("file://server/share/a").empty(), "remote host rejected");
  Check(PathFromFileUri("file:relative").empty(), "relative URI rejected");
}

void TestReplies() {
  Check(ReadPortalAnswer(0, "file:///home/me/My%20Games/Pack").path == "/home/me/My Games/Pack", "portal selection");
  Check(ReadPortalAnswer(1, "").outcome == Outcome::kCancelled, "portal cancel");
  Check(ReadPortalAnswer(2, "").outcome == Outcome::kFailed, "a portal that gave up is not a cancel");
  Check(ReadPortalAnswer(0, "https://x/a").outcome == Outcome::kInvalidReply, "a portal answer that is not a local file");
  Check(ReadPortalAnswer(0, "").outcome == Outcome::kInvalidReply, "a portal answer without a file");

  constexpr int kQuick = 300;
  Check(ReadDialogExit({0, 0, "/media/USB disk/Pack\n", "", 900}, kQuick).path == "/media/USB disk/Pack", "dialog selection");
  Check(ReadDialogExit({1, 0, "", "Gtk-WARNING: theme missing", 900}, kQuick).outcome == Outcome::kCancelled, "exit 1 is a cancel");
  Check(ReadDialogExit({1, 0, "", "", 40}, kQuick).outcome == Outcome::kFailed, "a dialog that ends at once was not cancelled");
  Check(ReadDialogExit({1, 0, "", "Gtk-WARNING **: cannot open display: ", 900}, kQuick).outcome == Outcome::kFailed,
        "zenity without a display was not cancelled");
  Check(ReadDialogExit({1, 0, "", "qt.qpa.xcb: could not connect to display", 900}, kQuick).outcome == Outcome::kFailed,
        "kdialog without a display was not cancelled");
  Check(ReadDialogExit({127, 0, "", "", 5}, kQuick).outcome == Outcome::kStartFailed, "exit 127 is a failure to start");
  Check(ReadDialogExit({255, 0, "", "", 900}, kQuick).outcome == Outcome::kFailed, "another exit code is a failure");
  Check(ReadDialogExit({0, 6, "", "", 900}, kQuick).outcome == Outcome::kFailed, "a crash is a failure");
  Check(ReadDialogExit({0, 0, "", "", 900}, kQuick).outcome == Outcome::kInvalidReply, "success without a path is invalid");
  Check(ReadDialogExit({0, 0, "game.live\n", "", 900}, kQuick).outcome == Outcome::kInvalidReply, "a relative path is invalid");

  Check(ReadWindowsDialog(true, "C:/game", 0).outcome == Outcome::kSelected, "Windows selection");
  Check(ReadWindowsDialog(false, "", 0).outcome == Outcome::kCancelled, "Windows cancel");
  Check(ReadWindowsDialog(false, "", 0x3003).outcome == Outcome::kFailed, "a Windows dialog error is not a cancel");
}

void TestChain() {
  struct Case {
    const char* what;
    Outcome portal, zenity, kdialog, result;
    int calls;
    const char* backend;
  };
  constexpr Outcome kYes = Outcome::kSelected, kNo = Outcome::kCancelled, kNone = Outcome::kUnavailable;
  const Case cases[] = {
      {"portal success stops the chain", kYes, kYes, kYes, kYes, 1, "portal"},
      {"portal cancel does not open another picker", kNo, kYes, kYes, kNo, 1, "portal"},
      {"portal unavailable falls back to zenity", kNone, kYes, kYes, kYes, 2, "zenity"},
      {"zenity cancel does not open kdialog", kNone, kNo, kYes, kNo, 2, "zenity"},
      {"zenity unavailable falls back to kdialog", kNone, kNone, kYes, kYes, 3, "kdialog"},
      {"a failure falls back", Outcome::kFailed, Outcome::kStartFailed, kYes, kYes, 3, "kdialog"},
      {"an invalid reply falls back", Outcome::kInvalidReply, Outcome::kUnsupported, kYes, kYes, 3, "kdialog"},
      {"no working backend is reported", kNone, kNone, kNone, kNone, 3, ""},
  };
  for (const Case& c : cases) {
    int calls = 0;
    const Report report = RunBackends({Fake("portal", c.portal, c.portal == kYes ? "/p" : "", calls),
                                       Fake("zenity", c.zenity, c.zenity == kYes ? "/z" : "", calls),
                                       Fake("kdialog", c.kdialog, c.kdialog == kYes ? "/k" : "", calls)});
    Check(report.result.outcome == c.result && calls == c.calls && report.backend == c.backend && int(report.attempts.size()) == c.calls,
          c.what);
  }
  int calls = 0;
  CancelFlag cancel{true};
  Check(RunBackends({Fake("zenity", kYes, "/z", calls)}, &cancel).result.outcome == kNo && calls == 0, "a cancelled chain opens nothing");
  Check(RunBackends({}).result.outcome == kNone, "an empty chain is unavailable");

  Report report;
  report.attempts = {{"portal", Outcome::kUnavailable, "no session bus"}, {"zenity", Outcome::kFailed, "no display"}};
  Check(DescribeAttempts(report) == "portal: unavailable (no session bus); zenity: failed (no display)", "the log names each backend and why it failed");
}

#if defined(__linux__)

const Request kFile{"It's a \"title\" $(touch pwned) `x`", {{"Packages", "*.pkg;*.bin"}}, false};

bool Gone(const std::string& pid) {
  std::ifstream stat("/proc/" + pid + "/stat");
  std::string line;
  return !std::getline(stat, line) || line.find(") Z ") != std::string::npos;
}

class Machine {
 public:
  Machine() {
    setenv("PATH", tree.Folder("bin").c_str(), 1);
    for (const char* name : {"DBUS_SESSION_BUS_ADDRESS", "XDG_RUNTIME_DIR", "APPDIR", "LD_LIBRARY_PATH"}) unsetenv(name);
    setup.program_dirs.clear();
    setup.portal_timeout_ms = 500;
  }
  void Install(const std::string& name, const std::string& script, bool executable = true, const std::string& shell = "/bin/sh") {
    const fs::path file = tree.File("bin/" + name, "#!" + shell + "\necho run >>'" + Path(name + ".runs") + "'\n" + script + "\n");
    fs::permissions(file, executable ? fs::perms::owner_all : fs::perms::owner_read | fs::perms::owner_write);
  }
  std::string Path(const std::string& name) const { return (tree.root() / name).string(); }
  std::string Read(const std::string& name) const {
    std::ifstream in(tree.root() / name);
    return {std::istreambuf_iterator<char>(in), {}};
  }
  bool Ran(const std::string& name) const { return !Read(name + ".runs").empty(); }
  Report Run(const Request& request = kFile, const CancelFlag* cancel = nullptr) const {
    return RunBackends(LinuxBackends(request, cancel, setup), cancel);
  }

  TempTree tree;
  LinuxSetup setup;
};

Outcome OutcomeOf(const Report& report, const std::string& backend) {
  for (const Attempt& attempt : report.attempts) {
    if (attempt.backend == backend) return attempt.outcome;
  }
  return Outcome::kSelected;
}

constexpr char kSelects[] = "printf '%s\\n' '/media/USB disk/Pacote \xC3\xA9'";
constexpr char kSelected[] = "/media/USB disk/Pacote \xC3\xA9";

void TestPrograms() {
  {
    Machine m;
    const Report report = m.Run();
    Check(report.result.outcome == Outcome::kUnavailable && report.attempts.size() == 3 && OutcomeOf(report, "portal") == Outcome::kUnavailable,
          "issue 2: a system with no bus, zenity or kdialog reports every backend as unavailable");
  }
  {
    Machine m;
    m.Install("zenity", "for a in \"$@\"; do printf '%s\\n' \"$a\"; done >'" + m.Path("args") + "'\n" + kSelects);
    m.Install("kdialog", kSelects);
    const Report report = m.Run();
    Check(report.backend == "zenity" && report.result.path == kSelected && !m.Ran("kdialog"), "zenity gives a path with spaces and accents");
    Check(m.Read("args") == "--file-selection\n--title=" + kFile.title + "\n--file-filter=Packages | *.pkg *.bin\n--file-filter=All files | *\n",
          "zenity gets its arguments as they are, with no shell in between");
  }
  {
    Machine m;
    m.Install("kdialog", kSelects);
    Check(m.Run().backend == "kdialog", "kdialog runs when zenity is not installed");
    Check(m.Run({"Folder", {}, true}).result.path == kSelected, "kdialog selects folders");
  }
  {
    Machine m;
    m.Install("zenity", "/bin/sleep 0.5; exit 1");
    m.Install("kdialog", kSelects);
    Check(m.Run().result.outcome == Outcome::kCancelled && !m.Ran("kdialog"), "cancelling zenity opens nothing else");
  }
  const struct {
    const char* what;
    const char* script;
    Outcome outcome;
  } broken[] = {
      {"zenity without a display falls back", "echo 'cannot open display: :0' >&2; /bin/sleep 0.5; exit 1", Outcome::kFailed},
      {"zenity that exits at once falls back", "exit 1", Outcome::kFailed},
      {"zenity that crashes falls back", "kill -SEGV $$", Outcome::kFailed},
      {"zenity with a missing library falls back", "echo 'error while loading shared libraries: libx.so' >&2; exit 127", Outcome::kStartFailed},
      {"zenity with an invalid reply falls back", "echo relative", Outcome::kInvalidReply},
  };
  for (const auto& c : broken) {
    Machine m;
    m.Install("zenity", c.script);
    m.Install("kdialog", kSelects);
    const Report report = m.Run();
    Check(OutcomeOf(report, "zenity") == c.outcome && report.backend == "kdialog", c.what);
  }
  {
    Machine m;
    m.Install("zenity", kSelects, false);
    m.Install("kdialog", kSelects, true, "/no/such/interpreter");
    const Report report = m.Run();
    Check(OutcomeOf(report, "zenity") == Outcome::kStartFailed && !m.Ran("zenity"), "a zenity that is not executable could not start");
    Check(OutcomeOf(report, "kdialog") == Outcome::kStartFailed, "a kdialog that cannot be run could not start");
  }
  {
    Machine m;
    setenv("PATH", "relative::", 1);
    m.Install("zenity", kSelects);
    Check(m.Run().result.outcome == Outcome::kUnavailable, "a PATH without the tool finds nothing");
    m.setup.program_dirs = {m.Path("bin")};
    Check(m.Run().backend == "zenity", "the system folders are searched when PATH is limited");
  }
}

void TestAppImageEnvironment() {
  Machine m;
  const std::string app = m.Path("mount");
  m.Install("zenity", "/usr/bin/env >'" + m.Path("environment") + "'\n" + kSelects);
  const fs::path bundled = m.tree.File("mount/usr/bin/zenity", "#!/bin/sh\necho /bundled\n");
  fs::permissions(bundled, fs::perms::owner_all);
  setenv("APPDIR", app.c_str(), 1);
  setenv("LD_LIBRARY_PATH", (app + "/usr/lib").c_str(), 1);
  setenv("PATH", (app + "/usr/bin:" + m.Path("bin")).c_str(), 1);
  Check(m.Run().result.path == kSelected, "a system zenity is used, never one inside the AppImage");
  Check(m.Read("environment").find("LD_LIBRARY_PATH=") == std::string::npos, "zenity does not load the AppImage's libraries");

  const std::vector<std::string> cleaned = SystemEnvironment(
      {"LD_LIBRARY_PATH=/app/usr/lib:/opt/lib", "LD_PRELOAD=/app/x.so", "PATH=/usr/bin:/app/usr/bin", "HOME=/app/home", "PATHS=/app"}, "/app");
  Check(cleaned == std::vector<std::string>{"LD_LIBRARY_PATH=/opt/lib", "PATH=/usr/bin", "HOME=/app/home", "PATHS=/app"},
        "only library and program lists lose the AppImage's folders");
  Check(SystemEnvironment({"PATH=/usr/bin"}, "") == std::vector<std::string>{"PATH=/usr/bin"}, "outside an AppImage nothing changes");
}

void TestStoppingADialog() {
  Machine m;
  m.Install("zenity", "/bin/sleep 60 &\necho $! >'" + m.Path("child") + "'\necho $$ >'" + m.Path("pid") + "'\nwait");
  m.Install("kdialog", kSelects);
  CancelFlag cancel{false};
  Report report;
  std::thread worker([&] { report = m.Run(kFile, &cancel); });
  Check(WaitFor([&] { return m.Read("pid").find('\n') != std::string::npos; }, [] {}), "zenity stays open");
  cancel = true;
  worker.join();
  const auto pid = [&](const char* name) { return m.Read(name).substr(0, m.Read(name).find('\n')); };
  Check(report.result.outcome == Outcome::kCancelled && !m.Ran("kdialog"), "closing an open dialog opens nothing else");
  Check(WaitFor([&] { return Gone(pid("pid")) && Gone(pid("child")); }, [] {}, 3), "no process of a closed dialog is left");
}

void TestPortal() {
#if defined(SSF2T_TEST_PORTAL)
  using fake_portal::Mode;
  static_assert(sizeof(DBusMessageIter) <= 16 * sizeof(void*), "file_dialog_linux.cpp reserves too little for libdbus");
  Machine m;
  m.Install("zenity", "printf '/zenity\\n'");
  char folder[] = "/tmp/ssf2t-bus-XXXXXX";
  if (!mkdtemp(folder)) return Check(false, "a folder for the private bus");
  setenv("PATH", "/usr/bin:/bin", 1);
  {
    const fake_portal::Bus bus(folder);
    setenv("PATH", m.Path("bin").c_str(), 1);
    Check(bus.ready(), "the private bus starts (dbus-daemon, package dbus)");
    setenv("DBUS_SESSION_BUS_ADDRESS", bus.address().c_str(), 1);
    if (bus.ready()) {
      Check(OutcomeOf(m.Run(), "portal") == Outcome::kUnavailable, "a bus without a portal falls back");

      const auto run = [&](const char* what, Mode mode, dbus_uint32_t code, const char* uri, const auto& expected) {
        const fake_portal::Portal portal(bus, mode, code, uri);
        Check(portal.ready(), "the stand-in portal starts");
        Check(expected(m.Run(), portal), what);
      };
      const auto falls_back = [](Outcome outcome) {
        return [outcome](const Report& r, const fake_portal::Portal&) { return OutcomeOf(r, "portal") == outcome && r.backend == "zenity"; };
      };
      run("the portal's answer reaches the connection that asked", Mode::kAnswer, 0, "file:///media/USB%20disk/Pacote%20%C3%A9",
          [](const Report& r, const fake_portal::Portal& p) {
            return r.backend == "portal" && r.result.path == kSelected && p.filters_valid() && !p.directory();
          });
      run("cancelling the portal opens nothing else", Mode::kAnswer, 1, "",
          [](const Report& r, const fake_portal::Portal&) { return r.backend == "portal" && r.result.outcome == Outcome::kCancelled; });
      run("a portal that gives up falls back", Mode::kAnswer, 2, "", falls_back(Outcome::kFailed));
      run("a portal answer that is no file falls back", Mode::kAnswer, 0, "smb://nas/x", falls_back(Outcome::kInvalidReply));
      run("a portal without a file chooser falls back", Mode::kNoFileChooser, 0, "", falls_back(Outcome::kUnsupported));
      run("a portal that never replies falls back", Mode::kSilent, 0, "", falls_back(Outcome::kFailed));
      run("a portal that stops falls back", Mode::kLeaves, 0, "", falls_back(Outcome::kFailed));
      {
        const fake_portal::Portal old(bus, Mode::kAnswer, 0, "file:///a", 2);
        Check(OutcomeOf(m.Run({"Folder", {}, true}), "portal") == Outcome::kUnsupported && !old.opened(), "an old portal is not asked for folders");
      }
      {
        const fake_portal::Portal portal(bus, Mode::kNeverAnswers);
        CancelFlag cancel{false};
        Report report;
        std::thread worker([&] { report = m.Run(kFile, &cancel); });
        Check(WaitFor([&] { return portal.opened(); }, [] {}), "the portal opens its dialog");
        cancel = true;
        worker.join();
        Check(report.result.outcome == Outcome::kCancelled && WaitFor([&] { return portal.caller_left(); }, [] {}),
              "closing the request ends its connection, which closes the portal's dialog");
      }
    }
  }
  Check(OutcomeOf(m.Run(), "portal") == Outcome::kUnavailable, "a bus that is gone falls back");
  std::error_code ec;
  fs::remove_all(folder, ec);
  Check(!ec, "the private bus folder is removed");
#else
  Check(false, "the portal suite needs libdbus-1-dev and dbus (tools/setup-linux-build-env.sh)");
#endif
}

#endif

}  // namespace

int main() {
  return Run("file dialog", {
      {"uris", TestUris},
      {"replies", TestReplies},
      {"chain", TestChain},
#if defined(__linux__)
      {"programs", TestPrograms},
      {"appimage", TestAppImageEnvironment},
      {"stopping", TestStoppingADialog},
      {"portal", TestPortal},
#endif
  });
}
