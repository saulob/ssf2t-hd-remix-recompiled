// Bug report SSF2-9VLGXF: one player of a real online match. The port's own service, socket, session, fight hook and
// rollback run the recompiled game, from the invite through Character Select to the end of the fights, without a window,
// sound or pads. tests/fight_match.mjs starts two of these, is the network between them, and compares what they print.
// Exits 77 without the game files.
//
// Run: ssf2t_fight_player base013|tu023 --lobby=<url> --name=<name> --token=<64 hex digits> --stun=<ip:port>
//      --silent=<port> --door=<public ip:port>=<ip:port> [--port=<own port>] [--any-interface] [--defect=<name>]
//      [--secrets=akuma,evil,violent]: the extra fighters this player turned on
// It takes one command per line on stdin and prints its answers as lines that start with '@'.
// With SSF2T_LIVE_MATCH it is the fight of ssf2t_results_match_player, whose menus are menu_engine_tests.cpp: host, accept,
// fight, leave and quit are then for the menus, and a fight goes on until the game leaves it.

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <regex>
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

// winsock2.h must come before the windows.h of fight_arena.h.
#include "online/connection_test.h"

#include <rex/platform/file.h>
#include <rex/ppc/hook.h>
#include <rex/settings_registry.h>

#include "crash_scene.h"
#include "defect_switch.h"
#define SSF2T_ARENA_LIVE_SESSION
#ifdef SSF2T_LIVE_MATCH
#define SSF2T_ARENA_WITH_MENUS
#define SSF2T_ARENA_GAME_HEAP
#endif
#include "fight_arena.h"

#include "character/akuma_navigation.h"
#include "character/evil_ryu_moves.h"
#include "character/evil_ryu_results.h"
#include "character/host_rollback.h"
#include "character/secret_select.h"
#include "character/ultra_audio.h"
#include "character/ultra_fighters.h"
#include "character/ultra_navigation.h"
#include "character/versus_cpu.h"
#include "character/violent_ken_data.h"
#include "fight_area.h"
#include "fight_tasks.h"
#include "live_match.h"
#include "match_end_fade.h"
#include "match_input.h"
#include "netplay/fight_snapshot.h"
#include "netplay/guest_simulation.h"
#include "netplay/input_route.h"
#include "netplay_runtime.h"
#include "online/identity.h"
#include "online_runtime.h"
#include "port_settings.h"
#include "process_load.h"
#include "results_fight.h"

namespace fs = std::filesystem;
namespace character = ssf2t::character;
namespace np = ssf2t::netplay;
namespace online = ssf2t::online;
namespace work = ssf2t::fight_work;
using namespace ssf2t::test;
using Clock = std::chrono::steady_clock;

namespace {

constexpr uint32_t kFastMusic = 1367, kRoundOver = 1411, kDrawKind = 1414, kTimeOver = 1415;
constexpr uint32_t kClock = 1408, kClockTicks = 1409, kY = 0xC, kWalkRow = 0x30;
constexpr uint32_t kSettled = 0x1A0;  // of a fighter: he has finished falling, or his pose
constexpr uint16_t kNextRoundPhase = 16, kMatchOverPhase = 18, kMatchOverScreen = 8;

// Of Character Select, the same as in select_audio_tests.cpp.
constexpr uint32_t kUi = 0x83CD52B8, kLive = 0x83CA6C9C, kAkumaMark = 0x83C133A8, kGridLayout = 0x83CA290E;
constexpr uint32_t kJoinedSides = 1168, kSelecting = 898, kLocked = 899, kPad = 912, kLastPad = 914;
constexpr uint32_t kSelectBytes = 0x8000, kUiBytes = 0x1000;
constexpr uint16_t kLightPunch = 0x10, kHeavyPunch = 0x40;
constexpr int kLockTicks = 100;  // from the confirm to the final fighter, and a little more

constexpr uint32_t kQueueTail = 0x83CD4050, kQueueHead = 0x83CD204C;

#ifdef SSF2T_LIVE_MATCH
constexpr bool kWithMenus = true;
#else
constexpr bool kWithMenus = false;
#endif

constexpr size_t kMaxFrames = 20000;
constexpr int kFramesPastTheEnd = 40;
constexpr int kMaxAttempts = 16, kMaxNaturalAttempts = 40;

struct Image {
  const FightBuild& fight;
  PPCFunc *select_enter, *select_tick, *net_sync, *start_queue;
  uint32_t state_function, fight_loop, input_table, controller_table, active_user, rng, side_order;
  uint32_t buttons[2][2];  // both tables, a slot each
  const char* guest;
};

template <typename G>
constexpr Image MakeImage(const FightBuild& fight, PPCFunc* enter, PPCFunc* tick, PPCFunc* net_sync, PPCFunc* queue,
                          const char* guest) {
  return {fight, enter, tick, net_sync, queue, G::kStateFunction, G::kFightLoop, G::kInputTable, G::kControllerInputTable,
          G::kActiveUser, G::kRngState, G::kSideOrder,
          {{np::ButtonConfigAddress<G>(false, 0), np::ButtonConfigAddress<G>(false, 1)},
           {np::ButtonConfigAddress<G>(true, 0), np::ButtonConfigAddress<G>(true, 1)}},
          guest};
}

struct Beat {
  const char* name;
  int gap;
  int frames;
  int16_t health[2];
  std::span<const Input> pads[2];
  bool out_of_time = false;
  bool full_meter = false;
};

constexpr Input kStill[] = {{0, 1}};
constexpr Input kWalks[] = {{0, 10}, {kRight, 25}, {0, 5}, {kLeft, 15}};
constexpr Input kWalksToo[] = {{0, 10}, {kLeft, 15}, {0, 10}, {kRight, 20}};
constexpr Input kJumpsOver[] = {{0, 10}, {kUp | kRight, 4}};
constexpr Input kCrouches[] = {{0, 5}, {kDown, 60}};
constexpr Input kFireball[] = {{0, 10}, {kDown, 3}, {kDown | kRight, 3}, {kRight, 2}, {kRight | kHeavyPunch, 3}};
constexpr Input kFireballLeft[] = {{0, 10}, {kDown, 3}, {kDown | kLeft, 3}, {kLeft, 2}, {kLeft | kHeavyPunch, 3}};
constexpr Input kGuards[] = {{0, 5}, {kDown | kRight, 100}};
constexpr Input kPunches[] = {{0, 12}, {kHeavyPunch, 3}};
constexpr Input kStepsInAndPunches[] = {{0, 25}, {kLeft, 30}, {0, 4}, {kHeavyPunch, 3}};

constexpr Beat kFirstRound[] = {
    {"walk", 240, 70, {kFullHealth, kFullHealth}, {kWalks, kWalksToo}},
    {"cross", 60, 80, {kFullHealth, kFullHealth}, {kJumpsOver, kCrouches}},
    {"fireball", 120, 120, {kFullHealth, kFullHealth}, {kFireball, kStill}},
    {"guard", 120, 120, {kFullHealth, kFullHealth}, {kFireball, kGuards}},
    // The guard's pushback still slides the second fighter apart when this starts.
    {"answer", 45, 90, {kFullHealth, kFullHealth}, {kStill, kStepsInAndPunches}},
    // The guard comes one frame later each time, until it is too late.
    {"late guard", 45, 70, {kFullHealth, 0}, {kPunches, {}}},
};
constexpr Beat kLateGuard[] = {kFirstRound[5]};
constexpr Beat kSecondWins[] = {{"second wins", 120, 120, {0, kFullHealth}, {kStill, kFireballLeft}}};
constexpr Beat kFirstWins[] = {{"first wins", 120, 120, {kFullHealth, 0}, {kFireball, kStill}}};
constexpr int kFirstLateGuard = 13;

// The pads of a fighter who looks right, turned round while the other one is on his left.
constexpr Input kWalksIn[] = {{0, 12}, {kRight, 40}, {0, 4}, {kHeavyPunch, 3}, {0, 25}, {kHeavyPunch, 3}};
constexpr Input kJumpsIn[] = {{0, 50}, {kUp | kRight, 4}, {0, 24}, {kHeavyPunch, 3}};
constexpr Beat kNatural[] = {{"walks in", 0, 110, {}, {kFireball, kWalksIn}}, {"jumps in", 0, 110, {}, {kFireball, kJumpsIn}}};

// Of the extra fighters, for who looks right.
constexpr uint16_t kLightKick = 0x100, kPunchButtons = 0x70, kKickButtons = 0x700;
constexpr Input kTeleports[] = {{0, 10}, {kRight, 3}, {kDown, 3}, {kDown | kRight, 2}, {kDown | kRight | kPunchButtons, 3}};
constexpr Input kTeleportsBack[] = {{0, 30}, {kRight, 3}, {kDown, 3}, {kDown | kRight, 2}, {kDown | kRight | kKickButtons, 3}};
constexpr Input kDemon[] = {{0, 10}, {kLightPunch, 1}, {0, 1}, {kLightPunch, 1}, {0, 1}, {kRight, 1}, {kRight | kLightKick, 1},
                            {0, 1}, {kHeavyPunch, 1}};
constexpr Input kSuperFireball[] = {{0, 10}, {kDown, 3}, {kDown | kRight, 3}, {kRight, 2}, {kDown, 3}, {kDown | kRight, 3},
                                    {kRight, 2}, {kRight | kHeavyPunch, 3}};
constexpr Input kSuperKicks[] = {{0, 10}, {kDown, 3}, {kDown | kRight, 3}, {kRight, 2}, {kDown, 3}, {kDown | kRight, 3},
                                 {kRight, 2}, {kRight | kLightKick, 3}};
constexpr Input kStepsAheadAndPunches[] = {{0, 25}, {kRight, 30}, {0, 4}, {kHeavyPunch, 3}};
constexpr Beat kSecretRound[] = {
    {"teleports", 240, 110, {kFullHealth, kFullHealth}, {kTeleports, kTeleportsBack}},
    {"demon", 90, 200, {kFullHealth, kFullHealth}, {kDemon, kSuperKicks}, false, true},
    {"other demon", 90, 200, {kFullHealth, kFullHealth}, {kSuperKicks, kDemon}, false, true},
    {"fireballs", 240, 120, {kFullHealth, kFullHealth}, {kFireball, kStill}},
    {"blows", 45, 90, {kFullHealth, 0}, {kPunches, kStepsAheadAndPunches}},
    {"finishes", 120, 120, {kFullHealth, 0}, {kFireball, kStill}},  // the blows alone may never end it
};
// Evil Ryu's own super would stop the one of a Violent Ken who stands first, so that one kicks before it.
constexpr Beat kViolentFirstRound[] = {
    {"teleports", 240, 110, {kFullHealth, kFullHealth}, {kTeleportsBack, kTeleportsBack}},
    {"super", 90, 200, {kFullHealth, kFullHealth}, {kSuperKicks, kStill}, false, true},
    kSecretRound[2], kSecretRound[3], kSecretRound[4], kSecretRound[5],
};
constexpr Beat kFirstFinishes[] = {{"first finishes", 120, 120, {kFullHealth, 0}, {kFireball, kStill}}};
constexpr Beat kSecondFinishes[] = {{"second finishes", 120, 120, {0, kFullHealth}, {kStill, kFireball}}};
constexpr Beat kSuperFinishes[] = {{"super finishes", 120, 140, {kFullHealth, 0}, {kSuperFireball, kStill}, false, true}};
constexpr Beat kDemonFinishes[] = {{"demon finishes", 150, 240, {kFullHealth, 0}, {kDemon, kStill}, false, true}};
constexpr Beat kEvenOnTime[] = {{"even on time", 240, 60, {60, 60}, {kStill, kStill}, true}};
constexpr Beat kBothDown[] = {{"both down", 240, 60, {-1, -1}, {kStill, kStill}}};
constexpr Beat kFirstOnTime[] = {{"first on time", 240, 60, {90, 30}, {kStill, kStill}, true}};
constexpr uint8_t kEvilCell = character::kEvilRyuCursorLive, kViolentCell = character::kViolentKenCursorLive;
constexpr uint8_t kAkumaCell = character::kAkumaSelect;

struct Plan {
  const char* name;
  uint8_t fighters[2];
  int to_beat;  // wins that do not end the match yet
  std::vector<std::span<const Beat>> rounds;
  bool natural = false;  // the game alone places the fighters and takes their health
  bool turns = false;    // the pads are for who looks right, whichever side he is on
};

const std::vector<Plan>& Plans() {
  static const std::vector<Plan> plans = {
      {"full", {kRyu, kKen}, 1, {kFirstRound, kSecondWins, kFirstWins}},
      {"short", {kRyu, kKen}, 0, {kLateGuard}},
      {"revenge", {kKen, kRyu}, 0, {kSecondWins}},
      {"natural", {kRyu, kKen}, 0, {kNatural}, true},
      {"evil_violent", {kEvilCell, kViolentCell}, 1, {kSecretRound, kSecondFinishes, kFirstFinishes}, false, true},
      {"violent_evil", {kViolentCell, kEvilCell}, 0, {kViolentFirstRound}, false, true},
      {"evil_evil", {kEvilCell, kEvilCell}, 0, {kSecretRound}, false, true},
      {"violent_violent", {kViolentCell, kViolentCell}, 0, {kViolentFirstRound}, false, true},
      {"evil_ryu", {kEvilCell, kRyu}, 0, {kSecretRound}, false, true},
      {"violent_ken", {kViolentCell, kKen}, 0, {kSecondFinishes}, false, true},
      {"akuma_evil", {kAkumaCell, kEvilCell}, 0, {kSecretRound}, false, true},
      {"akuma_violent", {kAkumaCell, kViolentCell}, 0, {kSecondFinishes}, false, true},
      {"clock", {kEvilCell, kViolentCell}, 0, {kEvenOnTime, kBothDown, kFirstOnTime}, false, true},
      {"super", {kRyu, kEvilCell}, 0, {kSuperFinishes}, false, true},
      {"demon", {kEvilCell, kKen}, 0, {kDemonFinishes}, false, true},
  };
  return plans;
}

uint16_t PadOf(std::span<const Input> pads, int frame) {
  for (const Input& input : pads) {
    if (frame < input.frames) return input.pad;
    frame -= input.frames;
  }
  return 0;
}

enum class Scene : uint8_t { kSelect, kRoundStart, kRound, kOver };

// Where the match is. The rollback saves and restores it with the game.
struct Progress {
  uint32_t frame = 0;
  uint32_t heap_next = 0;
  Scene scene = Scene::kSelect;
  uint8_t round = 0;
  uint8_t beat = 0;
  uint8_t attempt = 0;
  uint16_t since = 0;    // frames of this scene, or of this beat in a round
  uint16_t settled = 0;  // frames since both players locked, or since the round had a winner
  uint16_t last_pad[2] = {};
};

struct FrameRecord {
  uint16_t words[2] = {};
  uint16_t pads[2] = {};
  uint64_t state = 0;
  int16_t x[2] = {}, health[2] = {};
  uint16_t phase = 0;
  uint8_t round = 0, wins[2] = {}, winner = 0, first_winner = 0;
  Scene scene = Scene::kSelect;
  uint8_t beat = 0;
  uint32_t replays = 0;
  int16_t y[2] = {};
  uint32_t picture[2] = {}, boxes[2] = {}, walk[2] = {};
  uint8_t who[2] = {}, move[2] = {}, meter[2] = {}, time_over = 0;
  uint64_t rng = 0;
};

struct Options {
  std::string lobby, name, token;
  np::Endpoint stun;
  uint16_t silent = 0;
  uint16_t port = 0;  // any other when it is taken
  std::vector<std::array<std::string, 4>> doors;  // a player's public address and port, and where they are reached here
  bool any_interface = false;
  online::SecretSet secrets;
};
Options g_options;
online::SecretSet g_locked_secrets;
bool g_secrets_locked = false;
[[maybe_unused]] bool g_booted = false;

void Say(const std::string& line) {
  const std::string text = line + "\n";
  std::fwrite(text.data(), 1, text.size(), stdout);
}

uint64_t Hash(const uint8_t* bytes, size_t count, uint64_t hash) {
  for (size_t i = 0; i < count; ++i) hash = (hash ^ bytes[i]) * 0x100000001B3ull;
  return hash;
}

class FightPlayer;
FightPlayer* g_player = nullptr;
int g_me = 0;
np::HostStateCodec g_port_state;

void RunScene(PPCContext& ctx, uint8_t* base, PPCFunc* original);
void DrainSounds(uint8_t* base);
bool InTheSelect();

}  // namespace

// Stand-ins for online_runtime.cpp, whose socket is open to the network, and for the menus.
namespace ssf2t {

netplay::OnlineGameSocket& GameSocket() {
  static netplay::OnlineGameSocket socket;
  return socket;
}

namespace {

double Seconds() {
  static const auto start = Clock::now();
  return std::chrono::duration<double>(Clock::now() - start).count();
}

std::string Rerouted(std::string text) {
  const auto replace = [&text](const std::string& what, const std::string& by) {
    text = std::regex_replace(text, std::regex(what), by);
  };
  for (const auto& [ip, port, door_ip, door_port] : g_options.doors) {
    if (!text.contains("\"public_ip\":\"" + ip + "\"") || !text.contains("\"public_port\":" + port)) continue;
    replace("\"public_ip\":\"[^\"]*\"", "\"public_ip\":\"" + door_ip + "\"");
    replace("\"public_port\":\\d+", "\"public_port\":" + door_port);
  }
  replace("\"port\":\\d+", "\"port\":" + std::to_string(g_options.silent));
  replace("\"same_network\":true", "\"same_network\":false");
  return text;
}

// The real link to the local lobby. Only a peer's address changes on the way: from its public one to its router here.
class Link final : public online::LobbyChannel {
 public:
  explicit Link(const std::string& url) : inner_(online::OpenLobbyLink(url)) {}
  bool Poll(online::ChannelEvent& out) override {
    if (!inner_->Poll(out)) return false;
    if (out.kind == online::ChannelEvent::Kind::kText && out.text.contains("\"ev\":\"match.peer\"")) out.text = Rerouted(out.text);
    return true;
  }
  void Send(const std::string& text) override {
    if (text.contains("\"telemetry.fight\"") && text.contains("\"result\":")) {
      std::smatch result;
      std::smatch one, two;
      std::regex_search(text, one, std::regex("\"p1\":(\\d+)")), std::regex_search(text, two, std::regex("\"p2\":(\\d+)"));
      if (std::regex_search(text, result, std::regex("\"result\":\"([^\"]*)\""))) {
        Say("@report " + result[1].str() + " " + one[1].str() + "," + two[1].str());
      }
    }
    inner_->Send(text);
  }
  bool SendBinary(std::vector<uint8_t>&& bytes) override { return inner_->SendBinary(std::move(bytes)); }
  void Close() override { inner_->Close(); }

 private:
  std::unique_ptr<online::LobbyChannel> inner_;
};

const char* g_guest = online::kGuestBase013;

online::ServiceConfig MakeConfig() {
  online::ServiceConfig config;
  config.url = g_options.lobby;
  config.guest = g_guest;
  config.build = netplay::kNetplayBuild;
  config.version = "0.4.0";
#if defined(_WIN32)
  config.platform = "Windows";
#else
  config.platform = "Linux";
#endif
  config.upnp = false;
  config.synchronous_probes = true;
  config.game_socket = &GameSocket();
  config.host_port = config.join_port = GameSocket().bound_port();
  config.resolve_stun = [](const std::string&) { return std::vector<netplay::Endpoint>{g_options.stun}; };
  config.identity = [] {
    online::Identity identity;
    identity.token = g_options.token;
    identity.player_id = online::DerivePlayerId(identity.token);
    return identity;
  };
  if (g_options.secrets.Any()) config.secret = [] { return online::SecretCapabilities{{true, true, true}, g_options.secrets}; };
  config.log = [](const std::string& line) { Say("  " + line); };
  config.open_channel = [](const std::string& url) { return std::make_unique<Link>(url); };
  return config;
}

}  // namespace

online::OnlineService& Online() {
  static online::OnlineService service(MakeConfig());
  return service;
}
void PumpOnlineService() {
  Online().Apply({true, g_options.name});
  Online().Update(Seconds());
}
void LockOnlineSecrets(online::SecretSet secrets) {
  g_locked_secrets = secrets;
  g_secrets_locked = true;
  Say("@secrets " + std::to_string(secrets.Bits()));
}
void UnlockOnlineSecrets() { g_secrets_locked = false; }
#ifndef SSF2T_LIVE_MATCH
int32_t MatchInputUser() { return 0; }
int32_t MatchFightUser(int32_t) { return 0; }
void EndMatchInput(const char* reason) { Say(std::string("@ended ") + reason); }
#endif

}  // namespace ssf2t

namespace ssf2t::character {

SecretCells SecretCellsFor(uint8_t) {
  SecretCellInputs in;
  in.online_select = true;
  in.violent_ken_gameplay = ViolentKenGameplayReady();
  in.negotiated = g_secrets_locked ? g_locked_secrets : Online().SecretEffective();
  return ResolveSecretCells(in);
}
bool UltraFightersEnabled() { return g_options.secrets.evil_ryu || g_options.secrets.violent_ken; }
bool MarkRagingDemonVoice(int) { return false; }
bool MarkViolentMoveVoice(int, ViolentMoveVoice) { return false; }
VersusCpuOpponent& GlobalVersusCpu() {
  static VersusCpuOpponent opponent;
  return opponent;
}

}  // namespace ssf2t::character

namespace ssf2t::test {
int LocalPlayer() { return g_me; }  // for tables_differ
}  // namespace ssf2t::test

#define SCENE_HOOK(name)       \
  REX_EXTERN(__imp__##name);   \
  REX_HOOK_RAW(name) { RunScene(ctx, base, __imp__##name); }
#define NOT_IN_THE_SELECT(name) \
  REX_EXTERN(__imp__##name);    \
  REX_HOOK_RAW(name) { if (!InTheSelect()) __imp__##name(ctx, base); }

#ifdef SSF2T_LIVE_MATCH
#define SOUND_QUEUE(name)     \
  REX_EXTERN(__imp__##name);  \
  REX_HOOK_RAW(name) { if (g_arena_runs) DrainSounds(base); else __imp__##name(ctx, base); }
#define HEAP_OF_THE_FIGHT(allocate, give_back)                                                          \
  REX_EXTERN(__imp__##allocate);                                                                        \
  REX_EXTERN(__imp__##give_back);                                                                       \
  REX_HOOK_RAW(allocate) { if (g_arena_runs) Allocate(ctx); else __imp__##allocate(ctx, base); }        \
  REX_HOOK_RAW(give_back) { if (!OfTheFight(ctx.r3.u32)) __imp__##give_back(ctx, base); }
// In the frame pump of a fight, whose frames are not drawn, the game then runs its tasks (results_lobby.h).
#define NET_ACTIVE_IN_A_PUMP(name, original) \
  REX_EXTERN(original);                      \
  REX_EXTERN(name) {                         \
    original(ctx, base);                     \
    if (g_fight_runs && np::InFramePump()) ctx.r3.u64 = 1; \
  }

namespace {
bool OfTheFight(uint32_t address) { return g_heap.end != 0 && address >= g_heap.end - kHeapBytes && address < g_heap.end; }
}  // namespace

HEAP_OF_THE_FIGHT(base013_sub_8242DC08, base013_sub_8242D3B0)
HEAP_OF_THE_FIGHT(tu023_sub_8242E368, tu023_sub_8242DB10)
NET_ACTIVE_IN_A_PUMP(ssf2t_live_net_active_base013, __imp__base013_sub_8241CC08)
NET_ACTIVE_IN_A_PUMP(ssf2t_live_net_active_tu023, __imp__tu023_sub_8241D2E0)
#else
#define SOUND_QUEUE(name) \
  REX_HOOK_RAW(name) { DrainSounds(base); }
#endif

SCENE_HOOK(base013_sub_8223DD58)
#ifndef SSF2T_LIVE_MATCH
LEFT_OUT(base013_sub_823E9760)  // achievements
LEFT_OUT(tu023_sub_823E9E98)
#endif
LEFT_OUT(base013_sub_8225D608)  // the drawing at the end of a frame
#ifndef SSF2T_LIVE_MATCH  // the end of the match waits for the fade
LEFT_OUT(base013_sub_821D1BF8)
#endif
LEFT_OUT(base013_sub_821DB230)
NOT_IN_THE_SELECT(base013_sub_821837B0)  // its background
NOT_IN_THE_SELECT(base013_sub_82176668)
NOT_IN_THE_SELECT(base013_sub_8237C358)  // the queue of drawn objects
SOUND_QUEUE(base013_sub_823773B8)
LEFT_OUT(base013_sub_823D48B0)  // the voices of the music
LEFT_OUT(base013_sub_823D4DB0)
LEFT_OUT(base013_sub_823D4F70)
LEFT_OUT(base013_sub_823D4E00)
LEFT_OUT(base013_sub_823D4E78)
LEFT_OUT(base013_sub_823D5930)
LEFT_OUT(base013_sub_823D4ED0)

SCENE_HOOK(tu023_sub_8223DE80)
LEFT_OUT(tu023_sub_8225D700)
#ifndef SSF2T_LIVE_MATCH
LEFT_OUT(tu023_sub_821D1D18)
#endif
LEFT_OUT(tu023_sub_821DB8A0)
NOT_IN_THE_SELECT(tu023_sub_821837D0)
NOT_IN_THE_SELECT(tu023_sub_82176688)
NOT_IN_THE_SELECT(tu023_sub_8237C428)
SOUND_QUEUE(tu023_sub_82377488)
LEFT_OUT(tu023_sub_823D4F80)
LEFT_OUT(tu023_sub_823D5478)
LEFT_OUT(tu023_sub_823D5638)
LEFT_OUT(tu023_sub_823D54C8)
LEFT_OUT(tu023_sub_823D5540)
LEFT_OUT(tu023_sub_823D5FF0)
LEFT_OUT(tu023_sub_823D5598)

REX_EXTERN(base013_sub_8223DF78);
REX_EXTERN(base013_sub_82246D38);
REX_EXTERN(base013_sub_8241DEC8);
REX_EXTERN(base013_sub_82376E28);
REX_EXTERN(tu023_sub_8223E0A8);
REX_EXTERN(tu023_sub_82246D80);
REX_EXTERN(tu023_sub_8241E618);
REX_EXTERN(tu023_sub_82376EF8);
REX_EXTERN(base013_sub_823C33C8);
REX_EXTERN(tu023_sub_823C3970);
REX_EXTERN(base013_sub_8224ACF8);
REX_EXTERN(tu023_sub_8224AD40);

namespace {

const Image kBase013 = MakeImage<np::Base013Netplay>(kFightBase013, base013_sub_8223DF78, base013_sub_82246D38, base013_sub_8241DEC8,
                                                     base013_sub_82376E28, online::kGuestBase013);
const Image kTitleUpdate023 = MakeImage<np::TitleUpdate023Netplay>(kFightTitleUpdate023, tu023_sub_8223E0A8, tu023_sub_82246D80,
                                                                   tu023_sub_8241E618, tu023_sub_82376EF8, online::kGuestTu023);
const Image* g_image = nullptr;

// What the game keeps of a match, outside the memory a rollback restores.
struct MatchRecord {
  PPCFunc *end, *count;
  uint32_t winner, characters[2], sides, side_bytes;
};
const MatchRecord kRecordBase013{base013_sub_8224ACF8, base013_sub_823C33C8, 0x83C133F4, {0x83C133F0, 0x83C133EC}, 0x83C235D0, 608};
const MatchRecord kRecordTitleUpdate023{tu023_sub_8224AD40, tu023_sub_823C3970, 0x83C13474, {0x83C13470, 0x83C1346C}, 0x83C23690, 616};
constexpr uint32_t kMatchesWon = 8, kMatchesLost = 12;

// The commands of the driver, read on a thread of their own. The end of stdin is "quit".
class Commands {
 public:
  void Start() {
    reader_ = std::thread([this] {
      for (std::string line; std::getline(std::cin, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        Put(line);
        if (line == "quit") return;
      }
      Put("quit");
    });
  }
  void Join() {
    if (reader_.joinable()) reader_.join();
  }
  std::optional<std::string> Take() {
    const std::lock_guard lock(mutex_);
    if (lines_.empty()) return std::nullopt;
    std::string line = std::move(lines_.front());
    lines_.pop_front();
    return line;
  }

 private:
  void Put(std::string line) {
    const std::lock_guard lock(mutex_);
    lines_.push_back(std::move(line));
  }
  std::mutex mutex_;
  std::deque<std::string> lines_;
  std::thread reader_;
};
Commands g_commands;

class FightPlayer {
 public:
  FightPlayer(PPCContext& ctx, uint8_t* base) : arena_{g_image->fight, ctx, base} {}

  bool Start() {
    SetCrashScene("the game's boot");
    if (!arena_.Boot()) return false;
    const uint32_t before = arena_.Word(arena_.fight.game_state);
    if (kWithMenus) arena_.Word(arena_.fight.game_state, arena_.block);
    arena_.LoadFighters();
    if (kWithMenus) arena_.Word(arena_.fight.game_state, before);
    if (arena_.Word(arena_.fight.boot_buffer) == 1) {  // no buffer yet since the game's boot
      arena_.Word(arena_.fight.boot_buffer, g_heap.next);
      g_heap.next += np::kArenaSaveSize;
    }
    ui_ = g_heap.next;
    g_heap.next += kUiBytes;
    if (kWithMenus) StartTasks(arena_);
    else arena_.Call(g_image->start_queue);
    KeepBackground();
    fresh_block_.assign(arena_.At(arena_.block), arena_.At(arena_.block) + np::kArenaSaveSize);
    heap_start_ = g_heap.next;
    return true;
  }

  void KeepBackground() {
    boot_ui_ = arena_.Word(arena_.Variable(kUi));
    boot_background_ = arena_.Word(ssf2t::kHdBackground);
  }

  void SayReady() const {
    char ready[96];
    std::snprintf(ready, sizeof ready, " heap=%08X block=%08X port=%u", heap_start_, arena_.block, unsigned(ssf2t::GameSocket().bound_port()));
    Say("@ready id=" + online::DerivePlayerId(g_options.token) + ready);
  }

  // ---- For the menus ----

  void Turn() {
    ssf2t::PumpNetplayNetwork(arena_.base);
    Obey();
    Tell();
  }
  std::optional<LiveOrder> TakeOrder() {
    if (orders_.empty()) return std::nullopt;
    LiveOrder order = std::move(orders_.front());
    orders_.pop_front();
    return order;
  }
  LiveFight FightFor(const LiveOrder& order) {
    LiveFight fight;
    const Plan* plan = FindPlan(order.what);
    if (!plan) return fight;
    classic_ = order.style == "classic";
    KeepBackground();
    g_arena_runs = g_fight = g_fight_runs = true;
    fight.reason = Fight(*plan);
    g_arena_runs = g_fight = g_fight_runs = false;
    const size_t certain = records_.size() - std::min<size_t>(records_.size(), 10);  // the game clears its fighters at the end
    for (size_t i = 0; i < certain; ++i) {
      for (int side = 0; side < 2; ++side) fight.rounds[side] = std::max<int>(fight.rounds[side], records_[i].wins[side]);
    }
    return fight;
  }
  void Wait() { WaitForFrame(); }

  void Run() {
    SayReady();
    while (!quit_) {
      ssf2t::PumpNetplayNetwork(arena_.base);
      Obey();
      Tell();
      if (const Plan* plan = std::exchange(next_, nullptr)) Fight(*plan);
      Wait();
    }
    ssf2t::Online().LeaveMatch();
    for (int i = 0; i < 10; ++i) ssf2t::PumpNetplayNetwork(arena_.base), Wait();
    ssf2t::Online().Apply({false, g_options.name});
    for (int i = 0; i < 10; ++i) ssf2t::Online().Update(ssf2t::Seconds()), Wait();
  }

  bool InTheSelect() const { return playing_ && progress_.scene == Scene::kSelect; }

  void Frame(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
    if (!playing_) return original(ctx, base);
    if (!np::InRollbackFrame()) return;
    const bool replay = np::SuppressEffects();
    const uint32_t frame = progress_.frame;
    if (frame >= kMaxFrames) return;
    if (records_.size() <= frame) records_.resize(frame + 1);
    FrameRecord& record = records_[frame];
    for (uint32_t side = 0; side < 2; ++side) {
      record.words[side] = uint16_t(arena_.Word(g_image->input_table + side * np::kInputEntryStride + np::kInputCurrentOffset));
      record.pads[side] = arena_.Half(arena_.block + kPadWord[side]);
    }
    record.scene = progress_.scene;
    record.beat = progress_.beat;
    switch (progress_.scene) {
      case Scene::kSelect: Select(); break;
      case Scene::kRoundStart: StartRound(ctx, base, original); break;
      case Scene::kRound: PlayRound(ctx, base, original); break;
      case Scene::kOver: AfterTheFight(ctx, base, original); break;
    }
    ++progress_.frame;
    Look(record);
    if (DEFECT(predicted_result_kept) && (recorded_ || kWithMenus) && !replay && record.winner != 0 && !std::exchange(kept_, true)) {
      CountTheMatch(record.winner - 1u);
    }
    if (replay) {
      ++record.replays;
    } else {
      record.first_winner = record.winner;
      ++forward_;
    }
  }

  void Save(uint8_t* out) {
    progress_.heap_next = g_heap.next;
    std::memcpy(out, &progress_, sizeof progress_);
  }
  void Load(const uint8_t* in) {
    std::memcpy(&progress_, in, sizeof progress_);
    g_heap.next = progress_.heap_next;
  }

 private:
  const Beat& CurrentBeat() const { return plan_->rounds[progress_.round][progress_.beat]; }
  uint32_t Wins(int side) const { return arena_.Fighter(side) + np::kRoundWinsOffset; }

  // ---- The game, one simulated frame at a time ------------------------------------------------------------------

  // What the game's own way into Character Select leaves. The fight before it is still in the rest of the memory.
  void EnterSelect() {
    std::memset(arena_.At(arena_.block), 0, kSelectBytes);
    std::memset(arena_.At(ui_), 0, kUiBytes);
    arena_.Word(ui_ + 136, ui_ + 0x400);
    arena_.Word(arena_.fight.game_state, arena_.block);
    if (kWithMenus) EmptyTaskRequests(arena_);
    ShowSelect();
    arena_.Byte(arena_.fight.mode, kOnline);
    arena_.Byte(arena_.fight.style, classic_ ? kClassic : kRemix);
    arena_.Byte(arena_.Variable(kGridLayout), 1);
    arena_.Byte(arena_.block + kJoinedSides, 3);
    for (int side = 0; side < 2; ++side) {
      arena_.Byte(arena_.Fighter(side) + kSide, uint8_t(side));
      arena_.Byte(arena_.Fighter(side) + kSelecting, 1);
      arena_.Byte(arena_.Variable(kLive) + uint32_t(side), 0);
      arena_.Byte(arena_.Variable(kAkumaMark) + uint32_t(side), 0);
      for (const auto& table : g_image->buttons) {
        for (uint8_t i = 0; i < np::kButtonConfigBytes; ++i) arena_.Byte(table[side] + i, i);
      }
    }
    arena_.Call(g_image->select_enter);
  }
  // Neither word is in what the rollback restores.
  void ShowSelect() const {
    arena_.Word(arena_.Variable(kUi), ui_);
    arena_.Word(ssf2t::kHdBackground, ssf2t::kCharacterSelectBackground);
  }

  void Select() {
    ShowSelect();
    const uint32_t active = arena_.Variable(kActiveFighter);
    for (int side = 0; side < 2; ++side) {
      const uint32_t player = arena_.Fighter(side);
      const uint16_t pad = arena_.Half(arena_.block + kPadWord[side]);
      arena_.Word(active + 8, player);
      arena_.Word(active + 12, arena_.Fighter(1 - side));
      arena_.Half(player + kPad, pad);
      arena_.Half(player + kLastPad, std::exchange(progress_.last_pad[side], pad));
      arena_.Call(g_image->select_tick);
    }
    ++progress_.since;
    const bool locked = arena_.Byte(arena_.Fighter(0) + kLocked) != 0 && arena_.Byte(arena_.Fighter(1) + kLocked) != 0;
    progress_.settled = locked ? uint16_t(progress_.settled + 1) : uint16_t(0);
    if (progress_.settled >= kLockTicks) EnterFight();
  }

  void EnterFight() {
    const uint8_t chosen[2] = {arena_.Byte(arena_.Fighter(0) + kCharacter), arena_.Byte(arena_.Fighter(1) + kCharacter)};
    std::memcpy(chosen_, chosen, sizeof chosen_);  // the game clears its fighters when the match is over
    std::memcpy(arena_.At(arena_.block), fresh_block_.data(), fresh_block_.size());
    if (kWithMenus) EmptyTaskRequests(arena_);
    arena_.Word(arena_.Variable(kUi), boot_ui_);
    arena_.Word(ssf2t::kHdBackground, boot_background_);
    arena_.Byte(arena_.block + kSidesInPlay, 3);
    arena_.Byte(arena_.block + kDifficulty, 3);
    for (int side = 0; side < 2; ++side) {
      const uint32_t fighter = arena_.Fighter(side);
      arena_.Byte(fighter + kSide, uint8_t(side));
      arena_.Byte(fighter + kCharacter, chosen[side]);
      arena_.Byte(fighter + kHumanFlag, 1);
      arena_.Byte(fighter + kJoined, 1);
      arena_.Half(fighter + kOpponent, uint16_t(kFighterBlock[1 - side]));
      arena_.Byte(fighter + kHidden, plan_->fighters[side] == kAkumaCell);
      if (plan_->fighters[side] == kAkumaCell) arena_.Byte(fighter + kCharacter, FightArena::Seat(kAkuma));
    }
    if (g_options.secrets.Any()) arena_.LoadFighters();
    arena_.Call(arena_.fight.enter_fight);
    for (int side = 0; kWithMenus && side < 2; ++side) {
      arena_.Word(Book().characters[side], uint32_t(plan_->fighters[side] == kAkumaCell ? character::kAkumaGuestCharacter : chosen_[side]));
    }
    for (int side = 0; side < 2; ++side) {
      if (plan_->fighters[side] == kAkumaCell) arena_.SeatAkuma(side);
    }
    arena_.Half(arena_.block + kSubPhase, 4);
    arena_.Half(arena_.block + work::kRound, 0);
    for (int side = 0; side < 2; ++side) arena_.Byte(Wins(side), 0);
    Enter(Scene::kRoundStart);
  }

  void Enter(Scene scene) {
    progress_.scene = scene;
    progress_.since = progress_.settled = 0;
    progress_.beat = progress_.attempt = 0;
  }

  bool Left() const { return arena_.Word(g_image->state_function) != g_image->fight_loop; }

  // With the menus the game goes on to the winner and leaves the fight, as frames of the rollback.
  void AfterTheFight(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
    ++progress_.since;
    if (!kWithMenus || Left()) return;
    g_fight_ends = true;
    original(ctx, base);
    g_fight_ends = false;
  }

  // The first frame of the first round is the game's own fight init; the round starts on the next one.
  void StartRound(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
    const bool fight_init = progress_.round == 0 && progress_.since == 0;
    if (progress_.since == (progress_.round == 0 ? 1 : 0)) {
      arena_.Half(arena_.block + kSubPhase, 4);
      for (const uint32_t flag : {kRoundOver, work::kRoundWinner, kDrawKind, kTimeOver}) arena_.Byte(arena_.block + flag, 0);
      arena_.Call(arena_.fight.seed, {1, 0, 0});
      arena_.Half(arena_.block + kFightPhase, 6);
      arena_.Half(arena_.block + kFightStep, 0);
    }
    if (Phase() == kRoundIntro && arena_.Half(arena_.block + kFightStep) == kWaitsForTheEntrance) {
      arena_.Byte(arena_.block + kEntrance, 0);
    }
    Step(ctx, base, original);
    ++progress_.since;
    if (fight_init || Phase() < kFighting) return;
    arena_.Half(arena_.block + work::kRound, uint16_t(progress_.round));
    arena_.Half(arena_.block + np::kWinsToBeatOffset, uint16_t(plan_->to_beat));
    // A draw in the last round ends the match, so no round the plan still has to play may count as the last.
    arena_.Half(arena_.block + work::kLastRound, uint16_t(std::max<size_t>(plan_->to_beat * 2 + 1, plan_->rounds.size())));
    for (int side = 0; side < 2; ++side) arena_.Byte(arena_.Fighter(side) + kSettled, 0);
    Enter(Scene::kRound);
  }

  void PlayRound(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
    constexpr uint16_t kFalls = 90;  // frames until a fall or a pose is cut short
    const bool won = arena_.Byte(arena_.block + work::kRoundWinner) != 0;
    if (!won && progress_.since == 0) StartBeat();
    if (won && Phase() == kFighting && progress_.settled >= kFalls) {
      for (int side = 0; side < 2; ++side) arena_.Byte(arena_.Fighter(side) + kSettled, 1);
    }
    Step(ctx, base, original);
    if (arena_.Byte(arena_.block + work::kRoundWinner) != 0) ++progress_.settled;
    else if (++progress_.since >= CurrentBeat().frames) NextBeat();
    const uint16_t screen = arena_.Half(arena_.block + kSubPhase);
    if (screen == kMatchOverScreen || Phase() == kMatchOverPhase) {
      Enter(Scene::kOver);
    } else if (screen == work::kFightScreen && Phase() == kNextRoundPhase) {
      if (progress_.round + 1u >= plan_->rounds.size()) return Enter(Scene::kOver);
      ++progress_.round;
      Enter(Scene::kRoundStart);
    }
  }

  void StartBeat() {
    const Beat& beat = CurrentBeat();
    if (DEFECT(natural_fight_helped) && plan_->natural && progress_.attempt == 3) {
      for (int side = 0; side < 2; ++side) arena_.Half(arena_.Fighter(side) + kHealth, uint16_t(kFullHealth));
    }
    if (plan_->natural) return;
    if (beat.out_of_time) arena_.Byte(arena_.block + kClock, 0), arena_.Byte(arena_.block + kClockTicks, 1);
    if (beat.full_meter) arena_.Byte(arena_.Fighter(0) + kMeter, 0x30), arena_.Byte(arena_.Fighter(1) + kMeter, 0x30);
    arena_.Half(arena_.Fighter(0) + kX, uint16_t(640 - beat.gap / 2));
    arena_.Half(arena_.Fighter(1) + kX, uint16_t(640 + beat.gap / 2));
    for (int side = 0; side < 2; ++side) arena_.Half(arena_.Fighter(side) + kHealth, uint16_t(beat.health[side]));
  }
  void NextBeat() {
    progress_.since = 0;
    if (plan_->natural) {
      ++progress_.attempt;
      progress_.beat = uint8_t(progress_.attempt % plan_->rounds[progress_.round].size());
      return;
    }
    if (progress_.beat + 1u < plan_->rounds[progress_.round].size()) ++progress_.beat;
    else if (progress_.attempt < kMaxAttempts) ++progress_.attempt;
  }

  void Step(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
    arena_.Byte(arena_.block + kFastMusic, 0);
    original(ctx, base);
  }
  uint16_t Phase() const { return arena_.Half(arena_.block + kFightPhase); }

  // The bytes the game's own rollback checksum covers, and what the port adds to every saved frame.
  void Look(FrameRecord& record) const {
    uint64_t hash = Hash(arena_.At(arena_.block), 1638, 0xCBF29CE484222325ull);
    hash = Hash(arena_.At(arena_.block + 1792), 3328 - 1792, hash);
    hash = Hash(arena_.At(g_image->rng), np::kRngStateBytes, hash);
    hash = Hash(arena_.At(g_image->side_order), np::kSideOrderBytes, hash);
    std::vector<uint8_t> port(g_port_state.bytes);
    g_port_state.save(port.data());
    record.state = Hash(port.data(), port.size(), hash);
    for (int side = 0; side < 2; ++side) {
      record.x[side] = int16_t(arena_.Half(arena_.Fighter(side) + kX));
      record.health[side] = int16_t(arena_.Half(arena_.Fighter(side) + kHealth));
      record.wins[side] = arena_.Byte(Wins(side));
      record.y[side] = int16_t(arena_.Half(arena_.Fighter(side) + kY));
      record.picture[side] = arena_.Word(arena_.Fighter(side) + kAnimation);
      record.boxes[side] = arena_.Word(arena_.Fighter(side) + kBoxes);
      record.walk[side] = arena_.Word(arena_.Fighter(side) + kWalkRow);
      record.meter[side] = arena_.Byte(arena_.Fighter(side) + kMeter);
      record.move[side] = uint8_t(character::GlobalHostMoves().For(side).kind);
      record.who[side] = Who(side, arena_.Byte(arena_.Fighter(side) + kCharacter), arena_.Byte(arena_.Fighter(side) + kHidden) != 0);
    }
    record.time_over = arena_.Byte(arena_.block + kTimeOver);
    record.rng = Hash(arena_.At(g_image->rng), np::kRngStateBytes, 0xCBF29CE484222325ull);
    record.phase = Phase();
    record.round = progress_.round;
    record.winner = arena_.Byte(arena_.block + work::kRoundWinner);
  }

  static uint8_t Who(int side, uint8_t fighter, bool hidden) {
    const character::FighterIdentity asked = character::RequestedIdentity(side);
    if (hidden) return kAkuma;
    if (character::ReportsEvilRyu(fighter, asked, UltraFightersOn())) return kEvilRyu;
    return character::ReportsViolentKen(fighter, asked, UltraFightersOn()) ? kViolentKen : fighter;
  }
  static bool UltraFightersOn() { return character::UltraFightersEnabled(); }

  // ---- The player -----------------------------------------------------------------------------------------------

  uint16_t LocalPad(int side) const {
    switch (progress_.scene) {
      case Scene::kSelect: return SelectPad(side);
      case Scene::kRound: return InPadTable(RoundPad(side));
      default: return 0;
    }
  }

  // The pads' table, which is also the netplay word, holds the kicks one bit below the fight's word.
  static constexpr uint16_t InPadTable(uint16_t pad) { return uint16_t((pad & ~kKickButtons) | (pad & kKickButtons) >> 1); }

  // Once around the first cell and back, then to the fighter of the plan, one press at a time.
  uint16_t SelectPad(int side) const {
    constexpr int kFirstPress = 10, kBetween = 6;
    if (arena_.Byte(arena_.Fighter(side) + kLocked) != 0) return 0;
    if (progress_.since < kFirstPress || (progress_.since - kFirstPress) % kBetween != 0) return 0;
    const int press = (progress_.since - kFirstPress) / kBetween;
    if (press < 2) return (press == 0) == (side == 0) ? kRight : kLeft;
    return TowardsFighter(CellOf(side), plan_->fighters[side]);
  }
  uint8_t CellOf(int side) const {
    if (character::GlobalUltraNavigation().OnEvilRyu(side)) return kEvilCell;
    if (character::GlobalUltraNavigation().OnViolentKen(side)) return kViolentCell;
    return arena_.Byte(arena_.Variable(kLive) + uint32_t(side));
  }
  static uint16_t TowardsFighter(uint8_t on, uint8_t wanted) {
    constexpr int kColumns = 7;
    constexpr uint8_t kGrid[] = {16, 0, 1, 32, 2, 3, 17, 10, 4, 5, 18, 6, 7, 9, 11, 13, 14, 19, 15, 12, 8};
    if (on == wanted) return kLightPunch;
    const auto place = [&](uint8_t id) { return int(std::ranges::find(kGrid, id) - std::begin(kGrid)); };
    const int from = place(on), to = place(wanted);
    if (from / kColumns != to / kColumns) return from / kColumns < to / kColumns ? kDown : kUp;
    return from % kColumns < to % kColumns ? kRight : kLeft;
  }

  uint16_t RoundPad(int side) const {
    if (arena_.Byte(arena_.block + work::kRoundWinner) != 0) return 0;
    const Beat& beat = CurrentBeat();
    if (plan_->natural || plan_->turns) {
      const auto x = [&](int fighter) { return int16_t(arena_.Half(arena_.Fighter(fighter) + kX)); };
      const uint16_t pad = PadOf(beat.pads[side], progress_.since);
      return x(side) > x(1 - side) ? MirroredPad(pad) : pad;
    }
    if (!beat.pads[side].empty()) return PadOf(beat.pads[side], progress_.since);
    const Input late[] = {{0, kFirstLateGuard + progress_.attempt}, {uint16_t(kDown | kRight), 30}};
    return PadOf(late, progress_.since);
  }

  // The late guard waits until the first player has run every frame he may guess, so he sees a knockout that never was.
  bool HoldsTheGuard(int me) const {
#ifdef SSF2T_LIVE_MATCH
    if (me != 1 || progress_.scene != Scene::kRound || !CurrentBeat().pads[1].empty()) return false;
    return progress_.since == kFirstLateGuard + progress_.attempt && arena_.Byte(arena_.block + work::kRoundWinner) == 0 &&
           OtherPlayerCanGuessOn(g_image == &kTitleUpdate023);
#else
    return (void)me, false;
#endif
  }

  static std::string NoFight(const std::string& reason) {
    Say("@over reason=" + reason);
    return reason;
  }

  std::string Fight(const Plan& plan) {
    if (ssf2t::Online().netplay_info().first != online::NetplayLink::kConnected) return NoFight("not_connected");
    const auto assignment = ssf2t::Online().Assignment();
    if (!assignment) return NoFight("no_match");
    const int me = g_me = assignment->host ? 0 : 1;
    SetCrashScene("a fight, plan " + std::string(plan.name));
    plan_ = &plan;
    progress_ = {};
    records_.clear(), accepted_.clear();
    forward_ = 0;
    std::memset(chosen_, 0xFF, sizeof chosen_);
    if (recorded_) ForgetTheRecord();
    if (std::ranges::contains(plan.fighters, kAkumaCell)) LoadAkuma(plan);
    EnterSelect();
    if (kWithMenus && !TasksReady(arena_)) return NoFight("no_tasks");
    if (std::exchange(differs_, false)) arena_.Byte(g_image->buttons[0][0], 1), arena_.Byte(g_image->buttons[1][0], 1);
    // What another last fight left with the joiner: he takes the host's state before the first frame.
    if (fights_++ > 0 && me == 1) arena_.Half(arena_.Fighter(0) + kHealth, 77);
    playing_ = true;
    arena_.Word(g_image->state_function, g_image->fight_loop);
    arena_.Call(g_image->net_sync);
    const std::string reason = PlayUntilOver(me);
    arena_.Word(g_image->state_function, 0);
    playing_ = false;
    Press(0);
    if (recorded_ && reason == "over") TellTheRecord();
    if (reason != "quit") {
      for (int i = 0; i < 40; ++i) ssf2t::PumpNetplayNetwork(arena_.base), Wait();
    }
    if (std::ranges::contains(plan.fighters, kAkumaCell)) TellAkumaData();
    Report(reason);
    return reason;
  }

  // ---- The record of the match: the game counts it when the fight is left, after its last frame ----

  const MatchRecord& Book() const { return g_image == &kTitleUpdate023 ? kRecordTitleUpdate023 : kRecordBase013; }
  uint32_t SideOf(int side) const { return Book().sides + uint32_t(side) * Book().side_bytes; }
  void ForgetTheRecord() {
    kept_ = false;
    for (int side = 0; side < 2; ++side) {
      arena_.Word(SideOf(side) + kMatchesWon, 0), arena_.Word(SideOf(side) + kMatchesLost, 0);
      for (int host = 0; host < character::kResultsHostRows; ++host) character::GlobalHostResults(host).Reset(side);
    }
  }
  void CountTheMatch(uint32_t winner) {
    arena_.Word(Book().winner, winner);
    for (int side = 0; side < 2; ++side) arena_.Word(Book().characters[side], chosen_[side]);
    arena_.Call(Book().count);
  }
  void TellTheRecord() {
    arena_.Call(Book().end);  // names the winner from what the last frames of the fight left
    const uint32_t winner = arena_.Word(Book().winner);
    CountTheMatch(winner);
    std::string text = "@record " + std::to_string(int32_t(winner));
    for (int side = 0; side < 2; ++side) {
      int extra = 0;
      for (int host = 0; host < character::kResultsHostRows; ++host) {
        extra += character::GlobalHostResults(host).wins(side) + character::GlobalHostResults(host).losses(side);
      }
      text += " " + std::to_string(arena_.Word(SideOf(side) + kMatchesWon)) + " " +
              std::to_string(arena_.Word(SideOf(side) + kMatchesLost)) + " " + std::to_string(extra);
    }
    Say(text);
  }

  // Where the pictures of his own tables are.
  void TellAkumaData() const {
    const uint32_t data = arena_.Word(classic_ ? kClassicAkumaData : kRemixAkumaData);
    char text[64];
    std::snprintf(text, sizeof text, "@akuma %x %x %x", arena_.Word(data), arena_.Word(data + 4), arena_.Word(data + 12));
    Say(text);
  }

  // Outside the frames a rollback plays again: his files are read once for each style.
  void LoadAkuma(const Plan& plan) {
    arena_.Byte(arena_.fight.mode, kOnline);
    arena_.Byte(arena_.fight.style, classic_ ? kClassic : kRemix);
    for (int side = 0; side < 2; ++side) {
      arena_.Byte(arena_.Fighter(side) + kHumanFlag, 1);
      arena_.Byte(arena_.Fighter(side) + kHidden, plan.fighters[side] == kAkumaCell);
      arena_.Byte(arena_.Fighter(side) + kCharacter, FightArena::Seat(kAkuma));
    }
    arena_.LoadFighters();
  }

  // A fight of this player alone, whose rest stays in the game's and the port's memory when he goes online. Only the
  // stand-in for the game's heap starts again where it was.
  void PlayAlone(const std::string& what) {
    const uint32_t next = g_heap.next;
    const bool training = what == "training";
    std::memcpy(arena_.At(arena_.block), fresh_block_.data(), fresh_block_.size());
    arena_.Word(arena_.fight.game_state, arena_.block);
    arena_.Word(arena_.Variable(kUi), boot_ui_);
    arena_.Word(ssf2t::kHdBackground, boot_background_);
    arena_.Byte(arena_.fight.mode, training ? kTraining : kArcade);
    arena_.Byte(arena_.fight.style, training ? kRemix : kClassic);
    character::SetRequestedIdentity(0, training ? character::FighterIdentity::kViolentKen : character::FighterIdentity::kEvilRyu);
    character::SetRequestedIdentity(1, training ? character::FighterIdentity::kEvilRyu : character::FighterIdentity::kViolentKen);
    arena_.Byte(arena_.block + kSidesInPlay, 3);
    arena_.Byte(arena_.block + kDifficulty, 3);
    for (int side = 0; side < 2; ++side) {
      const uint32_t fighter = arena_.Fighter(side);
      arena_.Byte(fighter + kSide, uint8_t(side));
      arena_.Byte(fighter + kCharacter, FightArena::Seat((side == 0) == training ? kViolentKen : kEvilRyu));
      arena_.Byte(fighter + kHumanFlag, 1);
      arena_.Byte(fighter + kJoined, 1);
      arena_.Half(fighter + kOpponent, uint16_t(kFighterBlock[1 - side]));
      arena_.Byte(fighter + kHidden, 0);
    }
    arena_.LoadFighters();
    arena_.Call(arena_.fight.enter_fight);
    arena_.Half(arena_.block + kSubPhase, 4);
    arena_.Call(arena_.fight.step);
    const bool fought = arena_.StartRound(12345);
    for (int frame = 0; fought && frame < 400; ++frame) {
      const Beat& beat = kSecretRound[size_t(frame / 80)];
      for (int side = 0; side < 2; ++side) {
        const uint16_t pad = PadOf(beat.pads[side], frame % 80);
        arena_.Half(arena_.block + kPadWord[side], side == 1 ? MirroredPad(pad) : pad);
      }
      arena_.Call(arena_.fight.step);
    }
    std::memset(arena_.At(next), 0, g_heap.next - next);
    g_heap.next = next;
    Say(fought ? "@alone " + what : "@failed a fight alone");
  }

  std::string PlayUntilOver(int me) {
    const auto began = Clock::now();
    auto moved = began;
    while (true) {
      Obey();
      if (quit_) return "quit";
      const uint16_t pad = LocalPad(me);
      Press(pad);
      const uint32_t before = forward_;
      ssf2t::PumpNetplayNetwork(arena_.base);
      if (!HoldsTheGuard(me)) StepGame();
      const auto now = Clock::now();
      if (forward_ != before) {
        if (before == 0) Say("@started");
        accepted_.push_back(pad);
        moved = now;
      }
      if (kWithMenus && progress_.scene == Scene::kOver && Left()) return "over";
      const bool over = !kWithMenus && progress_.scene == Scene::kOver;
      if (over && progress_.since >= kFramesPastTheEnd) return "over";
      if (over && now - moved > std::chrono::seconds(1)) return "over";
      if (progress_.attempt >= (plan_->natural ? kMaxNaturalAttempts : kMaxAttempts)) return "no_winner";
      if (progress_.scene == Scene::kSelect && progress_.since > 1500) return "no_selection";
      if (progress_.scene == Scene::kRoundStart && progress_.since > 1500) return "no_round";
      if (!ssf2t::Online().Assignment()) return "match_ended";
      if (now - moved > std::chrono::seconds(forward_ == 0 ? 20 : 8)) return forward_ == 0 ? "never_started" : "stalled";
      Wait();
    }
  }
  // A spoiled step has nowhere to save its frame, which the rollback cannot recover from.
  void StepGame() {
    const uint32_t buffer = arena_.Word(arena_.fight.boot_buffer);
    if (std::exchange(spoiled_, false)) arena_.Word(arena_.fight.boot_buffer, 0);
    arena_.Call(arena_.fight.step);
    arena_.Word(arena_.fight.boot_buffer, buffer);
  }
  void Press(uint16_t pad) const {
    const int32_t user = ssf2t::MatchFightUser(int32_t(arena_.Word(g_image->active_user)));
    arena_.Word(np::ControllerWordAddress(g_image->controller_table, uint32_t(user)), pad);
  }

  void Report(const std::string& reason) const {
    std::string text;
    char line[512];
    for (size_t i = 0; i < records_.size(); ++i) {
      const FrameRecord& r = records_[i];
      std::snprintf(line, sizeof line, "@f %zu %x %x %x %x %016llx %d %d %d %d %u %u %u %u %u %u %u %u %u", i, r.words[0], r.words[1],
                    r.pads[0], r.pads[1], static_cast<unsigned long long>(r.state), r.x[0], r.x[1], r.health[0], r.health[1], r.phase,
                    r.round, r.wins[0], r.wins[1], r.winner, r.first_winner, unsigned(r.scene), r.beat, r.replays);
      text += line;
      std::snprintf(line, sizeof line, " %d %d %x %x %x %x %x %x %u %u %u %u %u %u %u %016llx\n", r.y[0], r.y[1], r.picture[0],
                    r.picture[1], r.boxes[0], r.boxes[1], r.walk[0], r.walk[1], r.who[0], r.who[1], r.move[0], r.move[1],
                    r.meter[0], r.meter[1], r.time_over, static_cast<unsigned long long>(r.rng));
      text += line;
    }
    for (size_t i = 0; i < accepted_.size(); ++i) {
      if (i % 200 == 0) text += i == 0 ? "@s" : "\n@s";
      std::snprintf(line, sizeof line, " %x", accepted_[i]);
      text += line;
    }
    const np::MatchTraffic traffic = ssf2t::GameSocket().traffic();
    std::snprintf(line, sizeof line, "\n@traffic %llu %llu %llu %llu %llu\n", static_cast<unsigned long long>(traffic.udp_tx_packets),
                  static_cast<unsigned long long>(traffic.udp_rx_packets), static_cast<unsigned long long>(traffic.relay_tx_packets),
                  static_cast<unsigned long long>(traffic.relay_rx_packets), static_cast<unsigned long long>(traffic.relay_rejected));
    text += line;
    std::snprintf(line, sizeof line, "@over reason=%s frames=%zu fighters=%u,%u", reason.c_str(), records_.size(),
                  chosen_[0], chosen_[1]);
    Say(text + line);
  }

  // ---- The driver -----------------------------------------------------------------------------------------------

  void Obey() {
    while (const auto line = g_commands.Take()) {
      std::istringstream words(*line);
      std::string verb, what, style;
      words >> verb >> what >> style;
      online::OnlineService& service = ssf2t::Online();
      if (verb == "quit") quit_ = true;
      constexpr std::string_view kForTheMenus[] = {"host", "accept", "fight", "leave", "quit"};
      if (kWithMenus && std::ranges::contains(kForTheMenus, verb)) orders_.push_back({verb, what, style});
      else if (verb == "quit") continue;
      else if (verb == "friend") service.AddFriend(what);
      else if (verb == "host") service.HostPlayerMatch({{"rounds", 3}});
      else if (verb == "cancel") service.CancelPlayerMatch();
      else if (verb == "invite") service.SendInvite(what);
      else if (verb == "accept") Accept(service);
      else if (verb == "decline") Decline(service);
      else if (verb == "leave") service.LeaveMatch();
      else if (verb == "load") TellLoad();
      else if (verb == "spoil") spoiled_ = true;
      else if (verb == "differ") differs_ = true;
      else if (verb == "alone") PlayAlone(what);
      else if (verb == "fight") next_ = FindPlan(what), classic_ = style == "classic", recorded_ = style == "record";
      else Say("@unknown " + *line);
    }
  }
  static const Plan* FindPlan(const std::string& name) {
    const auto found = std::ranges::find(Plans(), name, [](const Plan& plan) { return std::string(plan.name); });
    if (found == Plans().end()) Say("@unknown plan " + name);
    return found == Plans().end() ? nullptr : &*found;
  }
  static void Accept(online::OnlineService& service) {
    const auto invites = service.Invites();
    const auto ad = invites.empty() ? std::nullopt : service.AcceptInvite(invites.back().id);
    Say(ad && service.JoinPlayerMatch(ad->session) ? "@accepted" : "@accept_failed");
  }

  static void Decline(online::OnlineService& service) {
    const auto invites = service.Invites();
    if (!invites.empty()) service.DeclineInvite(invites.back().id);
  }
  static void TellLoad() {
    const ProcessLoad load = ThisProcess();
    Say("@load " + std::to_string(load.threads) + " " + std::to_string(load.handles) + " " + std::to_string(load.memory));
  }

  void Tell() {
    online::OnlineService& service = ssf2t::Online();
    const online::Snapshot now = service.snapshot();
    for (const online::Request& request : now.incoming) {
      if (answered_.insert(request.player).second) service.AcceptFriend(request.player);
    }
    const auto changed = [](std::string& last, const std::string& value) { return std::exchange(last, value) != value; };
    if (changed(signed_in_, service.SignedIn() ? now.friend_code : "")) Say("@signed_in " + signed_in_);
    if (changed(friends_, std::to_string(std::ranges::count_if(now.friends, &online::Friend::online)))) Say("@friends " + friends_);
    if (changed(hosting_, now.player_match.session)) Say("@hosting " + hosting_);
    if (changed(invite_, now.invites.empty() ? "" : now.invites.back().ad.session)) Say("@invite " + invite_);
    std::string match;
    if (const auto given = service.Assignment()) {
      match = "generation=" + std::to_string(given->generation) + " host=" + (given->host ? "1" : "0") +
              " transport=" + online::FightTransportOf(*given);
    }
    if (changed(match_, match)) Say("@match " + match_);
    if (changed(in_match_, now.match ? "1" : "0")) Say("@in_match " + in_match_);
    constexpr const char* kLinks[] = {"none", "connecting", "connected", "fighting"};
    if (changed(notice_, now.notice)) Say("@notice " + notice_);
    if (changed(link_, kLinks[size_t(service.netplay_info().first)])) Say("@link " + link_);
  }

  // Faster than the game's own 60 frames a second, and the same on both sides.
  void WaitForFrame() {
    constexpr auto kFrame = std::chrono::microseconds(6000);
    due_ = std::max(due_ + kFrame, Clock::now());
    while (Clock::now() < due_) std::this_thread::yield();
  }

  FightArena arena_;
  uint32_t ui_ = 0, boot_ui_ = 0, boot_background_ = 0, heap_start_ = 0;
  std::vector<uint8_t> fresh_block_;

  const Plan* plan_ = nullptr;
  const Plan* next_ = nullptr;
  Progress progress_;
  std::deque<LiveOrder> orders_;
  bool playing_ = false;
  bool quit_ = false;
  bool spoiled_ = false;
  bool differs_ = false;  // this player's buttons are not what the other one is told
  bool classic_ = false;
  bool recorded_ = false;  // the match also goes to the game's record
  bool kept_ = false;      // a guessed result was counted, for a defect
  int fights_ = 0;
  uint8_t chosen_[2] = {};
  uint32_t forward_ = 0;  // frames run for the first time
  std::vector<FrameRecord> records_;
  std::vector<uint16_t> accepted_;

  Clock::time_point due_{};
  std::set<std::string> answered_;
  std::string signed_in_, friends_, hosting_, invite_, match_, in_match_, link_, notice_;
};

void RunScene(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
  if (g_player) g_player->Frame(ctx, base, original);
  else original(ctx, base);
}
bool InTheSelect() { return g_player && g_player->InTheSelect(); }

void DrainSounds(uint8_t* base) {
  const uint32_t shift = g_image->fight.late_shift;
  ssf2t::GuestStoreBE16(base, kQueueHead + shift, ssf2t::LoadBE16(ssf2t::GuestHost(base, kQueueTail + shift), 0));
}

void SaveWithTheGame() {
  g_port_state = np::g_host_state;
  np::SetHostStateCodec({g_port_state.bytes + uint32_t(sizeof(Progress)),
                         [](uint8_t* out) { g_port_state.save(out), g_player->Save(out + g_port_state.bytes); },
                         [](const uint8_t* in) { g_port_state.load(in), g_player->Load(in + g_port_state.bytes); }});
}

#ifndef SSF2T_LIVE_MATCH
void HarnessEntry(PPCContext& __restrict ctx, uint8_t* base) {
  FightPlayer player(ctx, base);
  if (!player.Start()) return Say("@failed the game's boot");
  g_booted = true;
  g_player = &player;
  SaveWithTheGame();
  player.Run();
  np::SetHostStateCodec(g_port_state);
  g_player = nullptr;
  Say("@done");
}
#endif

std::optional<np::Endpoint> EndpointOf(const std::string& text) {
  const size_t colon = text.rfind(':');
  np::Endpoint endpoint;
  if (colon == std::string::npos || !np::ParseIPv4(text.substr(0, colon), endpoint.address)) return std::nullopt;
  endpoint.port = uint16_t(std::atoi(text.c_str() + colon + 1));
  return endpoint;
}

bool ReadOptions(int argc, char** argv) {
  const std::string image = argc > 1 ? argv[1] : "";
  if (image == "base013") g_image = &kBase013;
  if (image == "tu023") g_image = &kTitleUpdate023;
  for (int i = 2; i < argc; ++i) {
    const std::string_view argument = argv[i];
    const size_t equals = argument.find('=');
    const std::string_view key = argument.substr(0, equals);
    const std::string value(equals == std::string_view::npos ? "" : argument.substr(equals + 1));
    if (key == "--lobby") g_options.lobby = value;
    else if (key == "--name") g_options.name = value;
    else if (key == "--token") g_options.token = value;
    else if (key == "--silent") g_options.silent = uint16_t(std::atoi(value.c_str()));
    else if (key == "--port") g_options.port = uint16_t(std::atoi(value.c_str()));
    else if (key == "--any-interface") g_options.any_interface = true;
    else if (key == "--stun" && EndpointOf(value)) g_options.stun = *EndpointOf(value);
    else if (std::smatch door; key == "--door" && std::regex_match(value, door, std::regex("([^:]+):(\\d+)=([^:]+):(\\d+)"))) {
      g_options.doors.push_back({door[1], door[2], door[3], door[4]});
    } else if (key == "--secrets") {
      g_options.secrets = {value.contains("akuma"), value.contains("evil"), value.contains("violent")};
    } else if (key == "--defect") {
      static std::string name;
      name = value;
      g_defect = name;
    } else {
      return false;
    }
  }
  return g_image && !g_options.lobby.empty() && !g_options.name.empty() && g_options.token.size() == 64;
}

#ifdef SSF2T_LIVE_MATCH
std::unique_ptr<FightPlayer> g_live_player;
bool g_reads_commands = false;

int OpenLive(int argc, char** argv) {
  if (!ReadOptions(argc, argv)) {
    std::printf("tests/fight_match.mjs runs this program; its options are at the top of tests/fight_player.cpp\n");
    return 2;
  }
  ssf2t::g_guest = g_image->guest;
  character::SetViolentKenDirectory(fs::path(SSF2T_SOURCE_DIR) / "assets/characters");
  return ssf2t::GameSocket().Open({g_options.port, 0}, !g_options.any_interface) ? 0 : SetupFailed("a UDP socket");
}

bool BootLive(PPCContext& ctx, uint8_t* base, bool) {
  g_live_player = std::make_unique<FightPlayer>(ctx, base);
  g_arena_runs = true;
  const bool booted = g_live_player->Start();
  g_arena_runs = g_fight = false;
  if (!booted) return false;
  g_player = g_live_player.get();
  SaveWithTheGame();
  return true;
}

void ReadyLive() {
  g_commands.Start();
  g_reads_commands = true;
  g_player->SayReady();
}

// After the title: only the service goes on.
void CloseLive() {
  const auto service = [] { for (int i = 0; i < 20; ++i) ssf2t::Online().Update(ssf2t::Seconds()), std::this_thread::sleep_for(std::chrono::milliseconds(5)); };
  ssf2t::Online().LeaveMatch();
  service();
  ssf2t::Online().Apply({false, g_options.name});
  service();
  if (g_reads_commands) g_commands.Join();
  if (g_port_state.save) np::SetHostStateCodec(g_port_state);
  g_player = nullptr;
}

constexpr FightEngine kLiveEngine{BootLive, nullptr, nullptr, nullptr};
constexpr LiveMatch kLiveMatch{
    .open = OpenLive,
    .name = [] { return g_options.name; },
    .defect = [] { return std::string(g_defect); },
    .ready = ReadyLive,
    .turn = [] { if (g_player) g_player->Turn(); },
    .wait = [] { g_player->Wait(); },
    .take = [] { return g_player->TakeOrder(); },
    .fight = [](const LiveOrder& order) { return g_player->FightFor(order); },
    .say = Say,
    .close = CloseLive,
};
[[maybe_unused]] const bool g_linked = (g_live = &kLiveMatch, g_fight_engine = &kLiveEngine, true);
#endif

}  // namespace

#ifndef SSF2T_LIVE_MATCH
int main(int argc, char** argv) {
  NoCrashDialogs();
  if (!ReadOptions(argc, argv)) {
    std::printf("tests/fight_match.mjs runs this program; its options are at the top of tests/fight_player.cpp\n");
    return 2;
  }
  const fs::path game = fs::path(SSF2T_SOURCE_DIR) / "game/extracted";
  const bool update = g_image == &kTitleUpdate023;
  if (!GameFilesAreHere(game, update)) {
    Say("@no_game_files");
    return 77;
  }
  FailIfStuck(std::chrono::seconds(900));
  SetCrashScene("the start of the runtime");
  KeepCrashScene();
  ssf2t::g_guest = g_image->guest;
  character::SetViolentKenDirectory(fs::path(SSF2T_SOURCE_DIR) / "assets/characters");
  if (!ssf2t::GameSocket().Open({g_options.port, 0}, !g_options.any_interface)) return SetupFailed("a UDP socket");

  const std::string folder = "ssf2t_fight_player_" + g_options.name;
  HeadlessApp app(folder.c_str());
  if (!app.Start() || !rex::ppc::AddRecompiledCode(REX_RECOMPILED_CODE())) return SetupFailed("runtime modules");
  if (!rex::GetSettingsRegistry().Register(ssf2t::Settings())) return SetupFailed("the port's settings");
  // Runs at the same time must not share a copy: each removes its own when it ends.
  const fs::path install = rex::platform::GetExecutableFolder() / "fight-player-tmp" /
                           (g_options.name + "-" + std::to_string(std::random_device{}()));
  if (!MakeInstall(game, install, update)) return SetupFailed("a copy of the game's executable");
  g_commands.Start();
  const bool ran = RunHarness(g_image->fight.guest, HarnessEntry, install);
  std::error_code ignored;
  fs::remove_all(install, ignored);
  if (!ran) {
    std::printf("setup failed: the title did not load\n");
    std::fflush(stdout);
    std::_Exit(1);  // the reader may still wait for a line
  }
  g_commands.Join();
  rex::GetSettingsRegistry().Unregister(ssf2t::Settings());
  if (app.Shutdown() != 0) return SetupFailed("the app did not shut down cleanly");
  if (!g_booted) return 1;
  Say("@bye");
  return 0;
}
#endif
