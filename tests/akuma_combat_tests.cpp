// Issue #13 on a recompiled image: HD Remix Akuma in the game's own fights, with the port's hooks and the option Off
// and On. Exits 77 without the game files.
// Run: ssf2t_akuma_combat_tests base013|tu023 [--defect=<name in kDefects> | --matrix=projectile|moves]

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <initializer_list>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <rex/platform/file.h>
#include <rex/ppc/hook.h>
#include <rex/settings_registry.h>

#include "character/evil_ryu_moves.h"
#include "character/fighter_identity.h"
#include "character/ultra_audio.h"
#include "character/ultra_fighters.h"
#include "character/versus_cpu.h"
#include "character/violent_ken_actions.h"
#include "fight_arena.h"
#include "port_settings.h"

// The port's hooks, as functions a defect can change.
#pragma push_macro("REX_HOOK_RAW")
#undef REX_HOOK_RAW
#define REX_HOOK_RAW(name) [[maybe_unused]] static void Port_##name(PPCContext& __restrict ctx, uint8_t* base)
#include "../src/character/akuma_bug_fixes.cpp"
#pragma pop_macro("REX_HOOK_RAW")

namespace fs = std::filesystem;
namespace character = ssf2t::character;
using namespace ssf2t::test;

namespace {

enum class Defect {
  kNone, kOriginalBox, kShortFront, kTallBox, kMirroredBox, kClassicLeak, kOnlineLeak, kNetplayLeak, kOtherFighter,
  kActiveWhenOff, kDemonLocksJump, kDemonNeverGrabs, kRedInvulnerable, kRedUnthrowable, kDragonFirstFrame, kDragonLate,
  kDragonLostHit, kDragonStrongTwice, kBossLeak, kWrongAkumaTable, kDamage, kRecovery, kResidue,
};
Defect g_defect = Defect::kNone;
constexpr uint32_t kAttackOffset = 12;  // in an animation frame
constexpr uint8_t kStrongAttacks[] = {54, 55, 56};  // the first hit of Akuma's Dragon Punch, the one that takes the most
bool g_without_port = false;

struct GuestByte {
  uint32_t address;
  uint8_t value;
};
std::vector<GuestByte> g_tampered;  // what the bytes were before a defect changed them

void Tamper(uint8_t* base, uint32_t address, uint8_t value) {
  g_tampered.push_back({address, *ssf2t::GuestHost(base, address)});
  ssf2t::GuestStore8(base, address, value);
}

bool Has(Defect defect) { return g_defect == defect; }

template <typename H, typename G>
void InitHook(PPCContext& ctx, uint8_t* base, PPCFunc* port, PPCFunc* original) {
  if (g_without_port) return original(ctx, base);
  if (Has(Defect::kResidue) && character::g_fixes_active) return original(ctx, base);
  for (; !g_tampered.empty(); g_tampered.pop_back()) {
    ssf2t::GuestStore8(base, g_tampered.back().address, g_tampered.back().value);
  }
  port(ctx, base);

  character::GuestFrames frames{base};
  const uint32_t actions = character::RemixAkumaActions(frames, H::kRemixFighterData);
  const bool option = ssf2t::Settings().akuma_bug_fixes.Get();
  const uint8_t mode = *ssf2t::GuestHost(base, G::kGameMode);
  const bool online = mode == kOnline;
  if ((Has(Defect::kActiveWhenOff) && !option) || (Has(Defect::kOnlineLeak) && option && online) ||
      (Has(Defect::kNetplayLeak) && option && !online) || (Has(Defect::kBossLeak) && option && mode == kArcade)) {
    character::g_fixes_active = character::SetAkumaFrames(frames, actions, true);
  }
  if (!character::g_fixes_active) return;
  const auto record = [&](uint8_t action, int sub, int frame) {
    return character::AkumaFrameAddress(frames, actions, action, uint8_t(sub), uint8_t(frame));
  };
  for (int strength = 0; strength < 3; ++strength) {
    const auto dragon = [&](int frame) { return record(character::kAkumaDragonPunchAction, strength, frame); };
    if (Has(Defect::kRedInvulnerable)) {
      const uint32_t red = record(character::kAkumaFireballAction, character::kAkumaRedFireballSub + strength, 0);
      for (uint32_t i = 0; i < 3; ++i) Tamper(base, red + character::kAkumaHurtOffset + i, 0);
    }
    const auto lasts = [&](int frame, int ticks) { Tamper(base, dragon(frame) + character::kAkumaDurationOffset, uint8_t(ticks)); };
    const int startup = character::kAkumaDragonPunchLongTicks[strength];
    if (Has(Defect::kDragonFirstFrame) || Has(Defect::kDragonLostHit)) lasts(0, 1), lasts(1, startup);
    if (Has(Defect::kDragonLostHit)) Tamper(base, dragon(1) + kAttackOffset, 0);
    if (Has(Defect::kDragonLate)) lasts(0, startup + 2);
    if (Has(Defect::kDragonStrongTwice)) Tamper(base, dragon(3) + kAttackOffset, kStrongAttacks[strength]);
    if (Has(Defect::kRecovery)) Tamper(base, dragon(6) + 1, uint8_t(frames.U8(dragon(6) + 1) + 1));
  }
}

template <typename T>
void ThrowHook(PPCContext& ctx, uint8_t* base, PPCFunc* port, PPCFunc* original) {
  if (g_without_port || !character::g_fixes_active) return original(ctx, base);
  using H = typename T::Fixes;
  const character::GuestFrames guest{base};
  const uint32_t thrower = guest.U32(T::Netplay::kFightWork - 4);
  const uint32_t target = guest.U32(H::kFighterBlock) + guest.U16(thrower + character::kFighterOpponent);
  const auto plays = [&](uint32_t fighter, uint8_t move) {
    return guest.U8(fighter + character::kFighterAkuma) != 0 && guest.U8(fighter + character::kFighterMove) == move &&
           guest.U8(fighter + character::kFighterState) == character::kFighterStateSpecial;
  };
  if (Has(Defect::kDemonLocksJump)) return original(ctx, base);
  if (Has(Defect::kDemonNeverGrabs) && plays(thrower, character::kAkumaRagingDemonMove)) return T::Refuse(ctx, base);
  if (Has(Defect::kRedUnthrowable) && plays(target, 6)) return T::Refuse(ctx, base);
  port(ctx, base);
}

template <typename H, typename G>
void OverlapHook(PPCContext& ctx, uint8_t* base, PPCFunc* port, PPCFunc* original) {
  using Box = character::GuestAttackBox;
  const bool classic = *ssf2t::GuestHost(base, H::kHdStyle) == kClassic;
  const bool local = *ssf2t::GuestHost(base, G::kGameMode) == kLocalMatch;
  const bool leaks = ssf2t::Settings().akuma_bug_fixes.Get() &&
                     (Has(Defect::kClassicLeak) ? classic : Has(Defect::kOtherFighter) && local && !classic);
  if (g_without_port || (!character::g_fixes_active && !leaks)) return original(ctx, base);
  const character::GuestFrames guest{base};
  const uint32_t entry = guest.U32(G::kFightWork + 8);
  const auto with = [&](Box box) {
    const std::array<uint8_t, 4> bytes{uint8_t(box.x), uint8_t(box.y), box.half_width, box.half_height};
    std::array<uint8_t, 4> kept{};
    std::copy_n(ssf2t::GuestHost(base, entry), kept.size(), kept.begin());
    std::ranges::copy(bytes, ssf2t::GuestHost(base, entry));
    original(ctx, base);
    std::ranges::copy(kept, ssf2t::GuestHost(base, entry));
  };
  if (!character::IsAirFireballBox(guest, guest.U32(H::kAirFireballBoxes), entry)) {
    if (!leaks || !Has(Defect::kOtherFighter)) return port(ctx, base);
    const Box own = character::ReadAttackBox(guest, entry);
    return with({int8_t(own.x - 2), own.y, uint8_t(own.half_width - 2), own.half_height});
  }
  if (classic) return Has(Defect::kClassicLeak) ? with(character::kAirFireballFixedBox) : port(ctx, base);
  switch (g_defect) {
    case Defect::kOriginalBox: return original(ctx, base);
    case Defect::kShortFront: return with({-8, 10, 6, 10});
    case Defect::kTallBox: return with({-9, 10, 7, 12});
    case Defect::kMirroredBox: return with({9, 10, 7, 10});
    default: return port(ctx, base);
  }
}

}  // namespace

// What the extra fighters' own hooks ask of the rest of the port.
namespace ssf2t::character {
bool UltraFightersEnabled() { return true; }
bool MarkRagingDemonVoice(int) { return false; }
bool MarkViolentMoveVoice(int, ViolentMoveVoice) { return false; }
}  // namespace ssf2t::character

REX_HOOK_RAW(base013_sub_82389310) {
  InitHook<character::Base013AkumaFixes, ssf2t::netplay::Base013Netplay>(ctx, base, Port_base013_sub_82389310,
                                                                         __imp__base013_sub_82389310);
}
REX_HOOK_RAW(base013_sub_8238D028) {
  ThrowHook<character::Base013Throw>(ctx, base, Port_base013_sub_8238D028, __imp__base013_sub_8238D028);
}
REX_HOOK_RAW(base013_sub_821C90B0) {
  OverlapHook<character::Base013AkumaFixes, ssf2t::netplay::Base013Netplay>(ctx, base, Port_base013_sub_821C90B0,
                                                                            __imp__base013_sub_821C90B0);
}
REX_HOOK_RAW(tu023_sub_823893E0) {
  InitHook<character::TitleUpdate023AkumaFixes, ssf2t::netplay::TitleUpdate023Netplay>(
      ctx, base, Port_tu023_sub_823893E0, __imp__tu023_sub_823893E0);
}
REX_HOOK_RAW(tu023_sub_8238D018) {
  ThrowHook<character::TitleUpdate023Throw>(ctx, base, Port_tu023_sub_8238D018, __imp__tu023_sub_8238D018);
}
REX_HOOK_RAW(tu023_sub_821C91D0) {
  OverlapHook<character::TitleUpdate023AkumaFixes, ssf2t::netplay::TitleUpdate023Netplay>(
      ctx, base, Port_tu023_sub_821C91D0, __imp__tu023_sub_821C91D0);
}

namespace {

constexpr char kSetup[] = "the scenario is set up";
constexpr char kReplay[] = "the same inputs play the same fight twice";
constexpr char kOff[] = "with the option Off the game plays as without the port, frame by frame";
constexpr char kRear[] = "the air fireball hits 4 px less behind it, and nothing else behind it changes";
constexpr char kFront[] = "the front limit of the air fireball stays";
constexpr char kVertical[] = "the top and bottom limits of the air fireball stay";
constexpr char kFlight[] = "an air fireball that meets its target in front plays the original fight, frame by frame";
constexpr char kClash[] = "an air fireball meets other fireballs as in the original";
constexpr char kTorpedo[] = "Honda's torpedo passes under the back of the air fireball";
constexpr char kDemonEscape[] = "holding up after a blocked air fireball always jumps out of the Raging Demon";
constexpr char kDemonGrabs[] = "the Raging Demon grabs whoever does not jump, as the original does";
constexpr char kRedHit[] = "every kind of attack hits the red fireball from its first frame, not from its fifth";
constexpr char kRedThrow[] = "throws catch the red fireball in its first four frames";
constexpr char kRedRest[] = "both fireballs of the ground play as the original after their startup";
constexpr char kDragonStart[] = "the Dragon Punch first hits on its 4th, 4th and 5th frame, not on its 2nd";
constexpr char kDragonRest[] = "the Dragon Punch keeps its invulnerability, height, travel, length and later hits";
constexpr char kDragonHits[] = "the Dragon Punch lands the same hits for the same damage, and never more than three";
constexpr char kExchanges[] = "against jumps, attacks, blocks and in combos the Dragon Punch wins what it won";
constexpr char kSafeJump[] = "a safe jump lands and blocks the Dragon Punch of a rising Akuma";
constexpr char kBadJump[] = "a late jump still loses to the Dragon Punch";
constexpr char kTables[] = "each Akuma plays the tables the game loads for him";
constexpr char kBossOwn[] = "the Arcade's own Akuma, who plays the Classic data, and his opponent stay as they are";
constexpr char kModes[] = "the fixes play in Local Match, Training and Arcade, with Enable Akuma On and Off";
constexpr char kRounds[] = "the fixes hold in the next round and in a rematch";
constexpr char kCpu[] = "the game's own AI plays the corrected Akuma";
constexpr char kClassicOwn[] = "Classic plays the original game whatever the option";
constexpr char kOnlineOwn[] = "online plays the original game whatever the option";
constexpr char kNetplayOwn[] = "the developer Netplay Test plays the original game whatever the option";
constexpr char kOthers[] = "the other fighters play the original game whatever the option";
constexpr char kResidue[] = "nothing of the fixes is left after another option, mode, style or fighter";

const DefectCase<Defect> kDefects[] = {
    {Defect::kOriginalBox, "original-box", {kRear, kTorpedo}, {kFront, kVertical, kFlight, kClassicOwn}},
    {Defect::kShortFront, "short-front", {kFront}, {kRear, kVertical, kOff}},
    {Defect::kTallBox, "tall-box", {kVertical}, {kRear, kFront, kOff}},
    {Defect::kMirroredBox, "mirrored-box", {kRear, kFront}, {kVertical, kClassicOwn, kOff}},
    {Defect::kClassicLeak, "classic-leak", {kClassicOwn}, {kRear, kFront, kOnlineOwn, kOthers}},
    {Defect::kOnlineLeak, "online-leak", {kOnlineOwn}, {kRear, kFront, kClassicOwn, kNetplayOwn}},
    {Defect::kNetplayLeak, "netplay-leak", {kNetplayOwn}, {kRear, kFront, kOnlineOwn}},
    {Defect::kOtherFighter, "other-fighter", {kOthers}, {kRear, kFront, kClassicOwn, kOnlineOwn}},
    {Defect::kActiveWhenOff, "active-when-off", {kOff}, {kClassicOwn, kOthers}},
    {Defect::kDemonLocksJump, "demon-locks-jump", {kDemonEscape}, {kDemonGrabs, kRear, kDragonStart}},
    {Defect::kDemonNeverGrabs, "demon-never-grabs", {kDemonGrabs}, {kRedThrow, kDragonStart, kOff}},
    {Defect::kRedInvulnerable, "red-invulnerable", {kRedHit}, {kRedRest, kDragonStart, kOff},
     {kRedThrow}, "the throw test refuses a frame without hurt boxes"},
    {Defect::kRedUnthrowable, "red-unthrowable", {kRedThrow}, {kRedHit, kRedRest, kOff}},
    {Defect::kDragonFirstFrame, "dragon-first-frame", {kDragonStart, kSafeJump}, {kRedHit, kOff}},
    {Defect::kDragonLate, "dragon-late", {kDragonStart, kDragonRest}, {kRedHit, kOff}},
    {Defect::kDragonLostHit, "dragon-lost-hit", {kDragonHits, kDragonStart}, {kRedHit, kOff},
     {kDragonRest}, "the frame the hit was on is compared there too"},
    {Defect::kDragonStrongTwice, "dragon-strong-twice", {kDragonHits}, {kDragonStart, kRedHit, kOff},
     {kDragonRest}, "the later hits are compared there too"},
    {Defect::kBossLeak, "boss-leak", {kBossOwn}, {kRear, kFront, kClassicOwn, kOnlineOwn}},
    {Defect::kWrongAkumaTable, "wrong-akuma-table", {kTables}, {kOff, kClassicOwn, kOnlineOwn}},
    {Defect::kDamage, "damage", {kFlight, kRedRest, kDragonRest, kDragonHits}, {kRear, kFront, kDragonStart, kOff}},
    {Defect::kRecovery, "recovery", {kDragonRest}, {kDragonStart, kRedRest, kFlight, kOff}},
    {Defect::kResidue, "residue", {kResidue}, {kRear, kDragonStart, kRedHit}},
};
const DefectCase<Defect>* g_case = nullptr;

bool Needs(std::initializer_list<const char*> checks) { return ssf2t::test::Needs(g_case, checks); }

constexpr uint16_t kLightPunch = 0x10, kMediumPunch = 0x20, kHeavyPunch = 0x40;
constexpr uint16_t kLightKick = 0x100, kHeavyKick = 0x400;
constexpr uint16_t kPunches[] = {kLightPunch, kMediumPunch, kHeavyPunch};
constexpr const char* kStrengths[] = {"light", "medium", "heavy"};
constexpr uint8_t kHonda = 1, kBlanka = 2;

constexpr uint32_t kY = 0xC, kStep = 4, kHitClass = 0x55, kHeld = 0x63, kMove = 0x88;
constexpr uint32_t kProjectile = 0x1D4;  // the fighter's own, from the fight's block; 0 while there is none
constexpr uint8_t kJumpState = 4, kSpecialState = 0xC, kHitState = 0xE;
constexpr uint8_t kRedMove = 6;
constexpr int kGround = 40, kCentre = 640;

// Pads as Akuma sees them from the left side: right is towards the opponent. The arena mirrors them for the other side.
constexpr uint16_t kAhead = kRight, kAway = kLeft;

using Pads = std::vector<uint16_t>;

Pads Script(std::initializer_list<Input> inputs) {
  Pads pads;
  for (const Input& input : inputs) pads.insert(pads.end(), size_t(input.frames), input.pad);
  return pads;
}

Pads operator+(Pads first, const Pads& second) {
  first.insert(first.end(), second.begin(), second.end());
  return first;
}

uint16_t PadAt(const Pads& pads, int frame, uint16_t after = 0) {
  if (frame < 0) return 0;
  return size_t(frame) < pads.size() ? pads[size_t(frame)] : after;
}

Pads DragonPunch(uint16_t button) {
  return Script({{kAhead, 3}, {kDown, 3}, {kDown | kAhead, 2}, {uint16_t(kDown | kAhead | button), 3}});
}
Pads BlueFireball(uint16_t button) {
  return Script({{kDown, 2}, {kDown | kAhead, 2}, {kAhead, 1}, {uint16_t(kAhead | button), 3}});
}
Pads HalfCircle() {
  return Script({{kAhead, 2}, {kDown | kAhead, 2}, {kDown, 2}, {kDown | kAway, 2}, {kAway, 2}});
}
Pads RedFireball(uint16_t button) { return HalfCircle() + Script({{uint16_t(kAway | button), 3}}); }
Pads AirFireball(uint16_t jump, int wait, uint16_t button) {
  return Script({{jump, 3}, {0, wait}, {kDown, 2}, {kDown | kAhead, 2}, {uint16_t(kAhead | button), 2}});
}
const Pads kDemonInputs = {kLightPunch, 0, kLightPunch, 0, kAhead, kAhead | kLightKick, 0, kHeavyPunch};

struct Side {
  int16_t x, y, health;
  uint8_t state, step, move, hit_class, held;
  uint32_t record;
  uint8_t attack;
  std::array<uint8_t, 3> hurt;
  bool operator==(const Side&) const = default;
};

struct Shot {
  bool out;
  int16_t x, y;
  bool operator==(const Shot&) const = default;
};

struct Frame {
  Side akuma, other;
  Shot shot, other_shot;
  bool operator==(const Frame&) const = default;
};
using Film = std::vector<Frame>;

std::string Text(const Side& side) {
  char text[160];
  std::snprintf(text, sizeof text, "x %d y %d health %d state %X.%X move %d class %d held %d frame %08X attack %d hurt %d/%d/%d",
                side.x, side.y, side.health, side.state, side.step, side.move, side.hit_class, side.held, side.record,
                side.attack, side.hurt[0], side.hurt[1], side.hurt[2]);
  return text;
}

// Two films side by side; `same` decides what counts.
template <typename Same>
std::optional<std::string> FirstDifference(const Film& before, const Film& after, Same same) {
  for (size_t i = 0; i < std::min(before.size(), after.size()); ++i) {
    if (same(before[i], after[i], int(i))) continue;
    return "frame " + std::to_string(i) + ": [" + Text(before[i].akuma) + " | " + Text(before[i].other) + " | shot " +
           std::to_string(before[i].shot.x) + "," + std::to_string(before[i].shot.y) + "] became [" + Text(after[i].akuma) +
           " | " + Text(after[i].other) + " | shot " + std::to_string(after[i].shot.x) + "," +
           std::to_string(after[i].shot.y) + "]";
  }
  if (before.size() != after.size()) return "the films end apart";
  return std::nullopt;
}

bool Exact(const Frame& before, const Frame& after, int) { return before == after; }

struct Duel {
  uint8_t akuma = kAkuma;  // or the fighter that takes the place
  uint8_t other = kRyu;
  int side = 0;            // of Akuma
  uint8_t style = kRemix;
  uint8_t mode = kLocalMatch;
  bool cpu_akuma = false;
  bool still_boss = false;  // the pads hold the Arcade's own Akuma once his fight is loaded
};

struct Moment {
  std::vector<uint8_t> data, heap;
  uint32_t next = 0;
};

struct Arena : FightArena {
  Duel duel{};
  bool option = false;

  Arena(const FightBuild& game, PPCContext& guest_ctx, uint8_t* guest_base) : FightArena{game, guest_ctx, guest_base} {}

  uint32_t Akuma() const { return Fighter(duel.side); }
  uint32_t Other() const { return Fighter(1 - duel.side); }
  int Ahead() const { return duel.side == 0 ? 1 : -1; }
  int X(uint32_t object) const { return int16_t(Half(object + kX)); }
  int Y(uint32_t object) const { return int16_t(Half(object + kY)); }
  int Health(uint32_t fighter) const { return int16_t(Half(fighter + kHealth)); }

  uint32_t Projectile(uint32_t fighter) const {
    const uint16_t offset = Half(fighter + kProjectile);
    return offset != 0 && Byte(block + offset) != 0 ? block + offset : 0;
  }

  std::string Where(const std::string& what) const {
    return std::string(fight.name) + (duel.style == kRemix ? " Remix" : " Classic") + ", fighter " +
           std::to_string(duel.akuma) + " on side " + std::to_string(duel.side + 1) + " against " +
           std::to_string(duel.other) + ", mode " + std::to_string(duel.mode) + ", option " + (option ? "On" : "Off") + ": " +
           what;
  }

  Side View(uint32_t fighter) const {
    const uint32_t record = Word(fighter + kAnimation);
    return {int16_t(X(fighter)), int16_t(Y(fighter)), int16_t(Health(fighter)), Byte(fighter + kState), Byte(fighter + kStep),
            Byte(fighter + kMove), Byte(fighter + kHitClass), Byte(fighter + kHeld), record,
            Byte(record + kAttackOffset),
            {Byte(record + character::kAkumaHurtOffset), Byte(record + character::kAkumaHurtOffset + 1),
             Byte(record + character::kAkumaHurtOffset + 2)}};
  }
  Shot ViewShot(uint32_t fighter) const {
    const uint32_t shot = Projectile(fighter);
    return shot == 0 ? Shot{} : Shot{true, int16_t(X(shot)), int16_t(Y(shot))};
  }
  Frame View() const { return {View(Akuma()), View(Other()), ViewShot(Akuma()), ViewShot(Other())}; }

  void Option(bool on) {
    option = on;
    const bool set = ssf2t::Settings().akuma_bug_fixes.Set(rex::SettingLayer::kRuntime, on).has_value();
    Expect(set && ssf2t::Settings().akuma_bug_fixes.Get() == on, kSetup, "the option is written");
  }

  bool Begin(const Duel& chosen, bool on, uint32_t seed = 1) {
    Restart();
    g_tampered.clear();
    character::g_fixes_active = false;
    return Enter(chosen, on, seed);
  }

  // The next match of the same session: only what the game itself clears on its way to the select is cleared.
  bool Follow(const Duel& chosen, bool on, uint32_t seed = 1) {
    for (uint32_t word = 0; word < 12; ++word) Half(block + word * 2, 0);
    for (int side = 0; side < 2; ++side) Word(Fighter(side) + character::kFighterPadOffset, 0);
    return Enter(chosen, on, seed);
  }

  bool Enter(const Duel& chosen, bool on, uint32_t seed) {
    duel = chosen;
    Option(on);
    const std::array<uint8_t, 2> fighters = duel.side == 0 ? std::array{duel.akuma, duel.other} : std::array{duel.other, duel.akuma};
    character::ResetIdentities();
    character::GlobalHostMoves().Reset();
    for (int side = 0; side < 2; ++side) {
      if (fighters[side] == kEvilRyu) character::SetRequestedIdentity(side, character::FighterIdentity::kEvilRyu);
      if (fighters[side] == kViolentKen) character::SetRequestedIdentity(side, character::FighterIdentity::kViolentKen);
    }
    Word(fight.game_state, block);
    Call(fight.seed, {1, 0, 0});
    Byte(fight.style, duel.style);
    Byte(fight.mode, duel.mode);
    const bool arcade = duel.mode == kArcade;
    Byte(block + kSidesInPlay, arcade ? uint8_t(1 << (duel.cpu_akuma ? 1 - duel.side : duel.side)) : 3);
    Byte(block + kDifficulty, 3);
    Byte(block + character::kGameAttractOffset, 0);
    for (int side = 0; side < 2; ++side) {
      const bool akuma = side == duel.side;
      const bool human = akuma ? !duel.cpu_akuma : !arcade || duel.cpu_akuma;
      Byte(Fighter(side) + kSide, uint8_t(side));
      Byte(Fighter(side) + kCharacter, Seat(fighters[side]));
      Byte(Fighter(side) + kHumanFlag, human);
      Byte(Fighter(side) + kJoined, human);
      Half(Fighter(side) + kOpponent, uint16_t(kFighterBlock[1 - side]));
      Byte(Fighter(side) + kHidden, fighters[side] == kAkuma);
    }
    LoadFighters();
    Call(fight.enter_fight);
    for (int side = 0; side < 2; ++side) {
      if (fighters[side] == kAkuma) SeatAkuma(side);
    }
    Half(block + kSubPhase, 4);
    Call(fight.step);
    const bool ready = StartRound(seed);
    Expect(ready, kSetup, Where("a round that starts"));
    if (duel.still_boss) Byte(Other() + kHumanFlag, 1);
    return ready;
  }

  void Step(uint16_t akuma, uint16_t other) const {
    const bool mirrored = duel.side == 1;
    Half(block + kPadWord[duel.side], mirrored ? MirroredPad(akuma) : akuma);
    Half(block + kPadWord[1 - duel.side], mirrored ? MirroredPad(other) : other);
    const int health = Health(Other());
    Call(fight.step);
    const int left = Health(Other());
    if (g_defect == Defect::kDamage && character::g_fixes_active && left > 1 && left < health) {
      Half(Other() + kHealth, uint16_t(left - 1));
    }
  }

  void Place(int gap, int centre = kCentre) const {
    Half(Akuma() + kX, uint16_t(centre - Ahead() * (gap / 2)));
    Half(Other() + kX, uint16_t(X(Akuma()) + Ahead() * gap));
  }

  // Both scripts from now on; the opponent goes on with `other_after` when his ends.
  Film Play(const Pads& akuma, const Pads& other, int frames, uint16_t other_after = 0) const {
    Film film;
    film.reserve(size_t(frames));
    for (int i = 0; i < frames; ++i) {
      Step(PadAt(akuma, i), PadAt(other, i, other_after));
      film.push_back(View());
    }
    return film;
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
};

struct Limits {
  int rear, front, bottom, top;  // the last offsets of the target that are still hit
  bool operator==(const Limits&) const = default;
};

std::string Text(const std::optional<Limits>& limits) {
  if (!limits) return "never hits in front";
  char text[96];
  std::snprintf(text, sizeof text, "rear %d front %d bottom %d top %d", limits->rear, limits->front, limits->bottom, limits->top);
  return text;
}

// The limits of a projectile the game threw, each found by one more step of the game from the same moment: the target
// stands `offset` px ahead of it, the projectile `rise` px higher.
std::optional<Limits> ProjectileLimits(Arena& arena, const Duel& duel, bool option, const Pads& inputs, uint16_t stance,
                                       bool in_the_air = true) {
  constexpr int kFar = 95, kInside = 12, kTicksOut = 4, kChest = 34;
  if (!arena.Begin(duel, option)) return std::nullopt;
  // Away from the edges of the screen, which hold whoever stands far behind the projectile.
  arena.Place(160, kCentre + arena.Ahead() * 30);
  int out = 0;
  for (int i = 0; i < 80 && out < kTicksOut; ++i) {
    arena.Step(PadAt(inputs, i), stance);
    out += arena.Projectile(arena.Akuma()) != 0;
  }
  const uint32_t shot = arena.Projectile(arena.Akuma());
  Expect(out == kTicksOut && shot != 0, kSetup, arena.Where("a projectile in flight"));
  if (shot == 0) return std::nullopt;
  if (in_the_air) arena.Half(shot + kY, uint16_t(arena.Y(arena.Other()) + kChest));
  const Moment moment = arena.Save();

  const auto hits = [&](int offset, int rise) {
    arena.Load(moment);
    arena.Half(arena.Other() + kX, uint16_t(arena.X(shot) + arena.Ahead() * offset));
    arena.Half(shot + kY, uint16_t(arena.Y(shot) + rise));
    const int health = arena.Health(arena.Other());
    arena.Step(0, stance);
    return arena.Health(arena.Other()) < health || arena.Byte(arena.Other() + kState) == kHitState;
  };
  const auto limit = [&](auto probe, int inside, int outside) {
    while (std::abs(outside - inside) > 1) (probe((inside + outside) / 2) ? inside : outside) = (inside + outside) / 2;
    return inside;
  };
  const auto ahead = [&](int offset) { return hits(offset, 0); };
  const auto above = [&](int rise) { return hits(kInside, rise); };
  if (!ahead(kInside) || ahead(-kFar) || ahead(kFar) || above(-kFar) || above(kFar)) return std::nullopt;
  return Limits{limit(ahead, kInside, -kFar), limit(ahead, kInside, kFar), limit(above, 0, -kFar), limit(above, 0, kFar)};
}

constexpr int kRearCut = character::kAirFireballFixedBox.Rear() - character::kAirFireballOriginalBox.Rear();

void CheckLimits(Arena& arena, const Duel& duel, uint16_t jump, uint16_t button, uint16_t stance) {
  const Pads inputs = AirFireball(jump, 14, button);
  const std::optional<Limits> before = ProjectileLimits(arena, duel, false, inputs, stance);
  Expect(before.has_value(), kSetup, arena.Where("the original air fireball hits in front"));
  const std::optional<Limits> after = ProjectileLimits(arena, duel, true, inputs, stance);
  if (!before) return;
  const std::string where = arena.Where("stance " + std::to_string(stance) + ", button " + std::to_string(button) + ", Off " +
                                        Text(before) + ", On " + Text(after));
  Expect(after && after->rear == before->rear + kRearCut, kRear, where);
  Expect(after && after->front == before->front, kFront, where);
  Expect(after && after->bottom == before->bottom && after->top == before->top, kVertical, where);
}

constexpr uint16_t kStand = 0, kCrouch = kDown, kGuard = kRight, kLowGuard = kDown | kRight;  // of the opponent

void TestLimits(Arena& arena) {
  std::printf("the limits of the air fireball's box\n");
  CheckLimits(arena, {.other = kRyu}, kUp, kLightPunch, kStand);
  CheckLimits(arena, {.other = kRyu}, kUp | kAhead, kHeavyPunch, kGuard);
  CheckLimits(arena, {.other = kHonda, .side = 1}, kUp, kHeavyPunch, kCrouch);
  if (g_case) return;
  CheckLimits(arena, {.other = kChunLi}, kUp | kAway, kMediumPunch, kCrouch);
  CheckLimits(arena, {.other = kZangief}, kUp, kMediumPunch, kStand);
  CheckLimits(arena, {.other = kZangief, .side = 1}, kUp | kAway, kLightPunch, kLowGuard);
  CheckLimits(arena, {.other = kDhalsim}, kUp, kLightPunch, kStand);
  CheckLimits(arena, {.other = kDhalsim, .side = 1}, kUp | kAhead, kMediumPunch, kCrouch);
  CheckLimits(arena, {.other = kAkuma}, kUp, kHeavyPunch, kStand);
  CheckLimits(arena, {.other = kAkuma, .side = 1}, kUp, kHeavyPunch, kStand);
}

struct Contact {
  int frame = -1;
  int offset = 0;  // of the target from the projectile, ahead of it when positive
};

std::optional<Contact> FirstContact(const Film& film, int ahead) {
  for (size_t i = 1; i < film.size(); ++i) {
    const Frame &last = film[i - 1], &now = film[i];
    if (!last.shot.out) continue;
    if (now.other.health >= last.other.health && (now.other.state != kHitState || last.other.state == kHitState)) continue;
    const Shot& shot = now.shot.out ? now.shot : last.shot;
    return Contact{int(i), (now.other.x - shot.x) * ahead};
  }
  return std::nullopt;
}

struct Flights {
  int missed = 0, front = 0, rear = 0, escaped = 0;
};

// From here on the target counts as ahead of the ball: the body reaches past the cut zone. An arm of the Hadoken can
// reach only the cut zone from any distance.
constexpr int kAheadOfTheBall = 10, kNoDistance = 1000;

void CompareFlight(Arena& arena, const Moment (&start)[2], int gap, const Pads& akuma, const Pads& other, int frames,
                   uint16_t after, int ahead, const char* check, Flights& flights, const std::string& what) {
  Film films[2];
  std::optional<Contact> contacts[2];
  for (const int on : {0, 1}) {
    arena.Load(start[on]);
    arena.Option(on != 0);
    character::g_fixes_active = on != 0;
    arena.Place(gap);
    films[on] = arena.Play(akuma, other, frames, after);
    contacts[on] = FirstContact(films[on], arena.Ahead());
  }
  const auto& [before, now] = contacts;
  if (!before || before->offset >= ahead) {
    ++(before ? flights.front : flights.missed);
    const auto difference = FirstDifference(films[0], films[1], Exact);
    Expect(!difference, check, arena.Where(what + ", " + difference.value_or("")));
    return;
  }
  ++flights.rear;
  flights.escaped += !now;
  Expect(!now || now->frame >= before->frame, check, arena.Where(what + ": a hit that comes sooner"));
}

struct Reaction {
  const char* name;
  Pads pads;
  uint16_t after;
  int ahead = kAheadOfTheBall;
};

std::vector<Reaction> Reactions(bool ryu) {
  std::vector<Reaction> all = {{"stands", {}, kStand},          {"crouches", {}, kCrouch}, {"blocks", {}, kGuard},
                               {"blocks low", {}, kLowGuard}, {"jumps", {}, kUp},        {"walks under it", {}, kLeft}};
  if (!ryu) return all;
  all.push_back({"goes through it", Script({{kLeft, 3}, {kDown, 3}, {kDown | kLeft, 2}, {kDown | kLeft | kHeavyPunch, 3}}), 0, kNoDistance});
  all.push_back({"throws a fireball", Script({{0, 14}, {kDown, 2}, {kDown | kLeft, 2}, {kLeft, 1}, {kLeft | kHeavyPunch, 3}}), 0, kNoDistance});
  return all;
}

void PlayFlights(Arena& arena, const Duel& duel, const std::vector<int>& waits, const std::vector<int>& gaps) {
  Moment start[2];
  for (const int on : {0, 1}) {
    if (!arena.Begin(duel, on != 0)) return;
    start[on] = arena.Save();
  }
  Flights flights;
  for (const uint16_t jump : {kUp, uint16_t(kUp | kAhead), uint16_t(kUp | kAway)}) {
    for (const int wait : waits) {
      for (int strength = 0; strength < 3; ++strength) {
        for (const int gap : gaps) {
          for (const Reaction& reaction : Reactions(duel.other == kRyu)) {
            CompareFlight(arena, start, gap, AirFireball(jump, wait, kPunches[strength]), reaction.pads, 100, reaction.after,
                          reaction.ahead, kFlight, flights,
                          std::string(kStrengths[strength]) + ", jump " + std::to_string(jump) + ", wait " +
                              std::to_string(wait) + ", gap " + std::to_string(gap) + ", the target " + reaction.name);
          }
        }
      }
    }
  }
  std::printf("  against fighter %d: %d met in front, %d at the back (%d of them now miss), %d never met\n", duel.other,
              flights.front, flights.rear, flights.escaped, flights.missed);
  Expect(flights.front > 0 && flights.missed > 0, kSetup, arena.Where("air fireballs that hit and that miss"));
}

void TestFlight(Arena& arena) {
  std::printf("air fireballs from every jump, Off against On\n");
  if (g_case) return PlayFlights(arena, {}, {14}, {90, 220});
  PlayFlights(arena, {}, {3, 14, 26}, {60, 90, 150, 220});
  PlayFlights(arena, {.other = kZangief, .side = 1}, {14}, {90, 150, 220});
}

void TestClash(Arena& arena) {
  std::printf("two fireballs that meet\n");
  for (const Duel& duel : {Duel{.other = kAkuma}, Duel{.other = kRyu, .side = 1}}) {
    Moment start[2];
    for (const int on : {0, 1}) {
      if (!arena.Begin(duel, on != 0)) return;
      start[on] = arena.Save();
    }
    int met = 0;
    for (const int gap : {120, 180, 240}) {
      for (int delay = 0; delay < 25; delay += 4) {
        for (const uint16_t button : kPunches) {
          Pads other = duel.other == kAkuma ? AirFireball(kUp, 14, button) : BlueFireball(button);
          std::ranges::transform(other, other.begin(), MirroredPad);
          Film films[2];
          for (const int on : {0, 1}) {
            arena.Load(start[on]);
            arena.Option(on != 0);
            character::g_fixes_active = on != 0;
            arena.Place(gap);
            films[on] = arena.Play(AirFireball(kUp, 14, kLightPunch), Script({{0, delay}}) + other, 120);
          }
          met += std::ranges::any_of(films[0], [](const Frame& frame) { return frame.shot.out && frame.other_shot.out; });
          const auto difference = FirstDifference(films[0], films[1], Exact);
          Expect(!difference, kClash, arena.Where("gap " + std::to_string(gap) + ", delay " + std::to_string(delay) + ", " +
                                                  difference.value_or("")));
        }
      }
    }
    Expect(met > 0, kSetup, arena.Where("two fireballs in flight at once"));
  }
}

void TestTorpedo(Arena& arena) {
  std::printf("Honda's torpedo under the air fireball\n");
  for (const int side : {0, 1}) {
    Moment start[2];
    for (const int on : {0, 1}) {
      if (!arena.Begin({.other = kHonda, .side = side}, on != 0)) return;
      arena.Play({}, {}, 80, kLowGuard);
      start[on] = arena.Save();
    }
    Flights flights;
    for (const uint16_t jump : {kUp, uint16_t(kUp | kAhead)}) {
      for (const int gap : {60, 100, 120, 140, 180, 220}) {
        for (int delay = 0; delay < 64; delay += 4) {
          CompareFlight(arena, start, gap, AirFireball(jump, 14, kLightPunch),
                        Script({{kLowGuard, delay}, {kLeft, 2}, {kLeft | kHeavyPunch, 3}}), 115, 0, kAheadOfTheBall, kTorpedo, flights,
                        "jump " + std::to_string(jump) + ", gap " + std::to_string(gap) + ", torpedo after " + std::to_string(delay));
        }
      }
    }
    std::printf("  side %d: %d met in front, %d at the back, %d of them now pass, %d never met\n", side + 1, flights.front,
                flights.rear, flights.escaped, flights.missed);
    Expect(flights.front > 0 && flights.rear > 0, kSetup, arena.Where("torpedoes that meet the air fireball"));
    Expect(flights.escaped >= 5, kTorpedo, arena.Where(std::to_string(flights.escaped) + " torpedoes pass"));
  }
}

enum class Escape { kNeither, kGrabbed, kJumped };
struct DemonRun {
  Escape escape = Escape::kNeither;
  int after_stun = -1;     // frames from the end of blockstun to the grab
  bool held_up = false;    // on the frame of the grab
  bool operator==(const DemonRun&) const = default;
};

// An air fireball blocked in the corner, and the Raging Demon as early as Akuma lands.
class DemonScene {
 public:
  DemonScene(Arena& arena, const Duel& duel, bool option) : arena_(arena) {
    if (!arena_.Begin(duel, option)) return;
    for (int i = 0; i < 340; ++i) {
      const bool walks = i < 250 || arena_.Ahead() * (arena_.X(arena_.Other()) - arena_.X(arena_.Akuma())) > 60;
      arena_.Step(walks ? kAhead : 0, kGuard);
    }
    for (int i = 0; i < 6; ++i) arena_.Step(0, 0);
    corner_ = arena_.Save();
    const Defect defect = std::exchange(g_defect, Defect::kNone);
    ready_ = Find();
    g_defect = defect;
    Expect(ready_, kSetup, arena_.Where("a Raging Demon that arrives as blockstun ends"));
  }

  bool ready() const { return ready_; }

  // The opponent blocks, and presses `pad` from `wait` frames after the end of blockstun on, or from the block with 0.
  DemonRun Run(uint32_t seed, uint16_t pad, int wait) {
    arena_.Load(start_);
    arena_.Call(arena_.fight.seed, {seed, 0, 0});
    bool blocked = false;
    int free = -1;
    for (int i = 0; i < 70; ++i) {
      blocked |= arena_.Byte(arena_.Other() + kState) == kHitState;
      uint16_t other = kGuard;
      if (!blocked) other = arena_.Projectile(arena_.Akuma()) != 0 ? kGuard : 0;
      else if (wait == 0 || (free >= 0 && i - free >= wait)) other = pad;
      arena_.Step(PadAt(kDemonInputs, i), other);
      const Side target = arena_.View(arena_.Other());
      if (blocked && free < 0 && target.state != kHitState) free = i;
      if (target.held != 0) return {Escape::kGrabbed, free < 0 ? -1 : i - free, (other & kUp) != 0};
      if (target.state == kJumpState && target.y > kGround + 20) return {Escape::kJumped};
    }
    return {};
  }

 private:
  static constexpr int kToTheLanding = -1;

  // Plays the approach up to `stop` or the landing, whose frame it returns; 0 when the air fireball was not blocked.
  int Approach(int gap, int wait, int stop) {
    arena_.Load(corner_);
    arena_.Half(arena_.Akuma() + kX, uint16_t(arena_.X(arena_.Other()) - arena_.Ahead() * gap));
    arena_.Byte(arena_.Akuma() + kMeter, 0x30);
    const Pads inputs = AirFireball(kUp | kAhead, wait, kLightPunch);
    for (int i = 0; i < 110; ++i) {
      if (i == stop) return i;
      arena_.Step(PadAt(inputs, i), arena_.Projectile(arena_.Akuma()) != 0 ? kGuard : 0);
      const uint8_t state = arena_.Byte(arena_.Akuma() + kState);
      if (stop != kToTheLanding || i < 20 || state == kJumpState || state == kSpecialState) continue;
      const Side target = arena_.View(arena_.Other());
      return target.state == kHitState && (target.hit_class == 6 || target.hit_class == 8) ? i + 1 : 0;
    }
    return 0;
  }

  bool Find() {
    for (const int gap : {110, 120, 130, 100, 140, 150, 180, 200}) {
      for (const int wait : {23, 20, 26, 17, 11}) {
        const int landing = Approach(gap, wait, kToTheLanding);
        if (landing == 0) continue;
        Approach(gap, wait, landing - int(kDemonInputs.size()) + 1);
        start_ = arena_.Save();
        const DemonRun run = Run(1, 0, 0);
        if (run.escape == Escape::kGrabbed && run.after_stun >= 0 && run.after_stun <= 1) return true;
      }
    }
    return false;
  }

  Arena& arena_;
  Moment corner_, start_;
  bool ready_ = false;
};

struct DemonCounts {
  int grabbed = 0, jumped = 0, grabbed_with_up = 0;
};

void CheckDemon(Arena& arena, const Duel& duel, int seeds) {
  for (const bool on : {false, true}) {
    DemonScene scene(arena, duel, on);
    if (!scene.ready()) continue;
    const auto count = [&](uint16_t pad, int wait) {
      DemonCounts counts;
      for (int seed = 1; seed <= seeds; ++seed) {
        const DemonRun run = scene.Run(uint32_t(seed), pad, wait);
        counts.grabbed += run.escape == Escape::kGrabbed, counts.jumped += run.escape == Escape::kJumped;
        counts.grabbed_with_up += run.escape == Escape::kGrabbed && run.held_up;
      }
      return counts;
    };
    int jumped = 0, held = 0;
    for (const uint16_t up : {kUp, uint16_t(kUp | kLeft), uint16_t(kUp | kRight)}) {
      const DemonCounts counts = count(up, 0);
      jumped += counts.jumped, held += counts.grabbed_with_up;
      const std::string where = arena.Where("up " + std::to_string(up) + " held through blockstun: " + std::to_string(counts.jumped) +
                                            " of " + std::to_string(seeds) + " jump");
      if (on) Expect(counts.jumped == seeds, kDemonEscape, where);
      if (!on) Expect(counts.grabbed_with_up > 0, kSetup, where + ", so the original defect plays");
    }
    std::printf("  option %s, fighter %d, side %d: holding up jumps %d times and is grabbed %d\n", on ? "On" : "Off", duel.other,
                duel.side + 1, jumped, held);
    for (const int wait : {1, 2, 3}) {
      const DemonCounts counts = count(kUp, wait);
      const std::string where = arena.Where("up " + std::to_string(wait) + " frames after blockstun");
      if (on) Expect(counts.grabbed_with_up == 0, kDemonEscape, where);
      if (wait == 3) Expect(counts.grabbed == seeds, kDemonGrabs, where);
    }
    for (const uint16_t stays : {kStand, kCrouch, kGuard, kLowGuard}) {
      const DemonCounts counts = count(stays, 0);
      Expect(counts.grabbed == seeds, kDemonGrabs,
             arena.Where("pad " + std::to_string(stays) + " after blockstun: grabbed " + std::to_string(counts.grabbed) + " of " +
                         std::to_string(seeds)));
    }
  }
}

// Without an air fireball first.
void CheckPlainDemons(Arena& arena, const Duel& duel) {
  struct Target {
    const char* name;
    Pads pads;
    uint16_t after;
    bool grabbed;
  };
  const std::vector<Target> targets = {{"stands", {}, 0, true}, {"crouches", {}, kCrouch, true},
                                       {"jumps in time", Script({{0, 6}, {kUp, 3}}), 0, false}};
  for (const Target& target : targets) {
    Film films[2];
    for (const bool on : {false, true}) {
      if (!arena.Begin(duel, on)) return;
      arena.Place(90);
      arena.Byte(arena.Akuma() + kMeter, 0x30);
      films[on] = arena.Play(kDemonInputs, target.pads, 75, target.after);
      const bool grabbed = std::ranges::any_of(films[on], [](const Frame& frame) { return frame.other.held != 0; });
      Expect(grabbed == target.grabbed, kDemonGrabs, arena.Where(std::string("the target ") + target.name));
    }
    const auto difference = FirstDifference(films[0], films[1], Exact);
    Expect(!difference, kDemonGrabs, arena.Where(std::string("the target ") + target.name + ", " + difference.value_or("")));
  }
}

void TestDemon(Arena& arena) {
  std::printf("the Raging Demon after a blocked air fireball\n");
  CheckDemon(arena, {.other = kRyu}, g_case ? 12 : 24);
  CheckPlainDemons(arena, {.other = kRyu});
  if (g_case) return;
  CheckDemon(arena, {.other = kRyu, .side = 1}, 16);
  CheckDemon(arena, {.other = kZangief}, 16);
  CheckDemon(arena, {.other = kChunLi, .side = 1}, 16);
}

// What an attack timed against the red fireball does to it.
struct Reached {
  int frame = 0;  // of the move, from 1; 0 when the attack came before it or never
  int damage = 0;
  bool shot = false;
};

struct RedAttack {
  const char* name;
  uint8_t fighter;
  int gap;
  Pads pads;  // the last two frames press the button
  bool throws;
};

std::vector<RedAttack> RedAttacks() {
  return {
      {"a light punch", kRyu, 40, Script({{kLightPunch, 2}}), false},
      {"a heavy punch", kRyu, 45, Script({{kHeavyPunch, 2}}), false},
      {"a kick", kRyu, 45, Script({{kLightKick, 2}}), false},
      {"a low kick", kRyu, 45, Script({{kDown | kLightKick, 2}}), false},
      {"a sweep", kRyu, 60, Script({{kDown | kHeavyKick, 2}}), false},
      {"a fireball", kRyu, 90, Script({{kDown, 2}, {kDown | kLeft, 2}, {kLeft | kHeavyPunch, 2}}), false},
      {"a throw", kRyu, 32, Script({{kLeft | kHeavyPunch, 2}}), true},
      {"the Oicho throw", kHonda, 32,
       Script({{kLeft, 2}, {kDown | kLeft, 2}, {kDown, 2}, {kDown | kRight, 2}, {kRight, 2}, {kRight | kHeavyPunch, 2}}), true},
      {"the Spinning Piledriver", kZangief, 32,
       Script({{kRight, 2}, {kDown | kRight, 2}, {kDown, 2}, {kDown | kLeft, 2}, {kLeft, 2}, {kUp | kLeft, 1},
               {kUp | kHeavyPunch, 1}, {kHeavyPunch, 2}}), true},
  };
}

Reached AttackTheRedFireball(Arena& arena, const Moment& start, const RedAttack& attack, uint16_t button, int delay) {
  constexpr int kPress = 40;
  arena.Load(start);
  arena.Place(attack.gap);
  const Pads red = RedFireball(button);
  const int first = kPress - 10, other_first = kPress + delay - int(attack.pads.size()) + 2;
  Reached reached;
  bool touched = false;
  int health = arena.Health(arena.Akuma()), frame = 0;
  for (int i = 0; i < kPress + 60; ++i) {
    arena.Step(PadAt(red, i - first), PadAt(attack.pads, i - other_first));
    const Side akuma = arena.View(arena.Akuma());
    if (!touched && akuma.state == kSpecialState && akuma.move == kRedMove) ++frame;
    if (!touched && (akuma.health < health || akuma.held != 0)) {
      touched = true;
      reached = {frame, health - akuma.health, false};
    }
    reached.shot |= arena.Projectile(arena.Akuma()) != 0;
    health = akuma.health;
  }
  return reached;
}

void CheckRedAttack(Arena& arena, const RedAttack& attack, int side, uint16_t button) {
  constexpr int kFirstDelay = -14, kLastDelay = 14, kStartup = 4;
  const char* check = attack.throws ? kRedThrow : kRedHit;
  const Duel duel{.other = attack.fighter, .side = side};
  std::map<int, Reached> reached[2];
  for (const int on : {0, 1}) {
    if (!arena.Begin(duel, on != 0)) return;
    const Moment start = arena.Save();
    for (int delay = kFirstDelay; delay <= kLastDelay; ++delay) {
      const Reached result = AttackTheRedFireball(arena, start, attack, button, delay);
      if (result.frame > 0) reached[on][delay] = result;
    }
  }
  const auto first = [](const std::map<int, Reached>& all) {
    int frame = 1000;
    for (const auto& [delay, result] : all) frame = std::min(frame, result.frame);
    return frame;
  };
  const std::string what = std::string(attack.name) + ", button " + std::to_string(button);
  // Which side moves first decides whether a throw meets the frame of this step or of the last one.
  const int protects = first(reached[0]) - 1, reaches = first(reached[1]);
  Expect(protects == kStartup || (attack.throws && protects == kStartup + 1), kSetup,
         arena.Where(what + ": Off is safe up to frame " + std::to_string(protects) + ", so the original defect plays"));
  Expect(reaches == 1 || (attack.throws && reaches == 2), check,
         arena.Where(what + ": On first reaches frame " + std::to_string(reaches)));
  for (int frame = reaches; frame <= protects; ++frame) {
    const bool reached_it = std::ranges::any_of(reached[1], [frame](const auto& entry) { return entry.second.frame == frame; });
    Expect(reached_it, check, arena.Where(what + ": On never reaches frame " + std::to_string(frame)));
  }
  for (const auto& [delay, now] : reached[1]) {
    const std::string where = arena.Where(what + ", delay " + std::to_string(delay) + ", frame " + std::to_string(now.frame));
    if (now.frame <= protects) {
      Expect(!now.shot, check, where + ": the fireball still comes out");
      continue;
    }
    const auto before = reached[0].find(delay);
    Expect(before != reached[0].end() && before->second.frame == now.frame && before->second.damage == now.damage &&
               before->second.shot == now.shot,
           check, where + ": not as the original after the startup");
  }
}

void TestRed(Arena& arena) {
  std::printf("attacks and throws on the first frames of the red fireball\n");
  for (const RedAttack& attack : RedAttacks()) {
    if (!Needs({attack.throws ? kRedThrow : kRedHit})) continue;
    CheckRedAttack(arena, attack, 0, kLightPunch);
    if (g_case) continue;
    CheckRedAttack(arena, attack, 1, kHeavyPunch);
    CheckRedAttack(arena, attack, 0, kMediumPunch);
  }
}

// While `startup` lasts, the ids of its boxes may differ.
bool SameMove(const Frame& before, const Frame& after, bool startup, bool attack_too) {
  Frame left = before, right = after;
  if (startup) {
    left.akuma.hurt = right.akuma.hurt = {};
    if (attack_too) left.akuma.attack = right.akuma.attack = 0, left.akuma.record = right.akuma.record = 0;
  }
  return left == right;
}

int FirstSpecialFrame(const Film& film) {
  const auto at = std::ranges::find(film, kSpecialState, [](const Frame& frame) { return frame.akuma.state; });
  return int(at - film.begin());
}

void TestRedRest(Arena& arena) {
  std::printf("both ground fireballs beyond the startup\n");
  constexpr int kStartup = 4;
  for (int strength = 0; strength < 3; ++strength) {
    for (const bool red : {true, false}) {
      const Pads inputs = red ? RedFireball(kPunches[strength]) : BlueFireball(kPunches[strength]);
      for (const auto& [gap, guard] : {std::pair{60, false}, {200, false}, {200, true}, {280, false}}) {
        const Duel duel{.side = strength % 2};
        Film films[2];
        for (const bool on : {false, true}) {
          if (!arena.Begin(duel, on)) return;
          arena.Place(gap);
          films[on] = arena.Play(inputs, {}, 130, guard ? kGuard : kStand);
        }
        const int start = FirstSpecialFrame(films[0]);
        const auto difference = FirstDifference(films[0], films[1], [&](const Frame& before, const Frame& after, int frame) {
          return SameMove(before, after, red && frame >= start && frame < start + kStartup, false);
        });
        Expect(!difference, kRedRest,
               arena.Where(std::string(red ? "red " : "blue ") + kStrengths[strength] + ", gap " + std::to_string(gap) + ", " +
                           difference.value_or("")));
        const bool hits = std::ranges::any_of(films[1], [](const Frame& frame) { return frame.other.state == kHitState; });
        Expect(hits, kSetup, arena.Where("a ground fireball that reaches its target"));
      }
    }
  }
}

// The frame of the move whose attack box is the first; 0 when it has none.
int FirstActiveFrame(const Film& film) {
  const int start = FirstSpecialFrame(film);
  for (int i = start; i < int(film.size()) && film[size_t(i)].akuma.state == kSpecialState; ++i) {
    if (film[size_t(i)].akuma.attack != 0) return i - start + 1;
  }
  return 0;
}

constexpr int kOriginalDragonFrame = 2;
constexpr std::array kDragonFrames{4, 4, 5};

// The frame of the move on which it first hits or is blocked; 0 when it never does.
int FirstTouch(const Film& film) {
  const int start = FirstSpecialFrame(film);
  for (int i = start + 1; i < int(film.size()); ++i) {
    const Side &last = film[size_t(i) - 1].other, &now = film[size_t(i)].other;
    if (now.health < last.health || now.state == kHitState) return i - start + 1;
  }
  return 0;
}

Film PlayDragon(Arena& arena, const Duel& duel, bool on, uint16_t button, int gap, uint16_t stance) {
  if (!arena.Begin(duel, on)) return {};
  arena.Place(gap);
  return arena.Play(DragonPunch(button), {}, 110, stance);
}

constexpr int kNextTo = 30, kOutOfReach = 280;

void CheckDragon(Arena& arena, const Duel& duel) {
  for (size_t strength = 0; strength < 3; ++strength) {
    const uint16_t button = kPunches[strength];
    const int starts = kDragonFrames[strength];
    // The closest the target can be to the original without meeting its early hit.
    const auto later_hits_only = [&](uint16_t stance) {
      for (int gap = 60; gap < 130; gap += 10) {
        if (FirstTouch(PlayDragon(arena, duel, false, button, gap, stance)) >= starts) return gap;
      }
      return 0;
    };
    for (const auto& [gap, stance] : {std::pair{kOutOfReach, kStand}, {later_hits_only(kStand), kStand},
                                      {later_hits_only(kLowGuard), kLowGuard}}) {
      const std::string what = std::string(kStrengths[strength]) + ", gap " + std::to_string(gap) + ", stance " + std::to_string(stance);
      Expect(gap != 0, kSetup, arena.Where(what + ": a gap only the later hits reach"));
      if (gap == 0) continue;
      const Film films[2] = {PlayDragon(arena, duel, false, button, gap, stance), PlayDragon(arena, duel, true, button, gap, stance)};
      Expect(FirstActiveFrame(films[0]) == kOriginalDragonFrame, kSetup, arena.Where(what + ": the original first hit"));
      Expect((FirstTouch(films[0]) != 0) == (gap != kOutOfReach), kSetup, arena.Where(what + ": the reach"));
      Expect(FirstActiveFrame(films[1]) == starts, kDragonStart,
             arena.Where(what + ": frame " + std::to_string(FirstActiveFrame(films[1]))));
      const int start = FirstSpecialFrame(films[0]);
      const auto difference = FirstDifference(films[0], films[1], [&](const Frame& before, const Frame& after, int frame) {
        return SameMove(before, after, frame >= start && frame < start + starts - 1, true);
      });
      Expect(!difference, kDragonRest, arena.Where(what + ", " + difference.value_or("")));
    }
    // The early hit misses a standing Chun-Li, so a later one is her first.
    const int before = FirstTouch(PlayDragon(arena, duel, false, button, kNextTo, kStand));
    const int touch = FirstTouch(PlayDragon(arena, duel, true, button, kNextTo, kStand));
    Expect(touch == std::max(before, starts), kDragonStart,
           arena.Where(std::string(kStrengths[strength]) + ", next to its target: frame " + std::to_string(touch)));
  }
}

void TestDragon(Arena& arena) {
  std::printf("the Dragon Punch, frame by frame\n");
  for (const uint16_t button : kPunches) {
    const int touch = FirstTouch(PlayDragon(arena, {}, false, button, kNextTo, kStand));
    Expect(touch == kOriginalDragonFrame, kSetup, arena.Where("the original hits on frame " + std::to_string(touch)));
  }
  CheckDragon(arena, {});
  if (!g_case) CheckDragon(arena, {.other = kZangief, .side = 1});
}

struct Impact {
  int frame;  // of the move
  int damage;
  uint8_t attack;
  bool operator==(const Impact&) const = default;
};
using Impacts = std::vector<Impact>;

Impacts ImpactsOf(const Film& film) {
  Impacts impacts;
  const int start = FirstSpecialFrame(film);
  for (int i = std::max(start, 1); i < int(film.size()); ++i) {
    const int damage = film[size_t(i) - 1].other.health - film[size_t(i)].other.health;
    if (damage > 0) impacts.push_back({i - start + 1, damage, film[size_t(i)].akuma.attack});
  }
  return impacts;
}

bool Strong(const Impact& impact) { return std::ranges::find(kStrongAttacks, impact.attack) != std::end(kStrongAttacks); }

bool EachAttackOnce(const Impacts& impacts) {
  return std::ranges::adjacent_find(impacts, [](const Impact& a, const Impact& b) { return a.attack == b.attack; }) == impacts.end();
}

int Total(const Impacts& impacts) {
  int total = 0;
  for (const Impact& impact : impacts) total += impact.damage;
  return total;
}

std::string Text(const Impacts& impacts) {
  std::string text;
  for (const Impact& impact : impacts) {
    text += (text.empty() ? "" : " ") + std::to_string(impact.damage) + "@" + std::to_string(impact.frame);
  }
  return (text.empty() ? "nothing" : text) + " = " + std::to_string(Total(impacts));
}

// The same moment of a round with the option Off and On.
class BothOptions {
 public:
  BothOptions(Arena& arena, const Duel& duel, uint32_t seed = 1) : arena_(arena) {
    for (const int on : {0, 1}) {
      if (!arena_.Begin(duel, on != 0, seed)) return;
      start_[on] = arena_.Save();
    }
    ready_ = true;
  }
  bool ready() const { return ready_; }
  void Load(bool on) const {
    arena_.Load(start_[on]);
    arena_.Option(on);
    character::g_fixes_active = on;
  }
  Film Play(bool on, int gap, const Pads& akuma, const Pads& other, int frames, uint16_t after = 0) const {
    Load(on);
    arena_.Place(gap);
    return arena_.Play(akuma, other, frames, after);
  }

 private:
  Arena& arena_;
  Moment start_[2];
  bool ready_ = false;
};

constexpr int kDragonLength = 130, kMostHits = 3;
constexpr int kDrawSpread = 4;  // how far apart two draws of the strong hit may lie

// The game draws the damage of a hit from its random numbers, one step of them per frame. An original Dragon Punch that
// starts later, so that its strong hit lands on the frame the corrected one lands it, draws the same. A crouching target
// has taken a different number of them by then.
void CheckDragonHits(Arena& arena, const Duel& duel, const std::vector<int>& gaps, uint32_t seed, bool print) {
  const BothOptions both(arena, duel, seed);
  if (!both.ready()) return;
  for (const uint16_t stance : {kStand, kCrouch}) {
    for (size_t strength = 0; strength < 3; ++strength) {
      const Pads inputs = DragonPunch(kPunches[strength]);
      for (const int gap : gaps) {
        const Impacts before = ImpactsOf(both.Play(false, gap, inputs, {}, kDragonLength, stance));
        const Impacts after = ImpactsOf(both.Play(true, gap, inputs, {}, kDragonLength, stance));
        const std::string what = std::string(kStrengths[strength]) + ", gap " + std::to_string(gap) + ", target " +
                                 (stance == kStand ? "stands" : "crouches") + ": " + Text(before) + " became " + Text(after);
        if (print) std::printf("    %s\n", what.c_str());
        const std::string where = arena.Where("seed " + std::to_string(seed) + ", " + what);
        Expect(after.size() <= kMostHits && EachAttackOnce(after), kDragonHits, where);
        const bool strong = std::ranges::any_of(before, Strong);
        Expect(std::ranges::count_if(after, Strong) == (strong ? 1 : 0) && after.size() >= before.size(), kDragonHits, where);
        if (!strong || after.empty()) {
          Expect(before == after, kDragonHits, where);
          continue;
        }
        const Pads later = Script({{0, kDragonFrames[strength] - kOriginalDragonFrame}}) + inputs;
        const Impacts aligned = ImpactsOf(both.Play(false, gap, later, {}, kDragonLength, stance));
        const std::string first = where + ", the original on the same frame " + Text(aligned);
        const int drawn = stance == kStand ? 0 : kDrawSpread;
        Expect(!aligned.empty() && Strong(aligned[0]) && std::abs(aligned[0].damage - after[0].damage) <= drawn, kDragonHits, first);
        for (size_t i = 1; i < before.size() && i < after.size(); ++i) {
          Expect(before[i].attack == after[i].attack, kDragonHits, where);
          if (gap <= kNextTo + 10 && stance == kStand) Expect(before[i] == after[i], kDragonHits, where);
        }
      }
    }
  }
}

void TestDragonHits(Arena& arena) {
  std::printf("the hits of the Dragon Punch, damage@frame\n");
  if (g_case) return CheckDragonHits(arena, {}, {30, 60, 90}, 1, false);
  const std::vector<int> gaps = {30, 40, 50, 60, 70, 80, 90, 100, 110, 130};
  CheckDragonHits(arena, {}, gaps, 1, true);
  for (uint32_t seed = 2; seed <= 6; ++seed) CheckDragonHits(arena, {.side = int(seed % 2)}, gaps, seed, false);
  int side = 1;
  for (const uint8_t other : {kHonda, kBlanka, kChunLi, kZangief, kDhalsim, kTHawk, kAkuma}) {
    CheckDragonHits(arena, {.other = other, .side = side}, gaps, 1, false);
    side = 1 - side;
  }
}

struct Exchange {
  int hits = 0, most = 0, won = 0, lost = 0;
  long damage = 0;
};

// The same exchange Off and On at every delay of `other`.
template <typename Judge>
void PlayExchanges(Arena& arena, const BothOptions& both, const char* name, int gap, const Pads& akuma, const Pads& other,
                   uint16_t after, int first_delay, int last_delay, Judge judge) {
  long damage[2]{};  // of the three strengths, because each hit's is drawn at random
  for (size_t strength = 0; strength < 3; ++strength) {
    Exchange sums[2];
    for (int delay = first_delay; delay <= last_delay; ++delay) {
      Film films[2];
      Impacts impacts[2];
      for (const int on : {0, 1}) {
        const Pads dragon = Script({{0, std::max(0, delay)}}) + akuma + DragonPunch(kPunches[strength]);
        films[on] = both.Play(on != 0, gap, dragon, Script({{0, std::max(0, -delay)}}) + other, 190, after);
        impacts[on] = ImpactsOf(films[on]);
        Exchange& sum = sums[on];
        sum.hits += int(impacts[on].size()), sum.damage += Total(impacts[on]), sum.most = std::max(sum.most, Total(impacts[on]));
        sum.won += !impacts[on].empty(), sum.lost += films[on].back().akuma.health < kFullHealth;
      }
      const std::string where = arena.Where(std::string(name) + ", " + kStrengths[strength] + ", delay " + std::to_string(delay) +
                                            ": " + Text(impacts[0]) + " became " + Text(impacts[1]) + ", Akuma " +
                                            std::to_string(films[0].back().akuma.health) + " became " +
                                            std::to_string(films[1].back().akuma.health));
      Expect(impacts[1].size() <= kMostHits && EachAttackOnce(impacts[1]), kExchanges, where);
      judge(films, impacts, where);
    }
    std::printf("    %-22s %-6s Off: %2d won, %2d lost, %3d hits, %4ld damage, most %2d | On: %2d won, %2d lost, %3d hits, %4ld damage, most %2d\n",
                name, kStrengths[strength], sums[0].won, sums[0].lost, sums[0].hits, sums[0].damage, sums[0].most, sums[1].won,
                sums[1].lost, sums[1].hits, sums[1].damage, sums[1].most);
    Expect(sums[0].won > 0, kSetup, arena.Where(std::string(name) + ": exchanges the original wins"));
    Expect(sums[1].won >= sums[0].won && sums[1].lost <= sums[0].lost, kExchanges, arena.Where(std::string(name) + ": what it wins and loses"));
    Expect(sums[1].hits * 100 >= sums[0].hits * 95, kExchanges, arena.Where(std::string(name) + ": the hits of all of them"));
    damage[0] += sums[0].damage, damage[1] += sums[1].damage;
  }
  Expect(damage[1] * 100 >= damage[0] * 95, kExchanges, arena.Where(std::string(name) + ": the damage of all of them"));
}

void TestDragonExchanges(Arena& arena) {
  std::printf("the Dragon Punch against jumps, attacks and blocks\n");
  const auto nothing_more = [](const Film (&)[2], const Impacts (&)[2], const std::string&) {};
  const auto same_loss = [](const Film (&films)[2], const Impacts (&)[2], const std::string& where) {
    Expect(films[0].back().akuma.health == films[1].back().akuma.health, kExchanges, where + ": what Akuma loses");
  };
  for (const Duel& duel : {Duel{}, Duel{.other = kZangief, .side = 1}, Duel{.other = kKen}}) {
    const BothOptions both(arena, duel);
    if (!both.ready()) return;
    std::printf("  against fighter %d\n", duel.other);
    PlayExchanges(arena, both, "a jump-in", 130, {}, Script({{kUp | kLeft, 3}, {0, 24}, {kHeavyKick, 3}}), 0, 14, 40, same_loss);
    PlayExchanges(arena, both, "a neutral jump", 60, {}, Script({{kUp, 3}, {0, 24}, {kHeavyKick, 3}}), 0, 14, 40, same_loss);
    PlayExchanges(arena, both, "a heavy punch", 45, {}, Script({{kHeavyPunch, 3}}), 0, -12, 6, same_loss);
    PlayExchanges(arena, both, "a sweep", 50, {}, Script({{kDown | kHeavyKick, 3}}), 0, -12, 6, same_loss);
    PlayExchanges(arena, both, "a block", 34, {}, {}, kGuard, 0, 5, nothing_more);
    PlayExchanges(arena, both, "a low block", 34, {}, {}, kLowGuard, 0, 5, nothing_more);
  }
}

// A combo holds when the target never leaves hitstun between the opener and the first hit of the move.
void TestDragonCombos(Arena& arena) {
  std::printf("combos into the Dragon Punch, damage@frame\n");
  struct Opener {
    const char* name;
    uint16_t pad;
  };
  for (const uint8_t other : {kRyu, kHonda, kZangief}) {
    const BothOptions both(arena, {.other = other});
    if (!both.ready()) return;
    for (const Opener& opener : {Opener{"low light punch", kDown | kLightPunch}, Opener{"low medium punch", kDown | kMediumPunch}}) {
      for (size_t strength = 0; strength < 3; ++strength) {
        const Pads inputs = Script({{opener.pad, 2}, {kAhead, 2}, {kDown, 2}, {kDown | kAhead, 1},
                                    {uint16_t(kDown | kAhead | kPunches[strength]), 3}});
        Impacts impacts[2];
        bool combo[2]{};
        for (const int on : {0, 1}) {
          const Film film = both.Play(on != 0, 30, inputs, {}, kDragonLength);
          impacts[on] = ImpactsOf(film);
          const auto first = std::ranges::find(film, kHitState, [](const Frame& frame) { return frame.other.state; });
          const int dragon = FirstSpecialFrame(film);
          const int meets = impacts[on].empty() ? 0 : dragon + impacts[on].front().frame - 1;
          combo[on] = first != film.end() && int(first - film.begin()) < dragon && meets > 0 &&
                      std::all_of(first, film.begin() + meets, [](const Frame& frame) { return frame.other.state == kHitState; });
        }
        const std::string what = std::string("fighter ") + std::to_string(other) + ", " + opener.name + " into " + kStrengths[strength] +
                                 ": " + Text(impacts[0]) + " became " + Text(impacts[1]);
        std::printf("    %s%s\n", what.c_str(), combo[0] ? "" : " (no combo in the original)");
        Expect(combo[1] || !combo[0], kExchanges, arena.Where(what + ": the combo"));
        Expect(impacts[1].size() <= kMostHits, kExchanges, arena.Where(what));
      }
    }
  }
}

enum class Reversal { kNothing, kJumpInHits, kDragonHits, kBlocked };
constexpr const char* kReversals[] = {"nothing", "the jump-in hits", "the Dragon Punch hits", "blocked"};

class SafeJumpScene {
 public:
  SafeJumpScene(Arena& arena, int side, bool option, uint8_t riser = kAkuma) : arena_(arena) {
    if (!arena_.Begin({.akuma = riser, .other = kRyu, .side = side}, option)) return;
    arena_.Place(95, kCentre - arena_.Ahead() * 33);
    start_ = arena_.Save();
    for (int i = 0; i < 200 && wake_ == 0; ++i) {
      arena_.Step(0, i < 3 ? kSweep : 0);
      const Side akuma = arena_.View(arena_.Akuma());
      if (i > 10 && akuma.health < kFullHealth && akuma.state != kHitState && akuma.state != 0x14) wake_ = i;
    }
    Expect(wake_ > 0, kSetup, arena_.Where("a sweep that knocks Akuma down"));
  }

  bool ready() const { return wake_ > 0; }

  // Ryu jumps `jump` frames from the one Akuma rises on, kicks late, lands and blocks low.
  Reversal Run(int jump, uint16_t button) {
    hits_.clear();
    constexpr int kKick = 38;
    constexpr uint16_t kDiagonal = kDown | kAhead;
    const Pads dragon = Script({{kAhead, 2}, {0, 1}, {kDown, 2}, {kDiagonal, 2}, {uint16_t(kDiagonal | button), 2}});
    arena_.Load(start_);
    for (int i = 0; i < wake_ + 60; ++i) {
      const int air = i - (wake_ + jump);
      uint16_t other = 0;
      if (i < 3) other = kSweep;
      else if (air >= 0 && air < 3) other = kUp | kLeft;
      else if (air >= kKick && air < kKick + 3) other = kHeavyKick;
      else if (air > kKick + 3) other = kLowGuard;
      const uint16_t akuma = button == 0 ? uint16_t(0) : PadAt(dragon, i - (wake_ - 7));
      const int akuma_health = arena_.Health(arena_.Akuma()), other_health = arena_.Health(arena_.Other());
      arena_.Step(akuma, other);
      if (i >= wake_ - 6 && arena_.Health(arena_.Akuma()) < akuma_health) return Reversal::kJumpInHits;
      const bool hit = arena_.Byte(arena_.Other() + kState) == kHitState && i > 20;
      if (!hit && arena_.Health(arena_.Other()) >= other_health) continue;
      if (arena_.Health(arena_.Other()) < other_health) hits_.push_back(other_health - arena_.Health(arena_.Other()));
      for (int more = 0; more < 2; ++more) arena_.Step(akuma, other);
      const Side target = arena_.View(arena_.Other());
      if (target.state == kHitState && (target.hit_class == 6 || target.hit_class == 8)) return Reversal::kBlocked;
      for (int more = 0; more < 60; ++more) {
        const int health = arena_.Health(arena_.Other());
        arena_.Step(0, 0);
        if (arena_.Health(arena_.Other()) < health) hits_.push_back(health - arena_.Health(arena_.Other()));
      }
      return Reversal::kDragonHits;
    }
    return Reversal::kNothing;
  }

  // The damage of each hit of the last run.
  const std::vector<int>& hits() const { return hits_; }

  // The latest jump that still blocks, or 0.
  int LastSafeJump(uint16_t button) {
    int last = 0;
    for (int jump = -47; jump <= -40; ++jump) {
      if (Run(jump, button) == Reversal::kBlocked) last = jump;
    }
    return last;
  }

 private:
  static constexpr uint16_t kSweep = kDown | kHeavyKick;
  Arena& arena_;
  Moment start_;
  int wake_ = 0;
  std::vector<int> hits_;
};

// Counted from the frame Akuma rises on.
constexpr std::array kLastSafeJump{-46, -46, -45};

void TestSafeJump(Arena& arena) {
  std::printf("safe jumps on a rising Akuma\n");
  for (const int side : {0, 1}) {
    for (const bool on : {false, true}) {
      SafeJumpScene scene(arena, side, on);
      if (!scene.ready()) continue;
      const auto expect = [&](Reversal wanted, int jump, uint16_t button, const char* check) {
        const Reversal result = scene.Run(jump, button);
        Expect(result == wanted, check,
               arena.Where("jump " + std::to_string(jump) + ", button " + std::to_string(button) + ": " + kReversals[int(result)]));
      };
      for (size_t strength = 0; strength < 3; ++strength) {
        const uint16_t button = kPunches[strength];
        std::string reversals;
        for (int jump = -47; jump <= -39; ++jump) {
          if (jump <= -45) expect(Reversal::kJumpInHits, jump, 0, kSetup);  // so the jump is on time
          const bool safe = on && jump <= kLastSafeJump[strength];
          expect(safe ? Reversal::kBlocked : Reversal::kDragonHits, jump, button, safe ? kSafeJump : on ? kBadJump : kSetup);
          reversals += " " + std::to_string(jump) + ":";
          for (const int damage : scene.hits()) reversals += (reversals.back() == ':' ? "" : "+") + std::to_string(damage);
          if (safe) reversals += "(blocked)";
          Expect(scene.hits().size() <= kMostHits, kBadJump, arena.Where("the hits of the reversal:" + reversals));
        }
        std::printf("  side %d, option %s, %s:%s\n", side + 1, on ? "On" : "Off", kStrengths[strength], reversals.c_str());
      }
    }
    if (g_case) return;
    SafeJumpScene ryu(arena, side, false, kRyu), ken(arena, side, false, kKen);
    if (!ryu.ready() || !ken.ready()) continue;
    for (size_t strength = 0; strength < 3; ++strength) {
      const int with_ryu = ryu.LastSafeJump(kPunches[strength]), with_ken = ken.LastSafeJump(kPunches[strength]);
      std::printf("  side %d, %s: the last safe jump is %d on Ken, %d on Akuma and %d on Ryu\n", side + 1, kStrengths[strength], with_ken,
                  kLastSafeJump[strength], with_ryu);
      Expect(with_ryu != 0 && kLastSafeJump[strength] <= with_ryu && (with_ken == 0 || with_ken <= kLastSafeJump[strength]), kSafeJump,
             arena.Where(std::string(kStrengths[strength]) + ": between Ken's " + std::to_string(with_ken) + " and Ryu's " +
                         std::to_string(with_ryu)));
    }
  }
}

// Every move the fixes touch, next to an idle target.
Pads Everything(uint16_t button) {
  return DragonPunch(button) + Script({{0, 70}}) + RedFireball(button) + Script({{0, 90}}) + AirFireball(kUp, 14, button);
}
constexpr int kEverythingFrames = 330;

Film PlayEverything(Arena& arena, int gap, uint16_t button) {
  arena.Place(gap);
  return arena.Play(Everything(button), {}, kEverythingFrames);
}

void TestReplay(Arena& arena) {
  std::printf("the same inputs twice\n");
  for (const bool on : {false, true}) {
    Film films[2];
    for (Film& film : films) {
      if (!arena.Begin({}, on)) return;
      film = PlayEverything(arena, 40, kMediumPunch);
    }
    const auto difference = FirstDifference(films[0], films[1], Exact);
    Expect(!difference, kReplay, arena.Where(difference.value_or("")));
  }
}

void TestOff(Arena& arena) {
  std::printf("the option Off against the game without the port\n");
  for (const int side : {0, 1}) {
    for (const uint16_t button : {kLightPunch, kHeavyPunch}) {
      Film films[2];
      std::optional<Limits> limits[2];
      for (const bool port : {false, true}) {
        g_without_port = !port;
        if (arena.Begin({.side = side}, false)) films[port] = PlayEverything(arena, 40, button);
        limits[port] = ProjectileLimits(arena, {.side = side}, false, AirFireball(kUp, 14, button), kStand);
        g_without_port = false;
      }
      const auto difference = FirstDifference(films[0], films[1], Exact);
      Expect(!difference, kOff, arena.Where(difference.value_or("")));
      Expect(limits[0] && limits[0] == limits[1], kOff, arena.Where("the air fireball: " + Text(limits[0]) + ", " + Text(limits[1])));
    }
  }
}

// Off against On where the option must not matter.
void ExpectOriginal(Arena& arena, const Duel& duel, const char* check) {
  for (const uint16_t button : {kLightPunch, kHeavyPunch}) {
    Film films[2];
    std::optional<Limits> limits[2];
    for (const bool on : {false, true}) {
      if (!arena.Begin(duel, on)) return;
      films[on] = PlayEverything(arena, 40, button);
      limits[on] = ProjectileLimits(arena, duel, on, AirFireball(kUp, 14, button), kStand);
    }
    const auto difference = FirstDifference(films[0], films[1], Exact);
    Expect(!difference, check, arena.Where(difference.value_or("")));
    Expect(limits[0] && limits[0] == limits[1], check, arena.Where("the air fireball: " + Text(limits[0]) + ", " + Text(limits[1])));
  }
}

// The game gives the Akuma of its Arcade, and whoever meets him, the Classic data in HD Remix as well.
void TestBoss(Arena& arena) {
  std::printf("the Arcade's own Akuma, Off against On\n");
  for (const int side : {0, 1}) ExpectOriginal(arena, {.other = kAkuma, .side = side, .mode = kArcade, .still_boss = true}, kBossOwn);
  for (const Duel& duel : {Duel{.other = kAkuma, .mode = kArcade}, Duel{.other = kRyu, .side = 1, .mode = kArcade, .cpu_akuma = true}}) {
    Film films[2];
    for (const bool on : {false, true}) {
      if (!arena.Begin(duel, on)) return;
      films[on] = arena.Play(Everything(kLightPunch), {}, 1200);
    }
    const auto difference = FirstDifference(films[0], films[1], Exact);
    Expect(!difference, kBossOwn, arena.Where("a fight of the AI, " + difference.value_or("")));
  }
}

void TestTables(Arena& arena) {
  std::printf("the tables of every Akuma\n");
  for (const uint8_t style : {kRemix, kClassic}) {
    for (const uint8_t mode : {kLocalMatch, kTraining, kArcade, kOnline}) {
      for (const int side : {0, 1}) {
        for (const uint8_t other : {kRyu, kAkuma}) {
          for (const bool cpu : {false, true}) {
            if (cpu && mode != kLocalMatch && mode != kArcade) continue;
            if (!arena.Begin({.other = other, .side = side, .style = style, .mode = mode, .cpu_akuma = cpu}, false)) return;
            arena.CheckAkumaTables(side, kTables, arena.Where(cpu ? "the CPU's Akuma" : "the player's Akuma"));
            if (other == kAkuma) arena.CheckAkumaTables(1 - side, kTables, arena.Where("the other Akuma"));
          }
        }
      }
    }
  }
}

class DeveloperHost {
 public:
  DeveloperHost() { Set("1", ssf2t::kNetplayRoleHost); }
  ~DeveloperHost() { Set("0", ssf2t::kNetplayRoleOff); }

 private:
  static void Set(const char* developer, const char* role) {
#if defined(_WIN32)
    _putenv_s(ssf2t::kDeveloperControlsEnv, developer);
#else
    setenv(ssf2t::kDeveloperControlsEnv, developer, 1);
#endif
    const bool set = ssf2t::Settings().netplay_role.Set(rex::SettingLayer::kRuntime, std::string(role)).has_value();
    Expect(set && ssf2t::Settings().netplay_role.Get() == role, kSetup, "the Netplay Test role is written");
  }
};

void TestOriginals(Arena& arena) {
  std::printf("Classic, online and the Netplay Test, Off against On\n");
  if (Needs({kClassicOwn})) {
    ExpectOriginal(arena, {.style = kClassic}, kClassicOwn);
    ExpectOriginal(arena, {.side = 1, .style = kClassic}, kClassicOwn);
  }
  if (Needs({kOnlineOwn})) {
    ExpectOriginal(arena, {.mode = kOnline}, kOnlineOwn);
    ExpectOriginal(arena, {.side = 1, .mode = kOnline}, kOnlineOwn);
  }
  if (Needs({kNetplayOwn})) {
    const DeveloperHost host;
    ExpectOriginal(arena, {}, kNetplayOwn);
  }
}

void CheckOther(Arena& arena, uint8_t fighter, uint8_t against) {
  const Duel duel{.akuma = fighter, .other = against, .side = fighter % 2};
  Film films[2];
  for (const bool on : {false, true}) {
    if (!arena.Begin(duel, on)) return;
    films[on] = PlayEverything(arena, 60, kHeavyPunch);
    const Film more = arena.Play(BlueFireball(kHeavyPunch), {}, 90);
    films[on].insert(films[on].end(), more.begin(), more.end());
  }
  const auto difference = FirstDifference(films[0], films[1], Exact);
  Expect(!difference, kOthers, arena.Where(difference.value_or("")));
  if (fighter != kEvilRyu) return;
  for (const uint16_t stays : {kStand, kCrouch, kUp}) {
    for (const bool on : {false, true}) {
      if (!arena.Begin(duel, on)) return;
      arena.Place(90);
      arena.Byte(arena.Akuma() + kMeter, 0x30);
      films[on] = arena.Play(kDemonInputs, {}, 90, stays);
    }
    const auto demon = FirstDifference(films[0], films[1], Exact);
    Expect(!demon, kOthers, arena.Where("the Raging Demon, " + demon.value_or("")));
  }
}

void CheckOtherFireball(Arena& arena, uint8_t fighter, uint8_t against) {
  std::optional<Limits> limits[2];
  for (const bool on : {false, true}) {
    limits[on] = ProjectileLimits(arena, {.akuma = fighter, .other = against}, on, BlueFireball(kHeavyPunch), kStand, false);
  }
  Expect(limits[0] && limits[0] == limits[1], kOthers, arena.Where("the fireball: " + Text(limits[0]) + ", " + Text(limits[1])));
}

void TestOthers(Arena& arena) {
  std::printf("the other fighters, Off against On\n");
  CheckOtherFireball(arena, kRyu, kKen);
  if (g_case) return;
  for (const uint8_t fighter : {kKen, kEvilRyu, kViolentKen}) CheckOtherFireball(arena, fighter, kRyu);
  for (const uint8_t fighter : {kRyu, kHonda, kKen, kZangief, kEvilRyu, kViolentKen}) CheckOther(arena, fighter, kGuile);
}

// The first frames of the Dragon Punch and of the red fireball tell which Akuma plays.
bool PlaysCorrected(Arena& arena) {
  arena.Place(280);
  const Film dragon = arena.Play(DragonPunch(kLightPunch), {}, 90);
  arena.Place(280);
  const Film red = arena.Play(RedFireball(kLightPunch), {}, 40);
  const int start = FirstSpecialFrame(red);
  Expect(start < int(red.size()) && FirstActiveFrame(dragon) != 0, kSetup, arena.Where("a Dragon Punch and a red fireball"));
  return FirstActiveFrame(dragon) == kDragonFrames[0] && start < int(red.size()) &&
         red[size_t(start)].akuma.hurt != std::array<uint8_t, 3>{};
}

void TestModes(Arena& arena) {
  std::printf("the modes the option plays in\n");
  auto& unlock = ssf2t::Settings().enable_akuma;
  for (const bool unlocked : {false, true}) {
    Expect(unlock.Set(rex::SettingLayer::kRuntime, unlocked).has_value(), kSetup, "Enable Akuma is written");
    for (const uint8_t mode : {kLocalMatch, kTraining, kArcade}) {
      for (const int side : {0, 1}) {
        if (mode == kTraining && side == 1) continue;  // the dummy's side takes no pad
        for (const bool on : {false, true}) {
          if (!arena.Begin({.side = side, .mode = mode}, on)) continue;
          Expect(PlaysCorrected(arena) == on, kModes,
                 arena.Where(std::string("the first frames, Enable Akuma ") + (unlocked ? "On" : "Off")));
        }
      }
    }
  }
  Expect(unlock.Set(rex::SettingLayer::kRuntime, false).has_value(), kSetup, "Enable Akuma is written back");
}

void TestRounds(Arena& arena) {
  std::printf("rounds and rematches\n");
  if (!arena.Begin({}, true)) return;
  Expect(PlaysCorrected(arena), kRounds, arena.Where("the first round"));
  for (const uint32_t seed : {2u, 3u}) {
    if (arena.StartRound(seed)) Expect(PlaysCorrected(arena), kRounds, arena.Where("round " + std::to_string(seed)));
  }
  if (arena.Follow({}, true)) Expect(PlaysCorrected(arena), kRounds, arena.Where("a rematch"));
  if (arena.Follow({.other = kGuile, .side = 1}, true)) Expect(PlaysCorrected(arena), kRounds, arena.Where("another opponent"));
  if (arena.Follow({}, false)) Expect(!PlaysCorrected(arena), kRounds, arena.Where("the option turned off"));
  if (arena.Follow({}, true)) Expect(PlaysCorrected(arena), kRounds, arena.Where("the option turned on again"));
}

// Rounds of the game's own AI with Akuma, told apart by the frames it shows: the CPU has no state or move of its own.
void TestCpu(Arena& arena) {
  std::printf("the game's own AI with Akuma\n");
  for (const bool on : {false, true}) {
    int reds = 0, dragons = 0, protected_frames = 0;
    std::map<int, int> first_hits;
    for (const uint8_t other : {kRyu, kHonda, kZangief}) {
      for (const uint32_t seed : {1u, 2u, 3u}) {
        if (!arena.Begin({.other = other, .side = 1, .cpu_akuma = true}, on, seed)) return;
        const character::GuestFrames frames{arena.base};
        const uint32_t actions = arena.Word(arena.Word(0x83A37290) + character::kAkumaSelectedActionsOffset);
        std::map<uint32_t, uint8_t> kinds;
        for (int strength = 0; strength < 3; ++strength) {
          for (int frame = 0; frame < 8; ++frame) {
            const auto add = [&](uint8_t action, int sub) {
              kinds[character::AkumaFrameAddress(frames, actions, action, uint8_t(sub), uint8_t(frame))] = action;
            };
            add(character::kAkumaDragonPunchAction, strength);
            add(character::kAkumaFireballAction, character::kAkumaRedFireballSub + strength);
          }
        }
        uint8_t action = 0;
        int frame = 0;
        bool active = false;
        constexpr std::array<uint16_t, 6> kPlayer{0, kLowGuard, kRight, kUp | kLeft, kRight | kHeavyPunch, 0};
        for (int i = 0; i < 1400 && arena.Half(arena.block + kFightPhase) == kFighting; ++i) {
          // This player has the left side, so the arena, which speaks for Akuma, mirrors twice.
          arena.Step(0, MirroredPad(kPlayer[size_t(i / 40) % kPlayer.size()]));
          const Side akuma = arena.View(arena.Akuma());
          const auto kind = kinds.find(akuma.record);
          const uint8_t now = kind == kinds.end() ? uint8_t(0) : kind->second;
          if (now != action) {
            action = now, frame = 0, active = false;
            reds += action == character::kAkumaFireballAction, dragons += action == character::kAkumaDragonPunchAction;
          }
          ++frame;
          if (action == character::kAkumaFireballAction && frame <= 4) protected_frames += akuma.hurt == std::array<uint8_t, 3>{};
          if (action == character::kAkumaDragonPunchAction && !active && akuma.attack != 0) active = true, ++first_hits[frame];
        }
      }
    }
    std::printf("  option %s: %d red fireballs with %d protected first frames, %d Dragon Punches first active on", on ? "On" : "Off",
                reds, protected_frames, dragons);
    for (const auto& [frame, times] : first_hits) std::printf(" frame %d (%d times)", frame, times);
    std::printf("\n");
    Expect(reds > 0 && !first_hits.empty(), kSetup, arena.Where("an AI that uses both moves"));
    if (reds == 0 || first_hits.empty()) continue;
    const bool corrected = protected_frames == 0 && first_hits.begin()->first >= kDragonFrames[0];
    const bool original = protected_frames > 0 && first_hits.begin()->first == kOriginalDragonFrame;
    Expect(on ? corrected : original, kCpu, arena.Where("the first frames"));
  }
}

void TestResidue(Arena& arena) {
  std::printf("another match after one with the fixes\n");
  struct Next {
    const char* name;
    Duel duel;
    bool option;
  };
  const Next all[] = {{"Classic", {.style = kClassic}, true},          {"online", {.mode = kOnline}, true},
                      {"the option Off", {}, false},                   {"Ryu", {.akuma = kRyu, .other = kKen}, true},
                      {"Classic, side 2", {.side = 1, .style = kClassic}, true}};
  for (const Next& next : all) {
    Film films[2];
    for (const bool on : {false, true}) {
      if (!arena.Begin({}, on)) return;
      PlayEverything(arena, 280, kLightPunch);
      if (!arena.Follow(next.duel, next.option)) return;
      films[on] = PlayEverything(arena, 40, kLightPunch);
      const character::GuestFrames frames{arena.base};
      const uint32_t actions = character::RemixAkumaActions(frames, character::Base013AkumaFixes::kRemixFighterData);
      const bool expected = next.option && next.duel.mode != kOnline && next.duel.style == kRemix;
      Expect(character::ReadAkumaFrameState(frames, actions) ==
                 (expected ? character::AkumaFrameState::kFixed : character::AkumaFrameState::kOriginal),
             kResidue, arena.Where(std::string("the frame data in ") + next.name));
    }
    const auto difference = FirstDifference(films[0], films[1], Exact);
    Expect(!difference, kResidue, arena.Where(std::string(next.name) + ", " + difference.value_or("")));
  }
}

enum class Matrix { kNone, kProjectile, kMoves };

std::vector<uint8_t> EveryFighter() {
  std::vector<uint8_t> all;
  for (uint8_t id = 0; id <= kViolentKen; ++id) all.push_back(id);
  return all;
}

void PlayMatrix(Arena& arena, Matrix matrix) {
  for (const uint8_t other : EveryFighter()) {
    std::printf("against fighter %d\n", other);
    if (matrix == Matrix::kProjectile) {
      for (const int side : {0, 1}) {
        for (const uint16_t button : kPunches) {
          for (const uint16_t stance : {kStand, kCrouch, kGuard, kLowGuard}) CheckLimits(arena, {.other = other, .side = side}, kUp, button, stance);
        }
      }
      PlayFlights(arena, {.other = other}, {3, 14, 26}, {60, 120, 180, 240});
      if (other != kAkuma) CheckOther(arena, other, kGuile);
      continue;
    }
    for (const int side : {0, 1}) {
      CheckDemon(arena, {.other = other, .side = side}, 12);
      CheckDragon(arena, {.other = other, .side = side});
      CheckDragonHits(arena, {.other = other, .side = side}, {30, 40, 50, 60, 70, 80, 90, 100}, 1, side == 0);
    }
    for (const uint16_t button : kPunches) {
      CheckRedAttack(arena, {"a light punch", other, 34, Script({{kLightPunch, 2}}), false}, 0, button);
      CheckRedAttack(arena, {"a low kick", other, 34, Script({{kDown | kLightKick, 2}}), false}, 1, button);
    }
  }
}

const FightBuild* g_build = nullptr;
Matrix g_matrix = Matrix::kNone;
int g_baseline_failures = 0;  // of a defect run, before its defect

void RunTests(Arena& arena) {
  if (Needs({kReplay})) TestReplay(arena);
  if (Needs({kOff})) TestOff(arena);
  if (Needs({kRear, kFront, kVertical})) TestLimits(arena);
  if (Needs({kFlight})) TestFlight(arena);
  if (Needs({kClash})) TestClash(arena);
  if (Needs({kTorpedo})) TestTorpedo(arena);
  if (Needs({kDemonEscape, kDemonGrabs})) TestDemon(arena);
  if (Needs({kRedHit, kRedThrow})) TestRed(arena);
  if (Needs({kRedRest})) TestRedRest(arena);
  if (Needs({kDragonStart, kDragonRest})) TestDragon(arena);
  if (Needs({kDragonHits})) TestDragonHits(arena);
  if (Needs({kExchanges})) TestDragonExchanges(arena), TestDragonCombos(arena);
  if (Needs({kSafeJump, kBadJump})) TestSafeJump(arena);
  if (Needs({kTables})) TestTables(arena);
  if (Needs({kBossOwn})) TestBoss(arena);
  if (Needs({kModes})) TestModes(arena);
  if (Needs({kRounds})) TestRounds(arena);
  if (Needs({kCpu})) TestCpu(arena);
  if (Needs({kClassicOwn, kOnlineOwn, kNetplayOwn})) TestOriginals(arena);
  if (Needs({kOthers})) TestOthers(arena);
  if (Needs({kResidue})) TestResidue(arena);
}

REX_FUNC(HarnessEntry) {
  Arena arena{*g_build, ctx, base};
  const bool ready = arena.Boot();
  Expect(ready, kSetup, std::string(g_build->name) + ": the game's boot");
  if (!ready) return;
  if (g_matrix != Matrix::kNone) return PlayMatrix(arena, g_matrix);
  if (g_case) {
    std::printf("the same checks without the defect\n");
    RunTests(arena);
    g_baseline_failures = g_failures;
    if (g_failures != 0) return;
    std::printf("with the defect\n");
    g_defect = g_case->defect;
    g_first_akuma_table = g_defect == Defect::kWrongAkumaTable;
    g_defective = true;
  }
  RunTests(arena);
  std::fflush(stdout);
}

}  // namespace

int main(int argc, char** argv) {
  NoCrashDialogs();
  const std::string mode = argc > 1 ? argv[1] : "";
  if (mode == "base013") g_build = &kFightBase013;
  if (mode == "tu023") g_build = &kFightTitleUpdate023;
  const std::string option = argc > 2 ? argv[2] : "";
  for (const DefectCase<Defect>& known : kDefects) {
    if (option == std::string("--defect=") + known.name) g_case = &known;
  }
  if (option == "--matrix=projectile") g_matrix = Matrix::kProjectile;
  if (option == "--matrix=moves") g_matrix = Matrix::kMoves;
  const bool matrix = g_matrix != Matrix::kNone;
  if (!g_build || argc > 3 || (argc > 2 && !g_case && !matrix)) {
    std::printf("usage: %s base013|tu023 [--matrix=projectile|moves | --defect=<name>], where <name> is one of:\n", argv[0]);
    for (const DefectCase<Defect>& known : kDefects) std::printf("  %s\n", known.name);
    return 2;
  }
  const fs::path source = SSF2T_SOURCE_DIR;
  character::SetViolentKenDirectory(source / "assets/characters");
  const bool update = g_build->guest == ssf2t::GuestVersion::kTitleUpdate023;
  if (!GameFilesAreHere(source / "game/extracted", update)) {
    std::printf("not run: the game files are not on this machine\n");
    return 77;
  }
  FailIfStuck(std::chrono::seconds(matrix ? 3300 : 540));

  HeadlessApp app("ssf2t_akuma_combat_tests");
  if (!app.Start() || !rex::ppc::AddRecompiledCode(REX_RECOMPILED_CODE())) return SetupFailed("runtime modules");
  if (!rex::GetSettingsRegistry().Register(ssf2t::Settings())) return SetupFailed("the port's settings");
  const fs::path install = rex::platform::GetExecutableFolder() / "akuma-combat-tmp" /
                           (mode + "-" + (option.empty() ? "none" : option.substr(option.find('=') + 1)));
  if (!MakeInstall(source / "game/extracted", install, update)) return SetupFailed("a copy of the game's executable");
  if (!RunHarness(g_build->guest, HarnessEntry, install)) return SetupFailed("the title did not load");
  rex::GetSettingsRegistry().Unregister(ssf2t::Settings());
  const bool clean = app.Shutdown() == 0;

  std::printf("%s: %d checks, %d failures\n", mode.c_str(), g_checks, g_failures);
  if (!clean) return SetupFailed("the app did not shut down cleanly");
  return Verdict(g_case, g_baseline_failures);
}
