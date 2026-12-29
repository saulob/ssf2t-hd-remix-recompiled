#pragma once

#include <cstdint>
#include <optional>

#include "netplay/packet.h"
#include "netplay/session.h"

namespace ssf2t::netplay {

// A held fight simulates nothing, so nothing in the game ever ends it: each stage before frame 0 gets its own time.
enum class FightStart { kNone, kWaiting, kAgreeing, kRefused };

class FightStartLimit {
 public:
  static constexpr uint64_t kWaitingMs = 60000;
  static constexpr uint64_t kAgreeingMs = 10000;
  // Long enough for both peers to exchange and log what differs.
  static constexpr uint64_t kRefusedMs = 2000;

  // Called every frame with the current stage. True once that stage has lasted too long.
  bool Expired(FightStart stage, uint64_t now_ms) {
    if (stage != stage_) {
      stage_ = stage;
      since_ms_ = now_ms;
    }
    return stage != FightStart::kNone && now_ms - since_ms_ >= LimitOf(stage);
  }

  static constexpr const char* Reason(FightStart stage) {
    switch (stage) {
      case FightStart::kRefused: return "frame0_refused";
      case FightStart::kAgreeing: return "frame0_timeout";
      default: return "peer_not_ready";
    }
  }

 private:
  static constexpr uint64_t LimitOf(FightStart stage) {
    switch (stage) {
      case FightStart::kRefused: return kRefusedMs;
      case FightStart::kAgreeing: return kAgreeingMs;
      default: return kWaitingMs;
    }
  }

  FightStart stage_ = FightStart::kNone;
  uint64_t since_ms_ = 0;
};

// A host still busy with the match before answers later; another build or game version never will.
constexpr bool RejectedForGood(SessionState state, RejectReason reason) {
  return state == SessionState::kRejected && reason != RejectReason::kBusy;
}

}  // namespace ssf2t::netplay
