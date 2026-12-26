// Bug report SSF2-CJUTR7: where the runtime (KernelThread::SetActiveCPU) puts the game's threads on machines with few and
// many processors, and how often it warns. The function is copied into the test as the patches leave it.

#include <atomic>
#include <cstdint>
#include <thread>
#include <vector>

#include <rex/logging/log_category.h>
#include <rex/types.h>

#include "sdk_component.h"

using ssf2t::test::Check;

namespace {

std::atomic<rex::u32> g_processors{1};
std::atomic<int> g_warnings{0};

constexpr char kRecorded[] = "the game always reads back the processor it asked for";
constexpr char kBound[] = "with six processors or more each of the console's has one of its own";
constexpr char kLeftAlone[] = "with fewer the system places the threads";
constexpr char kIgnored[] = "the setting that ignores the game's choice still does";
constexpr char kOnce[] = "one warning, whoever calls and however often";

}  // namespace

#undef REXSYS_WARN_ONCE
#define REXSYS_WARN_ONCE(once, key, ...) (void)((once).IsFirst(key) && ++g_warnings)
#undef REX_ASSERT
#define REX_ASSERT(...) (void)0

namespace rex::platform {
u32 TestedProcessorCount() { return g_processors; }
}  // namespace rex::platform

namespace rex::component {

struct X_KTHREAD {
  u8 current_cpu = 0xFF;
};
struct X_KPCR {
  struct {
    u8 current_cpu = 0xFF;
  } prcb_data;
};
struct HostThread {
  std::vector<u64> masks;
  void SetAffinityMask(u64 mask) { masks.push_back(mask); }
};

class KernelThread {
 public:
  void SetActiveCPU(u8 cpu_index);

  struct Setting {
    bool ignored = false;
    bool Get() const { return ignored; }
  };
  struct Settings {
    Setting ignore_thread_affinities;
  };
  struct Memory {
    KernelThread* thread;
    template <typename T>
    T TranslateVirtual(u32 address) {
      return reinterpret_cast<T>(address == 1 ? static_cast<void*>(&thread->object) : &thread->block);
    }
  };

  bool IsGuestThread() const { return guest; }
  u32 GetGuestObject() const { return 1; }
  Memory* GetAddressSpace() { return &memory; }
  Settings& GetRuntimeSettings() { return settings; }

  bool guest = true;
  u32 pcr_address_ = 2;
  X_KTHREAD object;
  X_KPCR block;
  Memory memory{this};
  Settings settings;
  HostThread host;
  HostThread* thread_ = &host;
};

#define GetLogicalProcessorCount TestedProcessorCount
#include "set_active_cpu.inc"
#undef GetLogicalProcessorCount

}  // namespace rex::component

int main() {
  using rex::component::KernelThread;
  ssf2t::test::Watchdog watchdog(std::chrono::seconds(100));
  for (const rex::u32 processors : {6u, 8u, 16u, 32u, 64u, 1u, 2u, 4u, 5u}) {
    g_processors = processors;
    for (rex::u8 wanted = 0; wanted < 6; ++wanted) {
      KernelThread guest, host, ignoring;
      host.guest = false;
      ignoring.settings.ignore_thread_affinities.ignored = true;
      for (KernelThread* thread : {&guest, &host, &ignoring}) thread->SetActiveCPU(wanted);
      Check(guest.object.current_cpu == wanted && guest.block.prcb_data.current_cpu == wanted, kRecorded);
      Check(host.block.prcb_data.current_cpu == wanted, kRecorded);
      if (processors >= 6) Check(guest.host.masks == std::vector<rex::u64>{rex::u64{1} << wanted}, kBound);
      else Check(guest.host.masks.empty(), kLeftAlone);
      Check(ignoring.host.masks.empty(), kIgnored);
    }
    if (processors >= 6) Check(g_warnings == 0, kOnce);
  }
  // What the report had: 603 warnings from two threads, one for every interrupt of the GPU.
  g_processors = 2;
  std::vector<std::thread> threads;
  for (int i = 0; i < 2; ++i) {
    threads.emplace_back([] {
      KernelThread thread;
      for (int call = 0; call < 5000; ++call) thread.SetActiveCPU(rex::u8(call % 6));
    });
  }
  for (std::thread& thread : threads) thread.join();
  Check(g_warnings == 1, kOnce);
  return ssf2t::test::Finish("thread processors", {}, {
      {"warning_every_call", {kOnce}},
      {"binds_on_few_processors", {kLeftAlone, kOnce}},
      {"processor_not_recorded", {kRecorded}},
  });
}
