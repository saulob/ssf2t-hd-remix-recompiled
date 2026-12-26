#pragma once

#include <cstdint>

#include "gpu_fence_wait.h"

namespace ssf2t {

// XAudio mixes every period on two threads that meet after each of its stages. In the game's own barrier a thread that is
// not running while the marks are clear never sees that, and both wait forever. Here every meeting also has a number.
struct Base013AudioPass {
  static constexpr uint32_t kMeet = 0x839CB4B8;
  static constexpr uint32_t kFirstMeetingReturn = 0x839CBFEC;  // the one meeting each pass has exactly once
};
struct TitleUpdate023AudioPass {
  static constexpr uint32_t kMeet = 0x839CBC70;
  static constexpr uint32_t kFirstMeetingReturn = 0x839CC75C;
};

inline constexpr uint32_t kAudioThreadCount = 304;  // in the engine
inline constexpr uint32_t kAudioThreads = 308;      // in the engine, a handle per processor of the console
inline constexpr uint32_t kConsoleProcessors = 6;
inline constexpr uint32_t kCurrentProcessor = 268;  // in the thread's processor block
inline constexpr uint32_t kAudioPassBlockMs = 2;    // how soon a waiting thread sees that it has to stop

inline constexpr uint32_t kAudioPassMarks = (1u << kConsoleProcessors) - 1;
inline constexpr uint32_t kNextAudioPass = 1u << 16;
constexpr uint32_t AudioPassNumber(uint32_t word) { return word / kNextAudioPass; }

inline uint32_t LoadAudioPass(const uint32_t* word) { return __atomic_load_n(word, __ATOMIC_ACQUIRE); }

// Leaves the mark of a thread, or begins the next meeting if everybody is here. True for the thread that did.
inline bool ArriveAtAudioPass(uint32_t* word, uint32_t mark, uint32_t everybody, uint32_t& number) {
  uint32_t seen = __atomic_load_n(word, __ATOMIC_RELAXED);
  for (;;) {
    const uint32_t marks = (seen & kAudioPassMarks) | mark;
    const bool last = (marks & everybody) == everybody;
    const uint32_t next = last ? (seen & ~kAudioPassMarks) + kNextAudioPass : seen | mark;
    if (__atomic_compare_exchange_n(word, &seen, next, false, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
      number = AudioPassNumber(seen);
      return last;
    }
  }
}

// `wait` blocks while the word holds the value it is given; it may also return early.
template <typename Wait, typename Wake>
bool MeetAtAudioPass(uint32_t* word, uint32_t mark, uint32_t everybody, Wait&& wait, Wake&& wake) {
  uint32_t number = 0;
  if (ArriveAtAudioPass(word, mark, everybody, number)) {
    wake(word);
    return true;
  }
  for (uint32_t now = LoadAudioPass(word); AudioPassNumber(now) == number; now = LoadAudioPass(word)) wait(word, now);
  return false;
}

inline void WakeAudioPass(uint32_t* word) {
#if defined(_WIN32)
  WakeByAddressAll(word);
#else
  syscall(SYS_futex, word, FUTEX_WAKE_PRIVATE, INT32_MAX, nullptr, nullptr, 0);
#endif
}

}  // namespace ssf2t
