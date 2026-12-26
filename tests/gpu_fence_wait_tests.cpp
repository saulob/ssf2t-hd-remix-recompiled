// The Direct3D GPU waits: the sites and word arithmetic, the wait's state, and the host block. The generated code of
// each image is read to prove the sites, because a wrong return address would quietly bring the spin back. The
// runtime's fence writes and wakes are compiled from the patched command processor; see CMakeLists.txt.
// Run: ssf2t_gpu_fence_wait_tests

#include <array>
#include <atomic>
#include <chrono>
#include <climits>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <memory>
#include <span>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <rex/assert.h>
#include <rex/guest.h>
#include <rex/memory/stream.h>
#include <rex/platform/perf.h>
#include <rex/platform/sync.h>
#include <rex/platform/thread.h>
#include <rex/xenos/packet.h>
#include <rex/xenos/register.h>

#include "gpu_fence_wait.h"
#include "sdk_component.h"

#include "gpu/xenos/guest_endian.h"
#include "gpu/xenos/guest_wake.cpp"
#include "xenos/physical_memory.h"

#undef REX_PERF_INC
#define REX_PERF_INC(name)
#undef REX_PROFILE_SCOPE
#define REX_PROFILE_SCOPE(name)

namespace {

constexpr uint32_t kOldWord = 0x11111111;

uint32_t LoadRaw(const void* word) {
  return __atomic_load_n(static_cast<const uint32_t*>(word), __ATOMIC_ACQUIRE);
}

// Guest physical memory as the runtime's interface reads and writes it, big endian.
class TestMemory final : public rex::IPhysicalMemory {
 public:
  void Reset() { words_.fill(kOldWord); }
  uint32_t* Word(uint32_t address) { return &words_[address / sizeof(uint32_t)]; }

  rex::Result<void> CopyFromPhysical(uint32_t, std::span<std::byte>) override { return Unused<void>(); }
  rex::Result<void> CopyToPhysical(uint32_t, std::span<const std::byte>) override { return Unused<void>(); }
  rex::Result<std::span<std::byte>> GetWritablePhysicalSpan(rex::PhysicalRange) override {
    return Unused<std::span<std::byte>>();
  }
  rex::Result<std::span<const std::byte>> GetReadOnlyPhysicalSpan(rex::PhysicalRange range) override {
    if (!Holds(range.address, range.length)) return Unused<std::span<const std::byte>>();
    return std::as_bytes(std::span(words_)).subspan(range.address, range.length);
  }
  rex::Result<void> StoreRelease32(uint32_t address, uint32_t value) override {
    if (!Holds(address, sizeof(value))) return Unused<void>();
    __atomic_store_n(Word(address), rex::byte_swap(value), __ATOMIC_RELEASE);
    return {};
  }
  rex::Result<uint32_t> LoadAcquire32(uint32_t address) override {
    if (!Holds(address, sizeof(uint32_t))) return Unused<uint32_t>();
    return rex::byte_swap(LoadRaw(Word(address)));
  }

 private:
  template <typename T>
  static rex::Result<T> Unused() {
    return rex::Err<T>(rex::ErrorCategory::kMemory, "outside the test memory");
  }
  bool Holds(uint32_t address, uint32_t length) const { return uint64_t(address) + length <= sizeof(words_); }

  std::array<uint32_t, 256> words_{};
};

TestMemory g_memory;

}  // namespace

namespace rex::gpu::shipped {
#define SSF2T_FENCE_CODE "gpu_fence_packets_shipped.inc"
#include "gpu_fence_probe.inc"
#undef SSF2T_FENCE_CODE
}  // namespace rex::gpu::shipped

#if defined(SSF2T_MUTANT)
namespace rex::gpu::mutant {
#define SSF2T_FENCE_CODE "gpu_fence_packets.inc"
#include "gpu_fence_probe.inc"
#undef SSF2T_FENCE_CODE
}  // namespace rex::gpu::mutant
constexpr bool kCounterproof = true;
#else
constexpr bool kCounterproof = false;
#endif

namespace {

using namespace ssf2t;
using Clock = std::chrono::steady_clock;

int g_failures = 0;
int g_checks = 0;

#define CHECK(cond)                                                 \
  do {                                                              \
    ++g_checks;                                                     \
    if (!(cond)) {                                                  \
      ++g_failures;                                                 \
      std::printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
    }                                                               \
  } while (0)

std::string ReadFile(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  std::ostringstream text;
  text << in.rdbuf();
  return text.str();
}

std::string ReadSource(const char* relative) {
  return ReadFile(std::filesystem::path(SSF2T_SOURCE_DIR) / relative);
}

bool Has(const std::string& text, const std::string& needle) { return text.find(needle) != std::string::npos; }

double SecondsSince(Clock::time_point start) { return std::chrono::duration<double>(Clock::now() - start).count(); }

void WakeWord(uint32_t* word) {
#if defined(_WIN32)
  WakeByAddressAll(word);
#else
  syscall(SYS_futex, word, FUTEX_WAKE_PRIVATE, INT_MAX, nullptr, nullptr, 0);
#endif
}

double ProcessCpuSeconds() {
#if defined(_WIN32)
  FILETIME created, exited, kernel, user;
  GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user);
  const auto seconds = [](const FILETIME& t) {
    return (uint64_t(t.dwHighDateTime) << 32 | t.dwLowDateTime) / 1e7;
  };
  return seconds(kernel) + seconds(user);
#else
  timespec now{};
  clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &now);
  return double(now.tv_sec) + double(now.tv_nsec) / 1e9;
#endif
}

void TestSites() {
  for (size_t i = 0; i < kGpuWaitSiteCount; ++i) {
    CHECK(TitleUpdate023GpuFence::kSites[i].poll_return - Base013GpuFence::kSites[i].poll_return == 0x760);
    CHECK(TitleUpdate023GpuFence::kSites[i].word_offset == Base013GpuFence::kSites[i].word_offset);
  }
  CHECK(Base013GpuFence::kSites[0].word_offset == 0);
  CHECK(Base013GpuFence::kSites[1].word_offset == 60);
  CHECK(Base013GpuFence::kSites[2].word_offset == 4);
}

// Each site's poll call and the word its caller checks next, in the generated code of one image.
void CheckImage(const char* variant, const char* poll, const GpuWaitSites& sites) {
  std::string code;
  for (const auto& entry : std::filesystem::directory_iterator(std::filesystem::path(SSF2T_SOURCE_DIR) / "generated" / variant)) {
    if (entry.path().extension() == ".cpp") {
      code += ReadFile(entry.path());
    }
  }
  CHECK(!code.empty());
  for (const GpuWaitSite& site : sites) {
    char label[32];
    std::snprintf(label, sizeof(label), "ctx.lr = 0x%08X;", site.poll_return);
    const size_t at = code.find(label);
    CHECK(at != std::string::npos);
    if (at == std::string::npos) {
      continue;
    }
    CHECK(Has(code.substr(at - 64, 64), std::string("// bl ") + poll));
    const std::string after = code.substr(at, 800);
    CHECK(Has(after, "," + std::to_string(kGpuWritebackBlockOffset) + "(r"));
    CHECK(Has(after, "// lwz r11," + std::to_string(site.word_offset) + "(r11)"));
  }
}

void TestGeneratedCode() {
  CheckImage("base", "0x839a14b8", Base013GpuFence::kSites);
  CheckImage("tu", "0x839a1c10", TitleUpdate023GpuFence::kSites);
}

void TestHardwareAddress() {
  CHECK(GpuHardwareAddress(0xA0123000) == 0x00123000);
  CHECK(GpuHardwareAddress(0xC0123000) == 0x00123000);
  CHECK(GpuHardwareAddress(0xE0123000) == 0x00124000);
  CHECK(GpuHardwareAddress(0xE0123004) == 0x00124004);
  CHECK(GpuHardwareAddress(0xFFFFF000) == 0x20000000);
}

void TestWordWait() {
  GpuWordWait wait;
  CHECK(!wait.IsWait(0x7000, 5));
  wait.Begin(0x7000, 5, 10);
  CHECK(wait.IsWait(0x7000, 5));
  CHECK(!wait.IsWait(0x7000, 6));
  CHECK(!wait.IsWait(0x7010, 5));
  CHECK(wait.ShouldBlock(10));
  CHECK(!wait.ShouldBlock(11));
  CHECK(wait.seen() == 11);
  CHECK(wait.ShouldBlock(11));
  wait.End();
  CHECK(!wait.IsWait(0x7000, 5));
}

void TestHealth() {
  GpuWaitHealth timeouts;
  CHECK(timeouts.Record(GpuBlockResult::kTimedOut, false, true) == nullptr);
  CHECK(timeouts.blocking());

  GpuWaitHealth missed;
  for (uint32_t i = 0; i + 1 < kGpuWaitMissedWakeLimit; ++i) {
    CHECK(missed.Record(GpuBlockResult::kTimedOut, true, true) == nullptr);
  }
  CHECK(missed.blocking());
  CHECK(missed.Record(GpuBlockResult::kReturned, true, true) == nullptr);
  for (uint32_t i = 0; i + 1 < kGpuWaitMissedWakeLimit; ++i) {
    CHECK(missed.Record(GpuBlockResult::kTimedOut, true, true) == nullptr);
  }
  CHECK(missed.blocking());
  CHECK(missed.Record(GpuBlockResult::kTimedOut, true, true) != nullptr);
  CHECK(!missed.blocking());
  CHECK(missed.Record(GpuBlockResult::kTimedOut, true, true) == nullptr);

  GpuWaitHealth failed;
  CHECK(failed.Record(GpuBlockResult::kFailed, false, true) != nullptr);
  CHECK(!failed.blocking());

  GpuWaitHealth views;
  CHECK(views.Record(GpuBlockResult::kReturned, false, false) != nullptr);
  CHECK(!views.blocking());
}

void TestBlock() {
  alignas(4) uint32_t word = 1;

  auto start = Clock::now();
  CHECK(BlockWhileWordHolds(&word, 2, 2000) == GpuBlockResult::kReturned);
  CHECK(SecondsSince(start) < 1.0);

  CHECK(BlockWhileWordHolds(&word, 1, 20) == GpuBlockResult::kTimedOut);

  start = Clock::now();
  std::thread writer([&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    __atomic_store_n(&word, 7u, __ATOMIC_RELEASE);
    WakeWord(&word);
  });
  CHECK(BlockWhileWordHolds(&word, 1, 5000) == GpuBlockResult::kReturned);
  CHECK(__atomic_load_n(&word, __ATOMIC_ACQUIRE) == 7);
  CHECK(SecondsSince(start) < 2.0);
  writer.join();
}

// The port's wait must sleep through the frame: the spin it replaces burns the whole interval.
void TestBlockIsNotBusy() {
  alignas(4) uint32_t word = 1;
  const double cpu_start = ProcessCpuSeconds();
  const auto start = Clock::now();
  while (SecondsSince(start) < 0.4) {
    BlockWhileWordHolds(&word, 1, kGpuWaitBlockMs);
  }
  CHECK(ProcessCpuSeconds() - cpu_start < 0.2);
}

// A store added to the command processor for the guest must come with its wake, as the ones the probe runs do.
void CheckStoresAreWoken() {
  std::istringstream code(ReadFile(SSF2T_PATCHED_PROCESSOR));
  int stores = 0;
  int unwoken = 0;
  int lines_left = 0;
  for (std::string line; std::getline(code, line);) {
    if (lines_left && Has(line, "WakeGuestWordWaiters(")) {
      lines_left = 0;
    } else if (lines_left && --lines_left == 0) {
      ++unwoken;
    }
    const bool definition = line.starts_with("void ");
    if (!definition && (Has(line, "StoreReleaseHost(") || Has(line, "StoreReleaseSwapped("))) {
      ++stores;
      lines_left = 2;
    }
  }
  CHECK(stores == 3);
  CHECK(unwoken == 0);
}

void TestWiring() {
  const std::string hook = ReadSource("src/gpu_fence_wait.cpp");
  const size_t guard = hook.find("#if SSF2T_TITLE_UPDATE_IMAGE");
  CHECK(hook.find("REX_HOOK_RAW(base013_sub_839A14B8)") < guard);
  CHECK(guard < hook.find("REX_HOOK_RAW(tu023_sub_839A1C10)"));
  CHECK(Has(hook, "Base013GpuFence::kSites"));
  CHECK(Has(hook, "TitleUpdate023GpuFence::kSites"));
  CHECK(!Has(hook, "StoreBE"));
  CHECK(!Has(hook, "GuestStore"));

  CHECK(Has(ReadSource("CMakeLists.txt"), "src/gpu_fence_wait.cpp"));
  CheckStoresAreWoken();
  CHECK(Has(ReadSource("patches/rexglue-sdk/0038-command-processor-progress-wake.patch"), "read_ptr_writeback_ptr_"));
}

}  // namespace

int main() {
  const ssf2t::test::Watchdog watchdog{std::chrono::seconds(60)};
  if (!kCounterproof) {
    TestSites();
    TestGeneratedCode();
    TestHardwareAddress();
    TestWordWait();
    TestHealth();
    TestBlock();
    TestBlockIsNotBusy();
    TestWiring();
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
  }

  rex::gpu::shipped::CheckFencePublication();
#if defined(SSF2T_MUTANT)
  if (!ssf2t::test::g_failed.empty()) {
    for (const std::string& name : ssf2t::test::g_failed) std::printf("  FAIL (shipped code): %s\n", name.c_str());
    return 2;
  }
  rex::gpu::mutant::CheckFencePublication();
#endif
  const int publication = ssf2t::test::Finish(
      "gpu fence publication", {},
      {{"wake_removed",
        {"register to memory: the waiter is woken", "memory write: the waiter is woken",
         "conditional write: the waiter is woken", "shader done fence: the waiter is woken",
         "shader done counter: the waiter is woken"}},
       {"wake_before_store",
        {"register to memory: woken after the store", "memory write: woken after the store",
         "conditional write: woken after the store", "shader done fence: woken after the store",
         "shader done counter: woken after the store"}},
       {"event_write_shd_ignored",
        {"shader done fence: published", "shader done fence: the waiter is woken", "shader done counter: published",
         "shader done counter: the waiter is woken"}},
       {"waiter_rereads", {"a fence written before the block is not slept through"}},
       {"shutdown_ignored", {"shutdown releases the command processor's fence wait"}}});
  return g_failures || publication ? 1 : 0;
}
