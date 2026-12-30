// The buffer the game reads a text table into, once the port puts its own in its place: given back to the game's heap,
// once, and never while the game still reads it. The game's own loader runs over a file and a heap of this test.
// Headless; exits 77 without the game files. Run: ssf2t_text_buffer_tests base013|tu023 [--defect=<name in kDefects>]

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <vector>

#include <rex/kernel/heap.h>
#include <rex/kernel/title_runtime.h>
#include <rex/ppc/hook.h>

#define SSF2T_ARENA_GAME_HEAP
#include "character/character_moves.h"
#include "character/cpu_marker.h"
#include "character/ultra_fighters.h"
#include "defect_switch.h"
#include "defect_verdict.h"
#include "fight_arena.h"
#include "guest_memory.h"
#include "localization/active_language.h"
#include "localization/arcade_quotes.h"
#include "localization/baked_texture.h"
#include "localization/ui_text.h"

namespace fs = std::filesystem;
using namespace ssf2t::test;

REX_EXTERN(base013_sub_82439DB8);
REX_EXTERN(tu023_sub_8243A528);

namespace {

constexpr char kOnce[] = "a buffer the port replaced goes back to the game's heap once";
constexpr char kInUse[] = "a buffer the game still reads is never given back";
constexpr char kLines[] = "the game reads the lines of the table";

struct Case {
  const char* name;
  std::set<std::string> caught;  // exactly the checks that fail with it
};
const Case kDefects[] = {{"original_left", {kOnce}}, {"unchanged_given_back", {kInUse, kLines}}, {"copy_given_back", {kOnce}}};

struct Loader {
  ssf2t::GuestVersion guest;
  PPCFunc* load;
  uint32_t allocator_pointer, allocator;
};
const Loader kBaseLoader{ssf2t::GuestVersion::kBase013, base013_sub_82439DB8, 0x84817E70, 0x83A4EDBC};
const Loader kUpdateLoader{ssf2t::GuestVersion::kTitleUpdate023, tu023_sub_8243A528, 0x84818390, 0x83A4EE3C};

constexpr uint32_t kTableBytes = 132, kLineCount = 84, kBufferOfSlot = 88;
constexpr uint32_t kFileLines = 3;
constexpr char kFile[] = "3\t1a2b\r\nMOVE one\r\nMOVE two\r\nplain\r\n";

struct Block {
  uint32_t bytes = 0;
  int given_back = 0;
};

const Loader* g_loader = nullptr;
fs::path g_source;
std::map<uint32_t, Block> g_blocks;  // everything the game allocated
bool g_portuguese = false, g_moves = false;
size_t g_read = 0;

uint32_t NewMemory(uint32_t bytes) { return REX_RUNTIME()->GetGuestHeap().SystemHeapAlloc(bytes); }

void TakeFromHeap(PPCContext& ctx) {
  const uint32_t bytes = ctx.r3.u32, address = NewMemory(bytes);
  g_blocks[address] = {bytes, 0};
  ctx.r3.u64 = address;
}

// The memory is spoiled, so a line read from it afterwards is wrong.
void GiveBack(PPCContext& ctx, uint8_t* base) {
  const auto block = g_blocks.find(ctx.r3.u32);
  if (block == g_blocks.end()) return;
  ++block->second.given_back;
  std::memset(ssf2t::GuestHost(base, block->first), 0xDD, block->second.bytes - 1);
}

struct Loaded {
  uint32_t buffer = 0;
  std::vector<std::string> lines;
};

Loaded Load(PPCContext& ctx, uint8_t* base, uint32_t slot) {
  const uint32_t table = NewMemory(kTableBytes);
  std::memset(ssf2t::GuestHost(base, table), 0, kTableBytes);
  const PPCContext saved = ctx;
  ctx.r1.u32 -= 0x400;
  ctx.r3.u64 = table;
  ctx.r4.u64 = slot;
  ctx.r5.u64 = ctx.r6.u64 = 0;
  g_loader->load(ctx, base);
  const bool loaded = ctx.r3.u32 == 0;
  ctx = saved;
  Loaded result;
  if (!loaded) return result;
  result.buffer = ssf2t::LoadBE32(base, table + kBufferOfSlot + slot * 4);
  const uint32_t lines = ssf2t::LoadBE32(base, table + slot * 4), count = ssf2t::LoadBE32(base, table + kLineCount);
  for (uint32_t i = 0; i < std::min(count, kFileLines); ++i) {
    result.lines.emplace_back(reinterpret_cast<const char*>(ssf2t::GuestHost(base, ssf2t::LoadBE32(base, lines + i * 4))));
  }
  return result;
}

REX_FUNC(HarnessEntry) {
  ssf2t::StoreBE32(base, g_loader->allocator_pointer, g_loader->allocator);
  const std::vector<std::string> plain = {"MOVE one", "MOVE two", "plain"}, changed = {"KICK one", "KICK two", "plain"};
  const uint32_t file_buffer = uint32_t(sizeof kFile);
  struct Table {
    const char* name;
    bool portuguese, moves;
    uint32_t slot;
    bool replaced;
  };
  const Table kTables[] = {{"English as it is", false, false, 0, false},        {"the names of the extra moves", false, true, 0, true},
                           {"Portuguese over the English slot", true, false, 0, true}, {"both", true, true, 0, true},
                           {"another language while Portuguese is chosen", true, false, 1, false}};
  for (const Table& table : kTables) {
    g_portuguese = table.portuguese;
    g_moves = table.moves;
    for (int time = 1; time <= 3; ++time) {
      const std::string where = std::string(table.name) + ", load " + std::to_string(time);
      g_blocks.clear();
      const Loaded loaded = Load(ctx, base, table.slot);
      Expect(loaded.lines == (table.moves ? changed : plain), kLines,
             where + ": " + (loaded.lines.empty() ? "nothing" : loaded.lines.front()));
      int texts = 0, given_back = 0, others = 0;
      bool in_use_given_back = false;
      for (const auto& [address, block] : g_blocks) {
        const bool text = block.bytes == file_buffer;
        texts += text;
        (text ? given_back : others) += block.given_back;
        in_use_given_back |= address == loaded.buffer && block.given_back != 0;
      }
      Expect(!in_use_given_back, kInUse, where);
      Expect(texts == 1 && others == 0, kLines, where + ": the game allocated one buffer for the file and kept the rest");
      Expect(g_blocks.contains(loaded.buffer) == !table.replaced, table.replaced ? kOnce : kInUse, where + ": whose buffer is used");
      Expect(given_back == (table.replaced ? 1 : 0), table.replaced ? kOnce : kInUse,
             where + ": given back " + std::to_string(given_back) + " times");
    }
  }
}

int Play(const std::string& image, bool with_it) {
  g_defective = with_it;
  HeadlessApp app(("ssf2t_text_buffer_tests-" + image).c_str());
  if (!app.Start() || !rex::ppc::AddRecompiledCode(REX_RECOMPILED_CODE())) return SetupFailed("runtime modules");
  const fs::path install = rex::platform::GetExecutableFolder() / "text-buffer-tmp" / (image + "-" + RunTag());
  if (!MakeInstall(g_source / "game/extracted", install, g_loader == &kUpdateLoader)) return SetupFailed("a copy of the game's executable");
  if (!RunHarness(g_loader->guest, HarnessEntry, install)) return SetupFailed("the title did not load");
  if (app.Shutdown() != 0) return SetupFailed("the app did not shut down cleanly");
  std::error_code ec;
  fs::remove_all(install, ec);
  return 0;
}

void ReadFileText(PPCContext& ctx, uint8_t* base) {
  const size_t size = std::min<size_t>(ctx.r5.u32, sizeof kFile - 1 - g_read);
  std::memcpy(ssf2t::GuestHost(base, ctx.r4.u32), kFile + g_read, size);
  g_read += size;
  ctx.r3.u64 = size;
}

// `%d\t%x` of the first line, into r5 and r6.
void ScanFirstLine(PPCContext& ctx, uint8_t* base) {
  const char* text = reinterpret_cast<const char*>(ssf2t::GuestHost(base, ctx.r3.u32));
  char *after_count = nullptr, *after_hash = nullptr;
  ssf2t::StoreBE32(base, ctx.r5.u32, uint32_t(std::strtoul(text, &after_count, 10)));
  ssf2t::StoreBE32(base, ctx.r6.u32, uint32_t(std::strtoul(after_count, &after_hash, 16)));
  ctx.r3.u64 = uint64_t(after_count != text) + uint64_t(after_hash != after_count);
}

}  // namespace

// What the hooks of the texts ask the rest of the port.
namespace ssf2t {
const char* Tr(const char* english) { return english; }
namespace character {
bool UltraFightersEnabled() { return g_moves; }
void CaptureCpuMarkerTexture(const uint8_t*, size_t) {}
uint32_t PatchMoveListText(std::string& table) {
  uint32_t lines = 0;
  for (size_t at = 0; (at = table.find("MOVE", at)) != std::string::npos; ++lines) table.replace(at, 4, "KICK");
  return lines;
}
}  // namespace character
namespace localization {
bool PortugueseBrazilSelected() { return g_portuguese; }
const BakedTexture* LocalizeBakedTexture(uint8_t*, size_t) { return nullptr; }
size_t PatchArcadeQuotes(uint8_t*, size_t) { return 0; }
}  // namespace localization
}  // namespace ssf2t

// The game's heap and file, down to the calls its loader makes.
#define TEXT_FILE_HOOKS(allocate, give_back, path, format, open, size, read, close, scan) \
  REX_HOOK_RAW(allocate) { TakeFromHeap(ctx); }                                              \
  REX_HOOK_RAW(give_back) { GiveBack(ctx, base); }                                       \
  REX_HOOK_RAW(path) {}                                                                  \
  REX_HOOK_RAW(format) {}                                                                \
  REX_HOOK_RAW(open) { g_read = 0, ctx.r3.u64 = 1; }                                     \
  REX_HOOK_RAW(size) { ctx.r3.u64 = sizeof kFile - 1; }                                  \
  REX_HOOK_RAW(read) { ReadFileText(ctx, base); }                                        \
  REX_HOOK_RAW(close) {}                                                                 \
  REX_HOOK_RAW(scan) { ScanFirstLine(ctx, base); }

TEXT_FILE_HOOKS(base013_sub_8242DC08, base013_sub_8242D3B0, base013_sub_8247E078, base013_sub_823F19B8, base013_sub_824382B8,
                base013_sub_8248C9E8, base013_sub_82438420, base013_sub_824383A8, base013_sub_839FFD70)
TEXT_FILE_HOOKS(tu023_sub_8242E368, tu023_sub_8242DB10, tu023_sub_8247EBA8, tu023_sub_823F2128, tu023_sub_824389F8,
                tu023_sub_82435EE0, tu023_sub_82438B60, tu023_sub_82438AE8, tu023_sub_83A004D0)

// A process loads the game once, so a counterproof passes the same checks without its defect in a process before.
int main(int argc, char** argv) {
  NoCrashDialogs();
  g_source = SSF2T_SOURCE_DIR;
  const std::string image = argc > 1 ? argv[1] : "", option = argc > 2 ? argv[2] : "";
  if (image == "base013") g_loader = &kBaseLoader;
  if (image == "tu023") g_loader = &kUpdateLoader;
  const Case* known = nullptr;
#ifdef SSF2T_HAS_DEFECTS
  for (const Case& each : kDefects) {
    if (option == std::string("--defect=") + each.name) known = &each;
  }
#endif
  if (!g_loader || argc > 3 || (argc == 3 && !known)) {
    std::printf("usage: %s base013|tu023 [--defect=<name>], where <name> is one of:\n", argv[0]);
    for (const Case& each : kDefects) std::printf("  %s\n", each.name);
    return 2;
  }
  if (!GameFilesAreHere(g_source / "game/extracted", image == "tu023")) {
    std::printf("not run: the game files are not on this machine\n");
    return 77;
  }
  FailIfStuck(std::chrono::seconds(170));
  WalkEvidence healthy;
  if (known) {
    healthy = HealthyWalk(argv[0], image, rex::platform::GetExecutableFolder() / ("text-buffer-healthy-" + image + "-" + RunTag()),
                          std::chrono::seconds(80));
    if (!healthy.result.Exited(0)) return SetupFailed("the checks fail without the defect, so it proves nothing");
    g_defect = known->name;
  }
  const int code = Play(image, known != nullptr);
  std::printf("%s: %d checks, %d failures\n", image.c_str(), g_checks, g_failures);
  if (code != 0) return 1;
  if (!known) {
    LeaveEvidence(g_checks, g_failures, g_defect_reached);
    return g_checks > 0 && g_failures == 0 ? 0 : 1;
  }
  const WalkEvidence defective{{ChildResult::State::kExited, 0}, true, g_checks, g_failures, g_failed, g_defect_reached};
  return DefectExitCode(RejectDefect(healthy, defective, known->caught));
}
