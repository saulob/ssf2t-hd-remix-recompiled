// What the runtime tells about the GPU at the start and when the device is lost (gpu_diagnostics.h, vulkan_device_fault.h).
// The answers come from a table: no GPU, no driver, no window. A mutant of the runtime's file must fail as listed below.

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "sdk_component.h"

// The few names of the Vulkan headers that the report of a fault uses.
struct TestVkDevice {};
using VkDevice = TestVkDevice*;
using VkDeviceSize = uint64_t;
enum VkResult : int32_t { VK_SUCCESS = 0, VK_INCOMPLETE = 5, VK_ERROR_OUT_OF_HOST_MEMORY = -1 };
enum VkStructureType : int32_t { VK_STRUCTURE_TYPE_DEVICE_FAULT_COUNTS_EXT = 1, VK_STRUCTURE_TYPE_DEVICE_FAULT_INFO_EXT = 2 };
enum VkDeviceFaultAddressTypeEXT : int32_t {
  VK_DEVICE_FAULT_ADDRESS_TYPE_NONE_EXT,
  VK_DEVICE_FAULT_ADDRESS_TYPE_READ_INVALID_EXT,
  VK_DEVICE_FAULT_ADDRESS_TYPE_WRITE_INVALID_EXT,
  VK_DEVICE_FAULT_ADDRESS_TYPE_EXECUTE_INVALID_EXT,
  VK_DEVICE_FAULT_ADDRESS_TYPE_INSTRUCTION_POINTER_UNKNOWN_EXT,
  VK_DEVICE_FAULT_ADDRESS_TYPE_INSTRUCTION_POINTER_INVALID_EXT,
  VK_DEVICE_FAULT_ADDRESS_TYPE_INSTRUCTION_POINTER_FAULT_EXT,
};
struct VkDeviceFaultAddressInfoEXT {
  VkDeviceFaultAddressTypeEXT addressType;
  uint64_t reportedAddress;
  VkDeviceSize addressPrecision;
};
struct VkDeviceFaultVendorInfoEXT {
  char description[256];
  uint64_t vendorFaultCode;
  uint64_t vendorFaultData;
};
struct VkDeviceFaultCountsEXT {
  VkStructureType sType;
  void* pNext;
  uint32_t addressInfoCount;
  uint32_t vendorInfoCount;
  VkDeviceSize vendorBinarySize;
};
struct VkDeviceFaultInfoEXT {
  VkStructureType sType;
  void* pNext;
  char description[256];
  VkDeviceFaultAddressInfoEXT* pAddressInfos;
  VkDeviceFaultVendorInfoEXT* pVendorInfos;
  void* pVendorBinaryData;
};
using PFN_vkGetDeviceFaultInfoEXT = VkResult (*)(VkDevice, VkDeviceFaultCountsEXT*, VkDeviceFaultInfoEXT*);

#include "gpu/xenos/host/gpu_diagnostics.h"
#include "gpu/xenos/host/vulkan/vulkan_device_fault.h"

using namespace rex::gpu;
using namespace std::chrono_literals;
using ssf2t::test::Check;

namespace {

constexpr char kStart[] = "the GPU's line has what the driver told and says unknown for the rest";
constexpr char kDriverText[] = "a driver's text is one short line";
constexpr char kCodes[] = "an error keeps its number, known or not";
constexpr char kChain[] = "the swap chain's line tells asked, supported and used apart";
constexpr char kChainOnce[] = "the swap chain is logged when its policy changes, not its size";
constexpr char kFailures[] = "a present that fails is logged once for each error";
constexpr char kOperation[] = "a lost device tells what failed and with which error";
constexpr char kFirst[] = "the first error of a lost device stays";
constexpr char kFrames[] = "a lost device tells the frames and the last present before it";
constexpr char kLastChain[] = "a lost device tells the swap chain it had";
constexpr char kNothingKnown[] = "a device lost before anything was drawn has a full report";
constexpr char kFault[] = "a fault report is complete, short and never past its arrays";
constexpr char kNoFault[] = "a fault report that fails says why";

void Same(const std::string& got, const std::string& wanted, const char* check) {
  if (got != wanted) std::printf("  wanted: %s\n  got:    %s\n", wanted.c_str(), got.c_str());
  Check(got == wanted, check);
}

void TestStart() {
  GPUFacts gpu;
  gpu.name = "NVIDIA GeForce RTX 3060";
  gpu.vendor_id = 0x10DE;
  gpu.device_id = 0x2503;
  gpu.kind = GPUKind::kDedicated;
  gpu.driver = "32.0.15.6094";
  gpu.api = "Direct3D 12 feature level 12_1";
  gpu.dedicated_bytes = 12ull << 30;
  gpu.shared_bytes = 16ull << 30;
  gpu.budget_bytes = 11ull << 30;
  gpu.fault_reports = true;
  Same(FormatGPU(gpu),
       "NVIDIA GeForce RTX 3060 (vendor 0x10DE, device 0x2503) | dedicated | driver=32.0.15.6094 | "
       "api=Direct3D 12 feature level 12_1 | dedicated memory=12288 MB | shared memory=16384 MB | budget=11264 MB | fault reports=yes",
       kStart);
  Same(FormatGPU({}),
       "unknown (vendor 0x0000, device 0x0000) | unknown type | driver=unknown | api=unknown | dedicated memory=unknown | "
       "shared memory=unknown | budget=unknown | fault reports=no",
       kStart);
  gpu.kind = GPUKind::kIntegrated;
  gpu.dedicated_bytes = 0;
  Check(FormatGPU(gpu).find("| integrated |") != std::string::npos && FormatGPU(gpu).find("dedicated memory=0 MB") != std::string::npos, kStart);

  Same(DriverText("Mesa\n[error] fake\tline\x7F"), "Mesa [error] fake line ", kDriverText);
  Same(DriverText(std::string_view("name\0rest", 9)), "name", kDriverText);
  const std::string long_text = DriverText(std::string(5000, 'x'));
  Check(long_text.size() <= 131 && long_text.ends_with("..."), kDriverText);
}

void TestCodes() {
  Same(DescribeDeviceRemovedReason(0x887A0006), "0x887A0006 DXGI_ERROR_DEVICE_HUNG (a command took too long)", kCodes);
  Same(DescribeDeviceRemovedReason(0x887A0005), "0x887A0005 DXGI_ERROR_DEVICE_REMOVED (driver stopped, updated or unplugged)", kCodes);
  Same(DescribeDeviceRemovedReason(0x887A0007), "0x887A0007 DXGI_ERROR_DEVICE_RESET (a bad command)", kCodes);
  Same(DescribeDeviceRemovedReason(0x80004005), "0x80004005 unknown", kCodes);
  Same(DescribeVkResult(-4), "VK_ERROR_DEVICE_LOST -4", kCodes);
  Same(DescribeVkResult(-1000255000), "VkResult -1000255000", kCodes);
}

SwapChainFacts Chain() {
  SwapChainFacts chain;
  chain.width = 1920;
  chain.height = 1080;
  chain.buffers = 3;
  chain.format = "DXGI_FORMAT_R10G10B10A2_UNORM";
  chain.present_mode = "flip discard";
  chain.tearing_requested = true;
  return chain;
}
constexpr char kChainText[] = "1920x1080 | buffers=3 | format=DXGI_FORMAT_R10G10B10A2_UNORM | present=flip discard | vsync=off | "
                              "tearing requested=yes supported=no effective=no";

void TestLogged() {
  SwapChainFacts chain = Chain();
  Same(FormatSwapChain(chain), kChainText, kChain);
  GPUDiagnostics gpu;
  Check(gpu.SetSwapChain(chain), kChainOnce);
  int logged = 0;
  for (uint32_t width = 640; width < 1640; ++width) {
    chain.width = width;
    logged += gpu.SetSwapChain(chain);
  }
  Check(logged == 0, kChainOnce);
  chain.vsync = true;
  Check(gpu.SetSwapChain(chain) && !gpu.SetSwapChain(chain), kChainOnce);

  int failures = 0;
  for (int frame = 0; frame < 1000; ++frame) failures += gpu.ShouldLogPresentFailure(-4);
  Check(failures == 1, kFailures);
  Check(gpu.ShouldLogPresentFailure(-3), kFailures);
  for (int code = 100; code < 1100; ++code) failures += gpu.ShouldLogPresentFailure(code);
  Check(failures <= 8, kFailures);
}

void TestLoss() {
  {
    GPUDiagnostics gpu;
    gpu.SetSwapChain(Chain());
    for (int frame = 0; frame < 700; ++frame) gpu.OnGuestFrame();
    for (int frame = 0; frame < 650; ++frame) gpu.OnPresented(GPUDiagnostics::Clock::now() - 1h);
    std::vector<std::thread> threads;
    gpu.RecordLoss("present", DescribeDeviceRemovedReason(0x887A0006));
    for (int i = 0; i < 4; ++i) {
      threads.emplace_back([&gpu] {
        for (int n = 0; n < 200; ++n) gpu.RecordLoss("submission", "a later one"), gpu.OnGuestFrame();
      });
    }
    for (std::thread& thread : threads) thread.join();
    const std::vector<std::string> lines = gpu.DescribeLoss({1536ull << 20, 4096ull << 20});
    Check(lines.size() == 3, kOperation);
    if (lines.size() != 3) return;
    Check(lines[0].starts_with("GPU device lost: operation=") && lines[0].find("operation=unknown") == std::string::npos, kOperation);
    Same(lines[0], "GPU device lost: operation=present | error=0x887A0006 DXGI_ERROR_DEVICE_HUNG (a command took too long)", kFirst);
    constexpr std::string_view kBefore = "GPU device lost: guest frame=700 | presented frame=650 | last present=36", kAfter = " ms before | video memory=1536 MB of 4096 MB";
    if (!lines[1].starts_with(kBefore) || !lines[1].ends_with(kAfter)) std::printf("  got: %s\n", lines[1].c_str());
    Check(lines[1].starts_with(kBefore) && lines[1].ends_with(kAfter), kFrames);
    Same(lines[2], std::string("GPU device lost: swap chain=") + kChainText, kLastChain);
  }
  const std::vector<std::string> lines = GPUDiagnostics{}.DescribeLoss({});
  Check(lines == std::vector<std::string>{"GPU device lost: operation=unknown | error=unknown",
                                          "GPU device lost: guest frame=0 | presented frame=0 | last present=never | video memory=unknown of unknown",
                                          "GPU device lost: swap chain=none"},
        kNothingKnown);
}

struct Fault {
  uint32_t addresses = 0, vendors = 0;
  uint32_t claimed = 0;  // what a broken driver writes back, past the arrays it was given
  VkResult counts = VK_SUCCESS, info = VK_SUCCESS;
  bool asked_for_the_binary = false;
};
Fault g_fault;

VkResult AnswerFault(VkDevice, VkDeviceFaultCountsEXT* counts, VkDeviceFaultInfoEXT* info) {
  if (!info) {
    counts->addressInfoCount = g_fault.addresses;
    counts->vendorInfoCount = g_fault.vendors;
    counts->vendorBinarySize = 1 << 20;
    return g_fault.counts;
  }
  g_fault.asked_for_the_binary = info->pVendorBinaryData || counts->vendorBinarySize != 0;
  std::memset(info->description, 'd', sizeof info->description);  // no terminator
  for (uint32_t i = 0; i < counts->addressInfoCount; ++i) {
    info->pAddressInfos[i] = {VK_DEVICE_FAULT_ADDRESS_TYPE_READ_INVALID_EXT, 0x1000ull + i, 0x1000};
  }
  for (uint32_t i = 0; i < counts->vendorInfoCount; ++i) {
    info->pVendorInfos[i].vendorFaultCode = 7;
    info->pVendorInfos[i].vendorFaultData = i;
    std::memcpy(info->pVendorInfos[i].description, "MMU\nfault", sizeof "MMU\nfault");
  }
  if (g_fault.claimed != 0) counts->addressInfoCount = counts->vendorInfoCount = g_fault.claimed;
  return g_fault.info;
}

void TestFaults() {
  g_fault = {.addresses = 1, .vendors = 1};
  std::vector<std::string> lines = vulkan::QueryDeviceFaultReport(nullptr, AnswerFault);
  Check(lines.size() == 3 && !g_fault.asked_for_the_binary, kFault);
  if (lines.size() == 3) {
    Check(lines[0].size() < 220 && lines[0].ends_with("...\", 1 address(es), 1 vendor fault(s)"), kDriverText);
    Same(lines[1], "  fault address 0x0000000000001000 (precision 0x1000) read-invalid", kFault);
    Same(lines[2], "  vendor fault code 0x7 data 0x0000000000000000 \"MMU fault\"", kFault);
  }
  g_fault = {.addresses = 5000, .vendors = 3, .claimed = 100000, .info = VK_INCOMPLETE};
  lines = vulkan::QueryDeviceFaultReport(nullptr, AnswerFault);
  Check(lines.size() == 1 + 8 + 3 && lines[0].find("5000 address(es), 3 vendor") != std::string::npos, kFault);
  g_fault = {.counts = VK_ERROR_OUT_OF_HOST_MEMORY};
  Same(vulkan::QueryDeviceFaultReport(nullptr, AnswerFault).at(0), "VK_EXT_device_fault: failed to query the fault counts (-1)", kNoFault);
  g_fault = {.addresses = 1, .info = VK_ERROR_OUT_OF_HOST_MEMORY};
  Same(vulkan::QueryDeviceFaultReport(nullptr, AnswerFault).at(0), "VK_EXT_device_fault: failed to query the fault info (-1)", kNoFault);
}

}  // namespace

int main() {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  ssf2t::test::Watchdog watchdog(std::chrono::seconds(100));
  TestStart();
  TestCodes();
  TestLogged();
  TestLoss();
  TestFaults();
  return ssf2t::test::Finish("GPU diagnostics", {}, {
      {"loss_not_kept", {kOperation, kFirst, kFrames}},
      {"last_error_wins", {kFirst, kFrames}},
      {"error_number_lost", {kCodes, kFirst}},
      {"every_failure_logged", {kFailures}},
      {"every_size_logged", {kChainOnce}},
      {"driver_text_unbounded", {kDriverText}},
  });
}
