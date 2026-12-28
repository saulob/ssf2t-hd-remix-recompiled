// The runtime's XMA context (src/kernel/xma/context.cpp) with a decoder and a lock the test controls, so every
// interleaving of the title and the decoder thread is exact. No audio, no window.

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

#include <rex/logging/log_category.h>
#include <rex/logging/logger.h>
#include <rex/memory.h>
#include <rex/memory/stream.h>
#include <rex/platform.h>
#include <rex/platform/perf.h>
#include <rex/platform/sync.h>
#include <rex/platform/thread.h>
#include <simde/x86/ssse3.h>

#include "sdk_component.h"

using ssf2t::test::Check;
using ssf2t::test::Gate;

namespace {

std::atomic<int> g_locks{0};
std::atomic<int> g_waiting{0};
std::atomic<int> g_decodes{0};
std::atomic<Gate*> g_decode_gate{nullptr};
thread_local Gate* t_lock_gate = nullptr;

// Stands in for the context's std::mutex.
class ProbedMutex {
 public:
  void lock() {
    ++g_locks;
    if (Gate* gate = std::exchange(t_lock_gate, nullptr)) gate->Arrive();
    if (mutex_.try_lock()) return;
    ++g_waiting;
    mutex_.lock();
    --g_waiting;
  }
  bool try_lock() { return mutex_.try_lock(); }
  void unlock() { mutex_.unlock(); }

 private:
  std::mutex mutex_;
};

}  // namespace

// The parts of libavcodec the context calls. Every frame decodes to silence.
struct AVCodec {};
struct AVPacket {
  void* buf;
  uint8_t* data;
  int size;
};
struct AVCodecContext {
  int channels;
  int sample_rate;
  int flags2;
};
struct AVFrame {
  uint8_t* data[8];
};
constexpr int AV_CODEC_ID_XMAFRAMES = 1;
constexpr int AV_CODEC_FLAG2_SKIP_MANUAL = 1;
constexpr int AV_ERROR_MAX_STRING_SIZE = 64;
#define AVERROR(e) (-(e))

AVPacket* av_packet_alloc() { return new AVPacket{}; }
void av_packet_free(AVPacket** packet) { delete std::exchange(*packet, nullptr); }
void* av_buffer_alloc(int) { return nullptr; }
AVCodec* avcodec_find_decoder(int) {
  static AVCodec codec;
  return &codec;
}
AVCodecContext* avcodec_alloc_context3(const AVCodec*) { return new AVCodecContext{}; }
void avcodec_free_context(AVCodecContext** context) { delete std::exchange(*context, nullptr); }
int avcodec_open2(AVCodecContext*, const AVCodec*, void**) { return 0; }
AVFrame* av_frame_alloc() {
  static std::array<float, 512> silence{};
  auto* frame = new AVFrame{};
  frame->data[0] = frame->data[1] = reinterpret_cast<uint8_t*>(silence.data());
  return frame;
}
void av_frame_free(AVFrame** frame) { delete std::exchange(*frame, nullptr); }
int avcodec_send_packet(AVCodecContext*, const AVPacket*) {
  ++g_decodes;
  if (Gate* gate = g_decode_gate.exchange(nullptr)) gate->Arrive();
  return 0;
}
int avcodec_receive_frame(AVCodecContext*, AVFrame*) { return 0; }
int av_strerror(int, char* text, size_t size) {
  if (size) *text = 0;
  return 0;
}

// Its own name keeps these classes apart from the ones in the runtime library the test links.
#define kernel component
namespace rex::kernel {

class GuestAddressSpace {
 public:
  uint8_t* TranslateVirtual(u32 address) { return memory.data() + address; }
  uint8_t* TranslatePhysical(u32 address) { return memory.data() + address; }
  std::vector<uint8_t> memory = std::vector<uint8_t>(0x8000);
};

}  // namespace rex::kernel

namespace std {
using ssf2t_probed_mutex = ProbedMutex;
}
#define mutex ssf2t_probed_mutex
#include "kernel/xma/context.cpp"
#undef kernel
#undef mutex

namespace {

using rex::component::XMA_CONTEXT_DATA;
using rex::component::XMAContext;

constexpr uint32_t kContext = 0x1000, kInput = 0x2000, kOutput = 0x4000;

struct Title {
  rex::component::GuestAddressSpace memory;
  XMAContext context;

  Title() {
    context.Setup(0, &memory, kContext);
    // One packet with one frame of 512 bits: the 15-bit frame length follows the 32-bit packet header.
    const uint32_t frame_length = 512u << 17;
    for (int i = 0; i < 4; ++i) memory.memory[kInput + 4 + size_t(i)] = uint8_t(frame_length >> (24 - 8 * i));
    context.SetAllocated(true);
    PrepareSound();
    g_decodes = 0;
  }

  // Writes the context the way the title does before it starts a sound.
  void PrepareSound() {
    const std::array<uint8_t, sizeof(XMA_CONTEXT_DATA)> zero{};
    XMA_CONTEXT_DATA data(zero.data());
    data.input_buffer_0_packet_count = 1;
    data.input_buffer_0_valid = 1;
    data.input_buffer_0_ptr = kInput;
    data.input_buffer_read_offset = 32;
    data.output_buffer_valid = 1;
    data.output_buffer_block_count = 16;
    data.output_buffer_ptr = kOutput;
    data.sample_rate = 3;
    data.Store(memory.TranslateVirtual(kContext));
  }
  std::vector<uint8_t> Snapshot() const { return memory.memory; }
};

// The decoder thread after it saw the context enabled and before it has the lock.
struct SweepAtLock {
  explicit SweepAtLock(Title& title)
      : thread([this, &title] {
          t_lock_gate = &gate;
          worked = title.context.Work();
        }) {
    gate.WaitArrived();
  }
  bool Finish() {
    gate.Open();
    thread.join();
    return worked;
  }
  Gate gate;
  bool worked = false;
  std::thread thread;
};

void DisabledWhileTheDecoderWaits() {
  Title title;
  title.context.Enable();
  SweepAtLock sweep(title);
  Check(title.context.Work() && g_decodes == 1, "the kick decodes the sound once");
  title.context.Disable();
  title.context.WaitIdle(false);
  title.PrepareSound();
  const auto prepared = title.Snapshot();
  const bool worked = sweep.Finish();
  Check(!worked && g_decodes == 1, "a disabled context is not decoded by a sweep that was waiting");
  Check(title.Snapshot() == prepared, "nothing writes a context after the title disabled it");
}

void DisabledBeforeAnyDecode() {
  Title title;
  title.context.Enable();
  SweepAtLock sweep(title);
  title.context.Disable();
  const auto prepared = title.Snapshot();
  Check(!sweep.Finish() && g_decodes == 0, "a context disabled before its decode is not decoded");
  Check(title.Snapshot() == prepared, "a context disabled before its decode is not written");
}

void ReleasedAndReused() {
  Title title;
  title.context.Enable();
  SweepAtLock sweep(title);
  title.context.Release();
  title.context.SetAllocated(true);
  title.PrepareSound();
  const auto prepared = title.Snapshot();
  const bool worked = sweep.Finish();
  Check(!worked && g_decodes == 0 && title.Snapshot() == prepared,
        "a context released and given to another sound is not decoded by a sweep that was waiting");
}

void ReleasedWhileEnabled() {
  Title title;
  title.context.Enable();
  title.context.Release();
  const auto released = title.Snapshot();
  Check(!title.context.Work() && title.Snapshot() == released, "a released context is not decoded");
  title.context.SetAllocated(true);
  title.PrepareSound();
  Check(!title.context.IsEnabled() && !title.context.Work() && g_decodes == 0,
        "a reused context is not enabled until the title enables it");
}

void DisabledDuringTheDecode() {
  Title title;
  Gate decoding;
  g_decode_gate = &decoding;
  title.context.Enable();
  std::thread decoder([&] { title.context.Work(); });
  decoding.WaitArrived();
  std::atomic<bool> disabled{false};
  std::vector<uint8_t> after_disable;
  std::thread guest([&] {
    title.context.Disable();
    after_disable = title.Snapshot();
    disabled = true;
  });
  ssf2t::test::SpinUntil([&] { return g_waiting == 1 || disabled; });
  Check(!disabled, "disabling waits for the decode in progress");
  decoding.Open();
  decoder.join();
  guest.join();
  Check(title.Snapshot() == after_disable, "the decode in progress ends before disabling returns");
  Check(!title.context.IsEnabled() && !title.context.Work() && g_decodes == 1, "the context stays disabled after that decode");
}

void DisabledAndEnabledAgain() {
  Title title;
  title.context.Enable();
  SweepAtLock sweep(title);
  title.context.Disable();
  title.PrepareSound();
  title.context.Enable();
  const bool swept = sweep.Finish();
  const bool kicked = title.context.Work();
  Check(swept != kicked && g_decodes == 1, "a context enabled again is decoded once, by one of the two threads");
}

void EnabledDuringTheDecode() {
  Title title;
  Gate decoding;
  g_decode_gate = &decoding;
  title.context.Enable();
  std::thread decoder([&] { title.context.Work(); });
  decoding.WaitArrived();
  std::thread guest([&] { title.context.Enable(); });
  ssf2t::test::SpinUntil([] { return g_waiting == 1; });
  decoding.Open();
  decoder.join();
  guest.join();
  title.PrepareSound();
  Check(title.context.Work() && g_decodes == 2, "an enable during a decode is not lost");
}

void Cost() {
  Title title;
  g_locks = 0;
  for (int i = 0; i < 1000; ++i) title.context.Work();
  Check(g_locks == 0, "a sweep over an idle context takes no lock");
  title.context.Enable();
  g_locks = 0;
  title.context.Work();
  Check(g_locks == 1, "a decode takes the lock once");
}

}  // namespace

int main() {
  ssf2t::test::Watchdog watchdog(std::chrono::seconds(60));
  // The audio module of the runtime registers it in the game.
  const rex::log::LogCategory* const audio[] = {&rex::log::apu};
  if (!REX_LOGGER().AddCategories(audio)) return 1;
  DisabledWhileTheDecoderWaits();
  DisabledBeforeAnyDecode();
  ReleasedAndReused();
  ReleasedWhileEnabled();
  DisabledDuringTheDecode();
  DisabledAndEnabledAgain();
  EnabledDuringTheDecode();
  Cost();
  return ssf2t::test::Finish("xma context", {
      "a disabled context is not decoded by a sweep that was waiting",
      "nothing writes a context after the title disabled it",
      "a context disabled before its decode is not decoded",
      "a context disabled before its decode is not written",
      "a context released and given to another sound is not decoded by a sweep that was waiting",
      "a reused context is not enabled until the title enables it",
  });
}
