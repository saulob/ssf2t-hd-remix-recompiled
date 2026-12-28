#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include <rex/logging/logger.h>

namespace ssf2t::test {

// Counts the runtime's log by kind of line, for a suite that repeats the same work thousands of times. A warning or an
// error the suite did not declare is printed at once and counts as unexpected. Its memory and its text have a limit.
class LogDigest : public rex::log::ILogSink {
 public:
  using Level = rex::log::Level;
  using Print = std::function<void(const std::string&)>;
  struct Limits {
    size_t kinds = 24;
    size_t printed = 8;
    size_t text = 160;
  };

  LogDigest() : LogDigest(Limits{}, PrintLine) {}
  LogDigest(Limits limits, Print print) : limits_(limits), print_(std::move(print)) {}

  // Lines of `level` with `part` belong to the scenario. The suite compares Seen with the number it needs.
  void Declare(Level level, std::string part) {
    std::lock_guard lock(mutex_);
    declared_.push_back({level, std::move(part)});
  }

  void Write(const rex::log::Message& message) override {
    std::lock_guard lock(mutex_);
    ++total_;
    bool declared = false;
    for (Declared& known : declared_) {
      if (known.level != message.level || message.text.find(known.part) == std::string_view::npos) continue;
      ++known.seen;
      declared = true;
    }
    if (!declared && message.level >= Level::kWarn) Unexpected(message);
    Count(message);
  }
  void Flush() override {}

  uint64_t Total() const { return Read(total_); }
  uint64_t Unexpected() const { return Read(unexpected_); }
  uint64_t FirstUnexpected() const { return Read(first_unexpected_); }  // its place in the log, from 1; 0 for none

  uint64_t Seen(std::string_view part) const {
    std::lock_guard lock(mutex_);
    for (const Declared& known : declared_) {
      if (known.part == part) return known.seen;
    }
    return 0;
  }

  size_t StoredBytes() const {
    std::lock_guard lock(mutex_);
    size_t bytes = kinds_.capacity() * sizeof(Kind);
    for (const Kind& kind : kinds_) bytes += kind.key.capacity() + kind.first.capacity() + kind.last.capacity();
    return bytes;
  }

  std::string Summary() const {
    std::lock_guard lock(mutex_);
    std::string out = "log: " + std::to_string(total_) + " lines, " + std::to_string(unexpected_) + " unexpected";
    if (unexpected_) out += ", the first is line " + std::to_string(first_unexpected_);
    out += "\n";
    for (const Kind& kind : kinds_) {
      out += "  " + std::to_string(kind.count) + " x " + kind.first + "\n";
      if (kind.last != kind.first) out += "    last: " + kind.last + "\n";
    }
    if (other_) out += "  " + std::to_string(other_) + " x lines of other kinds\n";
    return out;
  }

 private:
  struct Declared {
    Level level;
    std::string part;
    uint64_t seen = 0;
  };
  struct Kind {
    std::string key;
    std::string first;
    std::string last;
    uint64_t count = 0;
  };

  static void PrintLine(const std::string& line) {
    std::fwrite(line.data(), 1, line.size(), stdout);
    std::fflush(stdout);
  }

  uint64_t Read(const uint64_t& value) const {
    std::lock_guard lock(mutex_);
    return value;
  }

  std::string Line(const rex::log::Message& message) const {
    std::string line{rex::log::LevelLetter(message.level), ' '};
    return line.append(message.category).append(" ").append(message.text.substr(0, limits_.text));
  }

  // Lines that differ in their numbers and addresses alone are of one kind.
  static std::string Key(const std::string& line) {
    std::string key;
    const auto hex = [](char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; };
    for (size_t at = 0; at < line.size();) {
      size_t end = at;
      while (end < line.size() && std::isalnum(static_cast<unsigned char>(line[end]))) ++end;
      if (end == at) {
        key += line[at++];
        continue;
      }
      const std::string word = line.substr(at, end - at);
      const bool digits = std::ranges::any_of(word, [](char c) { return c >= '0' && c <= '9'; });
      const std::string_view number = word.starts_with("0x") ? std::string_view(word).substr(2) : std::string_view(word);
      key += digits && std::ranges::all_of(number, hex) ? "#" : word;
      at = end;
    }
    return key;
  }

  void Unexpected(const rex::log::Message& message) {
    if (++unexpected_ == 1) first_unexpected_ = total_;
    if (unexpected_ <= limits_.printed) {
      print_("unexpected line " + std::to_string(total_) + ", thread " + std::to_string(message.thread_id) + ": " +
             Line(message) + "\n");
    }
  }

  void Count(const rex::log::Message& message) {
    std::string line = Line(message);
    std::string key = Key(line);
    const auto known = std::ranges::find(kinds_, key, &Kind::key);
    if (known != kinds_.end()) {
      ++known->count;
      known->last = std::move(line);
    } else if (kinds_.size() < limits_.kinds) {
      kinds_.push_back({std::move(key), line, line, 1});
    } else {
      ++other_;
    }
  }

  const Limits limits_;
  const Print print_;
  mutable std::mutex mutex_;
  std::vector<Declared> declared_;
  std::vector<Kind> kinds_;
  uint64_t total_ = 0;
  uint64_t other_ = 0;
  uint64_t unexpected_ = 0;
  uint64_t first_unexpected_ = 0;
};

}  // namespace ssf2t::test
