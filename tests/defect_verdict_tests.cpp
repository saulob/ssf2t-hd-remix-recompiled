// The verdict of the counterproofs that compare a walk without a defect with one that has it: only the exact set of
// expected failures of two whole walks is a detection. The child processes are this program itself.

#include "defect_verdict.h"

#include <cstdlib>
#include <functional>
#include <string>

#include "native_checks.h"

namespace fs = std::filesystem;
using namespace ssf2t::test;

namespace {

using State = ChildResult::State;
constexpr char kCaught[] = "the check that sees the defect";
constexpr char kAlso[] = "the check its consequence breaks";
constexpr char kOther[] = "a check the defect does not touch";

struct Walks {
  WalkEvidence healthy{{State::kExited, 0}, true, 40, 0, {}, 0};
  WalkEvidence defective{{State::kExited, 0}, true, 40, 3, {kCaught, kAlso}, 12};
  std::set<std::string> caught = {kCaught, kAlso};
};

void Rejects(const char* what, const std::function<void(Walks&)>& spoil, const std::string& reason) {
  Walks walks;
  spoil(walks);
  const std::string rejected = RejectDefect(walks.healthy, walks.defective, walks.caught);
  Expect(!rejected.empty() && rejected.find(reason) != std::string::npos, what, "\"" + rejected + "\"");
}

void CheckVerdict() {
  const Walks good;
  Expect(RejectDefect(good.healthy, good.defective, good.caught).empty(), "the exact failures of a whole walk are a detection",
         RejectDefect(good.healthy, good.defective, good.caught));
  Rejects("the expected failure and another one", [](Walks& w) { w.defective.failed.insert(kOther); }, "another check failed");
  Rejects("one of two expected failures", [](Walks& w) { w.defective.failed.erase(kAlso); }, "not caught");
  Rejects("only a failure nobody expects", [](Walks& w) { w.defective.failed = {kOther}; }, "not caught");
  Rejects("a defect that goes unnoticed", [](Walks& w) { w.defective.failed.clear(), w.defective.failures = 0; }, "not caught");
  Rejects("a defect that was not applied", [](Walks& w) { w.defective.defect_reached = 0; }, "never ran");
  Rejects("a defect that was on in both walks", [](Walks& w) { w.healthy.defect_reached = 1; }, "was on");
  Rejects("a crash before the defect", [](Walks& w) { w.defective = {{State::kCrashed, -1}, false, 0, 0, {}, 0}; }, "did not end cleanly");
  Rejects("a crash after the expected failures", [](Walks& w) { w.defective.result = {State::kCrashed, -1}; }, "did not end cleanly");
  Rejects("a hang", [](Walks& w) { w.defective.result = {State::kHung, -1}; }, "HANG");
  Rejects("a process that never started", [](Walks& w) { w.defective.result = {}; }, "NOT STARTED");
  Rejects("an exit code nobody expects", [](Walks& w) { w.defective.result.code = 3; }, "exit code 3");
  Rejects("a result that is cut off", [](Walks& w) { w.defective.ended = false; }, "cut off");
  Rejects("a walk that ends early", [](Walks& w) { w.defective.checks = 7; }, "7 checks");
  Rejects("a walk with more checks", [](Walks& w) { w.defective.checks = 41; }, "41 checks");
  Rejects("failures that do not add up", [](Walks& w) { w.defective.failures = 1; }, "add up");
  Rejects("a healthy walk with a failure", [](Walks& w) { w.healthy.failures = 1; }, "fail without");
  Rejects("a healthy walk that crashed", [](Walks& w) { w.healthy.result = {State::kCrashed, -1}; }, "did not end cleanly");
  Rejects("a healthy walk that hung", [](Walks& w) { w.healthy.result = {State::kHung, -1}; }, "HANG");
  Rejects("a healthy walk that never started", [](Walks& w) { w.healthy = {}; }, "NOT STARTED");
  Rejects("a healthy walk that checked nothing", [](Walks& w) { w.healthy.checks = w.defective.checks = 0; }, "nothing was checked");
  Rejects("a counterproof that expects nothing", [](Walks& w) { w.caught.clear(), w.defective.failed.clear(); }, "expects no failure");
}

// What a real process leaves behind, down to the way it dies.
int ChildEnds(const std::string& how) {
  if (how == "clean") LeaveEvidence(40, 0, 0);
  if (how == "code") return LeaveEvidence(40, 0, 0), 3;
  if (how == "crash") {
    LeaveEvidence(40, 0, 0);
#if defined(_WIN32)
    TerminateProcess(GetCurrentProcess(), 0xC0000005);
#else
    raise(SIGSEGV);
#endif
  }
#if !defined(_WIN32)
  if (how == "abort") LeaveEvidence(40, 0, 0), raise(SIGABRT);
#endif
  if (how == "hang") std::this_thread::sleep_for(std::chrono::seconds(60));
  if (how == "cut") std::ofstream(std::getenv(kEvidenceVariable)) << "40 0";
  if (how == "blank") std::ofstream(std::getenv(kEvidenceVariable), std::ios::trunc).flush();
  return 0;
}

void CheckProcesses(const char* self) {
  struct End {
    const char* how;
    const char* reason;  // empty: accepted
  };
  const End kEnds[] = {{"clean", ""},           {"code", "exit code 3"}, {"crash", "CRASH"}, {"hang", "HANG"},
                       {"silent", "cut off"}, {"cut", "cut off"},     {"blank", "cut off"},
#if !defined(_WIN32)
                       {"abort", "CRASH"}
#endif
  };
  const Walks good;
  for (const End& end : kEnds) {
    const fs::path file = fs::temp_directory_path() / ("ssf2t-walk-" + RunTag() + "-" + end.how);
    const auto limit = std::string(end.how) == "hang" ? std::chrono::seconds(1) : std::chrono::seconds(20);
    const WalkEvidence healthy = HealthyWalk(self, std::string("child:") + end.how, file, limit);
    const std::string rejected = RejectDefect(healthy, good.defective, good.caught);
    const bool ok = *end.reason ? rejected.find(end.reason) != std::string::npos : rejected.empty();
    Expect(ok, std::string("a real process: ") + end.how, "\"" + rejected + "\"");
  }
  const WalkEvidence absent = HealthyWalk("ssf2t-no-such-program", "child:clean", fs::temp_directory_path() / ("ssf2t-walk-" + RunTag()),
                                          std::chrono::seconds(5));
  Expect(!RejectDefect(absent, good.defective, good.caught).empty(), "a program that is not there", absent.result.Describe());
}

}  // namespace

int main(int argc, char** argv) {
  NoCrashDialogs();
  const std::string mode = argc > 1 ? argv[1] : "";
  if (mode.starts_with("child:")) return ChildEnds(mode.substr(6));
  FailIfStuck(std::chrono::seconds(100));
  CheckVerdict();
  CheckProcesses(argv[0]);
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
