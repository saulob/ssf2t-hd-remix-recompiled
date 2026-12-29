// The verdict of the rollback counterproof, fed with results that no healthy machine produces on demand.
#include <cstdio>
#include <functional>
#include <string>

#include "rollback_verdict.h"

namespace {

using ssf2t::test::ChildResult;
using ssf2t::test::RejectRollbackEvidence;
using ssf2t::test::RollbackEvidence;

int g_checks = 0, g_failures = 0;

RollbackEvidence Healthy() {
  return {{ChildResult::State::kExited, 0}, true, 22596, 22596, 3766, 0, 0, {}};
}

RollbackEvidence Defective() {
  return {{ChildResult::State::kExited, 0}, true, 22596, 22596, 3766, 12, 9,
          {ssf2t::test::kMovesRestored, ssf2t::test::kPortRestored}};
}

void Check(const char* what, const RollbackEvidence& evidence, bool defect, const std::string& rejected_for) {
  ++g_checks;
  const std::string reason = RejectRollbackEvidence(evidence, defect);
  const bool ok = rejected_for.empty() ? reason.empty() : reason.find(rejected_for) != std::string::npos;
  if (ok) return;
  ++g_failures;
  std::printf("FAIL %s: \"%s\"\n", what, reason.c_str());
}

void Rejects(const char* what, const std::function<void(RollbackEvidence&)>& spoil, const std::string& reason,
             bool defect = true) {
  RollbackEvidence evidence = defect ? Defective() : Healthy();
  spoil(evidence);
  Check(what, evidence, defect, reason);
}

}  // namespace

int main() {
  Check("a healthy session", Healthy(), false, "");
  Check("a defect seen on both fighters", Defective(), true, "");

  const auto crashed = [](RollbackEvidence& e) { e.result = {ChildResult::State::kCrashed, -1}; };
  Rejects("a crash before anything diverged", [&](RollbackEvidence& e) {
    crashed(e), e.ended = false, e.frames = 0, e.evil_moves_lost = e.violent_moves_lost = 0, e.failed.clear();
  }, "did not exit");
  Rejects("a crash after the divergence", [&](RollbackEvidence& e) { crashed(e), e.ended = false, e.frames = 46; }, "did not exit");
  Rejects("an abort that exits with a code", [](RollbackEvidence& e) { e.result.code = 3; }, "did not exit");
  Rejects("a timeout", [](RollbackEvidence& e) { e.result = {ChildResult::State::kHung, -1}; }, "did not exit");
  Rejects("a session that never started", [](RollbackEvidence& e) { e.result = {}; }, "did not exit");
  Rejects("a preparation left half done", [](RollbackEvidence& e) {
    e.frames = 0, e.loads = 0, e.failed = {"the scenario is set up"};
  }, "frames");
  Rejects("a truncated result", [](RollbackEvidence& e) { e.ended = false; }, "cut off");
  Rejects("an unexpected early end", [](RollbackEvidence& e) { e.frames = 12; }, "frames");
  Rejects("no reference", [](RollbackEvidence& e) { e.expected_frames = e.frames = 0; }, "played nothing");
  Rejects("another divergence", [](RollbackEvidence& e) {
    e.failed.push_back("the rounds end with a KO");
  }, "another check");
  Rejects("a mutation that was not applied", [](RollbackEvidence& e) {
    e.evil_moves_lost = e.violent_moves_lost = 0, e.failed.clear();
  }, "Evil Ryu");
  Rejects("only Evil Ryu seen", [](RollbackEvidence& e) { e.violent_moves_lost = 0; }, "Violent Ken");
  Rejects("lost moves without their check", [](RollbackEvidence& e) { e.failed = {ssf2t::test::kPortRestored}; }, "not reported");
  Rejects("a rollback that never ran", [](RollbackEvidence& e) { e.loads = 0; }, "taken back");
  Rejects("a healthy session with a failure", [](RollbackEvidence& e) {
    e.failed = {ssf2t::test::kMovesRestored};
  }, "another check", false);
  Rejects("a healthy session that lost a move", [](RollbackEvidence& e) { e.violent_moves_lost = 1; }, "without the defect", false);
  Rejects("a healthy session that crashed", crashed, "did not exit", false);

  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
