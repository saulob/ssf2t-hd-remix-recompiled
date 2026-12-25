// Issue #18: how long the match end fade lasts at any rate of updates and how far one update may move the volume, with an
// injected clock. No game files.
// Run: ssf2t_match_end_fade_timing_tests [--defect=discards-time|one-big-step]

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <set>
#include <string>
#include <vector>

#include "match_end_fade.h"
#include "music_fade.h"
#include "netplay/session.h"

using ssf2t::MusicFade;

namespace {

enum class Defect { kNone, kDiscardsTime, kOneBigStep };
Defect g_defect = Defect::kNone;

constexpr char kDuration[] = "the fade lasts a second and a half of play at any rate of updates and through short stalls";
constexpr char kSteps[] = "no update moves the volume further than the longest step";
constexpr char kSuspension[] = "a game that stopped does not use up the fade";
constexpr char kWait[] = "the fade waits longer than any rollback";

int g_checks = 0;
int g_failures = 0;
std::set<std::string> g_failed;

void Expect(bool ok, const char* what, const std::string& where) {
  ++g_checks;
  if (ok) return;
  ++g_failures;
  g_failed.insert(what);
  std::printf("  %s %s (%s)\n", g_defect == Defect::kNone ? "FAIL" : "caught", what, where.c_str());
}

void Update(MusicFade& fade, double seconds) {
  if (g_defect == Defect::kDiscardsTime) return fade.Advance(std::min(seconds, 0.05));
  if (g_defect == Defect::kOneBigStep) {
    for (; seconds > MusicFade::kLongestStep; seconds -= MusicFade::kLongestStep) fade.Advance(MusicFade::kLongestStep);
  }
  fade.Advance(seconds);
}

struct Result {
  double time = 0, first = 0, last = 0, step = 0, moved_after_longest = 0;
  bool finished = false, monotonic = true;
};

// `next` gives the seconds to each update in turn.
Result Play(const std::function<double(int)>& next) {
  Result result;
  MusicFade fade;
  fade.Start();
  result.first = fade.gain();
  double longest = 0;
  for (int i = 0; i < 100000 && !fade.finished(); ++i) {
    const double seconds = next(i), before = fade.gain(), elapsed = fade.elapsed();
    result.time += seconds;
    Update(fade, seconds);
    result.step = std::max(result.step, before - fade.gain());
    result.monotonic &= fade.gain() <= before;
    if (seconds > longest) longest = seconds, result.moved_after_longest = fade.elapsed() - elapsed;
  }
  result.last = fade.gain();
  result.finished = fade.finished();
  return result;
}

// The volume one step of the longest kind takes away at most, at the start of the fade.
double LongestGainStep() {
  const double left = 1.0 - MusicFade::kLongestStep / MusicFade::kSeconds;
  return 1.0 - left * left;
}

void Check(const std::string& name, const Result& result, double wanted, double granularity, const char* check) {
  std::printf("  %-28s %.3f s, %+.3f, largest step %.3f\n", name.c_str(), result.time, result.time - wanted, result.step);
  Expect(result.finished && result.first == 1.0 && result.last == 0.0 && result.monotonic, check, name);
  Expect(result.time >= wanted - 0.1 && result.time <= wanted + granularity, check, name + ", " + std::to_string(result.time));
  Expect(result.step <= LongestGainStep() + 1e-9, kSteps, name + ", " + std::to_string(result.step));
}

void Run() {
  std::printf("rates of updates\n");
  for (const int hz : {240, 144, 120, 60, 30, 20, 15, 10}) {
    const double period = 1.0 / hz;
    Check(std::to_string(hz) + " Hz", Play([period](int) { return period; }), MusicFade::kSeconds, period + 1e-6, kDuration);
  }

  constexpr double kFrame = 1.0 / 60.0;
  std::printf("stalls in the middle of a fade\n");
  for (const int milliseconds : {100, 250, 500}) {
    const double stall = milliseconds / 1000.0;
    Check(std::to_string(milliseconds) + " ms stall", Play([stall](int i) { return i == 30 ? kFrame + stall : kFrame; }),
          MusicFade::kSeconds, 2 * kFrame, kDuration);
  }

  std::printf("uneven updates\n");
  for (const int group : {6, 12}) {
    const double span = group * kFrame;
    Check("groups of " + std::to_string(group), Play([group, span](int i) { return i % group == 0 ? span : 0.0; }),
          MusicFade::kSeconds, span + 1e-6, kDuration);
  }
  uint32_t random = 7;
  Check("irregular", Play([&random](int) {
          random = random * 1103515245u + 12345u;
          return 0.002 + double((random >> 16) % 88) / 1000.0;
        }),
        MusicFade::kSeconds, 0.09, kDuration);

  std::printf("a game that stopped\n");
  for (const double gap : {1.0, 5.0}) {
    const Result result = Play([gap](int i) { return i == 30 ? kFrame + gap : kFrame; });
    const std::string name = std::to_string(int(gap)) + " s without updates";
    Check(name, result, MusicFade::kSeconds + gap, 2 * kFrame, kSuspension);
    Expect(result.moved_after_longest <= MusicFade::kShortestLimit + 1e-9, kSuspension,
           name + ", moved " + std::to_string(result.moved_after_longest));
  }
}

void CheckWait() {
  const uint32_t limit = ssf2t::netplay::kMaxRollback;
  Expect(ssf2t::netplay::RollbackConfig{}.max_rollback == limit && ssf2t::netplay::SessionConfig{}.max_rollback == limit &&
             ssf2t::kFinalResultFrames == int(limit) + 1,
         kWait, "the defaults of the core, the session and the fade");
}

}  // namespace

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  const std::string option = argc > 1 ? argv[1] : "";
  std::set<std::string> caught;
  if (option == "--defect=discards-time") caught = {kDuration, kSuspension};  // 50 ms still pass after a stop
  if (option == "--defect=one-big-step") caught = {kSteps, kSuspension};
  if (argc > 2 || (argc == 2 && caught.empty())) {
    std::printf("usage: %s [--defect=discards-time|one-big-step]\n", argv[0]);
    return 2;
  }

  CheckWait();
  Run();
  if (caught.empty()) {
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
  }
  if (g_failures != 0) {
    std::printf("setup failed: the checks fail without the defect, so it proves nothing\n");
    return 1;
  }
  g_defect = option == "--defect=discards-time" ? Defect::kDiscardsTime : Defect::kOneBigStep;
  std::printf("with the defect\n");
  g_failed.clear();
  Run();
  const bool exact = g_failed == caught;
  std::printf("%s\n", exact ? "the defect is detected, and only it" : "the failures are not the ones of this defect");
  return exact ? 0 : 1;
}
