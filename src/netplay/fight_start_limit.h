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

// A joiner asks again while its game is held at the start and the host has not answered or is still busy: starting the
// match over would let the game run on without the other side. FightStartLimit still bounds the wait.
class HeldStartRetry {
 public:
  static constexpr uint64_t kPauseMs = 2000;

  // True while the session is this case; it is started again after each pause.
  bool Run(Session& session, bool held, bool peer_seen, uint64_t now_ms) {
    const SessionState state = session.state();
    const bool unanswered = state == SessionState::kTimedOut ||
                            (state == SessionState::kRejected && session.reject_reason() == RejectReason::kBusy);
    if (!held || peer_seen || !unanswered) {
      waiting_ = false;
      return false;
    }
    if (!waiting_) {
      waiting_ = true;
      waiting_since_ms_ = now_ms;
    }
    if (now_ms - waiting_since_ms_ >= kPauseMs) {
      waiting_ = false;
      session.Start(now_ms);
    }
    return true;
  }

 private:
  bool waiting_ = false;
  uint64_t waiting_since_ms_ = 0;
};

}  // namespace ssf2t::netplay
