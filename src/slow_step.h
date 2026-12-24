#pragma once

#include <chrono>
#include <string_view>

#include <rex/logging/log_category.h>

namespace ssf2t {

inline constexpr std::chrono::milliseconds kSlowStep{1000};

// Logs a startup step that kept the player waiting. `name` must outlive the object.
class SlowStep {
 public:
  explicit SlowStep(std::string_view name) : name_(name) {}
  SlowStep(const SlowStep&) = delete;
  SlowStep& operator=(const SlowStep&) = delete;
  ~SlowStep() {
    const auto taken =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start_);
    if (taken >= kSlowStep) {
      REXLOG_INFO("Startup: {} took {} ms", name_, taken.count());
    }
  }

 private:
  std::string_view name_;
  std::chrono::steady_clock::time_point start_ = std::chrono::steady_clock::now();
};

}  // namespace ssf2t
