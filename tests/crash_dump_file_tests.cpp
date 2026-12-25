// Which crash dump belongs to which session log, what makes a dump unusable, and which old dumps are kept. Synthetic files
// only. A mutant build runs one scenario and must fail exactly the checks named for its defect.
// Run: ssf2t_crash_dump_file_tests

#include "crash_dump_file.h"

#include "log_path.h"
#include "synthetic_dump.h"

using namespace dump_test;
using picker_test::Check;
using picker_test::TempTree;

namespace {

bool Is(const fs::path& log, DumpProblem problem) { return FindCrashDump(log).problem == problem; }

void TestNames() {
  Check(CrashDumpName("ssf2t_hd_remix_012.log") == "ssf2t_hd_remix_012.dmp", "a dump is named after its log");
  Check(CrashDumpName("ssf2t_hd_remix_012.log", 2) == "ssf2t_hd_remix_012_2.dmp" &&
            CrashDumpName("ssf2t_hd_remix_012.log", 19) == "ssf2t_hd_remix_012_19.dmp",
        "later dumps of one log are numbered");
  Check(CrashDumpName("ssf2t_hd_remix_012.log", 20).empty() && CrashDumpName("ssf2t_hd_remix_012.log", 0).empty() &&
            CrashDumpName("notes.txt").empty() && CrashDumpName(".log").empty(),
        "nothing else has a dump name");
}

void TestRecords() {
  const std::string one = DumpLine("ssf2t_hd_remix_001.dmp", 4096, kCrash1), two = DumpLine("ssf2t_hd_remix_001_2.dmp", 9000, kCrash2);
  const std::optional<DumpRecord> last = ReadDumpRecord(kGameplay + one + kGameplay + two + kGameplay);
  Check(last && last->name == "ssf2t_hd_remix_001_2.dmp" && last->bytes == 9000 && last->crash == kCrash2, "the last dump of a log is its dump");
  std::string windows = one;
  windows.insert(windows.size() - 1, "\r");
  Check(ReadDumpRecord(windows).has_value(), "Windows line ends are read");
  Check(!ReadDumpRecord(kGameplay + kCrashBlock) && !ReadDumpRecord(""), "a log without a dump line names none");
  const std::string failed = "[2026-12-20 10:05:00.100] [error] [core] [t7] Minidump: not written, the dump writer failed (error 0x00000070)\n";
  Check(!ReadDumpRecord(failed), "a dump that was not written is no record");
  const std::string body = one.substr(one.find("Minidump"));
  std::string lower = one, small = one, huge = one;
  lower.replace(lower.find("A1)"), 2, "a1");
  small.replace(small.find(kCrash1), kCrash1.size(), "A1");
  huge.replace(huge.find("4096"), 4, "4096409640964096");
  for (const std::string& line : {body, "[2026-12-20 10:05:00.100] [info] [app] [t7] " + body, "[2026-12-20 10:05:00.100] [error] [core] [t7] said " + body,
                                  lower, small, huge}) {
    Check(!ReadDumpRecord(line), "only the crash report's own line is a record");
  }
}

void TestOwnDump() {
  TempTree tree;
  const fs::path folder = tree.Folder(fs::path(u8"a\u00e7\u00e3o \u65e5\u672c"));
  const fs::path log = CrashedSession(folder, 12);
  const CrashDump dump = FindCrashDump(log);
  Check(dump.usable(), "a crashed session's dump is found, Unicode folders included");
  Check(dump.file == folder / "ssf2t_hd_remix_012.dmp" && dump.name == "ssf2t_hd_remix_012.dmp" && dump.bytes == 4096 &&
            dump.crash == kCrash1 && dump.log == "ssf2t_hd_remix_012.log",
        "it says which file, how large and of which crash");
  Check(RecheckCrashDump(dump) == DumpProblem::kNone, "an untouched dump passes again");
}

void TestOtherSessions() {
  TempTree tree;
  const fs::path& folder = tree.root();
  const fs::path first = CrashedSession(folder, 1, kCrash1), second = CrashedSession(folder, 2, kCrash2);
  const fs::path quiet = tree.File(LogName(3), kGameplay);
  Write(folder / "ssf2t_hd_remix_003.dmp", DumpBytes(DumpComment(kCrash2, LogName(3))));
  for (const fs::path& file : {first, second, quiet, folder / "ssf2t_hd_remix_001.dmp", folder / "ssf2t_hd_remix_002.dmp"}) Age(file, std::chrono::minutes(5));
  Check(FindCrashDump(first).crash == kCrash1 && FindCrashDump(second).crash == kCrash2, "sessions of one moment keep their own dumps");
  Check(Is(quiet, DumpProblem::kNoCrash), "a dump beside a log that names none is not offered");

  Write(folder / "ssf2t_hd_remix_001.dmp", DumpBytes(DumpComment(kCrash2, LogName(1))));
  Check(Is(first, DumpProblem::kNotThisLog), "a dump of another crash is refused");
  Write(folder / "ssf2t_hd_remix_001.dmp", DumpBytes(DumpComment(kCrash1, LogName(2))));
  Check(Is(first, DumpProblem::kNotThisLog), "a dump of another log is refused");
  Write(folder / "ssf2t_hd_remix_001.dmp", DumpBytes("Another program's dump"));
  Check(Is(first, DumpProblem::kNotThisLog), "a dump of another program is refused");

  Write(quiet, kGameplay + DumpLine("ssf2t_hd_remix_002.dmp", 4096, kCrash2));
  Check(Is(quiet, DumpProblem::kNotThisLog), "a log cannot claim another session's file");
  Write(quiet, kGameplay + DumpLine("../ssf2t_hd_remix_003.dmp", 4096, kCrash2));
  Check(Is(quiet, DumpProblem::kNotThisLog), "a log cannot lead out of its folder");
}

void TestRenamed() {
  TempTree tree;
  CrashedSession(tree.root(), 1);
  fs::rename(tree.root() / LogName(1), tree.root() / LogName(8));
  Check(Is(tree.root() / LogName(8), DumpProblem::kNotThisLog), "a renamed log has no dump");
  const fs::path second = CrashedSession(tree.root(), 2);
  fs::rename(tree.root() / "ssf2t_hd_remix_002.dmp", tree.root() / "ssf2t_hd_remix_005.dmp");
  Check(Is(second, DumpProblem::kMissing), "a renamed dump is gone");
}

// The launcher hands its log to the game it starts, so one log can hold two crashes.
void TestTwoProcesses() {
  TempTree tree;
  const fs::path log = CrashedSession(tree.root(), 4, kCrash1);
  const std::string second = CrashDumpName(LogName(4), 2);
  Write(tree.root() / second, DumpBytes(DumpComment(kCrash2, LogName(4)), 8192));
  Write(log, Read(log) + kGameplay + kCrashBlock + DumpLine(second, 8192, kCrash2));
  const CrashDump dump = FindCrashDump(log);
  Check(dump.usable() && dump.name == second && dump.crash == kCrash2, "the newest crash of a shared log is the one offered");
}

void TestDamaged() {
  TempTree tree;
  const fs::path log = CrashedSession(tree.root(), 1);
  const fs::path file = tree.root() / "ssf2t_hd_remix_001.dmp";
  const std::string whole = Read(file);
  const auto with = [&](const std::string& bytes, size_t named) {
    Write(file, bytes);
    Write(log, kGameplay + kCrashBlock + DumpLine("ssf2t_hd_remix_001.dmp", named, kCrash1));
    return FindCrashDump(log).problem;
  };
  std::string text = whole;
  text.replace(0, 4, "text");
  Check(with(text, text.size()) == DumpProblem::kNotADump, "another format with the extension of a dump is refused");
  Check(with("", 0) == DumpProblem::kNotADump && with(whole.substr(0, 20), 20) == DumpProblem::kNotADump, "an empty file is no dump");
  for (const size_t size : {size_t(40), size_t(500), whole.size() - 1}) {
    Check(with(whole.substr(0, size), size) == DumpProblem::kIncomplete, "a dump cut short is refused, whatever size its log names");
  }
  Check(with(whole, whole.size() + 1) == DumpProblem::kIncomplete, "a dump smaller than the one written is refused");
  Check(with(whole + "x", whole.size()) == DumpProblem::kChanged, "a dump that grew is refused");
  Check(with(whole, whole.size()) == DumpProblem::kNone, "the whole dump is accepted again");
}

void TestTooLarge() {
  TempTree tree;
  Check(FindCrashDump(CrashedSession(tree.root(), 1, kCrash1, kMostDumpBytes)).usable(), "a dump of exactly the limit is accepted");
  Check(Is(CrashedSession(tree.root(), 2, kCrash1, kMostDumpBytes + 1), DumpProblem::kTooLarge), "a dump over the limit is refused");
}

void TestUnreadable() {
  TempTree tree;
  const fs::path log = CrashedSession(tree.root(), 1);
  const fs::path file = tree.root() / "ssf2t_hd_remix_001.dmp";
  picker_test::Remove(file);
  Check(Is(log, DumpProblem::kMissing), "a deleted dump is gone");
  tree.Folder("ssf2t_hd_remix_001.dmp");
  Check(Is(log, DumpProblem::kNotAFile), "a folder with a dump's name is refused");
  picker_test::Remove(file);
  std::error_code ec;
  Write(tree.root() / "elsewhere", DumpBytes(DumpComment(kCrash1, LogName(1))));
  fs::create_symlink(tree.root() / "elsewhere", file, ec);
  if (!ec) Check(Is(log, DumpProblem::kNotAFile), "a link with a dump's name is refused");
  Check(Is(tree.root() / LogName(99), DumpProblem::kNoCrash), "a log that is gone has no dump");
}

void TestRecheck() {
  TempTree tree;
  const CrashDump dump = FindCrashDump(CrashedSession(tree.root(), 1));
  Age(dump.file, std::chrono::minutes(30));
  Check(RecheckCrashDump(dump) == DumpProblem::kChanged, "a dump written again after it was chosen is refused");
  Write(dump.file, DumpBytes(DumpComment(kCrash2, LogName(1))));
  Check(RecheckCrashDump(dump) == DumpProblem::kNotThisLog, "a dump replaced after it was chosen is refused");
  picker_test::Remove(dump.file);
  Check(RecheckCrashDump(dump) == DumpProblem::kMissing, "a dump removed after it was chosen is refused");
}

void TestTidying() {
  TempTree tree;
  for (int session = 995; session < 1008; ++session) CrashedSession(tree.root(), session);
  Write(tree.root() / "ssf2t_hd_remix_1007_2.dmp", "second of one log");
  const auto old = std::chrono::minutes(60);
  for (const char* name : {"ssf2t_hd_remix_1007.dmp.part", "ssf2t_hd_remix_1006.dmp.part"}) Write(tree.root() / name, "cut short");
  Age(tree.root() / "ssf2t_hd_remix_1006.dmp.part", old);
  const std::vector<fs::path> others = {"notes.dmp", "game_001.dmp", "ssf2t_hd_remix_note.dmp", "ssf2t_hd_remix_001_20.dmp", "ssf2t_hd_remix_001.dmp.bak",
                                        "other.part", "sub/ssf2t_hd_remix_001.dmp", "bug_reports.json"};
  for (const fs::path& name : others) Age(tree.File(name), old);
  tree.Folder("ssf2t_hd_remix_002.dmp");

  TidyCrashDumps(tree.root());
  bool newest = fs::exists(tree.root() / "ssf2t_hd_remix_1007_2.dmp"), oldest_gone = true, logs = true, foreign = true;
  for (int session = 999; session < 1008; ++session) newest = newest && fs::exists(tree.root() / CrashDumpName(LogName(session)));
  for (int session = 995; session < 999; ++session) oldest_gone = oldest_gone && !fs::exists(tree.root() / CrashDumpName(LogName(session)));
  for (int session = 995; session < 1008; ++session) logs = logs && fs::exists(tree.root() / LogName(session));
  for (const fs::path& name : others) foreign = foreign && fs::exists(tree.root() / name);
  Check(newest, "the ten newest dumps stay");
  Check(oldest_gone, "older dumps are removed");
  Check(logs, "logs are never removed");
  Check(foreign && fs::is_directory(tree.root() / "ssf2t_hd_remix_002.dmp"), "nothing without this port's own dump name is touched");
  Check(!fs::exists(tree.root() / "ssf2t_hd_remix_1006.dmp.part"), "a dump left unfinished is removed");
  Check(fs::exists(tree.root() / "ssf2t_hd_remix_1007.dmp.part"), "a dump still being written stays");
  const auto before = tree.Snapshot();
  TidyCrashDumps(tree.root());
  TidyCrashDumps(tree.root() / "missing");
  Check(tree.Snapshot() == before, "tidying again changes nothing");
}

void TestNumbering() {
  TempTree tree;
  tree.File("ssf2t_hd_remix_003.log");
  tree.File("ssf2t_hd_remix_007_2.dmp");
  Check(NextLogFile(tree.root(), "ssf2t_hd_remix") == tree.root() / LogName(8), "a new log never takes the number of an old dump");
  tree.File("ssf2t_hd_remix_009.dmp.part");
  Check(NextLogFile(tree.root(), "ssf2t_hd_remix") == tree.root() / LogName(10), "nor of one being written");
  tree.File("ssf2t_hd_remix_050_1.dmp");
  tree.File("other_060.dmp");
  Check(NextLogFile(tree.root(), "ssf2t_hd_remix") == tree.root() / LogName(10), "other names do not count");
}

}  // namespace

int main() {
  return picker_test::Run("crash dump files", {
      {"names", TestNames},
      {"records", TestRecords},
      {"own dump", TestOwnDump},
      {"other sessions", TestOtherSessions},
      {"renamed", TestRenamed},
      {"two processes", TestTwoProcesses},
      {"damaged", TestDamaged},
      {"too large", TestTooLarge},
      {"unreadable", TestUnreadable},
      {"recheck", TestRecheck},
      {"tidying", TestTidying},
      {"numbering", TestNumbering},
  });
}
