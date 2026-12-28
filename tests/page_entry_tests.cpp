// The entry of the guest's page tables, 8 bytes since ReXGlue 0.16.1 and 16 before, and what the heaps keep in it. The
// union is copied from the SDK source without the assertion that follows it, so a wrong layout fails a check here; the
// heaps are those of the installed runtime. No window, no game files.

#include <array>
#include <cstdint>
#include <cstdio>

#include <rex/kernel/heap.h>
#include <rex/types.h>

#include "sdk_component.h"

using ssf2t::test::Check;

namespace component {
#include "page_entry.inc"
#undef u64
}  // namespace component

namespace {

using rex::kernel::BaseHeap;
using rex::kernel::HeapAllocation;

constexpr char kSize[] = "an entry takes 8 bytes";
constexpr char kWhole[] = "the fields fill the 64 bits of the entry, in order";
constexpr char kFields[] = "each field holds its largest value and leaves the others alone";
constexpr char kTables[] = "the tables of the console's memory take 8 bytes a page";
constexpr char kHeader[] = "the installed header and the installed runtime agree on the entry";
constexpr char kStates[] = "a page is reserved, committed, protected, decommitted and released";
constexpr char kNeighbours[] = "the regions on both sides of it keep their size and state";

struct Range {
  uint32_t base, size, page;
};
constexpr Range kRanges[] = {{0x00000000, 0x40000000, 0x1000},  {0x40000000, 0x3F000000, 0x10000}, {0x80000000, 0x10000000, 0x10000},
                             {0x90000000, 0x10000000, 0x1000},  {0xA0000000, 0x20000000, 0x10000}, {0xC0000000, 0x20000000, 0x1000000},
                             {0xE0000000, 0x1FD00000, 0x1000}};
constexpr uint32_t kPhysicalPages = 0x20000000 / 0x1000;  // the heap behind the last three has no address of its own
constexpr uint32_t kReadWrite = rex::kernel::kMemoryProtectRead | rex::kernel::kMemoryProtectWrite;

template <typename Entry>
std::array<uint64_t, 7> FieldsOf(const Entry& entry) {
  return {entry.base_address, entry.region_page_count, entry.allocation_protect, entry.current_protect, entry.state, entry.title, entry.reserved};
}

template <typename Entry>
void SetField(Entry& entry, size_t field, uint64_t value) {
  switch (field) {
    case 0: entry.base_address = value; break;
    case 1: entry.region_page_count = value; break;
    case 2: entry.allocation_protect = value; break;
    case 3: entry.current_protect = value; break;
    case 4: entry.state = value; break;
    case 5: entry.title = value; break;
    default: entry.reserved = value; break;
  }
}

void TestLayout() {
  using Entry = component::PageEntry;
  constexpr unsigned kBits[] = {20, 20, 4, 4, 2, 1, 13};
  Check(sizeof(Entry) == 8 && alignof(Entry) == 8, kSize);
  unsigned shift = 0;
  for (size_t field = 0; field < std::size(kBits); ++field) {
    const uint64_t most = (uint64_t(1) << kBits[field]) - 1;
    Entry entry{};
    entry.qword = 0;
    SetField(entry, field, most);
    Check(entry.qword == most << shift, kWhole);
    const auto values = FieldsOf(entry);
    for (size_t other = 0; other < values.size(); ++other) Check(values[other] == (other == field ? most : 0), kFields);
    shift += kBits[field];
  }
}

uint32_t TestTables(rex::kernel::GuestAddressSpace& memory) {
  uint32_t pages = kPhysicalPages;
  for (const Range& range : kRanges) {
    const BaseHeap* heap = memory.LookupHeap(range.base);
    // The header counts the pages by dividing the runtime's table by its own entry size.
    Check(heap && heap->GetTotalPageCount() == range.size / range.page, kHeader);
    pages += range.size / range.page;
  }
  Check(sizeof(rex::kernel::PageEntry) == 8, kHeader);
  Check(size_t(pages) * sizeof(component::PageEntry) == size_t(pages) * 8, kTables);
  return pages;
}

bool Region(BaseHeap& heap, uint32_t address, uint32_t base, uint32_t size, uint32_t state, uint32_t protect) {
  HeapAllocation info{};
  return heap.QueryRegionInfo(address, &info) && info.state == state && info.allocation_base == base &&
         info.allocation_size == size && info.protect == protect;
}

void TestVirtual(BaseHeap& heap) {
  using rex::kernel::kMemoryAllocationCommit;
  using rex::kernel::kMemoryAllocationReserve;
  const uint32_t page = heap.GetPageSize(), both = kMemoryAllocationReserve | kMemoryAllocationCommit;
  uint32_t span = 0;
  Check(heap.Alloc(page * 8, page, kMemoryAllocationReserve, kReadWrite, false, &span) && heap.Release(span), kStates);
  const uint32_t left = span, middle = span + page * 2, right = span + page * 5;
  Check(heap.AllocFixed(left, page * 2, page, both, kReadWrite) && heap.AllocFixed(right, page * 3, page, both, kReadWrite), kStates);
  const auto neighbours = [&] {
    Check(Region(heap, left, left, page * 2, both, kReadWrite) && Region(heap, right, right, page * 3, both, kReadWrite), kNeighbours);
  };
  neighbours();
  Check(heap.AllocFixed(middle, page * 3, page, kMemoryAllocationReserve, kReadWrite), kStates);
  Check(Region(heap, middle, middle, page * 3, kMemoryAllocationReserve, kReadWrite), kStates);
  neighbours();
  Check(heap.AllocFixed(middle, page * 3, page, kMemoryAllocationCommit, kReadWrite), kStates);
  Check(Region(heap, middle + page, middle, page * 3, both, kReadWrite), kStates);
  uint32_t old = 0;
  Check(heap.Protect(middle, page, rex::kernel::kMemoryProtectRead, &old) && old == kReadWrite, kStates);
  Check(Region(heap, middle, middle, page * 3, both, rex::kernel::kMemoryProtectRead), kStates);
  Check(Region(heap, middle + page, middle, page * 3, both, kReadWrite), kStates);
  neighbours();
  Check(heap.Decommit(middle + page, page), kStates);
  HeapAllocation info{};
  Check(heap.QueryRegionInfo(middle + page, &info) && info.state == kMemoryAllocationReserve, kStates);
  neighbours();
  uint32_t released = 0;
  Check(heap.Release(middle, &released) && released == page * 3, kStates);
  Check(heap.QueryRegionInfo(middle, &info) && info.state == 0 && info.region_size == page * 3, kStates);
  neighbours();
  Check(heap.Release(left) && heap.Release(right), kStates);
}

void TestPhysical(BaseHeap& heap) {
  const uint32_t page = heap.GetPageSize();
  const uint32_t both = rex::kernel::kMemoryAllocationReserve | rex::kernel::kMemoryAllocationCommit;
  uint32_t regions[3] = {};
  for (uint32_t& region : regions) Check(heap.Alloc(page * 2, page, both, kReadWrite, false, &region), kStates);
  uint32_t old = 0, now = 0;
  Check(heap.Protect(regions[1], page * 2, rex::kernel::kMemoryProtectRead, &old) && old == kReadWrite, kStates);
  Check(heap.QueryProtect(regions[1], &now) && now == rex::kernel::kMemoryProtectRead, kStates);
  Check(heap.Release(regions[1]), kStates);
  for (const uint32_t region : {regions[0], regions[2]}) Check(Region(heap, region, region, page * 2, both, kReadWrite), kNeighbours);
  Check(heap.Release(regions[0]) && heap.Release(regions[2]), kStates);
}

}  // namespace

int main() {
  ssf2t::test::Watchdog watchdog(std::chrono::seconds(100));
  TestLayout();
  rex::kernel::GuestAddressSpace memory;
  if (!memory.Initialize()) {
    std::printf("GuestAddressSpace::Initialize failed\n");
    return 2;
  }
  const uint32_t pages = TestTables(memory);
  std::printf("page tables: %u entries of %zu bytes, %zu KiB\n", pages, sizeof(rex::kernel::PageEntry),
              pages * sizeof(rex::kernel::PageEntry) / 1024);
  for (const uint32_t base : {0x00000000u, 0x40000000u}) TestVirtual(*memory.LookupHeap(base));
  for (const uint32_t base : {0xA0000000u, 0xE0000000u}) TestPhysical(*memory.LookupHeap(base));
  return ssf2t::test::Finish("page_entry", {},
                             {{"entry_of_0160", {kSize, kWhole, kTables}}, {"field_too_narrow", {kWhole, kFields}}});
}
