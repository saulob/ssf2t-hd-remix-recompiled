// Crash reporting must target the log of the current run, never the newest log in the folder:
// ActiveLogFile is the session log the app attached, empty before and after it.
// Run: ssf2t_active_log_tests

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include <rex/logging/logger.h>

#include "active_log.h"
#include "log_filter.h"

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

void Touch(const std::filesystem::path& file) {
  std::ofstream(file, std::ios::binary | std::ios::app);
}

std::string ReadText(const std::filesystem::path& file) {
  std::ifstream in(file, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

}  // namespace

int main() {
  std::error_code ec;
  const std::filesystem::path dir =
      std::filesystem::temp_directory_path(ec) / "ssf2t_active_log_tests";
  std::filesystem::remove_all(dir, ec);
  std::filesystem::create_directories(dir, ec);

  Touch(dir / "ssf2t_active_log_test_001.log");
  Touch(dir / "ssf2t_active_log_test_002.log");

  std::printf("no active log before a session log is attached\n");
  CHECK(ssf2t::ActiveLogFile().empty());

  const std::filesystem::path active = dir / "ssf2t_active_log_test_003.log";
  std::printf("active log is the run's own file, not the newest existing one\n");
  CHECK(ssf2t::AttachSessionLog(active));
  const std::filesystem::path detected = ssf2t::ActiveLogFile();
  std::printf("  active log: %s\n", detected.string().c_str());
  CHECK(detected == active);
  CHECK(detected != dir / "ssf2t_active_log_test_002.log");
  CHECK(std::filesystem::exists(active));

  std::printf("a second attach is refused and keeps the first file\n");
  CHECK(!ssf2t::AttachSessionLog(dir / "other.log"));
  CHECK(ssf2t::ActiveLogFile() == active);

  std::printf("a closed log takes no more lines\n");
  REXLOG_INFO("line before the close");
  CHECK(ssf2t::CloseLogFile());
  CHECK(!ssf2t::CloseLogFile());
  CHECK(ssf2t::ActiveLogFile().empty());
  REXLOG_INFO("line after the close");
  CHECK(ReadText(active).find("line before the close") != std::string::npos);
  CHECK(ReadText(active).find("line after the close") == std::string::npos);

  std::filesystem::remove_all(dir, ec);
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
