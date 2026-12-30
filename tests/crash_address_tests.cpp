// What a crash report says about the guest (DescribeCrashAddress in src/kernel/memory.cpp of the runtime), as the patches
// leave it: the whole text, its exact length and nothing of the buffer behind it. The library of this machine formats it,
// and on Linux also one that ends every text at the end of the buffer, as libstdc++ 13 does.

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <format>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include <rex/ppc/mmio.h>
#include <rex/types.h>

#include "sdk_component.h"

using ssf2t::test::Check;

namespace rex::crash_stubs {

constexpr u64 kMembase = u64{1} << 32;

class GuestAddressSpace {
 public:
  u8* GetVirtualMembase() const { return reinterpret_cast<u8*>(static_cast<uintptr_t>(kMembase)); }
  u32 HostToGuestVirtual(const void* host) const {
    return static_cast<u32>(reinterpret_cast<uintptr_t>(host) - kMembase);
  }
};

class KernelThread {
 public:
  static bool IsInThread() { return inside; }
  static KernelThread* GetCallingThread() {
    static KernelThread thread;
    return &thread;
  }
  u32 GetThreadID() const { return 7; }
  std::string_view GetCrashName() const { return "Main XThread"; }

  static inline bool inside = false;
};

inline std::atomic<GuestAddressSpace*> g_active_memory{nullptr};

}  // namespace rex::crash_stubs

namespace rex::this_library {
namespace {
using namespace ::rex::crash_stubs;
#include "crash_address.inc"
}  // namespace

struct Code {
  using Fault = GuestFault;
  using Type = GuestFaultType;
  static constexpr const char* kName = "this library";
  static void SetFault(const std::optional<Fault>& fault) { t_guest_fault = fault; }
  static u32 Describe(u64 host, std::span<char> out) { return DescribeCrashAddress(host, out); }
};
}  // namespace rex::this_library

#if !defined(_WIN32)
namespace rex::libstdcxx_13 {
// The code below finds this format_to_n before the one of the library.
namespace std {
using namespace ::std;
template <typename Out, typename... Args>
::std::format_to_n_result<Out> format_to_n(Out out, ::std::iter_difference_t<Out> most,
                                           ::std::format_string<Args...> format, Args&&... args) {
  auto result = ::std::format_to_n(out, most, format, ::std::forward<Args>(args)...);
  result.out = out + most;
  return result;
}
}  // namespace std
namespace {
using namespace ::rex::crash_stubs;
#include "crash_address.inc"
}  // namespace

struct Code {
  using Fault = GuestFault;
  using Type = GuestFaultType;
  static constexpr const char* kName = "libstdc++ 13";
  static void SetFault(const ::std::optional<Fault>& fault) { t_guest_fault = fault; }
  static u32 Describe(u64 host, ::std::span<char> out) { return DescribeCrashAddress(host, out); }
};
}  // namespace rex::libstdcxx_13
#endif

namespace {

using rex::crash_stubs::KernelThread;
using rex::crash_stubs::kMembase;

constexpr char kWhole[] = "the report names the fault, the guest address and the guest thread";
constexpr char kLength[] = "the length is the one of the text";
constexpr char kNoStack[] = "nothing of the buffer behind the text is reported";
constexpr char kKinds[] = "every kind of fault has its whole text";
constexpr char kNothing[] = "an address outside the guest gives no text";
constexpr char kShort[] = "a short buffer has the start of the text and nothing else";

constexpr char kOldByte = '\x07';  // what the stack held before

struct Described {
  std::string text;
  rex::u32 length = 0;
  bool wrote_past_the_end = false;
};

template <typename Code>
Described Describe(rex::u64 host, size_t size) {
  std::array<char, 512> stack;
  stack.fill(kOldByte);
  Described result;
  result.length = Code::Describe(host, std::span<char>(stack.data(), size));
  result.text.assign(stack.data(), std::min<size_t>(result.length, size));
  result.wrote_past_the_end = std::any_of(stack.begin() + static_cast<std::ptrdiff_t>(size), stack.end(),
                                          [](char c) { return c != kOldByte; });
  return result;
}

template <typename Code>
void Run() {
  using Type = typename Code::Type;
  constexpr size_t kReportBuffer = 256;
  rex::crash_stubs::GuestAddressSpace memory;
  rex::crash_stubs::g_active_memory = &memory;
  KernelThread::inside = true;

  const std::string whole =
      "unhandled title read of 0x00000006, guest address 0x00000006, guest thread 00000007 Main XThread";
  Code::SetFault(typename Code::Fault{.type = Type::kUnhandled, .address = 6});
  const Described report = Describe<Code>(kMembase + 6, kReportBuffer);
  std::printf("%s: length %u\n", Code::kName, report.length);
  Check(report.text == whole, kWhole);
  Check(report.length == whole.size(), kLength);
  Check(report.text.find(kOldByte) == std::string::npos, kNoStack);

  for (size_t size = 0; size <= whole.size() + 1; ++size) {
    const Described cut = Describe<Code>(kMembase + 6, size);
    Check(cut.length == std::min(size, whole.size()) && cut.text == whole.substr(0, size) && !cut.wrote_past_the_end,
          kShort);
  }

  const std::string thread = ", guest thread 00000007 Main XThread";
  Code::SetFault(typename Code::Fault{.type = Type::kMMIO, .address = 0x7FC80010, .is_write = true});
  Check(Describe<Code>(0, kReportBuffer).text == "GPU register write 0x7FC80010" + thread, kKinds);
  Code::SetFault(typename Code::Fault{.type = Type::kMMIO, .address = 0x7FEA0004});
  Check(Describe<Code>(0, kReportBuffer).text == "APU register read 0x7FEA0004" + thread, kKinds);
  Code::SetFault(typename Code::Fault{.type = Type::kPhysicalWrite,
                                      .address = 0xA0001000,
                                      .is_write = true,
                                      .physical_address = 0x1000,
                                      .guest_protect = 4,
                                      .physical_protect = 2});
  Check(Describe<Code>(0, kReportBuffer).text ==
            "unhandled guest physical write of 0xA0001000, physical 0x00001000, title protect 0x00000004, "
            "physical protect 0x00000002" + thread,
        kKinds);

  Code::SetFault(std::nullopt);
  KernelThread::inside = false;
  for (const rex::u64 host : {rex::u64{0}, kMembase - 1, kMembase * 2}) {
    Check(Describe<Code>(host, kReportBuffer).length == 0, kNothing);
  }
  rex::crash_stubs::g_active_memory = nullptr;
  Check(Describe<Code>(kMembase + 6, kReportBuffer).length == 0, kNothing);
}

}  // namespace

int main() {
// Without the patch, what the library of this machine gives depends on its version.
#if !defined(SSF2T_WITHOUT_PATCH)
  Run<rex::this_library::Code>();
#endif
#if !defined(_WIN32)
  Run<rex::libstdcxx_13::Code>();
#endif
  return ssf2t::test::Finish("crash address", {kWhole, kLength, kNoStack, kKinds, kShort},
                             {{"whole_buffer", {kWhole, kLength, kNoStack, kKinds, kShort}}});
}
