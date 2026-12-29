// A controller or the keyboard of one player, from the device to the fighter: SDL virtual controllers, ReXGlue's SDL3
// driver, the XAM calls the game makes and the game's own pad code, on both recompiled images. With "normal", the same
// calls as the port ships them. Exits 77 without the game files.
//
// Run: ssf2t_local_play_tests base013|tu023 pad1|pad2|keyboard|normal [--defect=<name>]

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include <rex/kernel/export.h>
#include <rex/module.h>
#include <rex/ppc/hook.h>
#include <rex/xam/title_lifecycle.h>

#include "defect_proof.h"
#include "fight_arena.h"
#include "netplay/rollback_core.h"
#include "netplay/input_route.h"
#include "virtual_pad.h"

using namespace ssf2t::test;
using ssf2t::local_session::Session;

namespace {

constexpr char kSetup[] = "the scenario is set up";
constexpr char kReturns[] = "each call answers for the players who are there and refuses the others";
constexpr char kSame[] = "the game's calls give what ReXGlue's own functions give";
constexpr char kBuffers[] = "a call writes its own structure, nothing around it, and nothing when it is refused";
constexpr char kPadState[] = "the buttons, sticks, triggers and packet number of the player's device reach the game unchanged";
constexpr char kKeystroke[] = "a press is one keystroke of the player's own number";
constexpr char kRumble[] = "vibration reaches the player's controller only";
constexpr char kFighter[] = "the player's device moves the player's fighter and no other";
constexpr char kTable[] = "the player's device fills its own entry of the game's controller table, which Character Select reads, and no other";
constexpr char kFocus[] = "focus decides for the keyboard and not for a test instance's controller";
constexpr char kReplug[] = "an unplugged controller is an idle pad, and works again when it is back";

constexpr uint32_t kOk = 0, kNoDevice = 0x48F, kBadArguments = 0xA0, kNoKeystroke = 0x10D2;
constexpr uint32_t kGamepad = 1, kAnyUser = 1u << 30;

SessionApp* g_app = nullptr;
bool g_local = false, g_keyboard = false;
std::vector<VirtualPad*> g_pads;
VirtualPad* g_own = nullptr;    // null for the keyboard
uint32_t g_user = 0;            // the game's user of the device under test
uint32_t g_users = 1;           // how many users have a device

// What a defect does to the game's read of a pad.
void OnReadPad(PPCFunc* original, PPCContext& ctx, uint8_t* base) {
  const uint32_t state = ctx.r4.u32;
  if (DEFECT(other_index)) ctx.r3.u64 = ctx.r3.u32 ^ 1;
  original(ctx, base);
  if (DEFECT(return_changed)) ctx.r3.u64 = kOk;
  if (!state || ctx.r3.u32 != kOk) return;
  if (DEFECT(buttons_changed)) ssf2t::GuestStore8(base, state + 5, ssf2t::GuestHost(base, state)[5] ^ 1);
  if (DEFECT(writes_past_state)) ssf2t::GuestStore8(base, state + 16, 0);
}

}  // namespace

REX_EXTERN(__imp__base013_sub_839C5180);
REX_EXTERN(__imp__tu023_sub_839C58E0);
REX_HOOK_RAW(base013_sub_839C5180) { OnReadPad(__imp__base013_sub_839C5180, ctx, base); }
REX_HOOK_RAW(tu023_sub_839C58E0) { OnReadPad(__imp__tu023_sub_839C58E0, ctx, base); }

REX_EXTERN(__imp__XamInputGetState);
REX_EXTERN(__imp__XamInputGetCapabilities);
REX_EXTERN(__imp__XamInputSetState);
REX_EXTERN(__imp__XamInputGetKeystrokeEx);
REX_EXTERN(base013_sub_823F3B90);
REX_EXTERN(base013_sub_823D37C0);
REX_EXTERN(base013_sub_823D3168);
REX_EXTERN(base013_sub_82250968);
REX_EXTERN(base013_sub_8237B170);
REX_EXTERN(tu023_sub_823F4300);
REX_EXTERN(tu023_sub_823D3E38);
REX_EXTERN(tu023_sub_823D3780);
REX_EXTERN(tu023_sub_822509B0);
REX_EXTERN(tu023_sub_8237B240);

namespace {

// The game's pad code, as in input_latency_tests.cpp.
struct PadBuild {
  const FightBuild& fight;
  PPCFunc *read_pad, *poll, *consume, *copy, *decode, *step_history;
  uint32_t controller_table, fighter_table, buffers, keys, key_list, actions, buttons, second_buttons, busy, no_pads, active_user;
};
const PadBuild kBuilds[] = {
    {kFightBase013, base013_sub_839C5180, base013_sub_823F3B90, base013_sub_823D37C0, base013_sub_823D3168,
     base013_sub_82250968, base013_sub_8237B170, 0x83CD6560, 0x83CD62F0, 0x83E3A040, 0x83A38B10, 0x8200B1E8, 0x83C31DD8,
     0x83CD5158, 0x83CA6D66, 0x83E37F74, 0x83E38488,
     ssf2t::netplay::Base013Netplay::kActiveUser},
    {kFightTitleUpdate023, tu023_sub_839C58E0, tu023_sub_823F4300, tu023_sub_823D3E38, tu023_sub_823D3780,
     tu023_sub_822509B0, tu023_sub_8237B240, 0x83CD6A78, 0x83CD6808, 0x83E3A560, 0x83A38B88, 0x8200B1F0, 0x83C322F0,
     0x83CD5670, 0x83CA727E, 0x83E3848C, 0x83E389A8, ssf2t::netplay::TitleUpdate023Netplay::kActiveUser},
};
const PadBuild* g_build = nullptr;

constexpr uint32_t kUsers = 4, kInputEntry = 156, kPadBuffer = 2100, kPorts = 0x83A37C08;
constexpr uint32_t kFighterWord = 912, kAttract = 920;
// A side with no controller. A side on an empty slot is a lost controller to the game, which then stops reading pads.
constexpr uint32_t kNobody = 0xFFFFFFFF;
constexpr uint16_t kLightPunch = 0x10, kMediumPunch = 0x20, kHeavyPunch = 0x40;
constexpr uint16_t kLightKick = 0x100, kMediumKick = 0x200, kHeavyKick = 0x400;
constexpr int kPipeline = 2;  // ticks from a read to the fighter

struct Command {
  const char* name;
  SDL_GamepadButton button;
  rex::VirtualKey key;  // kNone: not tried on the keyboard
  uint16_t pad;
  uint16_t table;    // in the game's controller table, where the kicks have other bits than in the fight
  uint16_t fighter;  // 0: not a button of the fight
};
constexpr rex::VirtualKey kNoKey = rex::VirtualKey::kNone;
constexpr Command kCommands[] = {
    {"up", SDL_GAMEPAD_BUTTON_DPAD_UP, kNoKey, rex::hid::kPadDPadUp, kUp, kUp},
    {"down", SDL_GAMEPAD_BUTTON_DPAD_DOWN, kNoKey, rex::hid::kPadDPadDown, kDown, kDown},
    {"left", SDL_GAMEPAD_BUTTON_DPAD_LEFT, kNoKey, rex::hid::kPadDPadLeft, kLeft, kLeft},
    {"right", SDL_GAMEPAD_BUTTON_DPAD_RIGHT, kNoKey, rex::hid::kPadDPadRight, kRight, kRight},
    {"A, confirm and light punch", SDL_GAMEPAD_BUTTON_SOUTH, rex::VirtualKey::kSpace, rex::hid::kPadA, kLightPunch, kLightPunch},
    {"B, cancel and medium punch", SDL_GAMEPAD_BUTTON_EAST, rex::VirtualKey::kBack, rex::hid::kPadB, kMediumPunch, kMediumPunch},
    {"X, heavy punch", SDL_GAMEPAD_BUTTON_WEST, rex::VirtualKey::kL, rex::hid::kPadX, kHeavyPunch, kHeavyPunch},
    {"Y, light kick", SDL_GAMEPAD_BUTTON_NORTH, rex::VirtualKey::kP, rex::hid::kPadY, 0x80, kLightKick},
    {"LB, medium kick", SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, kNoKey, rex::hid::kPadLeftShoulder, 0x100, kMediumKick},
    {"RB, heavy kick", SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, kNoKey, rex::hid::kPadRightShoulder, 0x200, kHeavyKick},
    {"Start", SDL_GAMEPAD_BUTTON_START, rex::VirtualKey::kReturn, rex::hid::kPadStart, 0, 0},
    {"Back", SDL_GAMEPAD_BUTTON_BACK, kNoKey, rex::hid::kPadBack, 0, 0},
};

// Those the device under test can give.
std::vector<Command> Commands() {
  std::vector<Command> commands;
  for (const Command& command : kCommands) {
    if (!g_keyboard || command.key != kNoKey) commands.push_back(command);
  }
  return commands;
}

void Hold(const Command& command, bool down) {
  if (g_keyboard) g_app->Key(command.key, down);
  else g_own->Button(command.button, down);
}
// Every controller but the one under test.
void OthersHold(SDL_GamepadButton button, bool down) {
  for (VirtualPad* pad : g_pads) {
    if (pad != g_own) pad->Button(button, down);
  }
}

struct Play : FightArena {
  Play(const FightBuild& game, PPCContext& guest_ctx, uint8_t* guest_base) : FightArena{game, guest_ctx, guest_base} {}

  // ---- The calls ----

  static constexpr uint32_t kGuard = 32;
  static constexpr uint8_t kUntouched = 0xCD;
  uint32_t Out() const { return scratch + kGuard; }

  struct Answer {
    uint32_t code = 0;
    std::vector<uint8_t> bytes;
    bool inside = false;     // nothing around the structure changed
    bool untouched = false;  // nor the structure
    bool operator==(const Answer&) const = default;
  };
  // `call` writes its structure of `size` bytes at Out(), with guard bytes on both sides.
  template <typename Function>
  Answer Ask(uint32_t size, const Function& call) const {
    const std::vector<uint8_t> guard(kGuard, kUntouched), fresh(size, kUntouched);
    std::memset(At(scratch), kUntouched, kGuard * 2 + size);
    Answer answer;
    answer.code = call(Out());
    answer.bytes.assign(At(Out()), At(Out()) + size);
    answer.inside = std::equal(guard.begin(), guard.end(), At(scratch)) &&
                    std::equal(guard.begin(), guard.end(), At(Out() + size));
    answer.untouched = answer.bytes == fresh;
    return answer;
  }
  Answer GameState(uint32_t user) const {
    return Ask(16, [&](uint32_t out) { return Call(g_build->read_pad, {user, out}); });
  }
  Answer State(PPCFunc* function, uint32_t user, uint32_t flags = kGamepad) const {
    return Ask(16, [&](uint32_t out) { return Call(function, {user, flags, out}); });
  }
  Answer Capabilities(PPCFunc* function, uint32_t user, uint32_t flags = kGamepad) const {
    return Ask(20, [&](uint32_t out) { return Call(function, {user, flags, out}); });
  }
  uint32_t Vibrate(uint32_t user, uint16_t speed) const {
    Half(scratch, speed);
    Half(scratch + 2, speed);
    return Call(__imp__XamInputSetState, {user, 0, scratch, 0, 0, 0});
  }
  // The answer's structure, and the user the call leaves at its first argument.
  std::pair<Answer, uint32_t> Keystroke(uint32_t user, uint32_t flags) const {
    const uint32_t user_at = scratch + 0xC0;
    Word(user_at, user);
    Answer answer = Ask(8, [&](uint32_t out) { return Call(__imp__XamInputGetKeystrokeEx, {user_at, flags, out}); });
    return {answer, Word(user_at)};
  }

  uint32_t Packet() const {
    const Answer answer = GameState(g_user);
    return ssf2t::LoadBE32(answer.bytes.data(), 0);
  }
  uint16_t Buttons(uint32_t user) const {
    const Answer answer = GameState(user);
    return answer.code == kOk ? ssf2t::LoadBE16(answer.bytes.data(), 4) : uint16_t(0);
  }

  // ---- The game's own pad code ----

  void PlugPads(uint32_t first_port, uint32_t second_port) {
    const PadBuild& b = *g_build;
    Restart();
    Word(fight.game_state, block);
    Byte(block + kAttract, 0);
    Byte(fight.mode, kLocalMatch);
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
    Word(b.active_user, g_user);  // the one the game checks for a side with no controller
    for (uint32_t user = 0; user < kUsers; ++user) {
      for (uint32_t i = 0; i < 8; ++i) Word(b.actions + 100 * user + 52 + 4 * i, i);
    }
    for (uint32_t side = 0; side < 2; ++side) {
      for (uint32_t i = 0; i < 6; ++i) Byte(b.buttons + 8 * side + i, uint8_t(i));
      Half(block + kPadWord[side], 0);
    }
    g_fight = false;
    Call(b.poll);  // a pad never read counts as unplugged, and its first press is dropped
    g_fight = true;
  }
  void Tick() const {
    const PadBuild& b = *g_build;
    Call(b.step_history);
    Call(b.decode);
    g_fight = false;
    Call(b.poll);
    Call(b.consume);
    Call(b.copy);
    g_fight = true;
  }
  // The word tests/fight_player.cpp drives Character Select and the fights with.
  uint16_t TableOf(uint32_t user) const {
    namespace np = ssf2t::netplay;
    return np::ControllerWord(Word(np::ControllerWordAddress(g_build->controller_table, user)));
  }
  uint16_t FighterReads(int side) const { return Half(Fighter(side) + kFighterWord); }
};
Play* g_play = nullptr;

std::string User(uint32_t user) { return "user " + std::to_string(user); }

PPCFunc* OfReXGlue(std::string_view name) {
  for (const rex::kernel::ExportEntry& entry : rex::kernel::GetExports(rex::kernel::ExportModule::kXAM)) {
    if (entry.name == name) return entry.fn;
  }
  return nullptr;
}

// ---- The scenarios ------------------------------------------------------------------------------------------------

void Calls() {
  const Play& play = *g_play;
  PPCFunc* const state = OfReXGlue("XamInputGetState");
  PPCFunc* const capabilities = OfReXGlue("XamInputGetCapabilities");
  Expect(state && capabilities, kSetup, "ReXGlue's functions");
  if (!state || !capabilities) return;
  for (const uint32_t user : {0u, 1u, 2u, 3u, 4u, 7u, 0xFFu}) {
    const uint32_t expected = user < g_users || user == 0xFF ? kOk : kNoDevice;
    const Play::Answer game = play.GameState(user), caps = play.Capabilities(__imp__XamInputGetCapabilities, user);
    Expect(game.code == expected && caps.code == expected, kReturns, User(user));
    Expect(game.inside && caps.inside && (expected == kOk || (game.untouched && caps.untouched)), kBuffers, User(user));
    if (g_defective) continue;
    Expect(game == play.State(state, user) && caps == play.Capabilities(capabilities, user), kSame, User(user));
    if (user == g_user && !g_keyboard) Expect(caps.bytes[0] == 1 && ssf2t::LoadBE16(caps.bytes.data(), 4) != 0, kReturns, User(user) + ", what it has");
  }
  if (g_defective) return;
  const Play::Answer keyboard = play.State(__imp__XamInputGetState, 0, 2);
  Expect(keyboard.code == kNoDevice && keyboard.untouched, kReturns, "a device that is not a gamepad");
  Expect(play.State(__imp__XamInputGetState, 3, kGamepad | kAnyUser).code == kOk, kReturns, "any user");
  Expect(play.Call(__imp__XamInputGetState, {g_user, kGamepad, 0}) == kOk, kReturns, "asked without a structure");
  Expect(play.Call(__imp__XamInputGetCapabilities, {g_user, kGamepad, 0}) == kBadArguments, kReturns, "capabilities without a structure");
  Expect(play.Call(__imp__XamInputSetState, {g_user, 0, 0}) == kBadArguments, kReturns, "vibration without a structure");
  Expect(play.Vibrate(g_users, 0) == kNoDevice && play.Vibrate(4, 0) == kNoDevice, kReturns, "vibration of nobody");
}

void PadState() {
  const Play& play = *g_play;
  const uint32_t idle = play.Packet();
  Expect(play.Packet() == idle && play.Buttons(g_user) == 0, kPadState, "read twice without a change");
  for (const Command& command : Commands()) {
    const uint32_t before = play.Packet();
    Hold(command, true);
    const uint16_t held = play.Buttons(g_user);
    const uint32_t pressed = play.Packet();
    const uint32_t again = play.Packet();
    Hold(command, false);
    Expect(held == command.pad && play.Buttons(g_user) == 0, kPadState, command.name);
    Expect(pressed == before + 1 && again == pressed && play.Packet() == pressed + 1, kPadState, std::string(command.name) + ", the packet number");
  }
  if (g_keyboard) return;
  g_own->Axis(SDL_GAMEPAD_AXIS_LEFTX, -32768);
  g_own->Axis(SDL_GAMEPAD_AXIS_RIGHTX, 32767);
  g_own->Axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 32767);
  const std::vector<uint8_t> bytes = play.GameState(g_user).bytes;
  const auto stick = [&bytes](size_t at) { return int16_t(ssf2t::LoadBE16(bytes.data(), at)); };
  // The driver turns a centred vertical axis into -1.
  Expect(bytes[6] == 255 && bytes[7] == 0 && stick(8) < -30000 && std::abs(stick(10)) <= 1 && stick(12) > 30000 &&
             std::abs(stick(14)) <= 1,
         kPadState, "the sticks and triggers");
  g_own->Axis(SDL_GAMEPAD_AXIS_LEFTX, 0);
  g_own->Axis(SDL_GAMEPAD_AXIS_RIGHTX, 0);
  g_own->Axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER, SDL_JOYSTICK_AXIS_MIN);  // where a trigger rests
}

void Keystrokes() {
  if (g_keyboard) return;  // its keys are typed, not read as a pad
  const Play& play = *g_play;
  const auto drain = [&play](uint32_t user, uint32_t flags) {
    for (int i = 0; i < 16 && play.Keystroke(user, flags).first.code == kOk; ++i) {
    }
  };
  for (const uint32_t flags : {kGamepad, kGamepad | kAnyUser}) {
    drain(0, kGamepad | kAnyUser);
    Expect(play.Keystroke(g_user, flags).first.code == kNoKeystroke, kKeystroke, "without a press");
    OthersHold(SDL_GAMEPAD_BUTTON_NORTH, g_local);
    g_own->Button(SDL_GAMEPAD_BUTTON_SOUTH, true);
    const auto [press, user] = play.Keystroke(g_user, flags);
    constexpr uint16_t kVirtualA = 0x5800;
    Expect(press.code == kOk && press.inside && ssf2t::LoadBE16(press.bytes.data(), 0) == kVirtualA && press.bytes[6] == g_user &&
               user == g_user,
           kKeystroke, "A");
    g_own->Button(SDL_GAMEPAD_BUTTON_SOUTH, false);
    OthersHold(SDL_GAMEPAD_BUTTON_NORTH, false);
  }
  drain(0, kGamepad | kAnyUser);
}

void Vibration() {
  const Play& play = *g_play;
  std::vector<int> before;
  for (const VirtualPad* pad : g_pads) before.push_back(pad->rumbles());
  Expect(play.Vibrate(g_user, 0xFFFF) == kOk, kRumble, "accepted");
  bool only = true;
  for (size_t i = 0; i < g_pads.size(); ++i) only = only && (g_pads[i]->rumbles() > before[i]) == (g_pads[i] == g_own);
  Expect(only, kRumble, "its own controller");
  play.Vibrate(g_user, 0);
}

// The same tick has the opposite direction and another button on every other controller.
void ToTheFighter() {
  Play& play = *g_play;
  for (const int side : {0, 1}) {
    for (const Command& command : Commands()) {
      if (command.fighter == 0) continue;
      play.PlugPads(side == 0 ? g_user : kNobody, side == 0 ? kNobody : g_user);
      Hold(command, true);
      OthersHold(command.button == SDL_GAMEPAD_BUTTON_DPAD_LEFT ? SDL_GAMEPAD_BUTTON_DPAD_RIGHT : SDL_GAMEPAD_BUTTON_DPAD_LEFT, true);
      std::vector<uint16_t> mine, other;
      for (int tick = 0; tick < kPipeline + 2; ++tick) {
        play.Tick();
        mine.push_back(play.FighterReads(side));
        other.push_back(play.FighterReads(1 - side));
      }
      bool own_entry = (play.TableOf(g_user) & command.table) == command.table;
      // The game leaves an empty slot with what it read for the one before it, so only real users are looked at.
      for (uint32_t user = 0; user < g_users; ++user) {
        own_entry = own_entry && (user == g_user || (play.TableOf(user) & command.table) == 0);
      }
      Expect(own_entry, kTable, command.name);
      Hold(command, false);
      OthersHold(SDL_GAMEPAD_BUTTON_DPAD_LEFT, false);
      OthersHold(SDL_GAMEPAD_BUTTON_DPAD_RIGHT, false);
      for (int tick = 0; tick < kPipeline + 1; ++tick) play.Tick();
      Expect(mine.back() == command.fighter && std::ranges::all_of(other, [](uint16_t word) { return word == 0; }) &&
                 play.FighterReads(side) == 0,
             kFighter, std::string(command.name) + ", side " + std::to_string(side + 1));
    }
  }
}

void Focus() {
  const Play& play = *g_play;
  const Command a = kCommands[4];
  g_app->Focus(false);
  Hold(a, true);
  Expect(play.Buttons(g_user) == (g_local && !g_keyboard ? a.pad : 0), kFocus, "without it");
  Hold(a, false);
  g_app->Focus(true);
  Hold(a, true);
  Expect(play.Buttons(g_user) == a.pad, kFocus, "with it");
  Hold(a, false);
}

void Unplugged() {
  if (!g_local || g_keyboard) return;
  const Play& play = *g_play;
  g_own->Button(SDL_GAMEPAD_BUTTON_SOUTH, true);
  g_own->Detach();
  OthersHold(SDL_GAMEPAD_BUTTON_EAST, true);
  const Play::Answer gone = play.GameState(g_user);
  Expect(gone.code == kOk && std::all_of(gone.bytes.begin() + 4, gone.bytes.end(), [](uint8_t byte) { return byte == 0; }) && gone.inside,
         kReplug, "gone");
  OthersHold(SDL_GAMEPAD_BUTTON_EAST, false);
  g_own->Attach();
  play.GameState(g_user);  // the driver opens it at a read, and hears nothing of it before that
  g_own->Button(SDL_GAMEPAD_BUTTON_NORTH, true);
  Expect(play.Buttons(g_user) == rex::hid::kPadY, kReplug, "back");
  g_own->Button(SDL_GAMEPAD_BUTTON_NORTH, false);
}

struct Counterproof {
  DefectProof proof;
  void (*scenario)();
};
const Counterproof kCounterproofs[] = {
    {{"other_index", {kPadState}}, PadState},
    {{"buttons_changed", {kPadState}}, PadState},
    {{"return_changed", {kReturns}}, Calls},
    {{"writes_past_state", {kBuffers}}, Calls},
};
const Counterproof* g_case = nullptr;
int g_result = 1;

REX_FUNC(HarnessEntry) {
  // Load alone leaves XAM without the input system; Launch, which needs a window, is what attaches it.
  auto* const xam = REX_INTERFACE(rex::xam::IXAMTitleLifecycle);
  Expect(xam, kSetup, "XAM's title lifecycle");
  if (!xam) return;
  xam->AttachSystems(nullptr, &g_app->input(), {});
  Play play{g_build->fight, ctx, base};
  g_play = &play;
  const bool ready = play.Boot();
  Expect(ready, kSetup, "the game's boot");
  if (!ready) return;
  if (g_case) {
    g_result = ProveDefect(g_case->proof, [] {
      g_defective = !ssf2t::test::g_defect.empty();
      g_case->scenario();
    }, g_failed);
    return;
  }
  for (const auto scenario : {Calls, PadState, Keystrokes, Vibration, ToTheFighter, Focus, Unplugged}) scenario();
  g_result = g_checks > 0 && g_failures == 0 ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
  NoCrashDialogs();
  const std::string image = argc > 1 ? argv[1] : "", device = argc > 2 ? argv[2] : "", option = argc > 3 ? argv[3] : "";
  for (const PadBuild& build : kBuilds) {
    if (image == build.fight.name) g_build = &build;
  }
  for (const Counterproof& known : kCounterproofs) {
    if (option == "--defect=" + std::string(known.proof.name)) g_case = &known;
  }
  g_keyboard = device == "keyboard";
  g_local = g_keyboard || device == "pad1" || device == "pad2";
  if (!g_build || (!g_local && device != "normal") || (!option.empty() && !g_case)) {
    std::printf("usage: %s base013|tu023 pad1|pad2|keyboard|normal [--defect=<name>]\n", argv[0]);
    return 2;
  }
  const std::filesystem::path game = std::filesystem::path(SSF2T_SOURCE_DIR) / "game/extracted";
  const bool update = g_build->fight.guest == ssf2t::GuestVersion::kTitleUpdate023;
  if (!GameFilesAreHere(game, update)) {
    std::printf("not run: the game files are not on this machine\n");
    return 77;
  }
  FailIfStuck(std::chrono::seconds(300));
  if (!OnlyVirtualControllers()) return SetupFailed("SDL's joysticks");

  const std::string name = image + "-" + device + "-" + (g_case ? std::string(g_case->proof.name) : "none");
  const std::filesystem::path folder = rex::platform::GetExecutableFolder() / "local-play-tmp" / name;
  VirtualPad one(1), two(2);
  g_pads = {&one, &two};
  Session session;
  session.player = device == "pad2" || g_keyboard ? 2 : 1;
  session.keyboard = g_keyboard;
  session.pad = uint32_t(session.player - 1);
  session.logs = folder / "session" / ("player" + std::to_string(session.player)) / "logs";
  if (!g_keyboard) g_own = session.player == 1 ? &one : &two;
  if (g_local) {
    ssf2t::local_session::StartPads(session);
  } else {
    // As shipped: the keyboard is user 0 and the controllers follow.
    g_user = 1;
    g_users = 3;
  }

  SessionApp app("ssf2t_local_play_tests", g_local ? &session : nullptr);
  g_app = &app;
  if (!app.Start() || !rex::ppc::AddRecompiledCode(REX_RECOMPILED_CODE())) return SetupFailed("runtime modules");
  if (!MakeInstall(game, folder / "game", update)) return SetupFailed("a copy of the game's executable");
  if (!RunHarness(g_build->fight.guest, HarnessEntry, folder / "game")) return SetupFailed("the title did not load");
  const bool clean = app.Shutdown() == 0;
  if (g_local) ssf2t::local_session::StopPads();
  std::printf("%s, %s: %d checks, %d failures\n", image.c_str(), device.c_str(), g_checks, g_failures);
  return clean ? g_result : SetupFailed("the app did not shut down cleanly");
}
