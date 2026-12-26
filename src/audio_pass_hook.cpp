#include <cstdint>
#include <thread>

#include <rex/kernel/object/kernel_thread.h>
#include <rex/ppc/hook.h>

#include "audio_pass.h"
#include "audio_progress.h"
#include "guest_memory.h"
#include "title_update_image.h"

namespace {

// A stop request leaves the wait as an exception.
struct AudioPassWait {
  AudioPassWait() { ssf2t::g_audio_progress.waiting.fetch_add(1, std::memory_order_relaxed); }
  ~AudioPassWait() { ssf2t::g_audio_progress.waiting.fetch_sub(1, std::memory_order_relaxed); }
  AudioPassWait(const AudioPassWait&) = delete;
  AudioPassWait& operator=(const AudioPassWait&) = delete;
};

void BlockAtAudioPass(const uint32_t* word, uint32_t seen) {
  if (ssf2t::BlockWhileWordHolds(word, seen, ssf2t::kAudioPassBlockMs) == ssf2t::GpuBlockResult::kFailed) {
    std::this_thread::yield();
  }
  rex::kernel::KernelThread::CheckStop();
}

template <typename G, typename Wait>
void MeetAtStageEnd(PPCContext& ctx, uint8_t* base, Wait&& wait) {
  const uint8_t* engine = ssf2t::GuestHost(base, ctx.r3.u32);
  if (ssf2t::LoadBE32(engine, ssf2t::kAudioThreadCount) == 0) {
    return;
  }
  uint32_t everybody = 0;
  for (uint32_t i = 0; i < ssf2t::kConsoleProcessors; ++i) {
    everybody |= uint32_t(ssf2t::LoadBE32(engine, ssf2t::kAudioThreads + i * 4) != 0) << i;
  }
  const uint32_t mark = 1u << *ssf2t::GuestHost(base, ctx.r13.u32 + ssf2t::kCurrentProcessor);
  const bool once_a_pass = uint32_t(ctx.lr) == G::kFirstMeetingReturn;
  const AudioPassWait waiting;
  if (ssf2t::MeetAtAudioPass(reinterpret_cast<uint32_t*>(ssf2t::GuestHost(base, ctx.r4.u32)), mark, everybody, wait,
                             ssf2t::WakeAudioPass) &&
      once_a_pass) {
    ssf2t::g_audio_progress.Pass(ssf2t::AudioClockMs());
  }
}

}  // namespace

REX_HOOK_RAW(base013_sub_839CB4B8) { MeetAtStageEnd<ssf2t::Base013AudioPass>(ctx, base, BlockAtAudioPass); }

#if SSF2T_TITLE_UPDATE_IMAGE
REX_HOOK_RAW(tu023_sub_839CBC70) { MeetAtStageEnd<ssf2t::TitleUpdate023AudioPass>(ctx, base, BlockAtAudioPass); }
#endif
