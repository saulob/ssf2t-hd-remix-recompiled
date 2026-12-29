#pragma once

// Which controller a test instance takes. SDL names a controller by its device path, the same in both
// processes whatever order each found them in.

#include <algorithm>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "local_session.h"

namespace ssf2t::local_session {

// Two controllers that report one path cannot be told apart and are not taken.
class PadOwner {
 public:
  // `rank`: the preferred controller in path order, negative for a keyboard player. `claim` holds one against the other
  // process, letting go of the previous one, and is false when that process holds it.
  PadOwner(int rank, std::function<bool(const std::string&)> claim) : rank_(rank), claim_(std::move(claim)) {}

  void Choose(const std::vector<std::string>& connected) {
    std::vector<std::string> usable = Usable(connected);
    if (rank_ < 0 || !held_.empty()) return;
    if (size_t(rank_) < usable.size()) std::rotate(usable.begin(), usable.begin() + rank_, usable.end());
    for (const std::string& key : usable) {
      if (Take(key)) return;
    }
  }

  // Whether this player may open the controller just added; `connected` includes it. While its own is there it never
  // moves to another.
  bool Takes(const std::string& key, const std::vector<std::string>& connected) {
    const std::vector<std::string> usable = Usable(connected);
    if (rank_ < 0 || !std::ranges::binary_search(usable, key)) return false;
    if (held_ == key) return true;
    return (held_.empty() || !std::ranges::binary_search(usable, held_)) && Take(key);
  }

  const std::string& held() const { return held_; }
  bool ambiguous() const { return ambiguous_; }

 private:
  // The keys only one controller has, sorted.
  std::vector<std::string> Usable(std::vector<std::string> connected) {
    std::ranges::sort(connected);
    std::vector<std::string> usable;
    ambiguous_ = false;
    for (size_t i = 0; i < connected.size();) {
      size_t next = i + 1;
      while (next < connected.size() && connected[next] == connected[i]) ++next;
      if (next == i + 1) usable.push_back(connected[i]);
      else ambiguous_ = true;
      i = next;
    }
    return usable;
  }

  bool Take(const std::string& key) {
    if (!claim_(key)) return false;
    held_ = key;
    return true;
  }

  int rank_;
  std::function<bool(const std::string&)> claim_;
  std::string held_;
  bool ambiguous_ = false;
};

// A controller's name in the claim folder and the log; the path itself can carry a serial number.
inline std::string PadName(const std::string& key) {
  uint64_t hash = 0xcbf29ce484222325ull;
  for (const char c : key) hash = (hash ^ static_cast<unsigned char>(c)) * 0x100000001b3ull;
  std::string name = "pad-";
  for (int shift = 60; shift >= 0; shift -= 4) name += "0123456789abcdef"[(hash >> shift) & 0xF];
  return name;
}

// Claims this player's controller and keeps the program's SDL from announcing any other. Call it before anything opens
// a gamepad; returns what to log.
std::string StartPads(const Session& self);
void StopPads();
// Lets the other processes take the controller; every other one stays hidden from this program.
void ReleaseClaim();

// `start` starts the program that takes this one's place and says whether it did. That program claims the controller as
// soon as it runs, so this one lets go first. Without it this player keeps the controller.
template <typename Start>
bool HandOver(const Session* self, const Start& start) {
  if (self) ReleaseClaim();
  const bool started = start();
  if (self && !started) StartPads(*self);
  return started;
}

}  // namespace ssf2t::local_session
