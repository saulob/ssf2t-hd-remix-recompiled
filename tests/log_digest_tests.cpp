// The digest that takes the place of thousands of equal log lines, on the runtime's real logger: every line counts, an
// unexpected one is printed and fails, and neither the memory nor the text grows with the number of lines.
// Run: ssf2t_log_digest_tests [--defect=<name in kDefects>]

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "log_digest.h"
#include "native_checks.h"
#include "process_resources.h"
#include "title_runtime_support.h"

namespace {

using rex::log::Level;
using ssf2t::test::Expect;
using ssf2t::test::LogDigest;

constexpr const char* kEveryLine = "every line counts, with its first and its last text";
constexpr const char* kWarnings = "an unexpected warning is printed and counted";
constexpr const char* kErrors = "an unexpected error is printed and counted, wherever it is";
constexpr const char* kContext = "an unexpected line keeps its text and its place";
constexpr const char* kDeclared = "a declared warning counts and is no failure";
constexpr const char* kSummary = "the summary has the totals of the run";
constexpr const char* kLimit = "the text and the memory stay below their limits";

enum class Defect { kNone, kWarningsHidden, kErrorsHidden, kCountWrong, kContextLost, kSummaryMissing, kUnbounded };

const ssf2t::test::DefectCase<Defect> kDefects[] = {
    {Defect::kWarningsHidden, "unexpected-warning-hidden", {kWarnings}, {kErrors}, {kLimit}, "its lines are gone from the count"},
    {Defect::kErrorsHidden, "unexpected-error-hidden", {kErrors}, {kWarnings}, {kContext}, "the line is not there"},
    {Defect::kCountWrong, "warning-count-incorrect", {kDeclared, kEveryLine}, {kLimit}, {kErrors, kWarnings, kContext, kSummary},
     "every total has one line too many"},
    {Defect::kContextLost, "diagnostic-context-lost", {kContext}, {kEveryLine, kDeclared}, {kErrors}, "its text names the error"},
    {Defect::kSummaryMissing, "summary-missing", {kSummary}, {kWarnings, kErrors}, {kEveryLine}, "the texts are in the summary"},
    {Defect::kUnbounded, "log-buffer-unbounded", {kLimit}, {kEveryLine, kErrors, kDeclared}},
};
Defect g_defect = Defect::kNone;

constexpr LogDigest::Limits kLimits;
constexpr const char* kKnownWarning = "no data folder";

// Listens to the logger as a suite does. A defect changes what reaches the digest or what it may keep.
class Listener final : public rex::log::ILogSink {
 public:
  Listener() : digest_(Limits(), [this](const std::string& line) { printed_ += line, ++lines_; }) {
    digest_.Declare(Level::kWarn, kKnownWarning);
    guard_.emplace(REX_LOGGER().AddSink(*this));
  }

  void Write(const rex::log::Message& message) override {
    if (message.category != "core") return;  // a controller may connect meanwhile
    const bool known = message.text.find(kKnownWarning) != std::string_view::npos;
    if (g_defect == Defect::kWarningsHidden && message.level == Level::kWarn && !known) return;
    if (g_defect == Defect::kErrorsHidden && message.level >= Level::kError) return;
    if (g_defect == Defect::kContextLost && message.level >= Level::kError) {
      rex::log::Message bare = message;
      bare.text = "failed";
      return digest_.Write(bare);
    }
    if (g_defect == Defect::kCountWrong && digest_.Total() == 0) digest_.Write(message);
    digest_.Write(message);
  }
  void Flush() override {}

  void Stop() { guard_.reset(); }
  const LogDigest& digest() const { return digest_; }
  const std::string& printed() const { return printed_; }
  size_t lines() const { return lines_; }
  std::string Summary() const { return g_defect == Defect::kSummaryMissing ? "" : digest_.Summary(); }

 private:
  static LogDigest::Limits Limits() {
    return g_defect == Defect::kUnbounded ? LogDigest::Limits{SIZE_MAX, SIZE_MAX, SIZE_MAX} : kLimits;
  }

  std::string printed_;
  size_t lines_ = 0;
  LogDigest digest_;
  std::optional<rex::ScopeGuard> guard_;
};

bool Has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

std::string Letters(int number) {
  std::string word;
  for (int i = 0; i < 4; ++i, number /= 20) word += char('g' + number % 20);
  return word;
}

// Every kind at its longest, twice in the summary, and the lines printed at once.
constexpr size_t kMostText = kLimits.kinds * 2 * (kLimits.text + 40) + kLimits.printed * (kLimits.text + 80) + 200;
constexpr size_t kMostStored = kLimits.kinds * 4 * (kLimits.text + 256);

void ExpectBounded(const Listener& log, const std::string& where) {
  Expect(log.printed().size() + log.Summary().size() <= kMostText, kLimit, where + ", text");
  Expect(log.digest().StoredBytes() <= kMostStored, kLimit, where + ", memory");
}

void CheckEqualLines() {
  for (const int count : {1, 10, 100, 1000, 100000}) {
    Listener log;
    for (int i = 1; i <= count; ++i) REXLOG_INFO("runtime {} initialized at {:#x}", i, 0x1000 + i);
    log.Stop();
    const std::string where = std::to_string(count) + " equal lines";
    const std::string last = "runtime " + std::to_string(count) + " initialized";
    Expect(log.digest().Total() == uint64_t(count), kEveryLine, where);
    Expect(Has(log.Summary(), "runtime 1 initialized") && Has(log.Summary(), last), kEveryLine, where + ", texts");
    Expect(log.lines() == 0 && log.digest().Unexpected() == 0, kDeclared, where);
    ExpectBounded(log, where);
  }
}

void CheckDifferentLines() {
  Listener log;
  constexpr int kLines = 4000;
  for (int i = 0; i < kLines; ++i) REXLOG_INFO("{} {}", Letters(i), std::string(1000, 'x'));
  log.Stop();
  Expect(log.digest().Total() == kLines, kEveryLine, "different lines");
  ExpectBounded(log, "different lines");
}

void CheckDeclaredWarnings() {
  for (const int count : {1, 1000, 40000}) {
    Listener log;
    for (int i = 0; i < count; ++i) REXLOG_WARN("run {}: {}", i, kKnownWarning);
    log.Stop();
    const std::string where = std::to_string(count) + " declared warnings";
    Expect(log.digest().Seen(kKnownWarning) == uint64_t(count) && log.digest().Unexpected() == 0, kDeclared, where);
    ExpectBounded(log, where);
  }
}

void CheckUnexpected() {
  constexpr int kLines = 1000;
  for (const int place : {1, kLines / 2, kLines}) {
    Listener log;
    for (int i = 1; i <= kLines; ++i) {
      if (i == place) {
        REXLOG_ERROR("save {} could not be written", place);
      } else if (i % 3 == 0) {
        REXLOG_WARN("run {}: {}", i, kKnownWarning);
      } else {
        REXLOG_INFO("run {}", i);
      }
    }
    log.Stop();
    const std::string where = "an error in line " + std::to_string(place);
    Expect(log.digest().Unexpected() == 1 && log.lines() == 1, kErrors, where);
    Expect(log.digest().FirstUnexpected() == uint64_t(place) &&
               Has(log.printed(), "save " + std::to_string(place) + " could not be written"), kContext, where);
    Expect(Has(log.Summary(), "1000 lines, 1 unexpected") || g_defect == Defect::kErrorsHidden, kSummary, where);
  }
  Listener log;
  for (int i = 0; i < kLines; ++i) REXLOG_WARN("the device {} does not answer", i);
  log.Stop();
  Expect(log.digest().Unexpected() == kLines && log.lines() >= 1, kWarnings, "the same warning many times");
  Expect(log.lines() <= kLimits.printed, kLimit, "the same warning many times, lines");
  ExpectBounded(log, "the same warning many times");
}

void CheckThreads() {
  constexpr int kThreads = 8, kLines = 5000;
  Listener log;
  std::vector<std::thread> threads;
  for (int t = 0; t < kThreads; ++t) {
    threads.emplace_back([] {
      for (int i = 0; i < kLines; ++i) {
        if (i % 2) REXLOG_INFO("thread line {}", i); else REXLOG_WARN("thread {}: {}", i, kKnownWarning);
      }
    });
  }
  for (std::thread& thread : threads) thread.join();
  log.Stop();
  Expect(log.digest().Total() == uint64_t(kThreads) * kLines, kEveryLine, "eight threads");
  Expect(log.digest().Seen(kKnownWarning) == uint64_t(kThreads) * kLines / 2, kDeclared, "eight threads");
  ExpectBounded(log, "eight threads");
}

// The listener leaves while a thread still writes.
void CheckEarlyEnd() {
  for (int round = 0; round < 20; ++round) {
    std::atomic<bool> stop{false};
    std::atomic<uint64_t> written{0};
    Listener log;
    std::thread writer([&] {
      while (!stop) {
        REXLOG_INFO("early {}", written.load());
        ++written;
      }
    });
    while (written < 50) std::this_thread::yield();
    log.Stop();
    const uint64_t total = log.digest().Total();
    const uint64_t before = written;
    while (written < before + 50) std::this_thread::yield();
    Expect(log.digest().Total() == total && total >= 50, kEveryLine, "an early end");
    Expect(Has(log.Summary(), std::to_string(total) + " lines"), kSummary, "an early end");
    stop = true;
    writer.join();
  }
}

void CheckMemory() {
  const auto before = ssf2t::test::MeasureProcess();
  Listener log;
  constexpr int kLines = 200000;
  for (int i = 0; i < kLines; ++i) REXLOG_INFO("mapped {} for {}", i, Letters(i % 500));
  log.Stop();
  const auto after = ssf2t::test::MeasureProcess();
  Expect(after.bytes - before.bytes < (32 << 20), kLimit, "the process after 200000 lines");
  ExpectBounded(log, "200000 lines");
}

void RunChecks() {
  CheckEqualLines();
  CheckDifferentLines();
  CheckDeclaredWarnings();
  CheckUnexpected();
  CheckThreads();
  CheckEarlyEnd();
  CheckMemory();
}

}  // namespace

int main(int argc, char** argv) {
  ssf2t::test::NoCrashDialogs();
  ssf2t::test::FailIfStuck(std::chrono::seconds(120));
  const ssf2t::test::DefectCase<Defect>* known = nullptr;
  for (const auto& defect : kDefects) {
    if (argc > 1 && std::string(argv[1]) == std::string("--defect=") + defect.name) known = &defect;
  }
  if (argc > 1 && !known) return ssf2t::test::SetupFailed("no such defect");
  ssf2t::test::HeadlessApp app("ssf2t_log_digest_tests");
  if (!app.Start({"--log.console=false"})) return ssf2t::test::SetupFailed("the runtime did not start");
  RunChecks();
  const int baseline = ssf2t::test::g_failures;
  if (known && baseline == 0) {
    g_defect = known->defect;
    ssf2t::test::g_defective = true;
    RunChecks();
  }
  app.Shutdown();
  std::printf("log digest: %d checks, %d failures\n", ssf2t::test::g_checks, ssf2t::test::g_failures);
  return ssf2t::test::Verdict(known, baseline);
}
