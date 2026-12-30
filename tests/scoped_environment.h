#pragma once

// An environment variable that holds UTF-8 text during one test, as the system gives it to a program.

#include <cstdlib>
#include <filesystem>
#include <string>
#include <utility>

#include "local_session.h"

namespace ssf2t::test {

class ScopedEnvironment {
 public:
  ScopedEnvironment(std::string name, const std::string& utf8)
      : name_(std::move(name)), before_(local_session::EnvironmentUtf8(name_.c_str())) {
    Set(utf8);
  }
  ~ScopedEnvironment() { Set(before_); }
  ScopedEnvironment(const ScopedEnvironment&) = delete;
  ScopedEnvironment& operator=(const ScopedEnvironment&) = delete;

 private:
  void Set(const std::string& utf8) const {
#if defined(_WIN32)
    // Fails for text outside the code page, after the wide variable is already set.
    (void)_wputenv_s(std::wstring(name_.begin(), name_.end()).c_str(),
                     std::filesystem::path(std::u8string(utf8.begin(), utf8.end())).c_str());
#else
    if (utf8.empty()) unsetenv(name_.c_str());
    else setenv(name_.c_str(), utf8.c_str(), 1);
#endif
  }

  std::string name_;
  std::string before_;
};

}  // namespace ssf2t::test
