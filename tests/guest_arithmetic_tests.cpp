// What the code generator must keep, on both recompiled images: the game's own floating point routines give the bits the
// console gives, a call keeps the registers it must, and a replayed fight ends in the same state. The expected bits come
// from a model of the instructions, not from a run. No window, GPU, sound or real clock. Exits 77 without the game files.
// Run: ssf2t_guest_arithmetic_tests base013|tu023 [--defect=<name in kDefects>]

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <rex/ppc/hook.h>

#include "crash_scene.h"
#include "fight_arena.h"
#include "netplay/guest_simulation.h"

using namespace ssf2t::test;

namespace {

enum class Defect { kNone, kRegisterCorrupted, kOneBitOff, kFlushModeLeaks, kStoreRounds, kDivergesOnReplay };
Defect g_defect = Defect::kNone;
bool Has(Defect defect) { return g_defect == defect; }
bool g_replaying = false;
uint32_t g_health = 0;

constexpr char kSetup[] = "the scene is the one the check needs";
constexpr char kRegisters[] = "a call keeps r1, r14 to r31 and f14 to f31, bit for bit";
constexpr char kSine[] = "the game's sine gives the console's bits";
constexpr char kRatio[] = "the sine over its angle gives the console's bits";
constexpr char kFlush[] = "a vector instruction that flushes denormals does not change the scalar ones after it";
constexpr char kStore[] = "a float stored as an integer is cut, not rounded";
constexpr char kKinds[] = "the C library tells odd, even and other numbers apart";
constexpr char kRepeat[] = "a fight from the same state goes the same way";
constexpr char kReplay[] = "a rollback that replays the same pads ends in the same state";

const DefectCase<Defect> kDefects[] = {
    {Defect::kRegisterCorrupted, "register-corrupted", {kRegisters}, {kSine, kRatio, kFlush, kStore, kKinds, kRepeat, kReplay}},
    {Defect::kOneBitOff, "one-bit-off", {kSine, kRatio}, {kRegisters, kStore, kKinds, kRepeat, kReplay},
     {kFlush}, "the ratio is made from the sine"},
    {Defect::kFlushModeLeaks, "flush-mode-leaks", {kFlush}, {kRegisters, kSine, kRatio, kStore, kKinds, kRepeat, kReplay}},
    {Defect::kStoreRounds, "store-rounds", {kStore}, {kRegisters, kSine, kRatio, kFlush, kKinds, kRepeat, kReplay}},
    {Defect::kDivergesOnReplay, "diverges-on-replay", {kReplay}, {kRegisters, kSine, kRatio, kFlush, kStore, kKinds, kRepeat}},
};
const DefectCase<Defect>* g_case = nullptr;
int g_baseline_failures = 0;

constexpr uint32_t kStoredAt = 160;
constexpr double kStoreScale = 255.0;
constexpr uint32_t kY = 0xC;
constexpr uint16_t kHeavyPunch = 0x40;

void AfterSine(PPCContext& ctx) {
  if (Has(Defect::kOneBitOff)) {
    ctx.f1.f64 = double(std::bit_cast<float>(std::bit_cast<uint32_t>(float(ctx.f1.f64)) ^ 1u));
  }
  // The host flushes while the context still says that it does not.
  if (Has(Defect::kFlushModeLeaks) && ctx.vscr.nj != 0) {
    using Host = rex::ppc::FPSCRPlatform;
    Host::SetCSR(uint32_t(Host::GetCSR() | Host::kFlushMask));
  }
}
void AfterRatio(PPCContext& ctx) {
  if (Has(Defect::kRegisterCorrupted)) ctx.f31.u64 ^= 1;
}
void AfterStore(PPCContext& ctx, uint8_t* base, double value) {
  if (Has(Defect::kStoreRounds)) ssf2t::GuestStoreBE32(base, ctx.r3.u32 + kStoredAt, uint32_t(int64_t(std::nearbyint(value * kStoreScale))));
}
void AfterStep(uint8_t* base) {
  if (Has(Defect::kDivergesOnReplay) && g_replaying) ssf2t::GuestStoreBE16(base, g_health, uint16_t(ssf2t::LoadBE16(ssf2t::GuestHost(base, g_health), 0) - 1));
}

}  // namespace

#define OBSERVED(name, before, after) \
  REX_EXTERN(__imp__##name);          \
  REX_HOOK_RAW(name) {                \
    before;                           \
    __imp__##name(ctx, base);         \
    after;                            \
  }
OBSERVED(base013_sub_839BA278, , AfterSine(ctx))
OBSERVED(tu023_sub_839BA9D8, , AfterSine(ctx))
OBSERVED(base013_sub_839BAC00, , AfterRatio(ctx))
OBSERVED(tu023_sub_839BB360, , AfterRatio(ctx))
OBSERVED(base013_sub_82451730, const double value = ctx.f1.f64, AfterStore(ctx, base, value))
OBSERVED(tu023_sub_82452270, const double value = ctx.f1.f64, AfterStore(ctx, base, value))
OBSERVED(base013_sub_8223DDB8, , AfterStep(base))
OBSERVED(tu023_sub_8223DEE0, , AfterStep(base))
REX_EXTERN(base013_sub_83A01760);
REX_EXTERN(tu023_sub_83A01EC0);
REX_EXTERN(base013_sub_823E90C0);
REX_EXTERN(tu023_sub_823E97F8);

namespace {

struct Build {
  const FightBuild& fight;
  PPCFunc *sine, *ratio, *store, *kind, *rollback;
};
const Build kBase013{kFightBase013, base013_sub_839BA278, base013_sub_839BAC00, base013_sub_82451730, base013_sub_83A01760, base013_sub_823E90C0};
const Build kTitleUpdate023{kFightTitleUpdate023, tu023_sub_839BA9D8, tu023_sub_839BB360, tu023_sub_82452270, tu023_sub_83A01EC0, tu023_sub_823E97F8};
const Build* g_build = nullptr;

struct Bits {
  float value;
  uint32_t result;
};
constexpr Bits kSines[] = {
    {0.1f, 0x3DCC7576u},        {-0.1f, 0xBDCC7576u}, {0.5f, 0x3EF57743u},   {1.0f, 0x3F576AA4u},
    {-1.0f, 0xBF576AA4u},       {1.5707964f, 0x3F800000u}, {2.0f, 0x3F68C7B6u}, {3.0f, 0x3E1081C8u},
    {-3.1415927f, 0x349C0000u}, {4.5f, 0xBF7A3F69u},  {6.0f, 0xBE8F0F92u},   {-7.25f, 0xBF52B56Cu},
    {10.0f, 0xBF0B44F2u},       {12.5f, 0xBD87D3F5u}, {-20.0f, 0xBF69B6C3u}, {100.0f, 0xBF01A156u},
};
constexpr Bits kRatios[] = {
    {0.25f, 0x3F667B21u}, {-0.25f, 0x3F667B21u}, {0.5f, 0x3F22F983u},   {0.75f, 0x3E99A769u}, {1.0f, 0xB3C6A018u},
    {1.5f, 0xBE594CAFu},  {-2.25f, 0x3DCCDF38u}, {3.75f, 0xBD75D8B0u}, {8.5f, 0x3D19634Du},
};
constexpr float kDenormal = 1e-39f;

constexpr size_t kKept = 18;

std::array<PPCRegister*, kKept> KeptIntegers(PPCContext& ctx) {
  return {&ctx.r14, &ctx.r15, &ctx.r16, &ctx.r17, &ctx.r18, &ctx.r19, &ctx.r20, &ctx.r21, &ctx.r22,
          &ctx.r23, &ctx.r24, &ctx.r25, &ctx.r26, &ctx.r27, &ctx.r28, &ctx.r29, &ctx.r30, &ctx.r31};
}
std::array<PPCRegister*, kKept> KeptFloats(PPCContext& ctx) {
  return {&ctx.f14, &ctx.f15, &ctx.f16, &ctx.f17, &ctx.f18, &ctx.f19, &ctx.f20, &ctx.f21, &ctx.f22,
          &ctx.f23, &ctx.f24, &ctx.f25, &ctx.f26, &ctx.f27, &ctx.f28, &ctx.f29, &ctx.f30, &ctx.f31};
}
// Numbers, denormals and signaling NaNs: a copy through the floating point unit would change some of them.
uint64_t KeptFloat(size_t i) {
  constexpr uint64_t kPatterns[] = {0x7FF0000000000001u, 0x0000000000000001u, 0x3FF8000000000000u, 0xFFF4000000000010u};
  return kPatterns[i % std::size(kPatterns)] + (uint64_t(i) << 8);
}

// The second call shows what the first one left in the host.
REX_FUNC(RatioTwice) {
  const double angle = ctx.f1.f64;
  g_build->ratio(ctx, base);
  ctx.f1.f64 = angle;
  g_build->ratio(ctx, base);
}

struct State {
  uint32_t checksum = 0;
  std::array<uint32_t, 8> seen{};  // both fighters' place, health and picture
  bool operator==(const State&) const = default;
};

struct Stage : FightArena {
  Stage(const FightBuild& game, PPCContext& guest_ctx, uint8_t* guest_base) : FightArena{game, guest_ctx, guest_base} {}

  std::string Where(const std::string& what) const { return std::string(fight.name) + ": " + what; }

  struct Answer {
    double f1;
    uint32_t r3;
  };
  // Like Call, and looks at the registers and the rounding of the host that the function must leave as they were.
  Answer CallKept(PPCFunc* function, const std::string& name, uint32_t r3 = 0, double f1 = 0.0, std::optional<bool> flushes = {}) {
    SetCrashScene(Where(name + ", f1 " + std::to_string(f1) + (g_defective ? ", with the defect" : "")));
    const PPCContext saved = ctx;
    ctx.r1.u32 -= 0x200;
    const uint32_t stack = ctx.r1.u32;
    ctx.r3.u64 = r3;
    ctx.f1.f64 = f1;
    if (flushes) ctx.vscr.nj = *flushes ? 1 : 0;
    ctx.lr = 0;
    ctx.fpscr.DisableFlushModeUnconditional();
    const auto integers = KeptIntegers(ctx), floats = KeptFloats(ctx);
    for (size_t i = 0; i < kKept; ++i) {
      integers[i]->u64 = 0xA5A5000000000000u + i;
      floats[i]->u64 = KeptFloat(i);
    }
    function(ctx, base);
    std::string changed = ctx.r1.u32 == stack ? "" : " r1";
    for (size_t i = 0; i < kKept; ++i) {
      if (integers[i]->u64 != 0xA5A5000000000000u + i) changed += " r" + std::to_string(14 + i);
      if (floats[i]->u64 != KeptFloat(i)) changed += " f" + std::to_string(14 + i);
    }
    Expect(changed.empty(), kRegisters, Where(name + ", changed:" + changed));
    const Answer answer{ctx.f1.f64, ctx.r3.u32};
    ctx = saved;
    ctx.fpscr.RestoreGuestBits(saved.fpscr.csr);
    return answer;
  }

  std::unique_ptr<ssf2t::netplay::Simulation> game;

  // The game's own save and load of a fight, as the online matches use them.
  void MakeRollback() {
    if (Word(fight.boot_buffer) == 1) {  // no buffer yet since the game's boot
      Word(fight.boot_buffer, g_heap.next);
      g_heap.next += ssf2t::netplay::kArenaSaveSize;
    }
    const ssf2t::netplay::GuestCalls calls{g_build->rollback, fight.step};
    if (g_build == &kBase013) {
      game = std::make_unique<ssf2t::netplay::GuestSimulation<ssf2t::netplay::Base013Netplay>>(ctx, base, calls);
    } else {
      game = std::make_unique<ssf2t::netplay::GuestSimulation<ssf2t::netplay::TitleUpdate023Netplay>>(ctx, base, calls);
    }
  }
  template <typename Work>
  auto OnOwnStack(Work&& work) const {
    const PPCContext saved = ctx;
    ctx.r1.u32 -= 0x200;
    const auto result = work();
    ctx = saved;
    return result;
  }
  std::vector<uint8_t> Save() const {
    std::vector<uint8_t> moment;
    Expect(OnOwnStack([&] { return game->Save(moment); }), kSetup, Where("a saved fight"));
    return moment;
  }
  void Load(const std::vector<uint8_t>& moment) const {
    Expect(OnOwnStack([&] { return game->Load(moment); }), kSetup, Where("a loaded fight"));
  }
  State View() const {
    State state{OnOwnStack([&] { return game->Checksum(); })};
    for (int side = 0; side < 2; ++side) {
      const uint32_t fighter = Fighter(side);
      const uint32_t seen[] = {Half(fighter + kX), Half(fighter + kY), Half(fighter + kHealth), Word(fighter + kAnimation)};
      std::ranges::copy(seen, state.seen.begin() + side * 4);
    }
    return state;
  }

  bool Begin() {
    Restart();
    Word(fight.game_state, block);
    Call(fight.seed, {1, 0, 0});
    Byte(fight.style, kRemix);
    Byte(fight.mode, kLocalMatch);
    Byte(block + kSidesInPlay, 3);
    Byte(block + kDifficulty, 3);
    for (int side = 0; side < 2; ++side) {
      Byte(Fighter(side) + kSide, uint8_t(side));
      Byte(Fighter(side) + kCharacter, side == 0 ? kRyu : kGuile);
      Byte(Fighter(side) + kHumanFlag, 1);
      Byte(Fighter(side) + kJoined, 1);
      Half(Fighter(side) + kOpponent, uint16_t(kFighterBlock[1 - side]));
      Byte(Fighter(side) + kHidden, 0);
    }
    LoadFighters();
    Call(fight.enter_fight);
    Half(block + kSubPhase, 4);
    Call(fight.step);
    g_health = Fighter(0) + kHealth;
    if (!StartRound(1)) return false;
    Half(Fighter(0) + kX, 615);
    Half(Fighter(1) + kX, 665);
    MakeRollback();
    return true;
  }

  void Play(int from, int count, bool replaying = false) {
    g_replaying = replaying;
    ssf2t::netplay::SetSuppressEffects(replaying);
    for (int tick = from; tick < from + count; ++tick) {
      for (int side = 0; side < 2; ++side) Half(block + kPadWord[side], PadAt(side, tick));
      CallKept(fight.step, "tick " + std::to_string(tick) + " of a fight");
    }
    ssf2t::netplay::SetSuppressEffects(false);
    g_replaying = false;
  }

  // Player 1 hits player 2 first; then every direction and button, held for a few ticks at a time.
  static uint16_t PadAt(int side, int tick) {
    if (tick < 48) return side == 0 && tick % 24 < 2 ? kHeavyPunch : 0;
    constexpr uint16_t kDirections[] = {0, kRight, kLeft, kDown, kUp, kDown | kRight, kDown | kLeft, kUp | kRight};
    constexpr uint16_t kButtons[] = {0x10, 0x20, 0x40, 0x100, 0x200, 0x400, 0, 0};
    uint32_t mixed = uint32_t(tick / 5 + 1) * 2654435761u + uint32_t(side) * 40503u;
    mixed ^= mixed >> 15;
    const uint16_t button = tick % 5 < 2 ? kButtons[mixed >> 8 & 7] : uint16_t(0);
    return uint16_t(kDirections[mixed & 7] | button);
  }
};

std::string Difference(const State& got, const State& wanted) {
  constexpr const char* kNames[] = {"x", "y", "health", "picture"};
  std::string text;
  const auto add = [&](const std::string& name, uint32_t a, uint32_t b) {
    if (a != b) text += (text.empty() ? "" : ", ") + name + " " + std::to_string(a) + ", wanted " + std::to_string(b);
  };
  for (size_t i = 0; i < got.seen.size(); ++i) add("player " + std::to_string(i / 4 + 1) + "'s " + kNames[i % 4], got.seen[i], wanted.seen[i]);
  add("checksum", got.checksum, wanted.checksum);
  return text;
}

std::string Shown(float value, uint32_t got, uint32_t wanted) {
  char text[96];
  std::snprintf(text, sizeof text, "of %.9g gives %08X, wanted %08X", double(value), got, wanted);
  return text;
}

void CheckRoutines(Stage& stage) {
  const auto bits = [](double value) { return std::bit_cast<uint32_t>(float(value)); };
  for (const bool flushes : {false, true}) {
    for (const Bits& known : kSines) {
      const uint32_t got = bits(stage.CallKept(g_build->sine, "the sine", 0, known.value, flushes).f1);
      Expect(got == known.result, kSine, stage.Where("the sine " + Shown(known.value, got, known.result)));
    }
    for (const Bits& known : kRatios) {
      const uint32_t got = bits(stage.CallKept(g_build->ratio, "the ratio", 0, known.value, flushes).f1);
      Expect(got == known.result, kRatio, stage.Where("the ratio " + Shown(known.value, got, known.result)));
    }
  }
  Expect(bits(stage.CallKept(g_build->ratio, "the ratio", 0, 0.0).f1) == 0x3F800000u, kRatio, stage.Where("the ratio of 0"));

  // The sine flushes the denormal angle to 0 with vector instructions; the division after it still sees the angle.
  for (const auto& [flushes, wanted] : {std::pair{false, 0x3F800000u}, std::pair{true, 0u}}) {
    const uint32_t got = bits(stage.CallKept(RatioTwice, "the ratio of a denormal", 0, kDenormal, flushes).f1);
    Expect(got == wanted, kFlush, stage.Where(std::string(flushes ? "flushing: " : "not flushing: ") + Shown(kDenormal, got, wanted)));
  }

  for (const float value : {0.0f, 0.001f, 0.25f, 0.5f, 0.999f, 1.0f, 2.5f, -0.5f, -1.0f}) {
    stage.CallKept(g_build->store, "the store", stage.scratch, value);
    const uint32_t got = stage.Word(stage.scratch + kStoredAt), wanted = uint32_t(int64_t(float(double(value) * kStoreScale)));
    Expect(got == wanted, kStore, stage.Where("the store " + Shown(value, got, wanted)));
  }
  stage.Word(stage.scratch + kStoredAt, 0);

  constexpr std::pair<double, uint32_t> kNumbers[] = {
      {0.0, 2}, {-0.0, 2}, {1.0, 1}, {-1.0, 1}, {2.0, 2}, {-7.0, 1}, {8.0, 2}, {0.5, 0}, {-2.5, 0}, {1e-310, 0},
      {4503599627370497.0, 1}, {9007199254740992.0, 2},
  };
  for (const auto& [value, wanted] : kNumbers) {
    const uint32_t got = stage.CallKept(g_build->kind, "the kind of a number", 0, value).r3;
    Expect(got == wanted, kKinds, stage.Where("the kind of " + std::to_string(value) + " is " + std::to_string(got)));
  }
}

void CheckFights(Stage& stage) {
  const bool ready = stage.Begin();
  Expect(ready, kSetup, stage.Where("a round that starts"));
  if (!ready) return;
  constexpr int kTicks = 240, kWindow = 8;
  constexpr int kDepths[] = {1, 3, kWindow};
  const std::vector<uint8_t> start = stage.Save();
  const State first = stage.View();
  bool moved = false, hurt = false;
  std::vector<State> wanted;
  for (int tick = 0; tick < kTicks; tick += kWindow) {
    stage.Play(tick, kWindow);
    wanted.push_back(stage.View());
    moved = moved || wanted.back().seen[0] != first.seen[0];
    hurt = hurt || wanted.back().seen[2] != first.seen[2] || wanted.back().seen[6] != first.seen[6];
  }
  Expect(moved && hurt, kSetup, stage.Where("fighters who move and hit"));

  stage.Load(start);
  for (size_t i = 0; i < wanted.size(); ++i) {
    stage.Play(int(i) * kWindow, kWindow);
    const std::string difference = Difference(stage.View(), wanted[i]);
    Expect(difference.empty(), kRepeat, stage.Where("up to tick " + std::to_string((i + 1) * kWindow) + ": " + difference));
    if (!difference.empty()) break;
  }

  stage.Load(start);
  for (size_t i = 0; i < wanted.size(); ++i) {
    const int depth = kDepths[i % std::size(kDepths)], from = int(i + 1) * kWindow - depth;
    stage.Play(int(i) * kWindow, kWindow - depth);
    const std::vector<uint8_t> before = stage.Save();
    stage.Play(from, depth);
    stage.Load(before);
    stage.Play(from, depth, true);
    const std::string difference = Difference(stage.View(), wanted[i]);
    Expect(difference.empty(), kReplay, stage.Where(std::to_string(depth) + " ticks again from tick " + std::to_string(from) + ": " + difference));
    if (!difference.empty()) return;
  }
}

void RunTests(Stage& stage) {
  CheckRoutines(stage);
  CheckFights(stage);
}

REX_FUNC(HarnessEntry) {
  Stage stage{g_build->fight, ctx, base};
  const bool ready = stage.Boot();
  Expect(ready, kSetup, stage.Where("the game's boot"));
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

  SetCrashScene("the start of the runtime");
  KeepCrashScene();
  HeadlessApp app("ssf2t_guest_arithmetic_tests");
  if (!app.Start() || !rex::ppc::AddRecompiledCode(REX_RECOMPILED_CODE())) return SetupFailed("runtime modules");
  const std::filesystem::path install =
      rex::platform::GetExecutableFolder() / "guest-arithmetic-tmp" / (image + "-" + (g_case ? g_case->name : "none"));
  if (!MakeInstall(source / "game/extracted", install, update)) return SetupFailed("a copy of the game's executable");
  if (!RunHarness(g_build->fight.guest, HarnessEntry, install)) return SetupFailed("the title did not load");
  const bool clean = app.Shutdown() == 0;

  std::printf("%s: %d checks, %d failures\n", image.c_str(), g_checks, g_failures);
  if (!clean) return SetupFailed("the app did not shut down cleanly");
  return Verdict(g_case, g_baseline_failures);
}
