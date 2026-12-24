// The modular runtime next to the program: every module starts from the program's own folder and is of the version the
// program was built with, a missing module fails the start cleanly, guest memory maps physical addresses where the port
// reads them, and the Linux crash report names a bad guest address in plain text. Each case runs in a child process, as it can hang or crash.
// Run: ssf2t_runtime_modules_tests

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include <rex/memory/mapped_ptr.h>
#include <rex/platform/file.h>
#include <rex/version.h>

#include "child_process.h"
#include "title_runtime_support.h"

#if !defined(_WIN32)
#include <dlfcn.h>
#include <fcntl.h>
#include <link.h>
#include <sys/resource.h>

#include <algorithm>
#include <fstream>
#include <iterator>
#endif

namespace {

// The port adds a guest address to the base itself, so the mapping must hold the 0xE0000000 offset.
static_assert(!rex::memory::detail::kPhysicalOffsetInCode);

int g_failures = 0;

#define CHECK(cond)                                                 \
  do {                                                              \
    if (!(cond)) {                                                  \
      ++g_failures;                                                 \
      std::printf("    FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
    }                                                               \
  } while (0)

constexpr const char* kModules[] = {"rexbase",       "rexppc", "rexkernel", "rexxam", "rexxbdm", "rexapp",
                                    "rexfilesystem", "rexapu", "rexhid",    "rexui",  "rexgpu"};

std::string_view Postfix() {
  const std::string_view config = REXGLUE_BUILD_CONFIG;
  return config == "Debug" ? "d" : config == "RelWithDebInfo" ? "rd" : "";
}

// The file of a loaded module, empty when the process has not loaded it.
std::filesystem::path LoadedModule(const std::string& name) {
#if defined(_WIN32)
  const HMODULE module = GetModuleHandleA((name + std::string(Postfix()) + ".dll").c_str());
  wchar_t path[32768];
  const DWORD length = module ? GetModuleFileNameW(module, path, DWORD(std::size(path))) : 0;
  return std::filesystem::path(std::wstring(path, length));
#else
  const std::string file = "lib" + name + std::string(Postfix()) + ".so";
  std::filesystem::path found;
  std::pair<const std::string*, std::filesystem::path*> query{&file, &found};
  dl_iterate_phdr(
      [](dl_phdr_info* info, size_t, void* data) {
        auto& [wanted, result] = *static_cast<decltype(query)*>(data);
        const std::filesystem::path path(info->dlpi_name);
        if (path.filename() != *wanted) {
          return 0;
        }
        *result = path;
        return 1;
      },
      &query);
  return found;
#endif
}

int RunStart() {
  ssf2t::test::HeadlessApp app("ssf2t_runtime_modules_tests");
  CHECK(app.Start());
  const std::filesystem::path folder = rex::platform::GetExecutableFolder();
  for (const char* name : kModules) {
    const std::filesystem::path file = LoadedModule(name);
    std::error_code ec;
    const bool own = !file.empty() && std::filesystem::equivalent(file.parent_path(), folder, ec);
    if (!own) {
      std::printf("    %s: %s\n", name, file.empty() ? "not loaded" : file.string().c_str());
    }
    CHECK(own);
  }
  CHECK(LoadedModule("rexruntime").empty());

  const std::string expected = "rexglue-v" REXGLUE_VERSION_STRING "-";
  const std::string stamp = rex::GetBuildStamp();
  std::printf("    %s\n", stamp.c_str());
  CHECK(stamp.find(expected) != std::string::npos);
  CHECK(std::string_view(REXGLUE_VERSION_STRING).starts_with(SSF2T_SDK_VERSION));

  CHECK(app.Shutdown() == 0);
  return g_failures ? 1 : 0;
}

class MissingModuleApp final : public ssf2t::test::HeadlessApp {
 public:
  MissingModuleApp() : HeadlessApp("ssf2t_runtime_modules_tests_missing") {}

 protected:
  void OnModules(std::vector<std::string>& modules) override { modules.push_back("rexmissing"); }
};

int RunMissing() {
  MissingModuleApp app;
  CHECK(!app.Start());
  CHECK(app.Shutdown() != 0);
  return g_failures ? 1 : 0;
}

int RunMemory() {
  ssf2t::test::HeadlessApp app("ssf2t_runtime_modules_tests_memory");
  CHECK(app.Start());
  CHECK(ssf2t::test::UseNoGameFiles());
  {
    rex::kernel::TitleRuntime runtime;
    const bool loaded = static_cast<bool>(runtime.Load());
    CHECK(loaded);
    if (loaded) {
      CHECK(rex::kernel::GetProcessRuntime() == &runtime);
      const auto address = runtime.GetGuestMemory().Allocate(0x10000, 0x10000, rex::kernel::GuestProtect::kReadWrite,
                                                             rex::kernel::GuestHeap::kPhysical);
      CHECK(address.has_value());
      if (address) {
        uint8_t* base = runtime.GetMembase().GetBase();
        const uint32_t physical = (*address & 0x1FFFFFFF) + 0x2000;
        std::memcpy(base + 0xA0000000u + physical, "SSF2T", 6);
        CHECK(std::memcmp(base + 0xC0000000u + physical, "SSF2T", 6) == 0);
        CHECK(std::memcmp(base + 0xE0000000u + physical - 0x1000, "SSF2T", 6) == 0);
      }
      runtime.Unload(rex::kernel::TitleUnloadReason::kTitleExit);
    }
    CHECK(rex::kernel::GetProcessRuntime() == nullptr);
  }
  CHECK(app.Shutdown() == 0);
  return g_failures ? 1 : 0;
}

#if !defined(_WIN32)
constexpr const char* kCrashText = "ssf2t_runtime_modules_tests_crash.txt";

// Reads a guest address that is never mapped, with the output going to a file.
int RunCrash() {
  const rlimit no_core{0, 0};
  setrlimit(RLIMIT_CORE, &no_core);
  const std::filesystem::path file = std::filesystem::temp_directory_path() / kCrashText;
  const int out = open(file.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
  if (out < 0 || dup2(out, STDOUT_FILENO) < 0 || dup2(out, STDERR_FILENO) < 0) {
    return 1;
  }
  ssf2t::test::HeadlessApp app("ssf2t_runtime_modules_tests_crash");
  if (!app.Start() || !ssf2t::test::UseNoGameFiles()) {
    return 1;
  }
  rex::kernel::TitleRuntime runtime;
  if (!runtime.Load()) {
    return 1;
  }
  return *reinterpret_cast<volatile uint8_t*>(runtime.GetMembase().GetBase() + 6) ? 2 : 3;
}

bool CheckCrashText(const char* self) {
  const std::filesystem::path file = std::filesystem::temp_directory_path() / kCrashText;
  std::error_code ec;
  std::filesystem::remove(file, ec);
  const auto result = ssf2t::test::RunChildProcess(self, "crash", std::chrono::seconds(60));
  std::printf("crash\n  %s\n", result.Describe().c_str());
  std::ifstream in(file, std::ios::binary);
  const std::string text{std::istreambuf_iterator<char>(in), {}};
  std::filesystem::remove(file, ec);
  const auto control = [](unsigned char c) { return (c < ' ' && c != '\n' && c != '\t') || c == 0x7F; };
  CHECK(result.state == ssf2t::test::ChildResult::State::kCrashed);
  CHECK(text.find("unhandled title read of 0x00000006, guest address 0x00000006") != std::string::npos);
  CHECK(std::none_of(text.begin(), text.end(), control));
  return g_failures == 0;
}
#endif

}  // namespace

int main(int argc, char** argv) {
  const std::string_view mode = argc > 1 ? argv[1] : "";
  if (mode == "start") {
    return RunStart();
  }
  if (mode == "missing") {
    return RunMissing();
  }
  if (mode == "memory") {
    return RunMemory();
  }
#if !defined(_WIN32)
  if (mode == "crash") {
    return RunCrash();
  }
#endif
  int failures = 0;
  for (const char* test : {"start", "start", "missing", "memory"}) {
    std::printf("%s\n", test);
    std::fflush(stdout);
    const auto result = ssf2t::test::RunChildProcess(argv[0], test, std::chrono::seconds(60));
    std::printf("  %s\n", result.Describe().c_str());
    failures += !result.Exited(0);
  }
#if !defined(_WIN32)
  failures += !CheckCrashText(argv[0]);
#endif
  std::printf("%s: %d failures\n", failures ? "FAIL" : "PASS", failures);
  return failures ? 1 : 0;
}
