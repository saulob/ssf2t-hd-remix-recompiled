#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include <rex/kernel/heap.h>
#include <rex/kernel/title_runtime.h>
#include <rex/ppc/hook.h>

#include "character/evil_ryu_results.h"
#include "character/fighter_identity.h"
#include "character/ultra_fighters.h"
#include "guest_memory.h"
#include "title_update_image.h"

namespace ssf2t::character {
namespace {

struct Base013Results {
  static constexpr uint32_t kMatchWinner = 0x83C133F4;
  static constexpr std::array<uint32_t, 2> kMatchCharacter = {0x83C133F0, 0x83C133EC};
  static constexpr uint32_t kLocalRecords = 0x83C235D0;
  static constexpr uint32_t kSessionRecords = 0x83C23A90;
  static constexpr uint32_t kShownRecords = 0x83C22248;
  static constexpr uint32_t kRecordBytes = 608;
};

#if SSF2T_TITLE_UPDATE_IMAGE
struct TitleUpdate023Results {
  static constexpr uint32_t kMatchWinner = 0x83C13474;
  static constexpr std::array<uint32_t, 2> kMatchCharacter = {0x83C13470, 0x83C1346C};
  static constexpr uint32_t kLocalRecords = 0x83C23690;
  static constexpr uint32_t kSessionRecords = 0x83C23DC8;
  static constexpr uint32_t kShownRecords = 0x83C222C8;
  static constexpr uint32_t kRecordBytes = 616;
};
#endif

constexpr uint32_t kRecordWins = 20;
constexpr uint32_t kRecordLosses = 88;
constexpr uint32_t kCellBytes = 12;
constexpr uint32_t kResultSlots = 8;
constexpr uint32_t kListEntries = kResultsRows * kResultsColumns;

struct GuestCells {
  uint32_t wins = 0;
  uint32_t losses = 0;
};

struct GuestRow {
  uint32_t list = 0;
  std::array<GuestCells, kResultsHostRows> cells{};
};

// The guest counts a match by side offline and by session player online, or not at all, so the row it raised is found
// by comparing. The Results screen of a session reads a copy of the player's record.
constexpr size_t kLocalPlayers = 2;
constexpr size_t kRecords = kLocalPlayers + 8;
using Counts = std::array<uint32_t, kRecords>;

template <typename H>
uint32_t CountAddress(size_t record, uint32_t counter) {
  const bool local = record < kLocalPlayers;
  const size_t player = local ? record : record - kLocalPlayers;
  return (local ? H::kLocalRecords : H::kSessionRecords) + uint32_t(player) * H::kRecordBytes + counter;
}

template <typename H>
Counts ReadCounts(const uint8_t* base, uint32_t counter) {
  Counts counts;
  for (size_t record = 0; record < kRecords; ++record) {
    counts[record] = LoadBE32(GuestHost(base, CountAddress<H>(record, counter)), 0);
  }
  return counts;
}

// True when the guest counted; the count then goes back to what it was.
template <typename H>
bool TakeBack(uint8_t* base, const Counts& before, uint32_t counter) {
  const Counts after = ReadCounts<H>(base, counter);
  for (size_t record = 0; record < kRecords; ++record) {
    if (after[record] != before[record] + 1) continue;
    const size_t player = record < kLocalPlayers ? record : record - kLocalPlayers;
    GuestStoreBE32(base, CountAddress<H>(record, counter), before[record]);
    GuestStoreBE32(base, H::kShownRecords + uint32_t(player) * H::kRecordBytes + counter, before[record]);
    return true;
  }
  return false;
}

// The match record the guest keeps for the results table. It raises the carrier's row for an Ultra fighter, so such a
// match is moved to that fighter's host book afterwards, by side and identity. Totals stay, since both are that player's
// wins. A match the guest does not count is not counted here either.
template <typename H>
void RecordMatch(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
  std::array<std::array<bool, 2>, kResultsHostRows> fought{};
  bool any = false;
  if (UltraFightersEnabled()) {
    for (size_t host = 0; host < fought.size(); ++host) {
      const HostResultsRow& row = kHostResultsRows[host];
      for (int side = 0; side < 2; ++side) {
        fought[host][size_t(side)] = RequestedIdentity(side) == row.identity &&
                                     LoadBE32(GuestHost(base, H::kMatchCharacter[size_t(side)]), 0) == uint32_t(row.carrier);
        any = any || fought[host][size_t(side)];
      }
    }
  }
  std::array<Counts, kResultsHostRows> wins{}, losses{};
  for (size_t host = 0; any && host < fought.size(); ++host) {
    const uint32_t carrier = uint32_t(kHostResultsRows[host].carrier) * 4;
    wins[host] = ReadCounts<H>(base, kRecordWins + carrier);
    losses[host] = ReadCounts<H>(base, kRecordLosses + carrier);
  }
  original(ctx, base);
  const int winner = any ? int(LoadBE32(GuestHost(base, H::kMatchWinner), 0)) : -1;
  for (size_t host = 0; host < fought.size(); ++host) {
    const uint32_t carrier = uint32_t(kHostResultsRows[host].carrier) * 4;
    bool counted = false;
    if (winner == 0 || winner == 1) {
      if (fought[host][size_t(winner)]) counted = TakeBack<H>(base, wins[host], kRecordWins + carrier);
      if (fought[host][size_t(1 - winner)]) counted = TakeBack<H>(base, losses[host], kRecordLosses + carrier) || counted;
    }
    GlobalHostResults(int(host)).Record(counted ? winner : -1, fought[host]);
  }
}

void WriteCell(uint8_t* base, uint32_t cell, const char* text) {
  char* out = reinterpret_cast<char*>(GuestHost(base, cell));
  std::snprintf(out, kCellBytes, "%s", text);
}

GuestRow& RowFor(uint32_t slot) {
  static std::array<GuestRow, kResultSlots> rows{};
  return rows[slot];
}

bool EnsureRow(GuestRow& row) {
  if (row.list) return true;
  const uint32_t list = REX_RUNTIME()->GetGuestHeap().SystemHeapAlloc(kListEntries * 4);
  if (!list) return false;
  for (GuestCells& cells : row.cells) {
    cells.wins = REX_RUNTIME()->GetGuestHeap().SystemHeapAlloc(kCellBytes);
    cells.losses = REX_RUNTIME()->GetGuestHeap().SystemHeapAlloc(kCellBytes);
    if (!cells.wins || !cells.losses) return false;
  }
  row.list = list;
  return true;
}

// The grid takes the list this native returns and reads rows x columns entries, so once the grid has grown every call
// must answer with the longer list, also in a lobby where the rows stay blank and hidden.
void PlayerResults(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
  const uint32_t slot = ctx.r3.u32;
  original(ctx, base);
  const uint32_t native = ctx.r3.u32;
  if (!ResultsRowReady() || native == 0 || slot >= kResultSlots) return;
  GuestRow& row = RowFor(slot);
  if (!EnsureRow(row)) return;
  for (int host = 0; host < kResultsHostRows; ++host) {
    char wins[kCellBytes] = "";
    char losses[kCellBytes] = "";
    if (slot < 2) {
      std::snprintf(wins, sizeof(wins), "%d", GlobalHostResults(host).wins(int(slot)));
      std::snprintf(losses, sizeof(losses), "%d", GlobalHostResults(host).losses(int(slot)));
    }
    WriteCell(base, row.cells[size_t(host)].wins, wins);
    WriteCell(base, row.cells[size_t(host)].losses, losses);
  }
  for (int display = 0; display < kResultsRows; ++display) {
    const uint32_t entry = row.list + uint32_t(display) * kResultsColumns * 4;
    const int host = ResultsHostRow(display);
    if (host >= 0) {
      GuestStoreBE32(base, entry, row.cells[size_t(host)].wins);
      GuestStoreBE32(base, entry + 4, row.cells[size_t(host)].losses);
      continue;
    }
    const int source = ResultsNativeRow(display);
    const uint32_t from = native + uint32_t(source) * kResultsColumns * 4;
    GuestStoreBE32(base, entry, LoadBE32(GuestHost(base, from), 0));
    GuestStoreBE32(base, entry + 4, LoadBE32(GuestHost(base, from + 4), 0));
  }
  ctx.r3.u64 = row.list;
}

void PlayerResultsCharacter(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
  const uint32_t slot = ctx.r3.u32;
  original(ctx, base);
  if (!ResultsRowReady() || slot > 1) return;
  for (int host = 0; host < kResultsHostRows; ++host) {
    const HostResultsRow& row = kHostResultsRows[size_t(host)];
    if (ctx.r3.u32 == uint32_t(row.carrier) && GlobalHostResults(host).last_match(int(slot))) {
      ctx.r3.u64 = uint64_t(row.character);
      return;
    }
  }
}

void ResetPlayerResults(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
  const int slot = int(ctx.r3.u32);
  original(ctx, base);
  for (int host = 0; host < kResultsHostRows; ++host) GlobalHostResults(host).Reset(slot);
}

}  // namespace
}  // namespace ssf2t::character

REX_EXTERN(__imp__base013_sub_823C33C8);
REX_HOOK_RAW(base013_sub_823C33C8) {
  ssf2t::character::RecordMatch<ssf2t::character::Base013Results>(ctx, base, __imp__base013_sub_823C33C8);
}
REX_EXTERN(__imp__base013_sub_823C8468);
REX_HOOK_RAW(base013_sub_823C8468) { ssf2t::character::PlayerResults(ctx, base, __imp__base013_sub_823C8468); }
REX_EXTERN(__imp__base013_sub_823C85E0);
REX_HOOK_RAW(base013_sub_823C85E0) { ssf2t::character::PlayerResultsCharacter(ctx, base, __imp__base013_sub_823C85E0); }
REX_EXTERN(__imp__base013_sub_823C8540);
REX_HOOK_RAW(base013_sub_823C8540) { ssf2t::character::ResetPlayerResults(ctx, base, __imp__base013_sub_823C8540); }

#if SSF2T_TITLE_UPDATE_IMAGE
REX_EXTERN(__imp__tu023_sub_823C3970);
REX_HOOK_RAW(tu023_sub_823C3970) {
  ssf2t::character::RecordMatch<ssf2t::character::TitleUpdate023Results>(ctx, base, __imp__tu023_sub_823C3970);
}
REX_EXTERN(__imp__tu023_sub_823C8A60);
REX_HOOK_RAW(tu023_sub_823C8A60) { ssf2t::character::PlayerResults(ctx, base, __imp__tu023_sub_823C8A60); }
REX_EXTERN(__imp__tu023_sub_823C8BD8);
REX_HOOK_RAW(tu023_sub_823C8BD8) { ssf2t::character::PlayerResultsCharacter(ctx, base, __imp__tu023_sub_823C8BD8); }
REX_EXTERN(__imp__tu023_sub_823C8B38);
REX_HOOK_RAW(tu023_sub_823C8B38) { ssf2t::character::ResetPlayerResults(ctx, base, __imp__tu023_sub_823C8B38); }
#endif
