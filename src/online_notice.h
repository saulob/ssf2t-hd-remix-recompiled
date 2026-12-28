#pragma once

#include <deque>
#include <string>
#include <utility>
#include <vector>

namespace ssf2t {

inline constexpr double kOnlineNoticeSeconds = 4.0;
inline constexpr size_t kMaxWaitingNotices = 3;

// The online service's notices over the running game, one at a time. A repeated one is shown once, and the oldest are
// dropped when more wait than a player would read.
class OnlineNotice {
 public:
  void Add(std::vector<std::string> notices) {
    for (std::string& notice : notices) {
      const std::string& last = waiting_.empty() ? shown_ : waiting_.back();
      if (notice.empty() || notice == last) continue;
      waiting_.push_back(std::move(notice));
      if (waiting_.size() > kMaxWaitingNotices) waiting_.pop_front();
    }
  }

  // The text to draw at `now`; empty when there is none.
  const std::string& Text(double now) {
    if (!shown_.empty() && now - shown_at_ < kOnlineNoticeSeconds) return shown_;
    shown_.clear();
    if (waiting_.empty()) return shown_;
    shown_ = std::move(waiting_.front());
    waiting_.pop_front();
    shown_at_ = now;
    return shown_;
  }

 private:
  std::deque<std::string> waiting_;
  std::string shown_;
  double shown_at_ = 0;
};

}  // namespace ssf2t
