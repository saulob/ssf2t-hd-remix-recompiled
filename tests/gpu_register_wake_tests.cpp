// GPU register writes and wakes: progress wakes after the read pointer and scratch writes and the Windows host thread
// affinity (patches/rexglue-sdk 0038 and 0043), and the runtime's own bulk register writes and signed scissor compare.
// The register range rule is mirrored here; the patch text and the SDK source are checked for the wiring.
// Run: ssf2t_gpu_register_wake_tests

#include <cstdint>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

#include "sdk_source.h"

namespace {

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

std::string ReadPatch(const char* name) {
  std::ifstream in(std::string(SSF2T_SOURCE_DIR) + "/patches/rexglue-sdk/" + name, std::ios::binary);
  std::ostringstream text;
  text << in.rdbuf();
  return text.str();
}

bool Has(const std::string& text, const char* needle) {
  return text.find(needle) != std::string::npos;
}

struct Span {
  uint32_t first;
  uint32_t last;
};

constexpr uint32_t kRegisterCount = 0x5003;
constexpr Span kFloatConstants{0x4000, 0x47FF};
constexpr Span kFetchConstants{0x4800, 0x48BF};
constexpr Span kBoolLoopConstants{0x4900, 0x4927};
constexpr Span kScratch{0x0578, 0x057F};
constexpr Span kCoherStatus{0x0A31, 0x0A31};
constexpr Span kLut{0x1922, 0x1925};

bool Overlaps(uint32_t first, uint32_t last, Span span) {
  return first <= span.last && last >= span.first;
}

bool SideEffectFree(uint32_t first, uint32_t last) {
  return first <= last && last < kRegisterCount && !Overlaps(first, last, kFloatConstants) &&
         !Overlaps(first, last, kFetchConstants) && !Overlaps(first, last, kBoolLoopConstants) &&
         !Overlaps(first, last, kScratch) && !Overlaps(first, last, kCoherStatus) && !Overlaps(first, last, kLut);
}

void TestRegisterRanges() {
  CHECK(SideEffectFree(0x2000, 0x2010));
  CHECK(SideEffectFree(0x0100, 0x0200));
  CHECK(!SideEffectFree(0x0570, 0x0580));
  CHECK(!SideEffectFree(kScratch.first, kScratch.first));
  CHECK(!SideEffectFree(0x0A00, 0x0A31));
  CHECK(SideEffectFree(0x0A00, 0x0A30));
  CHECK(!SideEffectFree(0x1925, 0x1930));
  CHECK(!SideEffectFree(0x3FFF, 0x4000));
  CHECK(!SideEffectFree(0x4927, 0x4930));
  CHECK(SideEffectFree(0x4928, 0x4930));
  CHECK(!SideEffectFree(5, 4));
  CHECK(!SideEffectFree(kRegisterCount - 1, kRegisterCount));
}

void TestPatchContent() {
  const std::string wake = ReadPatch("0038-command-processor-progress-wake.patch");
  CHECK(Has(wake, "+  WakeGuestWordWaiters(GetPhysicalForRead(physical_memory_, read_ptr_writeback_ptr_, sizeof(u32)));"));
  CHECK(Has(wake, "+      WakeGuestWordWaiters(GetPhysicalForRead(physical_memory_, mem_addr, sizeof(u32)));"));

  const std::string affinity = ReadPatch("0043-d3d12-host-threads-avoid-cpu0.windows.patch");
  CHECK(Has(affinity, "REX_SETTING(bool, gpu_host_threads_avoid_cpu0, true"));
  CHECK(Has(affinity, "std::popcount(static_cast<u64>(process_mask)) < 8"));
  CHECK(Has(affinity, "return static_cast<u64>(process_mask) & ~static_cast<u64>(0b11);"));
  CHECK(Has(affinity, "async_submission_thread_->SetAffinityMask(host_thread_affinity_mask);"));
}

void TestSdkSource() {
  const std::filesystem::path sdk = ssf2t::test::SdkSource(SSF2T_SOURCE_DIR);
  if (sdk.empty()) {
    std::printf("note: the SDK source is not on this machine, its register ranges and scissor are not checked\n");
    return;
  }
  const std::string processor = ssf2t::test::ReadUnixText(sdk / "src/gpu/xenos/command_processor.cpp");
  for (const char* range :
       {"{xenos::Register::SCRATCH_REG0, xenos::Register::SCRATCH_REG7},",
        "{xenos::Register::COHER_STATUS_HOST, xenos::Register::COHER_STATUS_HOST},",
        "{xenos::Register::DC_LUT_RW_INDEX, xenos::Register::DC_LUT_30_COLOR},",
        "{xenos::Register::SHADER_CONSTANT_000_X, xenos::Register::SHADER_CONSTANT_511_W},",
        "{xenos::Register::SHADER_CONSTANT_FETCH_00_0, xenos::Register::SHADER_CONSTANT_FETCH_31_5},",
        "{xenos::Register::SHADER_CONSTANT_BOOL_000_031, xenos::Register::SHADER_CONSTANT_LOOP_31},"}) {
    CHECK(Has(processor, range));
  }
  const std::string scissor = ssf2t::test::ReadUnixText(sdk / "src/gpu/xenos/draw_extent_estimator.cpp");
  CHECK(Has(scissor, "if (scissor_bottom >= static_cast<i32>(xenos::kTexture2DCubeMaxWidthHeight)) {"));
  CHECK(Has(scissor, "if (scissor_right >= static_cast<i32>(xenos::kTexture2DCubeMaxWidthHeight)) {"));
}

}  // namespace

int main() {
  TestRegisterRanges();
  TestPatchContent();
  TestSdkSource();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
