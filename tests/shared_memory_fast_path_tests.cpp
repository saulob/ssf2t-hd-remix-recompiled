// Shared memory valid-page fast path of the ReXGlue runtime (SharedMemory::RequestRanges): every range is allocated
// first, and a request whose pages are all valid returns before taking the page lock. The page test, the allocation step,
// the invalidation that clears a valid bit and the publication ordering are mirrored here; the request itself runs only
// with a GPU, so the SDK source is inspected for the wiring.
// Run: ssf2t_shared_memory_fast_path_tests

#include <atomic>
#include <cstdio>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "sdk_source.h"

namespace {

int g_failures = 0;
int g_checks = 0;

#define CHECK(cond)                                                 \
  do {                                                              \
    ++g_checks;                                                     \
    if (!(cond)) {                                                  \
      ++g_failures;                                                 \
      std::printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
    }                                                               \
  } while (0)

bool Has(const std::string& text, const char* needle) {
  return text.find(needle) != std::string::npos;
}

// The geometry used here (the real one is a 512 MB buffer, 4 KB pages and 16-bit blocks of 64
// pages).
constexpr uint32_t kPageLog2 = 12;
constexpr uint32_t kBufferLog2 = 22;
constexpr uint32_t kBufferSize = 1u << kBufferLog2;
constexpr uint32_t kPageCount = kBufferSize >> kPageLog2;
constexpr uint32_t kBlockCount = kPageCount / 64;
constexpr uint32_t kSparseGranularityLog2 = 20;
constexpr uint32_t kAllocationCount = kBufferSize >> kSparseGranularityLog2;

bool AnyUnset(const std::vector<uint64_t>& bits, uint32_t first, uint32_t count) {
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t bit = first + i;
    if (!((bits[bit >> 6] >> (bit & 63)) & 1)) {
      return true;
    }
  }
  return false;
}

void SetBits(std::vector<uint64_t>& bits, uint32_t first, uint32_t count, bool value) {
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t bit = first + i;
    const uint64_t mask = uint64_t(1) << (bit & 63);
    if (value) {
      bits[bit >> 6] |= mask;
    } else {
      bits[bit >> 6] &= ~mask;
    }
  }
}

// Mirrors SharedMemory::AreAllPagesValidUnlocked.
bool AreAllPagesValid(const std::vector<uint64_t>& valid, uint32_t start, uint32_t length) {
  const uint32_t page_first = start >> kPageLog2;
  const uint32_t page_last = (start + length - 1) >> kPageLog2;
  const uint32_t block_first = page_first >> 6;
  const uint32_t block_last = page_last >> 6;
  for (uint32_t block = block_first; block <= block_last; ++block) {
    uint64_t needed = UINT64_MAX;
    if (block == block_first) {
      needed &= ~((uint64_t(1) << (page_first & 63)) - 1);
    }
    if (block == block_last && (page_last & 63) != 63) {
      needed &= (uint64_t(1) << ((page_last & 63) + 1)) - 1;
    }
    if ((valid[block] & needed) != needed) {
      return false;
    }
  }
  return true;
}

std::vector<uint64_t> AllValidPages() { return std::vector<uint64_t>(kBlockCount, UINT64_MAX); }
std::vector<uint64_t> AllAllocated() {
  return std::vector<uint64_t>((kAllocationCount + 63) / 64, UINT64_MAX);
}

// Mirrors the start of SharedMemory::RequestRanges; returns whether it ends without taking the lock.
bool Request(const std::vector<uint64_t>& valid, std::vector<uint64_t>& allocated, bool sparse,
             std::initializer_list<std::pair<uint32_t, uint32_t>> ranges) {
  for (const auto& [start, length] : ranges) {
    if (length && (start > kBufferSize || (kBufferSize - start) < length)) {
      return false;
    }
  }
  bool all_valid = true;
  for (const auto& [start, length] : ranges) {
    if (!length) {
      continue;
    }
    if (sparse) {
      const uint32_t first = start >> kSparseGranularityLog2;
      SetBits(allocated, first, ((start + length - 1) >> kSparseGranularityLog2) - first + 1, true);
    }
    all_valid = all_valid && AreAllPagesValid(valid, start, length);
  }
  return all_valid;
}

bool Request(const std::vector<uint64_t>& valid, std::initializer_list<std::pair<uint32_t, uint32_t>> ranges) {
  std::vector<uint64_t> none;
  return Request(valid, none, false, ranges);
}

void TestAllPagesValid() {
  std::printf("all pages valid and allocated takes the fast path\n");
  const std::vector<uint64_t> valid = AllValidPages();
  // Empty ranges are skipped and an empty request is valid.
  CHECK(Request(valid, {}));
  CHECK(Request(valid, {{0, 0}, {1000, 0}}));
  // A single page, a whole non-adjacent page, and a range covering whole blocks.
  CHECK(Request(valid, {{0, 1}}));
  CHECK(Request(valid, {{kBufferSize - 1, 1}}));
  CHECK(Request(valid, {{0, kBufferSize}}));
  CHECK(Request(valid, {{4096, 40000}}));
}

void TestInvalidPageFallsBack() {
  std::printf("one invalid page falls back\n");
  std::vector<uint64_t> valid = AllValidPages();
  const uint32_t first = 4096 >> kPageLog2;
  CHECK(Request(valid, {{4096, 40000}}));
  SetBits(valid, first + 4, 1, false);
  CHECK(!Request(valid, {{4096, 40000}}));
  // An invalid page outside the requested pages does not matter.
  SetBits(valid, first + 4, 1, true);
  SetBits(valid, first + 30, 1, false);
  CHECK(Request(valid, {{4096, 4000}}));
}

void TestUnallocatedRangeIsAllocated() {
  std::printf("a valid but unallocated range is allocated before the fast path returns\n");
  std::vector<uint64_t> valid = AllValidPages();
  std::vector<uint64_t> allocated = AllAllocated();
  const uint32_t allocation = 4096 >> kSparseGranularityLog2;
  SetBits(allocated, allocation, 1, false);
  SetBits(allocated, allocation + 2, 1, false);
  CHECK(Request(valid, allocated, true, {{4096, 40000}}));
  CHECK(!AnyUnset(allocated, allocation, 1));
  // An allocation outside the range is left alone.
  CHECK(AnyUnset(allocated, allocation + 2, 1));
  // An invalid earlier range does not stop the allocation of a later one.
  SetBits(valid, 4096 >> kPageLog2, 1, false);
  CHECK(!Request(valid, allocated, true, {{4096, 4096}, {(allocation + 2) << kSparseGranularityLog2, 4096}}));
  CHECK(!AnyUnset(allocated, allocation + 2, 1));
}

void TestInvalidation() {
  std::printf("invalidation makes the next request take the normal path\n");
  std::vector<uint64_t> valid = AllValidPages();
  CHECK(Request(valid, {{8192, 20000}}));
  // The invalidation callback clears the written pages, so the same request now takes the lock.
  SetBits(valid, 8192 >> kPageLog2, 1, false);
  CHECK(!Request(valid, {{8192, 20000}}));
  // Re-uploaded (valid again) the fast path is taken again.
  SetBits(valid, 8192 >> kPageLog2, 1, true);
  CHECK(Request(valid, {{8192, 20000}}));
}

void TestPartialBlocks() {
  std::printf("pages outside the range in the same blocks do not matter\n");
  const std::vector<uint64_t> zero_blocks(kBlockCount, 0);
  const uint32_t start = (3 << 6) + 20;
  const uint32_t end = (5 << 6) + 40;
  // Only the requested pages are considered: everything else is invalid.
  std::vector<uint64_t> partial = zero_blocks;
  SetBits(partial, start, end - start + 1, true);
  CHECK(Request(partial, {{start << kPageLog2, (end - start + 1) << kPageLog2}}));
  // One requested page within the range is invalid.
  SetBits(partial, (4 << 6) + 1, 1, false);
  CHECK(!Request(partial, {{start << kPageLog2, (end - start + 1) << kPageLog2}}));
}

void TestSpanningGroups() {
  std::printf("a range spanning multiple groups behaves correctly\n");
  std::vector<uint64_t> valid = AllValidPages();
  const uint32_t start = (2 << 6) + 5;
  const uint32_t end = (7 << 6) + 9;
  const uint32_t length = (end - start + 1) << kPageLog2;
  CHECK(Request(valid, {{start << kPageLog2, length}}));
  // A page in a middle block is invalid.
  SetBits(valid, (4 << 6) + 33, 1, false);
  CHECK(!Request(valid, {{start << kPageLog2, length}}));
  // A range ending exactly at the end of the buffer, and two separate ranges at once.
  SetBits(valid, (4 << 6) + 33, 1, true);
  CHECK(Request(valid, {{kBufferSize - 16384, 16384}}));
  CHECK(Request(valid, {{0, 4096}, {kBufferSize - 4096, 4096}}));
  // Out of bounds.
  CHECK(!Request(valid, {{kBufferSize, 1}}));
  CHECK(!Request(valid, {{kBufferSize - 1, 2}}));
}

void TestPublicationOrdering() {
  std::printf("validity publication ordering\n");
  // Clears come from any thread under the lock and only the GPU thread sets bits, so the fast path reads with a relaxed
  // load. A reader never sees a page become valid again once a clear has been observed.
  std::atomic<uint64_t> valid{UINT64_MAX};
  std::atomic<bool> done{false};
  std::atomic<int> resurrected{0};
  std::thread writer([&] {
    for (uint32_t bit = 0; bit < 64; ++bit) {
      valid.fetch_and(~(uint64_t(1) << bit), std::memory_order_relaxed);
      std::this_thread::yield();
    }
    done.store(true, std::memory_order_release);
  });
  std::vector<std::thread> readers;
  for (int r = 0; r < 4; ++r) {
    readers.emplace_back([&] {
      uint64_t saw_invalid = 0;
      while (!done.load(std::memory_order_acquire)) {
        const uint64_t page = valid.load(std::memory_order_relaxed);
        const uint64_t newly_invalid = saw_invalid & page;
        if (newly_invalid) {
          resurrected.fetch_add(1, std::memory_order_relaxed);
        }
        saw_invalid |= ~page;
        std::this_thread::yield();
      }
    });
  }
  writer.join();
  for (std::thread& reader : readers) {
    reader.join();
  }
  CHECK(resurrected.load() == 0);
}

void TestSdkSource() {
  const std::filesystem::path sdk = ssf2t::test::SdkSource(SSF2T_SOURCE_DIR);
  if (sdk.empty()) {
    std::printf("note: the SDK source is not on this machine, its fast path is not checked\n");
    return;
  }
  std::printf("SDK fast path and wiring\n");
  const std::string source = ssf2t::test::ReadUnixText(sdk / "src/gpu/xenos/shared_memory.cpp");
  const size_t request = source.find("bool SharedMemory::RequestRanges(");
  const std::string body = source.substr(request, source.find("\n}\n", request) - request);
  const size_t allocate = body.find("if (!AllocateHostGPUMemory(start, length)) {");
  const size_t test = body.find("all_valid = AreAllPagesValidUnlocked(start, length);");
  const size_t fast_return = body.find("if (all_valid) {\n    return true;");
  const size_t lock = body.find("Acquire()");
  CHECK(request != std::string::npos && allocate != std::string::npos && test != std::string::npos);
  CHECK(fast_return != std::string::npos && allocate < test && test < fast_return);
  CHECK(lock == std::string::npos || fast_return < lock);
  CHECK(Has(source, "std::atomic_ref<u64>(system_page_flags_valid_[i]).load(std::memory_order_relaxed);"));
  CHECK(Has(source, "std::atomic_ref<u64>(bits).store(value, std::memory_order_relaxed);"));
}

}  // namespace

int main() {
  TestAllPagesValid();
  TestInvalidPageFallsBack();
  TestUnallocatedRangeIsAllocated();
  TestInvalidation();
  TestPartialBlocks();
  TestSpanningGroups();
  TestPublicationOrdering();
  TestSdkSource();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
