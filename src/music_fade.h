#pragma once

#include <algorithm>

namespace ssf2t {

// A gain that falls to zero over kSeconds. It knows neither the music nor why it ends.
class MusicFade {
 public:
  static constexpr double kSeconds = 1.5;
  static constexpr double kLongestStep = 0.1;
  static constexpr double kShortestLimit = 1.0 / 60.0;
  // Longer without an update is a game that stopped, not one that is slow.
  static constexpr double kSuspended = 0.75;

  void Start() { *this = {}; }

  // Time beyond one step is kept and paid back over the next updates, at most twice as fast as they come.
  void Advance(double seconds) {
    if (seconds > kSuspended) seconds = kShortestLimit;
    seconds = std::max(seconds, 0.0);
    owed_ += seconds;
    const double step = std::min(owed_, std::clamp(2.0 * seconds, kShortestLimit, kLongestStep));
    owed_ -= step;
    elapsed_ = std::min(elapsed_ + step, kSeconds);
  }

  // The tolerance absorbs the sum of many small steps.
  bool finished() const { return elapsed_ >= kSeconds - 1e-9; }
  double elapsed() const { return elapsed_; }

  // Loudness follows roughly the square of the time left, so the fall sounds even.
  double gain() const {
    const double left = finished() ? 0.0 : 1.0 - elapsed_ / kSeconds;
    return left * left;
  }

 private:
  double elapsed_ = 0.0;
  double owed_ = 0.0;
};

}  // namespace ssf2t
