// Bug report SSF2-PNZSUH on a recompiled image: from the read of a pad to the fighter, and from the end of a frame's
// drawing to its hand-over. The game's own pad, fight and Direct3D code run on pads and a device in memory: no window, no
// GPU, no real clock. Exits 77 without the game files.
// Run: ssf2t_input_latency_tests base013|tu023 [--defect=<name in kDefects>]

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <rex/platform/file.h>
#include <rex/ppc/hook.h>

#include "fight_arena.h"
#include "netplay/input_model.h"

using namespace ssf2t::test;

static constexpr uint32_t AddressIn(std::string_view function) {
  uint32_t address = 0;
  for (const char digit : function.substr(function.size() - 8)) {
    address = address << 4 | uint32_t(digit <= '9' ? digit - '0' : digit - 'A' + 10);
  }
  return address;
}
static void Through(uint32_t address, PPCFunc* port, PPCFunc* original, PPCContext& ctx, uint8_t* base);

// The port's hooks in their places, each behind a gate that a defect can change.
#pragma push_macro("REX_HOOK_RAW")
#undef REX_HOOK_RAW
#define REX_HOOK_RAW(name)                                                                        \
  static void Port_##name(PPCContext& __restrict ctx, uint8_t* base);                             \
  REX_DETAIL_HOOK_DEFINE(name) { Through(AddressIn(#name), Port_##name, __imp__##name, ctx, base); } \
  static void Port_##name(PPCContext& __restrict ctx, uint8_t* base)
#include "../src/swap_present_order.cpp"
#pragma pop_macro("REX_HOOK_RAW")

namespace {

enum class Defect {
  kNone,
  kLateOneFrame,
  kLateTwoFrames,
  kPreviousState,
  kPollAfterUse,
  kTimeLag,
  kLostPress,
  kLateRelease,
  kPlayerTwoLate,
  kStaleAfterStall,
  kMotionLost,
  kStartupChanged,
  kPictureHeld,
  kWaitsTwice,
  kNoWait,
};
Defect g_defect = Defect::kNone;
bool Has(Defect defect) { return g_defect == defect; }

bool g_on_device = false;        // Swap runs on the device in memory
bool g_original_order = false;   // without the port's hooks
std::array<uint16_t, 4> g_pads{};  // the buttons held, by user
std::array<std::vector<uint16_t>, 4> g_reads;
bool g_stalled = false;

// What the pad of a user answers to one read of the game.
uint16_t ReadPad(uint32_t user) {
  std::vector<uint16_t>& reads = g_reads[user];
  const uint16_t now = g_pads[user];
  const auto before = [&](size_t count) { return reads.size() < count ? uint16_t(0) : reads[reads.size() - count]; };
  uint16_t answer = now;
  if (Has(Defect::kLateOneFrame) || (Has(Defect::kPlayerTwoLate) && user == 1)) answer = before(1);
  if (Has(Defect::kLateTwoFrames)) answer = before(2);
  if (Has(Defect::kLostPress)) answer = now & before(1);
  if (Has(Defect::kLateRelease)) answer = now | before(1);
  if (Has(Defect::kStaleAfterStall) && g_stalled) answer = before(1);
  reads.push_back(now);
  return answer;
}

void AnswerPad(PPCContext& ctx, uint8_t* base) {
  const uint32_t user = ctx.r3.u32 & 3, state = ctx.r4.u32;
  for (uint32_t i = 0; i < 16; ++i) ssf2t::GuestStore8(base, state + i, 0);
  ssf2t::GuestStoreBE16(base, state + 4, ReadPad(user));
  ctx.r3.u64 = 0;
}

constexpr uint32_t kNoKeystroke = 1167;
constexpr uint32_t kRingEnd = 48;  // in the device

}  // namespace

REX_HOOK_RAW(base013_sub_839C5180) { AnswerPad(ctx, base); }
REX_HOOK_RAW(tu023_sub_839C58E0) { AnswerPad(ctx, base); }
REX_HOOK_RAW(base013_sub_839C5258) { ctx.r3.u64 = kNoKeystroke; }
REX_HOOK_RAW(tu023_sub_839C59B8) { ctx.r3.u64 = kNoKeystroke; }

// The parts of Direct3D a Swap calls that need the console's own device.
#define NOT_ON_THE_DEVICE(name, answer) \
  REX_EXTERN(__imp__##name);            \
  REX_HOOK_RAW(name) {                  \
    if (g_on_device) {                  \
      answer;                           \
    } else {                            \
      __imp__##name(ctx, base);         \
    }                                   \
  }
#define LEFT_OUT_ON_THE_DEVICE(name) NOT_ON_THE_DEVICE(name, )
#define RING_ON_THE_DEVICE(name) \
  NOT_ON_THE_DEVICE(name, ctx.r3.u64 = ssf2t::LoadBE32(ssf2t::GuestHost(base, ctx.r3.u32 + kRingEnd), 0))

RING_ON_THE_DEVICE(base013_sub_839B1F70)
NOT_ON_THE_DEVICE(base013_sub_839A14B8, ctx.r3.u64 = 0)
LEFT_OUT_ON_THE_DEVICE(base013_sub_839A13C0)
LEFT_OUT_ON_THE_DEVICE(base013_sub_839A13F0)
LEFT_OUT_ON_THE_DEVICE(base013_sub_839A4560)
LEFT_OUT_ON_THE_DEVICE(base013_sub_839B1840)
LEFT_OUT_ON_THE_DEVICE(base013_sub_839B1C90)
LEFT_OUT_ON_THE_DEVICE(base013_sub_839B3610)
LEFT_OUT_ON_THE_DEVICE(base013_sub_839B4448)
LEFT_OUT_ON_THE_DEVICE(base013_sub_839B4540)
LEFT_OUT_ON_THE_DEVICE(base013_sub_839B4640)
LEFT_OUT_ON_THE_DEVICE(base013_sub_839B4690)
LEFT_OUT_ON_THE_DEVICE(base013_sub_839B8248)
LEFT_OUT_ON_THE_DEVICE(base013_sub_839B9A90)
LEFT_OUT_ON_THE_DEVICE(base013_sub_839B9D38)
LEFT_OUT_ON_THE_DEVICE(base013_sub_839BBAF0)
LEFT_OUT_ON_THE_DEVICE(base013_sub_839BBD20)
LEFT_OUT_ON_THE_DEVICE(base013_sub_839BBD50)
LEFT_OUT_ON_THE_DEVICE(base013_sub_839BE260)
RING_ON_THE_DEVICE(tu023_sub_839B26D0)
NOT_ON_THE_DEVICE(tu023_sub_839A1C10, ctx.r3.u64 = 0)
LEFT_OUT_ON_THE_DEVICE(tu023_sub_839A1B18)
LEFT_OUT_ON_THE_DEVICE(tu023_sub_839A1B48)
LEFT_OUT_ON_THE_DEVICE(tu023_sub_839A4CC0)
LEFT_OUT_ON_THE_DEVICE(tu023_sub_839B1FA0)
LEFT_OUT_ON_THE_DEVICE(tu023_sub_839B23F0)
LEFT_OUT_ON_THE_DEVICE(tu023_sub_839B3D70)
LEFT_OUT_ON_THE_DEVICE(tu023_sub_839B4BA8)
LEFT_OUT_ON_THE_DEVICE(tu023_sub_839B4CA0)
LEFT_OUT_ON_THE_DEVICE(tu023_sub_839B4DA0)
LEFT_OUT_ON_THE_DEVICE(tu023_sub_839B4DF0)
LEFT_OUT_ON_THE_DEVICE(tu023_sub_839B89A8)
LEFT_OUT_ON_THE_DEVICE(tu023_sub_839BA1F0)
LEFT_OUT_ON_THE_DEVICE(tu023_sub_839BA498)
LEFT_OUT_ON_THE_DEVICE(tu023_sub_839BC250)
LEFT_OUT_ON_THE_DEVICE(tu023_sub_839BC480)
LEFT_OUT_ON_THE_DEVICE(tu023_sub_839BC4B0)
LEFT_OUT_ON_THE_DEVICE(tu023_sub_839BE9C0)

REX_EXTERN(base013_sub_823F3B90);
REX_EXTERN(base013_sub_823D37C0);
REX_EXTERN(base013_sub_823D3168);
REX_EXTERN(base013_sub_82250968);
REX_EXTERN(base013_sub_8237B170);
REX_EXTERN(base013_sub_839AA138);
REX_EXTERN(tu023_sub_823F4300);
REX_EXTERN(tu023_sub_823D3E38);
REX_EXTERN(tu023_sub_823D3780);
REX_EXTERN(tu023_sub_822509B0);
REX_EXTERN(tu023_sub_8237B240);
REX_EXTERN(tu023_sub_839AA898);

namespace {

struct InputBuild {
  const FightBuild& fight;
  const char* generated;
  PPCFunc *poll, *consume, *copy, *decode, *step_history;
  PPCFunc *synchronize, *original_synchronize, *swap, *wait;
  uint32_t synchronize_address, frame_return;
  uint32_t controller_table, fighter_table, buffers, keys, key_list, actions, buttons, time_lag;
  uint32_t second_buttons;  // set when the buttons come from another table
  uint32_t busy, no_pads;  // the game reads no pad while one of these is set
  std::array<uint32_t, 11> order;  // see TestOrder
};

const InputBuild kBase013{
    kFightBase013, "base",
    base013_sub_823F3B90, base013_sub_823D37C0, base013_sub_823D3168, base013_sub_82250968, base013_sub_8237B170,
    Port_base013_sub_839AA130, __imp__base013_sub_839AA130, base013_sub_839AA138, base013_sub_839A9C48,
    ssf2t::Base013SwapOrder::kSynchronize, ssf2t::Base013SwapOrder::kFrameReturn,
    0x83CD6560, 0x83CD62F0, 0x83E3A040, 0x83A38B10, 0x8200B1E8, 0x83C31DD8, 0x83CD5158, 0x83CD516D, 0x83CA6D66,
    0x83E37F74, 0x83E38488,
    {0x8223DEA8, 0x8223DDB8, 0x823EDB18, 0x82250968, 0x823ED578, 0x823EC8A8, 0x823F73C8, 0x823F1E18, 0x823D37C0, 0x823D3168, 0x8237B170}};
const InputBuild kTitleUpdate023{
    kFightTitleUpdate023, "tu",
    tu023_sub_823F4300, tu023_sub_823D3E38, tu023_sub_823D3780, tu023_sub_822509B0, tu023_sub_8237B240,
    Port_tu023_sub_839AA890, __imp__tu023_sub_839AA890, tu023_sub_839AA898, tu023_sub_839AA3A8,
    ssf2t::TitleUpdate023SwapOrder::kSynchronize, ssf2t::TitleUpdate023SwapOrder::kFrameReturn,
    0x83CD6A78, 0x83CD6808, 0x83E3A560, 0x83A38B88, 0x8200B1F0, 0x83C322F0, 0x83CD5670, 0x83CD5685, 0x83CA727E,
    0x83E3848C, 0x83E389A8,
    {0x8223DFD0, 0x8223DEE0, 0x823EE208, 0x822509B0, 0x823EDC68, 0x823ECF98, 0x823F7B38, 0x823F2588, 0x823D3E38, 0x823D3780, 0x8237B240}};
const InputBuild* g_build = nullptr;

}  // namespace

static void Through(uint32_t address, PPCFunc* port, PPCFunc* original, PPCContext& ctx, uint8_t* base) {
  const bool synchronizes = address == g_build->synchronize_address;
  if (g_original_order || Has(Defect::kPictureHeld)) return original(ctx, base);
  if (!synchronizes && t_waiting_device != 0) {
    if (Has(Defect::kNoWait)) {
      t_waiting_device = 0;
      return original(ctx, base);
    }
    if (Has(Defect::kWaitsTwice)) {
      const PPCContext arguments = ctx;
      ctx.r4.u64 = 0;
      g_build->wait(ctx, base);
      ctx = arguments;
    }
  }
  port(ctx, base);
}

namespace {

constexpr char kSetup[] = "the scenario is set up";
constexpr char kOrder[] = "the game reads its pads right after its swap, and simulates before it draws";
constexpr char kNoLag[] = "the game's own time lag option is off, and online ignores it";
constexpr char kPress[] = "a press reaches the fighter two ticks after its read";
constexpr char kRelease[] = "a release reaches the fighter two ticks after its read";
constexpr char kOneTick[] = "a press of one tick is neither lost nor stretched";
constexpr char kTogether[] = "directions held together and quick changes arrive as they were read";
constexpr char kPlayers[] = "player 2 waits as long as player 1, whatever the ports";
constexpr char kDelay[] = "the pad and the game each add exactly the ticks expected of them";
constexpr char kOnce[] = "the game reads each pad once a tick";
constexpr char kTable[] = "each button has its own bit in the table of the pads";
constexpr char kNewest[] = "after a stall the fighter gets the pad as it is now";
constexpr char kPicture[] = "a frame hands over its picture before it waits for the vblank";
constexpr char kOneWait[] = "each frame hands over one picture and waits for one vblank";
constexpr char kPackets[] = "all other packets of a frame stay as they are";
constexpr char kOthers[] = "other callers and Direct3D's own asynchronous swap keep their packets";
constexpr char kPace[] = "each step of the game starts when it did, at every load and after a stall";
constexpr char kLeaves[] = "a picture leaves when its drawing ends, at every load and after a stall";
constexpr char kNeutral[] = "the port's order of a swap changes nothing in a fight, nor in the reads of the pads";
constexpr char kFilm[] = "a fight played from the pads is the fight of the same words, frame by frame";
constexpr char kMoves[] = "each motion gives the move it should";
constexpr char kNearMiss[] = "a button without the motion stays a normal";
constexpr char kReversal[] = "a Dragon Punch comes out on the first free frame after a knockdown";
constexpr char kGuards[] = "holding back blocks a high attack, and down and back a low one";
constexpr char kStartup[] = "the startup of each normal lasts what the game's data says";

const DefectCase<Defect> kDefects[] = {
    {Defect::kLateOneFrame, "late-one-frame", {kPress, kRelease, kFilm}, {kDelay, kOneTick, kPlayers, kPicture},
     {kNewest}, "the newest state arrives late too"},
    {Defect::kLateTwoFrames, "late-two-frames", {kPress, kRelease}, {kDelay, kOneTick, kPlayers},
     {kNewest}, "the newest state arrives late too"},
    {Defect::kPreviousState, "previous-state", {kPress, kRelease}, {kDelay, kOneTick, kPlayers},
     {kNewest}, "the newest state arrives late too"},
    {Defect::kPollAfterUse, "poll-after-use", {kPress, kRelease}, {kDelay, kOneTick, kPlayers},
     {kNewest}, "the newest state arrives late too"},
    {Defect::kTimeLag, "time-lag", {kPress, kRelease, kNoLag}, {kDelay, kOneTick, kPlayers},
     {kNewest}, "the newest state arrives late too"},
    {Defect::kLostPress, "lost-press", {kOneTick, kPress}, {kRelease, kPlayers},
     {kTogether, kNewest}, "a state read once is lost in them too"},
    {Defect::kLateRelease, "late-release", {kRelease, kOneTick}, {kPress, kPlayers},
     {kTogether, kNewest}, "the old state stays in them too"},
    {Defect::kPlayerTwoLate, "player-two-late", {kPlayers}, {kPress, kRelease, kOneTick, kTogether, kNewest}},
    {Defect::kStaleAfterStall, "stale-after-stall", {kNewest}, {kPress, kRelease, kOneTick, kTogether, kPlayers}},
    {Defect::kMotionLost, "motion-lost", {kMoves}, {kFilm, kNearMiss, kStartup}},
    {Defect::kStartupChanged, "startup-changed", {kStartup}, {kFilm, kMoves, kNearMiss}},
    {Defect::kPictureHeld, "picture-held", {kPicture, kLeaves}, {kOneWait, kPackets, kOthers, kPace}},
    {Defect::kWaitsTwice, "waits-twice", {kOneWait, kPackets, kPace}, {kPicture, kOthers, kLeaves}},
    {Defect::kNoWait, "no-wait", {kOneWait, kPackets, kPace}, {kPicture, kOthers, kLeaves}},
};
const DefectCase<Defect>* g_case = nullptr;

bool Needs(std::initializer_list<const char*> checks) { return ssf2t::test::Needs(g_case, checks); }

constexpr uint16_t kLightPunch = 0x10, kMediumPunch = 0x20, kHeavyPunch = 0x40;
constexpr uint16_t kLightKick = 0x100, kMediumKick = 0x200, kHeavyKick = 0x400;

// The kicks have one bit in the table of the pads and another in the fight; the game's decode moves them.
struct Button {
  uint16_t word, table, pad;
  const char* name;
};
constexpr Button kButtons[] = {
    {kUp, kUp, 0x0001, "up"},
    {kDown, kDown, 0x0002, "down"},
    {kLeft, kLeft, 0x0004, "left"},
    {kRight, kRight, 0x0008, "right"},
    {kLightPunch, 0x10, 0x1000, "light punch"},
    {kMediumPunch, 0x20, 0x2000, "medium punch"},
    {kHeavyPunch, 0x40, 0x4000, "heavy punch"},
    {kLightKick, 0x80, 0x8000, "light kick"},
    {kMediumKick, 0x100, 0x0100, "medium kick"},
    {kHeavyKick, 0x200, 0x0200, "heavy kick"},
};

uint16_t Translated(uint16_t word, uint16_t Button::*to) {
  uint16_t bits = 0;
  for (const Button& button : kButtons) bits |= (word & button.word) != 0 ? button.*to : 0;
  return bits;
}
uint16_t PadOf(uint16_t word) { return Translated(word, &Button::pad); }
uint16_t TableOf(uint16_t word) { return Translated(word, &Button::table); }

using Words = std::vector<uint16_t>;  // of a fight, one per tick

Words Script(std::initializer_list<Input> inputs) {
  Words words;
  for (const Input& input : inputs) words.insert(words.end(), size_t(input.frames), input.pad);
  return words;
}
uint16_t WordAt(const Words& words, int tick) { return tick >= 0 && size_t(tick) < words.size() ? words[size_t(tick)] : uint16_t(0); }

struct Moment {
  std::vector<uint8_t> data, heap;
  uint32_t next = 0;
};

constexpr uint32_t kInputEntry = 156, kCurrent = 8, kPrevious = 12, kPressed = 16;  // the tables of the pads
constexpr uint32_t kUsers = 4;
constexpr uint32_t kPadBuffer = 2100;
constexpr uint32_t kPorts = 0x83A37C08;
constexpr uint32_t kFighterWord = 912;
constexpr uint32_t kFirstButton = 1064;  // the light punch of the first pad, in a buffer of the pads
constexpr uint32_t kAttract = 920;

struct Stage : FightArena {
  std::function<void()> draw{};  // between the decode and the read of the pads

  Stage(const FightBuild& game, PPCContext& guest_ctx, uint8_t* guest_base) : FightArena{game, guest_ctx, guest_base} {}

  // What the game's own menus and pad start leave: the buttons in their standard places.
  void PlugPads(uint32_t first_port = 0, uint32_t second_port = 1) {
    const InputBuild& b = *g_build;
    const uint32_t buffer = b.buffers + 8;
    std::memset(At(buffer), 0, kPadBuffer * 2);
    Word(b.buffers, buffer);
    Word(b.buffers + 4, buffer + kPadBuffer);
    std::memset(At(b.controller_table), 0, kInputEntry * kUsers);
    std::memset(At(b.fighter_table), 0, kInputEntry * 2);
    std::memset(At(b.busy), 0, 13);
    std::memset(At(b.no_pads), 0, 2);
    Byte(b.second_buttons, 0);
    Word(b.keys, b.key_list);
    Word(b.keys + 4, 60);
    Word(kPorts, first_port);
    Word(kPorts + 4, second_port);
    for (uint32_t user = 0; user < kUsers; ++user) {
      for (uint32_t i = 0; i < 8; ++i) Word(b.actions + 100 * user + 52 + 4 * i, i);
    }
    for (uint32_t side = 0; side < 2; ++side) {
      for (uint32_t i = 0; i < 6; ++i) Byte(b.buttons + 8 * side + i, uint8_t(i));
    }
    for (int side = 0; side < 2; ++side) Half(block + kPadWord[side], 0);
    g_pads = {};
    g_stalled = false;
    g_fight = false;
    Call(b.poll);  // a pad never read counts as unplugged, and its first press is dropped
    g_fight = true;
    for (std::vector<uint16_t>& reads : g_reads) reads.clear();
    if (Has(Defect::kTimeLag)) Byte(b.time_lag, 1);
  }

  void Decode() {
    Call(g_build->decode);
    if (!Has(Defect::kMotionLost)) return;
    for (const uint32_t word : kPadWord) {
      const uint16_t held = Half(block + word);
      if ((held & (kLeft | kRight)) != 0) Half(block + word, held & ~kDown);
    }
  }

  // The end of a tick in the game's own order: decode, swap, read, use.
  void EndTick() {
    const InputBuild& b = *g_build;
    Decode();
    if (draw) draw();
    g_fight = false;
    const auto use = [&] {
      if (Has(Defect::kPreviousState)) SwapBuffers();
      Call(b.consume);
      if (Has(Defect::kPreviousState)) SwapBuffers();
      Call(b.copy);
    };
    if (Has(Defect::kPollAfterUse)) use();
    Call(b.poll);
    if (!Has(Defect::kPollAfterUse)) use();
    g_fight = true;
  }

  void SwapBuffers() {
    const uint32_t previous = Word(g_build->buffers), current = Word(g_build->buffers + 4);
    Word(g_build->buffers, current);
    Word(g_build->buffers + 4, previous);
  }

  Moment Save() const {
    return {std::vector<uint8_t>(base + kDataStart, base + fight.data_end),
            std::vector<uint8_t>(At(heap), At(heap) + (g_heap.next - heap)), g_heap.next};
  }
  void Load(const Moment& moment) {
    std::copy(moment.data.begin(), moment.data.end(), base + kDataStart);
    std::copy(moment.heap.begin(), moment.heap.end(), At(heap));
    if (g_heap.next > moment.next) std::fill_n(At(moment.next), g_heap.next - moment.next, uint8_t(0));
    dirty_end = std::max(dirty_end, g_heap.next);
    g_heap.next = moment.next;
  }

  uint32_t Reserve(uint32_t bytes) {
    g_heap.next = (g_heap.next + 0xFFF) & ~0xFFFu;
    const uint32_t address = g_heap.next;
    g_heap.next += bytes;
    return address;
  }
};

// ---- The order of the game's own code ---------------------------------------------------------------------------

std::string FunctionText(uint32_t address) {
  char head[64];
  std::snprintf(head, sizeof head, "(%s_sub_%08X) {", g_build->fight.name, address);
  static std::vector<std::string> files;
  if (files.empty()) {
    const auto folder = std::filesystem::path(SSF2T_SOURCE_DIR) / "generated" / g_build->generated;
    for (const auto& entry : std::filesystem::directory_iterator(folder)) {
      if (entry.path().extension() != ".cpp") continue;
      std::ifstream in(entry.path(), std::ios::binary);
      files.emplace_back(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
  }
  for (const std::string& file : files) {
    const size_t at = file.find(head);
    if (at != std::string::npos) return file.substr(at, file.find("\n}", at) - at);
  }
  return {};
}

void TestOrder() {
  std::printf("the order of the game's own frame\n");
  const auto [loop, step, tail, decode, draw, after, swap, callbacks, consume, copy, history] = g_build->order;
  const auto in_order = [](uint32_t function, std::initializer_list<uint32_t> calls) {
    const std::string text = FunctionText(function);
    size_t at = 0;
    for (const uint32_t call : calls) {
      char line[32];
      std::snprintf(line, sizeof line, "// bl 0x%08x", call);
      at = text.find(line, at);
      Expect(at != std::string::npos, kOrder, std::string(line) + " in its place");
      if (at == std::string::npos) return;
    }
  };
  in_order(loop, {step, tail});
  in_order(step, {history});
  in_order(tail, {decode, draw, after});
  in_order(draw, {swap, callbacks});
  in_order(swap, {g_build->synchronize_address, g_build->synchronize_address + 8});
  in_order(after, {consume, copy});
}

// ---- From a pad to the fighter ----------------------------------------------------------------------------------

constexpr int kPipeline = 2;

struct Route {
  int side;
  uint32_t first_port, second_port;
};

std::string Text(const Words& words) {
  std::string text;
  char word[8];
  for (const uint16_t value : words) {
    std::snprintf(word, sizeof word, "%X ", value);
    text += word;
  }
  return text;
}

// Tick by tick, for the pad held at the end of each: the fighter's word, the table's, and whether the read has the light
// punch.
struct Arrival {
  Words fighter, table;
  std::vector<bool> read;
};

Arrival Arrive(Stage& stage, const Route& route, const Words& held, uint8_t mode = kLocalMatch, uint8_t lag = 0, int stall_at = -1) {
  stage.Restart();
  stage.Word(stage.fight.game_state, stage.block);
  stage.Byte(stage.block + kAttract, 0);
  stage.Byte(stage.fight.mode, mode);
  stage.PlugPads(route.first_port, route.second_port);
  if (lag != 0) stage.Byte(g_build->time_lag, lag);
  const uint32_t user = route.side == 0 ? route.first_port : route.second_port;
  Arrival seen;
  for (int tick = 0; tick < int(held.size()) + 6; ++tick) {
    stage.Call(g_build->step_history);
    seen.fighter.push_back(stage.Half(stage.Fighter(route.side) + kFighterWord));
    g_stalled = tick == stall_at;
    if (g_stalled) {
      for (const uint16_t missed : {uint16_t(kLeft), uint16_t(kUp | kLightKick)}) g_pads[user] = PadOf(missed);
    }
    g_pads[user] = PadOf(WordAt(held, tick));
    stage.EndTick();
    seen.table.push_back(uint16_t(stage.Word(g_build->fighter_table + kInputEntry * uint32_t(route.side) + kCurrent)));
    seen.read.push_back((stage.Word(stage.Word(g_build->buffers + 4) + kFirstButton) & 1) != 0);
  }
  return seen;
}
Words Seen(Stage& stage, const Route& route, const Words& held, uint8_t mode = kLocalMatch, uint8_t lag = 0, int stall_at = -1) {
  return Arrive(stage, route, held, mode, lag, stall_at).fighter;
}

Words Trimmed(const Words& words) {
  const auto held = [](uint16_t word) { return word != 0; };
  const auto first = std::ranges::find_if(words, held);
  const auto last = std::find_if(words.rbegin(), words.rend(), held).base();
  return first < last ? Words(first, last) : Words{};
}

constexpr Route kFirst{0, 0, 1};

struct Delay {
  int read, fighter;
  bool operator==(const Delay&) const = default;
};

// The ticks a defect adds before the read and before the fighter.
Delay AddedBy(Defect defect) {
  switch (defect) {
    case Defect::kLateOneFrame:
    case Defect::kLostPress:
      return {1, 1};
    case Defect::kLateTwoFrames:
      return {2, 2};
    case Defect::kPreviousState:
    case Defect::kPollAfterUse:
    case Defect::kTimeLag:
      return {0, 1};
    default:
      return {0, 0};
  }
}

void CheckDelay(Stage& stage) {
  constexpr int kAt = 1;
  const Arrival seen = Arrive(stage, kFirst, Script({{0, kAt}, {kLightPunch, 3}}));
  const auto first = [](const auto& list, auto value) { return int(std::ranges::find(list, value) - list.begin()); };
  const Delay delay{first(seen.read, true) - kAt, first(seen.fighter, kLightPunch) - kAt - kPipeline};
  const std::string text = "the read " + std::to_string(delay.read) + " and the fighter " + std::to_string(delay.fighter) + " ticks late";
  std::printf("  a light punch: %s\n", text.c_str());
  Expect(delay == AddedBy(g_defect), kDelay, text);
  const bool once = std::ranges::all_of(g_reads, [&](const auto& reads) { return reads.size() == seen.fighter.size(); });
  Expect(once, kOnce, std::to_string(g_reads[0].size()) + " reads in " + std::to_string(seen.fighter.size()) + " ticks");
}

void TestPads(Stage& stage) {
  std::printf("from the pads to the fighters\n");
  const uint8_t lag = stage.Byte(g_build->time_lag);
  if (!g_defective) Expect(lag == 0, kNoLag, "after the game's start");
  CheckDelay(stage);
  constexpr int kAt = 1, kHeld = 3;
  for (const Button& button : kButtons) {
    const auto [seen, table, read] = Arrive(stage, kFirst, Script({{0, kAt}, {button.word, kHeld}}));
    Expect(std::ranges::count(table, button.table) + std::ranges::count(table, 0) == std::ssize(table) &&
               std::ranges::count(table, button.table) > 0,
           kTable, std::string(button.name) + ": " + Text(table));
    const auto press = std::ranges::find(seen, button.word);
    const auto release = std::find(press, seen.end(), uint16_t(0));
    const std::string where = std::string(button.name) + ": " + Text(seen);
    Expect(press != seen.end() && press - seen.begin() == kAt + kPipeline, kPress, where);
    Expect(release != seen.end() && release - seen.begin() == kAt + kHeld + kPipeline, kRelease, where);
    const Words once = Seen(stage, kFirst, {0, button.word});
    Expect(Trimmed(once) == Words{button.word}, kOneTick, std::string(button.name) + ": " + Text(once));
  }

  const Words alternating = {kRight, 0, kRight, 0, kRight, 0, kHeavyPunch, 0, kHeavyPunch};
  Expect(Trimmed(Seen(stage, kFirst, alternating)) == alternating, kOneTick, "one tick on, one tick off");
  const Words sequences[] = {
      {kDown, kDown | kRight, kRight, kRight | kHeavyPunch},
      {kRight, kLeft, kRight, kLeft, kUp, kDown},
      {kRight | kUp, kLeft | kUp, kLeft | kDown, kRight | kDown},
      {kLightPunch | kLightKick, kMediumPunch | kMediumKick | kDown, kHeavyPunch | kHeavyKick | kLeft},
  };
  for (const Words& sequence : sequences) {
    const Words seen = Seen(stage, kFirst, sequence);
    Expect(Trimmed(seen) == sequence, kTogether, Text(sequence) + "became " + Text(seen));
  }

  if (Needs({kPlayers})) {
    for (const Words& sequence : sequences) {
      const Words first = Seen(stage, kFirst, sequence);
      for (const Route route : {Route{1, 0, 1}, Route{0, 1, 2}, Route{1, 1, 2}, Route{0, 1, 0}, Route{1, 1, 0}}) {
        const Words seen = Seen(stage, route, sequence);
        Expect(seen == first, kPlayers, "side " + std::to_string(route.side + 1) + ", ports " + std::to_string(route.first_port + 1) +
                                            " and " + std::to_string(route.second_port + 1) + ": " + Text(seen));
      }
    }
  }

  constexpr int kStall = 3;
  const Words around = {kRight, kRight, kRight, kDown | kHeavyKick, kDown | kHeavyKick, 0};
  const Words seen = Seen(stage, kFirst, around, kLocalMatch, 0, kStall);
  Expect(seen[kStall + kPipeline] == around[kStall], kNewest, Text(seen));

  if (Needs({kNoLag})) {
    const Words held = Script({{0, 1}, {kRight, 3}});
    Expect(Seen(stage, kFirst, held) == Seen(stage, kFirst, held, kOnline, 1), kNoLag, "online, with the option on");
  }
}

// ---- From the end of the drawing to the picture -----------------------------------------------------------------

struct Packet {
  uint32_t head = 0;
  std::vector<uint32_t> words{};
  bool operator==(const Packet&) const = default;

  uint32_t Type() const { return head >> 30; }
  bool Is(uint32_t command) const { return Type() == 3 && ((head >> 8) & 0x7F) == command; }
};
using Packets = std::vector<Packet>;

constexpr uint32_t kInterrupt = 0x54, kBinMask = 0x60, kPicturePacket = 0x64, kWaitForWord = 0x3C;
constexpr uint32_t kPictureTexture = 0x4800;  // the register of the texture that goes with the picture
constexpr uint32_t kDevicePointers[] = {0x82000548, 0x8200054C};
constexpr uint32_t kRingBytes = 0x10000;
constexpr uint32_t kSecondFlip = 10943;  // in the device; the game's state is kept through the flip

struct Swap {
  const char* name;
  bool of_the_frame, asynchronous, second_flip;
};

std::optional<Packets> PacketsOf(const Stage& stage, uint32_t ring) {
  const uint32_t end = stage.Word(ring);
  const uint32_t first = ring + 0x1000;
  if (end < first || end >= first + kRingBytes) return std::nullopt;
  Packets packets;
  for (uint32_t at = first + 4; at <= end; at += 4) {
    Packet packet{stage.Word(at)};
    if (packet.Type() == 2) continue;
    const uint32_t count = packet.Type() == 1 ? 2 : ((packet.head >> 16) & 0x3FFF) + 1;
    for (uint32_t i = 0; i < count; ++i) packet.words.push_back(stage.Word(at += 4));
    packets.push_back(std::move(packet));
  }
  return packets;
}

struct MemoryDevice {
  uint32_t at, ring, texture;
};

MemoryDevice PlaceDevice(Stage& stage) {
  const uint32_t device = stage.Reserve(0x10000), ring = stage.Reserve(0x1000 + kRingBytes + 0x1000);
  const uint32_t texture = stage.Reserve(0x1000), written_back = stage.Reserve(0x1000), picture = stage.Reserve(0x1000);
  stage.Word(device + 10896, written_back);
  stage.Word(device + 10900, written_back + 0x100);
  stage.Word(device + 13596, 1);
  const uint32_t header[] = {0x8A000002, picture | 6, (719u << 13) | 1279u, 0, 0, 0};
  for (uint32_t i = 0; i < std::size(header); ++i) stage.Word(texture + 28 + 4 * i, header[i]);
  return {device, ring, texture};
}

// The game's own Synchronize and Swap, on an empty ring.
void RunSwap(Stage& stage, const MemoryDevice& device, const Swap& swap, bool original) {
  const uint32_t first = device.ring + 0x1000;
  stage.Word(device.at + kRingEnd, first);
  stage.Word(device.at + 52, first + kRingBytes);
  stage.Word(device.at + 56, first + kRingBytes);
  stage.Word(device.at + ssf2t::kDeviceSwapFlags, swap.asynchronous ? ssf2t::kSwapWaitsAtTheFlip : 0);
  stage.Byte(device.at + kSecondFlip, swap.second_flip ? 0x40 : 0);
  std::array<uint32_t, 2> devices{};
  for (size_t i = 0; i < devices.size(); ++i) {
    devices[i] = stage.Word(stage.Word(kDevicePointers[i]));
    stage.Word(stage.Word(kDevicePointers[i]), device.at);
  }

  g_on_device = true;
  g_original_order = original;
  PPCContext& ctx = stage.ctx;
  const PPCContext saved = ctx;
  ctx.r1.u32 -= 0x200;
  ctx.r3.u64 = device.at;
  ctx.lr = swap.of_the_frame ? g_build->frame_return : g_build->frame_return + 4;
  Through(g_build->synchronize_address, g_build->synchronize, g_build->original_synchronize, ctx, stage.base);
  ctx.r3.u64 = device.at;
  ctx.r4.u64 = device.texture;
  ctx.r5.u64 = 0;
  g_build->swap(ctx, stage.base);
  ctx = saved;
  g_on_device = false;
  g_original_order = false;

  for (size_t i = devices.size(); i-- > 0;) stage.Word(stage.Word(kDevicePointers[i]), devices[i]);
}

Packets SwapPackets(Stage& stage, const Swap& swap, bool original) {
  stage.Restart();
  const MemoryDevice device = PlaceDevice(stage);
  RunSwap(stage, device, swap, original);
  stage.Word(device.ring, stage.Word(device.at + kRingEnd));
  const std::optional<Packets> packets = PacketsOf(stage, device.ring);
  Expect(packets && !packets->empty(), kSetup, std::string(swap.name) + ": the packets of a swap");
  return packets.value_or(Packets{});
}

bool GoesWithThePicture(const Packet& packet) {
  return packet.Is(kPicturePacket) || (packet.Type() == 0 && (packet.head & 0x7FFF) == kPictureTexture);
}
Packets Only(const Packets& packets, bool picture) {
  Packets kept;
  std::ranges::copy_if(packets, std::back_inserter(kept), [picture](const Packet& packet) {
    return picture ? GoesWithThePicture(packet) : !GoesWithThePicture(packet) && !packet.Is(kBinMask);
  });
  return kept;
}

using Ns = int64_t;
constexpr Ns kMs = 1'000'000, kVblank = 16'666'667;

struct Load {
  const char* name;
  Ns cpu, gpu, stall;
};
constexpr Load kLoads[] = {
    {"a light frame", 2 * kMs, 1 * kMs, 0},     {"a common frame", 4 * kMs, 3 * kMs, 0},
    {"both half busy", 8 * kMs, 8 * kMs, 0},    {"a busy CPU", 12 * kMs, 4 * kMs, 0},
    {"a busy GPU", 4 * kMs, 12 * kMs, 0},       {"a GPU behind the display", 4 * kMs, 18 * kMs, 0},
    {"a CPU behind the display", 20 * kMs, 4 * kMs, 0},
    {"a stall of 16 ms", 4 * kMs, 3 * kMs, 16 * kMs}, {"a stall of 33 ms", 4 * kMs, 3 * kMs, 33 * kMs},
    {"a stall of 50 ms", 4 * kMs, 3 * kMs, 50 * kMs}, {"a stall of 100 ms", 4 * kMs, 3 * kMs, 100 * kMs},
};

struct Timeline {
  std::vector<Ns> steps, drawn, pictures;
};

// The game's loop: a step of the CPU, its drawing behind the frame before it, and the packets of the swap in their order.
// The next step starts once the frame before has passed its vblank.
Timeline Run(const Packets& packets, const Load& load) {
  constexpr int kFrames = 300, kStallAt = 100;
  Timeline timeline;
  Ns step = 0, last_done = 0;
  for (int i = 0; i < kFrames; ++i) {
    timeline.steps.push_back(step);
    const Ns submitted = step + load.cpu + (i == kStallAt ? load.stall : 0);
    Ns now = std::max(submitted, last_done) + load.gpu;
    timeline.drawn.push_back(now);
    for (const Packet& packet : packets) {
      if (packet.Is(kInterrupt)) now = (now / kVblank + 1) * kVblank;
      if (packet.Is(kPicturePacket)) timeline.pictures.push_back(now);
    }
    step = std::max(submitted, last_done);
    last_done = now;
  }
  return timeline;
}

// A pad read as step n starts is drawn by step n + 1.
double ReadToPicture(const Timeline& timeline) {
  double total = 0;
  const size_t from = timeline.steps.size() / 2, to = timeline.steps.size() - 1;
  for (size_t i = from; i < to; ++i) total += double(timeline.pictures[i + 1] - timeline.steps[i]);
  return total / double(to - from) / kMs;
}

void TestSwap(Stage& stage) {
  std::printf("the packets of a frame\n");
  Packets with_port, original;
  for (const Swap& swap : {Swap{"the frame's swap", true, false, false}, Swap{"the frame's swap, state kept", true, false, true}}) {
    original = SwapPackets(stage, swap, true);
    with_port = SwapPackets(stage, swap, false);
    const auto count = [&](uint32_t command) {
      return std::ranges::count_if(with_port, [command](const Packet& packet) { return packet.Is(command); });
    };
    const auto place = [&](uint32_t command) {
      return std::ranges::find_if(with_port, [command](const Packet& packet) { return packet.Is(command); }) - with_port.begin();
    };
    Expect(place(kPicturePacket) < std::min(place(kInterrupt), place(kWaitForWord)) || count(kInterrupt) == 0, kPicture, swap.name);
    Expect(count(kPicturePacket) == 1 && count(kInterrupt) == 1, kOneWait,
           std::string(swap.name) + ": " + std::to_string(count(kPicturePacket)) + " pictures, " +
               std::to_string(count(kInterrupt)) + " waits");
    Expect(Only(with_port, false) == Only(original, false) && Only(with_port, true) == Only(original, true), kPackets, swap.name);
  }

  for (const Swap& swap : {Swap{"another caller", false, false, false}, Swap{"another caller, state kept", false, false, true},
                           Swap{"Direct3D's asynchronous swap", true, true, false}}) {
    Expect(SwapPackets(stage, swap, true) == SwapPackets(stage, swap, false), kOthers, swap.name);
  }
  stage.Restart();
  if (std::ranges::none_of(original, [](const Packet& packet) { return packet.Is(kPicturePacket); }) ||
      std::ranges::none_of(with_port, [](const Packet& packet) { return packet.Is(kPicturePacket); })) {
    Expect(false, kSetup, "a picture to follow");
    return;
  }

  for (const Load& load : kLoads) {
    const Timeline before = Run(original, load), after = Run(with_port, load);
    Expect(after.steps == before.steps, kPace, load.name);
    Expect(after.pictures == after.drawn, kLeaves, load.name);
    if (!g_defective) {
      std::printf("  calculated for %s: from the read to the picture %.1f ms, %.1f ms without the port\n", load.name,
                  ReadToPicture(after), ReadToPicture(before));
    }
  }
}

// ---- Fights played from the pads --------------------------------------------------------------------------------

constexpr uint32_t kY = 0xC, kStep = 4, kCountdown = 0x18, kHitClass = 0x55, kMove = 0x88;
constexpr uint32_t kProjectile = 0x1D4;  // the fighter's own, from the fight's block; 0 while there is none
constexpr uint32_t kDuration = 1, kAttack = 12;  // in an animation frame
constexpr uint8_t kNormalState = 0xA, kSpecialState = 0xC, kHitState = 0xE, kDownState = 0x14;
constexpr int kCentre = 640;

// Words as the fighter sees them from the left side: right is towards the opponent. They are mirrored for the other side.
constexpr uint16_t kAhead = kRight, kAway = kLeft;

struct Side {
  int16_t x, y, health;
  uint8_t state, step, move, hit_class;
  uint32_t record;
  uint16_t countdown;  // the ticks left of the record
  uint8_t attack;      // the attack box of the record; 0 without one
  bool operator==(const Side&) const = default;
};
struct Buttons {
  uint16_t pad, table, fight;  // the same buttons on their way to the fighter
  bool SameWords(const Buttons& other) const { return table == other.table && fight == other.fight; }
};
struct Shot {
  bool out;
  int16_t x, y;
  bool operator==(const Shot&) const = default;
};
struct Frame {
  Side mine, other;
  Shot shot, other_shot;
  Buttons my_buttons, other_buttons;
  bool operator==(const Frame& frame) const {
    return mine == frame.mine && other == frame.other && shot == frame.shot && other_shot == frame.other_shot;
  }
};
using Film = std::vector<Frame>;

std::string Text(const Side& side, const Buttons& buttons) {
  char text[256];
  std::snprintf(text, sizeof text,
                "pad %04X table %03X fight %03X, x %d y %d health %d state %X.%X move %d, record %08X with %d ticks left and attack %d",
                buttons.pad, buttons.table, buttons.fight, side.x, side.y, side.health, side.state, side.step, side.move,
                side.record, side.countdown, side.attack);
  return text;
}

int FirstDifference(const Film& a, const Film& b) {
  const auto [left, right] = std::ranges::mismatch(a, b);
  return left == a.end() && right == b.end() ? -1 : int(left - a.begin());
}

// Also in the words that the pads leave on their way to the fighters.
int FirstDivergence(const Film& a, const Film& b) {
  const auto [left, right] = std::ranges::mismatch(a, b, [](const Frame& x, const Frame& y) {
    return x == y && x.my_buttons.SameWords(y.my_buttons) && x.other_buttons.SameWords(y.other_buttons);
  });
  return left == a.end() && right == b.end() ? -1 : int(left - a.begin());
}

int FirstAttack(const Film& film, Side Frame::*side) {
  const auto found = std::ranges::find_if(film, [side](const Frame& frame) { return (frame.*side).attack != 0; });
  return found == film.end() ? -1 : int(found - film.begin());
}

struct Duel {
  uint8_t mine, other;
  int side;
  uint8_t style;
};

enum class Draws { kNothing, kInTheOriginalOrder, kInThePortsOrder };
enum class Gives { kAnything, kShot, kRise, kNoSpecial };

struct Scene {
  const char* name;
  Words mine, other;
  int gap, frames;
  Gives gives = Gives::kAnything;
};

std::map<uint32_t, uint8_t> g_durations;  // of the animation frames seen, as the game has them
uint32_t g_changed_record = 0;

struct DuelStage : Stage {
  Duel duel{};
  Moment start{};
  uint32_t device_end = 0;

  DuelStage(const FightBuild& game, PPCContext& guest_ctx, uint8_t* guest_base) : Stage{game, guest_ctx, guest_base} {}

  uint32_t Mine() const { return Fighter(duel.side); }
  uint32_t Other() const { return Fighter(1 - duel.side); }
  int Ahead() const { return duel.side == 0 ? 1 : -1; }
  std::string Where(const std::string& what) const {
    return std::string(fight.name) + (duel.style == kRemix ? " Remix" : " Classic") + ", fighter " + std::to_string(duel.mine) +
           " on side " + std::to_string(duel.side + 1) + ": " + what;
  }

  Side View(uint32_t fighter) const {
    const uint32_t record = Word(fighter + kAnimation);
    return {int16_t(Half(fighter + kX)), int16_t(Half(fighter + kY)), int16_t(Half(fighter + kHealth)), Byte(fighter + kState),
            Byte(fighter + kStep), Byte(fighter + kMove), Byte(fighter + kHitClass), record,
            Half(fighter + kCountdown), Byte(record + kAttack)};
  }
  Buttons ViewButtons(int side) const {
    return {g_pads[size_t(side)], uint16_t(Word(g_build->fighter_table + kInputEntry * uint32_t(side) + kCurrent)),
            Half(block + kPadWord[side])};
  }
  Shot ViewShot(uint32_t fighter) const {
    const uint16_t offset = Half(fighter + kProjectile);
    const uint32_t shot = offset != 0 && Byte(block + offset) != 0 ? block + offset : 0;
    return shot == 0 ? Shot{} : Shot{true, int16_t(Half(shot + kX)), int16_t(Half(shot + kY))};
  }

  bool Begin(const Duel& chosen) {
    duel = chosen;
    Restart();
    Word(fight.game_state, block);
    Call(fight.seed, {1, 0, 0});
    Byte(fight.style, duel.style);
    Byte(fight.mode, kLocalMatch);
    Byte(block + kSidesInPlay, 3);
    Byte(block + kDifficulty, 3);
    Byte(block + kAttract, 0);
    for (int side = 0; side < 2; ++side) {
      Byte(Fighter(side) + kSide, uint8_t(side));
      Byte(Fighter(side) + kCharacter, side == duel.side ? duel.mine : duel.other);
      Byte(Fighter(side) + kHumanFlag, 1);
      Byte(Fighter(side) + kJoined, 1);
      Half(Fighter(side) + kOpponent, uint16_t(kFighterBlock[1 - side]));
      Byte(Fighter(side) + kHidden, 0);
    }
    LoadFighters();
    Call(fight.enter_fight);
    Half(block + kSubPhase, 4);
    Call(fight.step);
    const bool ready = StartRound(1);
    Expect(ready, kSetup, Where("a round that starts"));
    start = Save();
    return ready;
  }

  // Both fighters' words from the pads, or straight into the table the pads fill, at the end of the same tick.
  Film Play(const Scene& scene, bool from_pads, int centre = kCentre, Draws draws = Draws::kNothing) {
    Load(start);
    if (Has(Defect::kStartupChanged) && g_changed_record != 0) {
      Byte(g_changed_record + kDuration, uint8_t(g_durations[g_changed_record] + 1));
    }
    Half(Mine() + kX, uint16_t(centre - Ahead() * (scene.gap / 2)));
    Half(Other() + kX, uint16_t(centre - Ahead() * (scene.gap / 2) + Ahead() * scene.gap));
    PlugPads();
    draw = nullptr;
    if (draws != Draws::kNothing) {
      draw = [this, device = PlaceDevice(*this), draws] {
        RunSwap(*this, device, {"the frame's swap", true, false, false}, draws == Draws::kInTheOriginalOrder);
      };
      device_end = g_heap.next;
    }
    Film film;
    for (int tick = 0; tick < scene.frames; ++tick) {
      const Buttons my_buttons = ViewButtons(duel.side), other_buttons = ViewButtons(1 - duel.side);
      Call(fight.step);
      film.push_back({View(Mine()), View(Other()), ViewShot(Mine()), ViewShot(Other()), my_buttons, other_buttons});
      std::array<uint16_t, 2> words{};
      words[size_t(duel.side)] = WordAt(scene.mine, tick);
      words[size_t(1 - duel.side)] = WordAt(scene.other, tick);
      if (duel.side == 1) std::ranges::transform(words, words.begin(), MirroredPad);
      if (from_pads) {
        for (size_t side = 0; side < 2; ++side) g_pads[side] = PadOf(words[side]);
        EndTick();
        continue;
      }
      Decode();
      for (uint32_t side = 0; side < 2; ++side) {
        const uint32_t entry = g_build->fighter_table + kInputEntry * side;
        const auto edges = ssf2t::netplay::MakeEdges(TableOf(words[side]), uint16_t(Word(entry + kCurrent)));
        Word(entry + kCurrent, edges.current);
        Word(entry + kPrevious, edges.previous);
        Word(entry + kPressed, edges.pressed);
      }
    }
    draw = nullptr;
    return film;
  }
};

Words Hadouken(uint16_t button, uint16_t ahead = kAhead) {
  return Script({{kDown, 2}, {uint16_t(kDown | ahead), 2}, {ahead, 1}, {uint16_t(ahead | button), 3}});
}
Words Shoryuken(uint16_t button) {
  return Script({{kAhead, 3}, {kDown, 3}, {kDown | kAhead, 2}, {uint16_t(kDown | kAhead | button), 3}});
}
Words Then(Words first, const Words& second) {
  first.insert(first.end(), second.begin(), second.end());
  return first;
}
Words NegativeEdge(int held) {
  constexpr uint16_t kHold = kHeavyPunch;
  return Script({{kHold, held}, {kHold | kDown, 2}, {kHold | kDown | kAhead, 2}, {kHold | kAhead, 1}, {kAhead, 3}});
}

bool GaveSpecial(const Film& film) {
  return std::ranges::any_of(film, [](const Frame& frame) { return frame.mine.state == kSpecialState; });
}

bool GaveWhatItShould(const Film& film, Gives gives) {
  if (gives == Gives::kAnything) return true;
  if (gives == Gives::kNoSpecial) return !GaveSpecial(film);
  if (gives == Gives::kShot) {
    return GaveSpecial(film) && std::ranges::any_of(film, [](const Frame& frame) { return frame.shot.out; });
  }
  return std::ranges::any_of(film, [&](const Frame& frame) {
    return frame.mine.state == kSpecialState && frame.mine.y >= film.front().mine.y + 20;
  });
}

std::vector<Scene> ScenesOf(uint8_t fighter) {
  if (fighter == kGuile) {
    return {{"Sonic Boom", Script({{kAway, 75}, {kAhead, 2}, {kAhead | kHeavyPunch, 3}}), {}, 200, 130, Gives::kShot},
            {"a boom without the charge", Script({{kAway, 5}, {kAhead, 2}, {kAhead | kHeavyPunch, 3}}), {}, 200, 60, Gives::kNoSpecial}};
  }
  Words turns;
  for (int i = 0; i < 6; ++i) turns.insert(turns.end(), {kAhead, kAway});
  return {
      {"walk forward", Script({{kAhead, 20}}), {}, 160, 40},
      {"walk back", Script({{kAway, 20}}), {}, 160, 40},
      {"crouch", Script({{kDown, 20}}), {}, 160, 40},
      {"jump", Script({{kUp, 3}}), {}, 160, 70},
      {"jump forward", Script({{kUp | kAhead, 3}}), {}, 160, 70},
      {"light punch", Script({{kLightPunch, 2}}), {}, 160, 50},
      {"medium punch", Script({{kMediumPunch, 2}}), {}, 160, 50},
      {"heavy punch", Script({{kHeavyPunch, 2}}), {}, 160, 60},
      {"light kick", Script({{kLightKick, 2}}), {}, 160, 50},
      {"medium kick", Script({{kMediumKick, 2}}), {}, 160, 50},
      {"heavy kick", Script({{kHeavyKick, 2}}), {}, 160, 60},
      {"a press of one tick", Script({{kLightPunch, 1}}), {}, 160, 50},
      {"a button held", Script({{kHeavyPunch, 30}}), {}, 160, 60},
      {"a low kick", Script({{kDown | kHeavyKick, 3}}), {}, 160, 60},
      {"a jump kick", Script({{kUp | kAhead, 3}, {0, 20}, {kHeavyKick, 2}}), {}, 120, 80},
      {"a turn every tick", turns, {}, 160, 40},
      {"punches from both", Script({{kHeavyPunch, 2}, {0, 30}, {kLightPunch, 2}}), Script({{0, 3}, {kMediumPunch, 2}}), 50, 90},
      {"Hadouken", Hadouken(kHeavyPunch), {}, 200, 110, Gives::kShot},
      {"Shoryuken", Shoryuken(kHeavyPunch), {}, 160, 90, Gives::kRise},
      {"Hadouken after changing sides", Then(Script({{kUp | kAhead, 3}, {0, 50}}), Hadouken(kHeavyPunch, kAway)), {}, 50, 130},
      {"a punch without the motion", Script({{kAway, 4}, {kAway | kHeavyPunch, 3}}), {}, 200, 60, Gives::kNoSpecial},
  };
}

std::string Text(const Film& film, size_t tick, Side Frame::*side, Buttons Frame::*buttons) {
  return Text(film[tick].*side, film[tick].*buttons) + ", first attack box at tick " + std::to_string(FirstAttack(film, side));
}

void CompareFilms(const DuelStage& stage, const Scene& scene, const Film& played, const Film& expected, const char* check = kFilm) {
  const int tick = FirstDivergence(played, expected);
  std::string where = scene.name;
  if (tick >= 0) {
    const size_t at = size_t(tick);
    const bool of_mine = played[at].mine != expected[at].mine || !played[at].my_buttons.SameWords(expected[at].my_buttons);
    const auto side = of_mine ? &Frame::mine : &Frame::other;
    const auto buttons = of_mine ? &Frame::my_buttons : &Frame::other_buttons;
    char command[64];
    std::snprintf(command, sizeof command, ", tick %d, command %03X of %s", tick,
                  WordAt(of_mine ? scene.mine : scene.other, tick - kPipeline), of_mine ? "the fighter" : "the opponent");
    where += std::string(command) + "\n    expected " + Text(expected, at, side, buttons) + "\n    got      " + Text(played, at, side, buttons);
  }
  Expect(tick < 0, check, stage.Where(where));
}

Words Later(Words words) {
  if (!words.empty()) words.insert(words.begin(), 0);
  return words;
}

void CheckScenes(DuelStage& stage, bool print) {
  const Scene nothing{"nothing", {}, {}, 160, 130};
  const Film idle = stage.Play(nothing, true);
  for (const Scene& scene : ScenesOf(stage.duel.mine)) {
    const Film played = stage.Play(scene, true), words = stage.Play(scene, false);
    CompareFilms(stage, scene, played, words);
    if (Has(Defect::kLateOneFrame)) {
      const Scene later{scene.name, Later(scene.mine), Later(scene.other), scene.gap, scene.frames};
      Expect(FirstDifference(played, stage.Play(later, false)) < 0, kDelay, stage.Where(std::string(scene.name) + ", a tick later"));
    }
    Expect(GaveWhatItShould(played, scene.gives), scene.gives == Gives::kNoSpecial ? kNearMiss : kMoves, stage.Where(scene.name));
    const Film still = stage.Play({"nothing", {}, {}, scene.gap, scene.frames}, false);
    const int moves = FirstDifference(played, still);
    Expect(moves >= kPipeline, kSetup, stage.Where(std::string(scene.name) + ": the fighter that moves"));
    if (print) std::printf("  %s: first seen %d ticks after the first read\n", scene.name, moves);
  }
  Expect(FirstDivergence(stage.Play(nothing, true), idle) < 0, kSetup, stage.Where("each fight starts from the same state"));
  if (stage.duel.mine != kRyu) return;
  const bool on_release = std::ranges::any_of(std::array{50, 60, 70, 80}, [&](int held) {
    const Scene scene{"Hadouken on the release", NegativeEdge(held), {}, 200, held + 70, Gives::kShot};
    const Film played = stage.Play(scene, true);
    CompareFilms(stage, scene, played, stage.Play(scene, false));
    return GaveWhatItShould(played, scene.gives);
  });
  Expect(on_release, kMoves, stage.Where("Hadouken on the release of a button"));
}

// The records before the attack box of each normal, against the durations in the game's own data. A normal takes its state
// a tick before its first record: that tick still shows the pose the fighter had.
void CheckStartup(DuelStage& stage, bool print) {
  for (const int gap : {50, 200}) {
    for (const Button& button : kButtons) {
      if (button.word < kLightPunch) continue;
      const Film played = stage.Play({"a normal", Script({{button.word, 2}}), {}, gap, 60}, true);
      const auto view = [&](size_t tick) -> const Side& { return played[tick].mine; };
      size_t at = 1;
      while (at < played.size() && (view(at).state != kNormalState || view(at).record == view(at - 1).record)) ++at;
      const size_t first = at;
      const std::string name = std::string(button.name) + ", gap " + std::to_string(gap);
      while (at < played.size() && view(at).attack == 0) {
        const uint32_t record = view(at).record;
        if (!g_defective) g_durations[record] = stage.Byte(record + kDuration);
        if (g_changed_record == 0) g_changed_record = record;
        size_t end = at;
        while (end < played.size() && view(end).record == record) ++end;
        const int duration = g_durations[record];
        char text[128];
        std::snprintf(text, sizeof text, ": record %08X shown %d ticks of %d, countdown from %d", record, int(end - at), duration,
                      view(at).countdown);
        Expect(int(end - at) == duration && view(at).countdown == duration, kStartup, stage.Where(name + text));
        at = end;
      }
      Expect(first < at && at < played.size(), kSetup, stage.Where(name + ": a normal with a startup and an attack box"));
      if (print && at < played.size()) {
        std::printf("  %s: record %08X at tick %d, attack %d of record %08X after %d ticks\n", name.c_str(), view(first).record,
                    int(first), view(at).attack, view(at).record, int(at - first));
      }
    }
  }
}

// The same pads with the game's swap in each tick, in its original order and in the port's.
void CheckNeutralSwap(DuelStage& stage) {
  struct End {
    Film film;
    Moment moment;
    size_t reads;
  };
  const auto play = [&](const Scene& scene, Draws draws) {
    End end{stage.Play(scene, true, kCentre, draws), stage.Save(), g_reads[0].size()};
    const auto device = end.moment.heap.begin() + (stage.start.next - stage.heap);
    std::fill(device, device + (stage.device_end - stage.start.next), uint8_t(0));
    return end;
  };
  for (const Scene& scene : ScenesOf(stage.duel.mine)) {
    const Film undrawn = stage.Play(scene, true);
    const End original = play(scene, Draws::kInTheOriginalOrder), port = play(scene, Draws::kInThePortsOrder);
    CompareFilms(stage, scene, original.film, undrawn, kNeutral);
    CompareFilms(stage, scene, port.film, original.film, kNeutral);
    Expect(port.reads == original.reads && port.moment.next == original.moment.next &&
               port.moment.data == original.moment.data && port.moment.heap == original.moment.heap,
           kNeutral, stage.Where(std::string(scene.name) + ": the memory and the reads after it"));
  }
}

void CheckGuards(DuelStage& stage) {
  const auto loses = [](const Film& film) {
    return std::ranges::any_of(film, [&](const Frame& frame) { return frame.mine.health < film.front().mine.health; });
  };
  const auto blocks = [](const Film& film) {
    return std::ranges::any_of(film, [](const Frame& frame) {
      return frame.mine.state == kHitState && (frame.mine.hit_class == 6 || frame.mine.hit_class == 8);
    });
  };
  struct Attack {
    const char* name;
    uint16_t attack, guard;
  };
  for (const Attack& attack : {Attack{"a high kick", kHeavyKick, kAway}, Attack{"a sweep", kDown | kHeavyKick, kDown | kAway}}) {
    int landed = 0;
    for (const int gap : {40, 50, 60, 70, 80}) {
      const Words kick = Script({{attack.attack, 3}});
      if (!loses(stage.Play({attack.name, {}, kick, gap, 60}, true))) continue;
      const Scene guarded{attack.name, Script({{attack.guard, 60}}), kick, gap, 60};
      const Film played = stage.Play(guarded, true);
      CompareFilms(stage, guarded, played, stage.Play(guarded, false));
      if (!blocks(played) && !loses(played)) continue;  // out of reach
      ++landed;
      Expect(!loses(played), kGuards, stage.Where(std::string(attack.name) + ", gap " + std::to_string(gap)));
    }
    Expect(landed > 0, kSetup, stage.Where(std::string(attack.name) + " that lands"));
  }
}

void CheckReversal(DuelStage& stage) {
  const Words sweep = Script({{kDown | kHeavyKick, 3}});
  const int centre = kCentre - stage.Ahead() * 33;
  const Film down = stage.Play({"a knockdown", {}, sweep, 95, 200}, true, centre);
  int rises = 0;
  for (int i = 11; i < int(down.size()) && rises == 0; ++i) {
    const Side& mine = down[size_t(i)].mine;
    if (mine.health < kFullHealth && mine.state != kHitState && mine.state != kDownState) rises = i;
  }
  Expect(rises > 0, kSetup, stage.Where("a sweep that knocks down"));
  if (rises == 0) return;
  bool found = false;
  for (int early = 14; early >= 2 && !found; --early) {
    const Scene scene{"Shoryuken on the rise", Then(Script({{0, rises - early}}), Shoryuken(kHeavyPunch)), sweep, 95, rises + 50};
    const Film played = stage.Play(scene, true, centre);
    const auto special = std::ranges::find(played, kSpecialState, [](const Frame& frame) { return frame.mine.state; });
    if (special == played.end() || special == played.begin()) continue;
    const uint8_t before = std::prev(special)->mine.state;
    if (before != kHitState && before != kDownState) continue;
    found = true;
    CompareFilms(stage, scene, played, stage.Play(scene, false, centre));
  }
  Expect(found, kReversal, stage.Where("every start of the motion"));
}

void TestFights(DuelStage& stage) {
  std::printf("fights from the pads\n");
  for (const uint8_t style : {kRemix, kClassic}) {
    for (const int side : {0, 1}) {
      for (const uint8_t fighter : {kRyu, kGuile}) {
        if (g_case && (style != kRemix || side != 0)) continue;
        if (!stage.Begin({fighter, kRyu, side, style})) return;
        const bool print = !g_case && style == kRemix && side == 0;
        if (Needs({kFilm, kMoves, kNearMiss})) CheckScenes(stage, print);
        if (Needs({kNeutral})) CheckNeutralSwap(stage);
        if (fighter != kRyu) continue;
        if (Needs({kStartup})) CheckStartup(stage, print);
        if (Needs({kGuards})) CheckGuards(stage);
        if (Needs({kReversal})) CheckReversal(stage);
      }
    }
  }
}

int g_baseline_failures = 0;  // of a defect run, before its defect

void RunTests(DuelStage& stage) {
  if (!g_case) TestOrder();
  if (Needs({kPress, kRelease, kOneTick, kTogether, kPlayers, kNewest, kNoLag, kDelay})) TestPads(stage);
  if (Needs({kPicture, kOneWait, kPackets, kOthers, kPace, kLeaves})) TestSwap(stage);
  if (Needs({kFilm, kMoves, kNearMiss, kReversal, kGuards, kStartup, kNeutral})) TestFights(stage);
}

std::string RunText() {
#if defined(_WIN32)
  const std::string platform = "Windows, ";
#else
  const std::string platform = "Linux, ";
#endif
  return platform + g_build->fight.name + (g_defective ? std::string(", with the defect ") + g_case->name : ", without a defect");
}

REX_FUNC(HarnessEntry) {
  g_describe = RunText;
  DuelStage stage{g_build->fight, ctx, base};
  const bool ready = stage.Boot();
  Expect(ready, kSetup, std::string(g_build->fight.name) + ": the game's boot");
  if (!ready) return;
  if (g_case) {
    std::printf("the same checks without the defect\n");
    RunTests(stage);
    g_baseline_failures = g_failures;
    if (g_failures != 0) return;
    std::printf("with the defect\n");
    g_defect = g_case->defect;
    g_defective = true;
  }
  RunTests(stage);
  std::fflush(stdout);
}

}  // namespace

int main(int argc, char** argv) {
  NoCrashDialogs();
  const std::string image = argc > 1 ? argv[1] : "";
  if (image == "base013") g_build = &kBase013;
  if (image == "tu023") g_build = &kTitleUpdate023;
  const std::string option = argc > 2 ? argv[2] : "";
  for (const DefectCase<Defect>& known : kDefects) {
    if (option == std::string("--defect=") + known.name) g_case = &known;
  }
  if (!g_build || argc > 3 || (argc > 2 && !g_case)) {
    std::printf("usage: %s base013|tu023 [--defect=<name>], where <name> is one of:\n", argv[0]);
    for (const DefectCase<Defect>& known : kDefects) std::printf("  %s\n", known.name);
    return 2;
  }
  const std::filesystem::path source = SSF2T_SOURCE_DIR;
  const bool update = g_build->fight.guest == ssf2t::GuestVersion::kTitleUpdate023;
  if (!GameFilesAreHere(source / "game/extracted", update)) {
    std::printf("not run: the game files are not on this machine\n");
    return 77;
  }
  FailIfStuck(std::chrono::seconds(540));

  HeadlessApp app("ssf2t_input_latency_tests");
  if (!app.Start() || !rex::ppc::AddRecompiledCode(REX_RECOMPILED_CODE())) return SetupFailed("runtime modules");
  const std::filesystem::path install =
      rex::platform::GetExecutableFolder() / "input-latency-tmp" / (image + "-" + (g_case ? g_case->name : "none"));
  if (!MakeInstall(source / "game/extracted", install, update)) return SetupFailed("a copy of the game's executable");
  if (!RunHarness(g_build->fight.guest, HarnessEntry, install)) return SetupFailed("the title did not load");
  const bool clean = app.Shutdown() == 0;

  std::printf("%s: %d checks, %d failures\n", image.c_str(), g_checks, g_failures);
  if (!clean) return SetupFailed("the app did not shut down cleanly");
  return Verdict(g_case, g_baseline_failures);
}
