// Who closes a guest handle, on the runtime's real object table: an owner closes what it opened, once, and nothing else.
// The table refuses zero, pseudo and closed handles, and gives a closed handle's number to the next object.
// Run: ssf2t_handle_ownership_tests [--defect=<name in kDefects>]

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <format>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <rex/kernel/object/object_pin.h>
#include <rex/kernel/object/object_table.h>
#include <rex/kernel/types/status.h>

#include "log_digest.h"
#include "native_checks.h"
#include "owned_handles.h"
#include "title_runtime_support.h"

namespace {

using rex::kernel::IObjectTable;
using rex::kernel::ObjectPin;
using rex::kernel::X_HANDLE;
using ssf2t::test::Expect;

constexpr const char* kClosed = "an owner closes every handle it opened";
constexpr const char* kUnowned = "a handle that was never opened is not closed";
constexpr const char* kOnce = "a repeated shutdown closes nothing";
constexpr const char* kReused = "a repeated shutdown leaves the object that got the same number";
constexpr const char* kPending = "an object stays while something refers to it";
constexpr const char* kPartial = "a start that fails half way closes what it opened";
constexpr const char* kConcurrent = "shutdowns at the same time close every handle once";
constexpr const char* kRefused = "the table refuses zero, pseudo and closed handles";
constexpr const char* kReported = "a close that fails has one warning with the handle";
constexpr const char* kOrphans = "no object is left behind";

enum class Defect { kNone, kZeroClosed, kClosedTwice, kReusedClosed, kLeaked, kReferenceLost, kReportLost };

const ssf2t::test::DefectCase<Defect> kDefects[] = {
    {Defect::kZeroClosed, "invalid-handle-close", {kUnowned, kPartial}, {kClosed, kOnce, kOrphans}},
    {Defect::kClosedTwice, "double-handle-close", {kClosed, kConcurrent}, {kUnowned, kOrphans}, {kPartial, kPending},
     "every shutdown closes twice"},
    {Defect::kReusedClosed, "reused-handle-closed", {kReused}, {kClosed, kUnowned, kPending}, {kOnce, kConcurrent},
     "the owner still knows the numbers it closed"},
    {Defect::kLeaked, "valid-handle-leaked", {kClosed, kOrphans}, {kUnowned, kRefused}, {kPartial, kConcurrent, kPending, kReused},
     "the handle stays open everywhere"},
    {Defect::kReferenceLost, "stale-runtime-reference", {kPending}, {kClosed, kOrphans}},
    {Defect::kReportLost, "failed-close-hidden", {kReported}, {kClosed, kRefused}},
};
Defect g_defect = Defect::kNone;

// What a suite does with its handles; a defect gets one of the rules wrong.
class Owner {
 public:
  explicit Owner(IObjectTable& table) : table_(table), handles_(table) {}

  X_HANDLE Add(X_HANDLE handle) {
    std::lock_guard lock(mutex_);
    if (handle ? g_defect == Defect::kReusedClosed || g_defect == Defect::kClosedTwice : g_defect == Defect::kZeroClosed) {
      wrong_.push_back(handle);
    }
    if (handle && g_defect == Defect::kLeaked && !leaked_) {
      leaked_ = true;
      return handle;
    }
    return handles_.Add(handle);
  }

  size_t CloseAll() {
    size_t refused = handles_.CloseAll();
    std::lock_guard lock(mutex_);
    if (g_defect != Defect::kReusedClosed || std::exchange(closed_, true)) {
      for (const X_HANDLE handle : std::exchange(wrong_, {})) refused += !table_.Close(handle);
    }
    return refused;
  }

 private:
  IObjectTable& table_;
  ssf2t::test::OwnedHandles handles_;
  std::mutex mutex_;
  std::vector<X_HANDLE> wrong_;
  bool closed_ = false;
  bool leaked_ = false;
};

X_HANDLE Open(IObjectTable& table) {
  const auto handle = table.AddEvent(true, false);
  return handle ? *handle : 0;
}

bool IsOpen(IObjectTable& table, X_HANDLE handle) { return static_cast<bool>(table.Get(handle)); }

void CheckOwner(IObjectTable& table) {
  Owner owner(table);
  std::vector<X_HANDLE> handles;
  for (int i = 0; i < 6; ++i) handles.push_back(owner.Add(Open(table)));
  const auto open = [&table](X_HANDLE handle) { return IsOpen(table, handle); };
  Expect(std::ranges::all_of(handles, open), kClosed, "the handles are open");
  Expect(owner.CloseAll() == 0, kClosed, "the table takes every close");
  Expect(std::ranges::none_of(handles, open), kClosed, "the handles are closed");
  Expect(owner.CloseAll() == 0, kOnce, "the second shutdown");

  Owner nothing(table);
  nothing.Add(0);
  Expect(nothing.CloseAll() == 0, kUnowned, "the only thread was not created");
}

void CheckRefused(IObjectTable& table) {
  const X_HANDLE closed = Open(table);
  Expect(table.Close(closed).has_value(), kRefused, "the first close");
  const size_t objects = table.GetAll().size();
  for (const X_HANDLE handle : {X_HANDLE(0), X_HANDLE(0xFFFFFFFF), closed}) {
    const auto result = table.Close(handle);
    Expect(!result && result.error().code == rex::kernel::StatusError(rex::kernel::X_STATUS_INVALID_HANDLE).code, kRefused, std::format("handle {:08X}", uint32_t(handle)));
  }
  Expect(table.GetAll().size() == objects, kRefused, "nothing else was closed");
}

void CheckReused(IObjectTable& table) {
  Owner owner(table);
  const X_HANDLE old = owner.Add(Open(table));
  owner.CloseAll();
  X_HANDLE next = 0;
  for (int i = 0; i < 40000; ++i) {
    next = Open(table);
    if (next == old) break;
    static_cast<void>(table.Close(next));
  }
  Expect(next == old, kReused, "the number comes back");
  owner.CloseAll();
  Expect(IsOpen(table, next), kReused, "the new object");
  if (IsOpen(table, next)) static_cast<void>(table.Close(next));
}

void CheckPending(IObjectTable& table) {
  Owner owner(table);
  const X_HANDLE handle = owner.Add(Open(table));
  uint32_t address = 0;
  {
    const ObjectPin pin = table.Get(handle);
    address = pin.GetGuestAddress();
    if (g_defect != Defect::kReferenceLost) Expect(table.Reference(pin).has_value(), kPending, "the reference");
  }
  Expect(owner.CloseAll() == 0, kPending, "the handle closes");
  Expect(!IsOpen(table, handle), kPending, "the number is free");
  bool there = false;
  {
    const ObjectPin pin = table.GetByAddress(address);
    there = static_cast<bool>(pin);
    if (there) Expect(table.Dereference(pin).has_value(), kPending, "the reference ends");
  }
  Expect(there, kPending, "the object without a handle");
  Expect(!table.GetByAddress(address), kPending, "the object goes with its last reference");

  // Two handles of one object are closed one by one.
  Owner twin(table);
  const X_HANDLE first = twin.Add(Open(table));
  const auto second = table.Duplicate(first);
  Expect(second.has_value() && twin.CloseAll() == 0 && IsOpen(table, *second), kPending, "a second handle");
  if (second) static_cast<void>(table.Close(*second));
}

void CheckPartialStart(IObjectTable& table) {
  for (int created = 0; created < 4; ++created) {
    const size_t objects = table.GetAll().size();
    size_t refused = 0;
    {
      Owner owner(table);
      for (int i = 0; i < created; ++i) owner.Add(Open(table));
      owner.Add(0);
      refused = owner.CloseAll();
    }
    Expect(refused == 0 && table.GetAll().size() == objects, kPartial, std::to_string(created) + " of 4 created");
  }
}

void CheckConcurrent(IObjectTable& table) {
  constexpr int kThreads = 8, kHandles = 400;
  for (int round = 0; round < 5; ++round) {
    Owner owner(table);
    std::vector<X_HANDLE> handles;
    for (int i = 0; i < kHandles; ++i) handles.push_back(owner.Add(Open(table)));
    std::atomic<size_t> refused{0};
    std::atomic<bool> go{false};
    std::vector<std::thread> threads;
    for (int t = 0; t < kThreads; ++t) {
      threads.emplace_back([&] {
        while (!go) std::this_thread::yield();
        refused += owner.CloseAll();
        for (int i = 0; i < 50; ++i) {  // other owners that open and close at the same time
          Owner other(table);
          other.Add(Open(table));
          refused += other.CloseAll();
        }
      });
    }
    go = true;
    for (std::thread& thread : threads) thread.join();
    Expect(refused == 0, kConcurrent, "round " + std::to_string(round));
  }
}

void CheckReported(IObjectTable& table) {
  ssf2t::test::LogDigest digest;
  const X_HANDLE closed = Open(table);
  static_cast<void>(table.Close(closed));
  const std::string line = std::format("Handle {:08X} did not close", uint32_t(closed));
  digest.Declare(rex::log::Level::kWarn, line);
  {
    const auto listening = REX_LOGGER().AddSink(digest);
    const X_HANDLE open = Open(table);
    rex::kernel::CloseOwned(table, open);
    Expect(digest.Seen(line) == 0 && digest.Unexpected() == 0, kReported, "a close that works says nothing");
    if (g_defect == Defect::kReportLost) {
      static_cast<void>(table.Close(closed));
    } else {
      rex::kernel::CloseOwned(table, closed);
    }
  }
  Expect(digest.Seen(line) == 1 && digest.Unexpected() == 0, kReported, "a closed handle");
}

void RunChecks(IObjectTable& table) {
  const size_t objects = table.GetAll().size();
  CheckOwner(table);
  CheckRefused(table);
  CheckReused(table);
  CheckPending(table);
  CheckPartialStart(table);
  CheckConcurrent(table);
  CheckReported(table);
  Expect(table.GetAll().size() == objects, kOrphans, "after every shutdown");
}

// One runtime for each run, so what a defect leaves behind ends with it. The owner outlives its runtime.
bool RunOnce() {
  rex::kernel::TitleRuntime runtime;
  if (!runtime.Load()) return false;
  RunChecks(runtime.GetObjectTable());
  runtime.Unload(rex::kernel::TitleUnloadReason::kTitleExit);
  return rex::kernel::GetProcessRuntime() == nullptr;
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
  ssf2t::test::HeadlessApp app("ssf2t_handle_ownership_tests");
  if (!app.Start({"--log.console=false"}) || !ssf2t::test::UseNoGameFiles()) {
    return ssf2t::test::SetupFailed("the runtime did not start");
  }
  if (!RunOnce()) return ssf2t::test::SetupFailed("no runtime");
  const int baseline = ssf2t::test::g_failures;
  if (known && baseline == 0) {
    g_defect = known->defect;
    ssf2t::test::g_defective = true;
    if (!RunOnce()) return ssf2t::test::SetupFailed("no second runtime");
  }
  app.Shutdown();
  std::printf("handle ownership: %d checks, %d failures\n", ssf2t::test::g_checks, ssf2t::test::g_failures);
  return ssf2t::test::Verdict(known, baseline);
}
