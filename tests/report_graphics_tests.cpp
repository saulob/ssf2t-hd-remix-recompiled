// What a bug report tells about the GPU when its log is too long to go whole: the start of the log is cut, its GPU lines are
// not, and they stand in front of the lost device or the crash. Nothing is sent and no window opens.

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

#include "bug_report.h"
#include "log_scrubber.h"
#include "sdk_component.h"

using namespace ssf2t;
using test::Check;
namespace fs = std::filesystem;

namespace {

constexpr char kSetup[] = "the report is built from a log that is shortened";
constexpr char kSummary[] = "a shortened log still names the GPU, its driver, its memory and the swap chain";
constexpr char kProcessorAndSound[] = "a shortened log still names the processors, the audio output and the last audio stall";
constexpr char kNewest[] = "the last swap chain counts";
constexpr char kPlace[] = "the GPU's lines stand in front of the lost device or the crash";
constexpr char kEnd[] = "the lost device and the crash stay whole";
constexpr char kPrivate[] = "the GPU's lines hold nothing private";
constexpr char kOnce[] = "nothing is told twice";
constexpr char kSize[] = "the report stays within what the service takes";
constexpr char kWhole[] = "a log that goes whole is not changed";

const std::string kStamp = "[2026-12-25 10:00:00.000] [info] [gpu] [t42] ";
const std::string kGpuLine = "DXGI adapter: NVIDIA GeForce RTX 3060 (vendor 0x10DE, device 0x2503) | dedicated | driver=32.0.15.6094 | "
                             "api=Direct3D 12 feature level 12_1 | dedicated memory=12288 MB | shared memory=16384 MB | "
                             "budget=11264 MB | fault reports=yes";
const std::string kFirstChain = "Swap chain: 1280x720 | buffers=3 | present=flip discard | vsync=on";
const std::string kLastChain = "Swap chain: 1920x1080 | buffers=3 | present=flip discard | vsync=off";
const std::string kProcessor = "Runtime CPU: Intel Celeron N4000 | logical processors=2 | usable=2 | game threads=placed by the system";
const std::string kSound = "Audio output: driver=wasapi | 48000 Hz | 2 channels";
const std::string kStall = "Audio engine: stands still while the game goes on, 812 passes, last 2000 ms ago, 2 waiting";
const std::string kStart = kStamp + "Build: Release x86-64 | ReXGlue SDK 0.16.0 | Direct3D 12\n" + kStamp + kGpuLine + "\n" + kStamp +
                           "Runtime GPU: selected=Automatic | resolved=NVIDIA GeForce RTX 3060\n" + kStamp +
                           "Runtime display: the screen of SauloB at 203.0.113.9 in C:\\Users\\SauloB\\x\n" + kStamp + kFirstChain + "\n" +
                           kStamp + kLastChain + "\n" + kStamp + kProcessor + "\n" + kStamp + kSound + "\n" + kStamp + "Audio engine: goes on after 2.1 s\n" + kStamp +
                           kStall + "\n" + kStamp + "a line that only mentions a Swap chain: nothing\n";
const std::string kLoss = "[2026-12-25 11:00:00.000] [error] [gpu] [t42] GPU device lost: operation=present | "
                          "error=0x887A0006 DXGI_ERROR_DEVICE_HUNG (a command took too long)\n";
const std::string kCrash = "[2026-12-25 11:00:00.100] [error] [core] [t42] CRASH REPORT\nCode: 0x40000015\n";

bool Has(std::string_view text, std::string_view part) { return text.find(part) != std::string_view::npos; }
size_t Count(std::string_view text, std::string_view part) {
  size_t count = 0;
  for (size_t at = text.find(part); at != std::string_view::npos; at = text.find(part, at + 1)) ++count;
  return count;
}

std::string Filler(size_t bytes) {
  std::string text;
  for (int i = 0; text.size() < bytes; ++i) text += kStamp + "a routine line of the session, number " + std::to_string(i) + "\n";
  return text;
}

std::string Reported(const std::string& log_text) {
  const fs::path file = fs::temp_directory_path() /
                        ("ssf2t_report_graphics_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".log");
  std::ofstream(file, std::ios::binary) << log_text;
  GameLog log;
  log.path = file;
  log.name = "ssf2t_hd_remix_001.log";
  PrivateFacts facts;
  facts.user_names = {"SauloB"};
  facts.profile_folders = {"C:\\Users\\SauloB"};
  const BuildResult built = BuildBugReport("The picture froze in the middle of a fight", log, {}, facts);
  std::error_code ec;
  fs::remove(file, ec);
  Check(built.package.has_value(), kSetup);
  return built.package ? built.package->Value("log_text") : std::string();
}

void CheckLong(size_t filler) {
  const std::string text = Reported(kStart + Filler(filler) + kLoss + kCrash);
  Check(Has(text, "a routine line") && !Has(text, "number 0\n"), kSetup);
  Check(Has(text, kGpuLine) && Has(text, "Swap chain:") && Has(text, "Build: Release") && Has(text, "Runtime GPU: selected"), kSummary);
  Check(Has(text, kProcessor) && Has(text, kSound) && Has(text, kStall) && !Has(text, "goes on after"), kProcessorAndSound);
  if (Has(text, "Swap chain:")) Check(Has(text, kLastChain) && !Has(text, kFirstChain) && !Has(text, "only mentions"), kNewest);
  Check(!Has(text, "SauloB") && !Has(text, "203.0.113.9"), kPrivate);
  Check(text.ends_with(kLoss + kCrash), kEnd);
  if (const size_t gpu = text.find("DXGI adapter:"), loss = text.find("GPU device lost:"); gpu != std::string::npos) {
    Check(gpu < loss && !Has(std::string_view(text).substr(gpu, loss - gpu), "a routine line"), kPlace);
  }
  Check(text.size() <= kMostLogBytes && text.size() > kMostLogBytes * 3 / 4, kSize);
}

void RunTests() {
  CheckLong(100 * 1024);   // the start is in the part that is read, not in the part that is sent
  CheckLong(1024 * 1024);  // the start is not even in the part that is read

  const std::string twice = Reported(kStart + Filler(200 * 1024) + kStart);
  Check(Count(twice, "DXGI adapter:") == 1 && Count(twice, "Runtime GPU:") == 1, kOnce);

  const std::string whole = kStart.substr(0, kStart.find(kStamp + "Runtime display")) + Filler(4096) + kLoss;
  Check(Reported(whole) == whole, kWhole);
  Check(Reported(Filler(200 * 1024)).starts_with("[2026"), kWhole);
}

}  // namespace

int main() {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  test::Watchdog watchdog(std::chrono::seconds(100));
  RunTests();
  return test::Finish("GPU in a shortened report", {}, {
      {"summary_lost", {kSummary, kProcessorAndSound}},
      {"processor_and_sound_lost", {kProcessorAndSound}},
      {"summary_not_scrubbed", {kPrivate}},
      {"summary_far_from_the_end", {kPlace}},
      {"summary_repeats", {kOnce}},
  });
}
