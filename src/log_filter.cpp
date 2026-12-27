#include "log_filter.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string_view>
#include <utility>

#include <rex/logging/logger.h>

#include "port_settings.h"

namespace ssf2t {
namespace {

// Informational lines kept in Minimal mode: the first-line facts a failure report needs.
constexpr std::string_view kEssentialInfo[] = {
    "Super Street Fighter II Turbo HD Remix port ",
    "Build:",
    "Launcher Display:",
    "Launcher Gameplay:",
    "Launcher Graphics:",
    "Runtime ",
    "User data:",
    "Player settings:",
    "Game files:",
    "File picker:",
    "Game license:",
    "Purchase screens:",
    "Title Update",
    "network smoothing row",
    "online_match refused",
    "online_match ended",
    "Graphics card:",
    "Audio output:",
    "Internal render resolution:",
    "Language:",
    "DXGI adapter:",
    "Vulkan device:",
    "Swap chain:",
    "Vulkan instance API version",
    "SDL video driver:",
    "Windows crash reporting enabled for current log.",
    "Linux crash reporting enabled for current log.",
    "Execution complete: clean exit",
    "Window closing",
    "Title terminated",
    "Launcher closed",
    "Process ",
    "Restart:",
    "Startup:",
};

// Routine lines stop at this size, so a session left running cannot fill the disk; warnings go on to twice the size.
constexpr uint64_t kMaxLogBytes = 100ull * 1024 * 1024;

// The logger calls Write under its sink lock, so the file sink needs no lock of its own.
class SessionLogSink final : public rex::log::ILogSink {
 public:
  explicit SessionLogSink(std::unique_ptr<rex::log::LogFileSink> file) : file_(std::move(file)) {}

  void SetMinimal(bool minimal) { minimal_.store(minimal, std::memory_order_release); }
  bool minimal() const { return minimal_.load(std::memory_order_acquire); }
  const std::filesystem::path& path() const { return file_->GetPath(); }

  void Write(const rex::log::Message& message) override {
    if (minimal() && !ShouldLogInMinimalMode(message.level, message.category, message.text)) {
      return;
    }
    if (written_ >= 2 * kMaxLogBytes || (written_ >= kMaxLogBytes && message.level < rex::log::Level::kWarn)) {
      return;
    }
    written_ += message.text.size() + kLineOverhead;
    file_->Write(message);
  }

  void Flush() override { file_->Flush(); }

 private:
  static constexpr uint64_t kLineOverhead = 48;

  std::unique_ptr<rex::log::LogFileSink> file_;
  uint64_t written_ = 0;
  std::atomic<bool> minimal_{false};
};

std::mutex g_mutex;
std::unique_ptr<SessionLogSink> g_sink;
rex::ScopeGuard g_guard;

}  // namespace

bool ShouldLogInMinimalMode(rex::log::Level level, std::string_view category, std::string_view message) {
  if (level >= rex::log::Level::kWarn) {
    return true;
  }
  if (level < rex::log::Level::kInfo) {
    return false;
  }
  if (category == "gpu" && message.starts_with("DXGI adapter:")) {
    return true;
  }
  for (const std::string_view prefix : kEssentialInfo) {
    if (message.starts_with(prefix)) {
      return true;
    }
  }
  return false;
}

bool DetailedLoggingEnabled() { return Settings().detailed_logging.Get(); }

bool AttachSessionLog(const std::filesystem::path& file) {
  std::lock_guard lock(g_mutex);
  if (g_sink) {
    return false;
  }
  rex::log::LineFormat format;
  format.timestamp = rex::log::TimestampStyle::kDateTime;
  format.category = true;
  format.thread = true;
  format.color = false;
  auto opened = rex::log::LogFileSink::Open(file, format);
  if (!opened) {
    return false;
  }
  g_sink = std::make_unique<SessionLogSink>(std::move(*opened));
  g_sink->SetMinimal(!DetailedLoggingEnabled());
  g_guard = REX_LOGGER().AddSink(*g_sink);
  return true;
}

void ApplyDetailedLogging() {
  const bool minimal = !DetailedLoggingEnabled();
  std::lock_guard lock(g_mutex);
  if (g_sink) {
    g_sink->SetMinimal(minimal);
  }
}

bool MinimalLogFilterInstalled() {
  std::lock_guard lock(g_mutex);
  return g_sink != nullptr && g_sink->minimal();
}

bool CloseLogFile() {
  std::unique_ptr<SessionLogSink> sink;
  rex::ScopeGuard guard;
  {
    std::lock_guard lock(g_mutex);
    sink = std::move(g_sink);
    guard = std::move(g_guard);
  }
  if (!sink) {
    return false;
  }
  // Removing the sink waits for a line being written, so it is destroyed only once no thread can reach it.
  guard.Reset();
  sink->Flush();
  return true;
}

std::filesystem::path SessionLogFile() {
  std::lock_guard lock(g_mutex);
  return g_sink ? g_sink->path() : std::filesystem::path{};
}

}  // namespace ssf2t
