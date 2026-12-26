// Included once per copy of the excerpts, inside a namespace of rex::gpu. SSF2T_FENCE_CODE names the copy.

using namespace rex::xenos;
using ssf2t::GpuBlockResult;
using ssf2t::test::Check;

struct Clock {
  static u64 QueryGuestTickCount() { return 7; }
};

struct Wake {
  const void* address;
  u32 value;
};
std::vector<Wake> g_wakes;

void WakeGuestWordWaiters(const void* host_address) {
  g_wakes.push_back({host_address, LoadRaw(host_address)});
  rex::gpu::WakeGuestWordWaiters(host_address);
}

void WarnIfStoreFailed(const rex::Result<void>& stored, u32) { Check(bool(stored), "a store lands in memory"); }

// Stands for the command processor thread's handle: replacing it joins the thread.
struct ScopeGuard {
  std::thread thread;
  ScopeGuard() = default;
  explicit ScopeGuard(std::thread started) : thread(std::move(started)) {}
  ScopeGuard& operator=(ScopeGuard&& other) {
    if (thread.joinable()) thread.join();
    thread = std::move(other.thread);
    return *this;
  }
  ~ScopeGuard() {
    if (thread.joinable()) thread.join();
  }
};

// The members the excerpted functions use.
class CommandProcessor {
 public:
  static constexpr u32 kGPUClocksPerGuestTick = 10;
  struct RegisterFile {
    std::array<u32, 0x6000> values{};
  };
  struct Event {
    void Set() {}
  };
  struct VSync {
    bool IsVSyncEnabled() const { return false; }
  };

  explicit CommandProcessor(rex::IPhysicalMemory& memory) : physical_memory_(memory) {}

  void PublishReadPointer(u32 index);
  void WriteRegister(u32 index, u32 value);
  void StorePacketDword(u32 address, u32 value);
  bool Dispatch(u32 opcode, memory::RingBuffer* reader, u32 packet, u32 count);
  bool ExecutePacketType3_REG_TO_MEM(memory::RingBuffer* reader, u32 packet, u32 count);
  bool ExecutePacketType3_MEM_WRITE(memory::RingBuffer* reader, u32 packet, u32 count);
  bool ExecutePacketType3_COND_WRITE(memory::RingBuffer* reader, u32 packet, u32 count);
  bool ExecutePacketType3_EVENT_WRITE(memory::RingBuffer* reader, u32 packet, u32 count);
  bool ExecutePacketType3_EVENT_WRITE_SHD(memory::RingBuffer* reader, u32 packet, u32 count);
  void WaitForRegisterOrMemory(memory::RingBuffer* reader, bool is_memory, u32 poll_reg_addr, u32 wait_function,
                               u32 ref, u32 mask, u32 wait);
  void Shutdown();

  u32 ReadRegisterValue(u32 index) const { return register_file_->values[index]; }
  void OnPacketMemoryWrite(u32, u32) {}
  void PollBackgroundWork() {}
  void PrepareForWait(bool, u32, u32) {
    if (on_wait) on_wait();
  }
  void ReturnFromWait(bool, u32, u32) {}
  void SyncCoherency() {}

  std::function<void()> on_wait;
  rex::IPhysicalMemory& physical_memory_;
  std::unique_ptr<RegisterFile> register_file_ = std::make_unique<RegisterFile>();
  u32 read_ptr_writeback_ptr_ = 0;
  u32 read_ptr_published_ = 0;
  u32 primary_packet_start_ = 0;
  memory::RingBuffer* primary_reader_ = nullptr;
  std::atomic<bool> worker_running_{true};
  std::unique_ptr<rex::platform::Event> guest_progress_event_;
  std::unique_ptr<Event> write_ptr_index_event_ = std::make_unique<Event>();
  VSync vsync_;
  VSync* graphics_system_ = &vsync_;
  ScopeGuard worker_thread_;
};

#include SSF2T_FENCE_CODE

bool Run(CommandProcessor& processor, u32 opcode, std::initializer_list<u32> body) {
  std::array<u32, 16> ring{};
  size_t at = 0;
  for (u32 dword : body) ring[at++] = rex::byte_swap(dword);
  memory::RingBuffer reader(reinterpret_cast<u8*>(ring.data()), sizeof(ring));
  return processor.Dispatch(opcode, &reader, 0, u32(body.size()));
}

// The word held kOldWord before its packet ran.
void CheckFence(const std::string& path, u32 address, u32 expected) {
  bool woken = false;
  bool after_store = true;
  for (const Wake& wake : g_wakes) {
    if (wake.address == g_memory.Word(address)) {
      woken = true;
      after_store = after_store && wake.value == rex::byte_swap(expected);
    }
  }
  Check(rex::byte_swap(LoadRaw(g_memory.Word(address))) == expected, (path + ": published").c_str());
  Check(woken, (path + ": the waiter is woken").c_str());
  Check(after_store, (path + ": woken after the store").c_str());
}

// Every packet and writeback that stores a word the guest can wait on. The low bits 2 keep the value's byte order.
void CheckWrites() {
  CommandProcessor processor(g_memory);
  auto& registers = processor.register_file_->values;
  g_memory.Reset();
  g_wakes.clear();

  registers[0x10] = 0x12345678;
  Run(processor, PM4_REG_TO_MEM, {0x10, 0x100 | 2});
  CheckFence("register to memory", 0x100, 0x12345678);

  Run(processor, PM4_MEM_WRITE, {0x110 | 2, 0x22, 0x33});
  CheckFence("memory write", 0x110, 0x22);
  CheckFence("memory write", 0x114, 0x33);

  Run(processor, PM4_COND_WRITE, {0x100 | 0x7, 0x10, 0, 0, 0x120 | 2, 0x44});
  CheckFence("conditional write", 0x120, 0x44);

  registers[std::to_underlying(Register::SCRATCH_UMSK)] = 1;
  registers[std::to_underlying(Register::SCRATCH_ADDR)] = 0x130;
  Run(processor, PM4_COND_WRITE, {0x7, 0x10, 0, 0, std::to_underlying(Register::SCRATCH_REG0), 0x55});
  CheckFence("scratch register", 0x130, 0x55);

  Run(processor, PM4_EVENT_WRITE_SHD, {CACHE_FLUSH_TS, 0x140 | 2, 0x66});
  CheckFence("shader done fence", 0x140, 0x66);

  Run(processor, PM4_EVENT_WRITE_SHD, {0x80000000u | CACHE_FLUSH_TS, 0x150 | 2, 0});
  CheckFence("shader done counter", 0x150, 7 * CommandProcessor::kGPUClocksPerGuestTick);

  processor.read_ptr_writeback_ptr_ = 0x160;
  processor.PublishReadPointer(0x77);
  CheckFence("read pointer", 0x160, 0x77);
}

// The guest reads the fence, the command processor writes and wakes it, and only then does the guest block.
void CheckLateBlock() {
  CommandProcessor processor(g_memory);
  g_memory.Reset();
  const u32 seen = LoadRaw(g_memory.Word(0x170));
  Run(processor, PM4_MEM_WRITE, {0x170 | 2, 0x88});
  Check(BlockWhileWordHolds(g_memory.Word(0x170), seen, 2000) == GpuBlockResult::kReturned,
        "a fence written before the block is not slept through");
}

// The word never changes, so only the runtime's wake can release the thread.
void CheckRuntimeWake() {
  alignas(4) u32 word = kOldWord;
  std::atomic<bool> done{false};
  GpuBlockResult result = GpuBlockResult::kFailed;
  std::thread waiter([&] {
    result = BlockWhileWordHolds(&word, kOldWord, 5000);
    done = true;
  });
  while (!done) {
    rex::gpu::WakeGuestWordWaiters(&word);
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  waiter.join();
  Check(result == GpuBlockResult::kReturned, "the runtime's wake releases a blocked thread");
}

// The command processor waits on a fence nobody will write while the runtime shuts down.
void CheckShutdown() {
  CommandProcessor processor(g_memory);
  g_memory.Reset();
  std::atomic<bool> waiting{false};
  processor.on_wait = [&] { waiting = true; };
  processor.worker_thread_ = ScopeGuard(std::thread([&] {
    u32 ring = 0;
    memory::RingBuffer reader(reinterpret_cast<u8*>(&ring), sizeof(ring));
    processor.WaitForRegisterOrMemory(&reader, true, 0x180 | 2, 0x3, 0x99, 0xFFFFFFFF, 0);
  }));
  ssf2t::test::SpinUntil([&] { return waiting.load(); });

  std::atomic<bool> stopped{false};
  std::thread stopper([&] {
    processor.Shutdown();
    stopped = true;
  });
  const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (!stopped && std::chrono::steady_clock::now() < limit) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  Check(stopped, "shutdown releases the command processor's fence wait");
  if (!stopped) processor.StorePacketDword(0x180 | 2, 0x99);
  stopper.join();
}

void CheckFencePublication() {
  CheckWrites();
  CheckLateBlock();
  CheckRuntimeWake();
  CheckShutdown();
}
