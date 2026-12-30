// Bug reports SSF2-28576Y, SSF2-3HBC4R, SSF2-EU6TA6 and SSF2-7365LS on a recompiled image: the game's own menu flows,
// natives and pad reading, with the port's hooks and the SDK's input system. The screens, the lobby's sessions and the
// online service are stand-ins in this process. No window, sound or network. Exits 77 without the game files.
// Run: ssf2t_menu_engine_tests base013|tu023 [--defect=<name in kCounterproofs> | --report=SSF2-EU6TA6|SSF2-7365LS|results]
// ssf2t_results_fight_tests is the same program with results_fight.cpp: it also takes --report=fought and the defects fought-*.

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "process_tree.h"

#include <rex/app_info.h>
#include <rex/driver.h>
#include <rex/driver_context.h>
#include <rex/driver_module.h>
#include <rex/driver_registration.h>
#include <rex/hid/input_driver.h>
#include <rex/hid/input_system.h>
#include <rex/input_keys.h>
#include <rex/kernel/object/kernel_thread.h>
#include <rex/kernel/title_paths.h>
#include <rex/kernel/title_runtime.h>
#include <rex/logging/logger.h>
#include <rex/module.h>
#include <rex/platform/file.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/recompiled_code.h>
#include <rex/settings_registry.h>

#include "character/evil_ryu_results.h"
#include "character/fighter_identity.h"
#include "character/ultra_fighters.h"
#include "crash_scene.h"
#include "game_files.h"
#include "game_license.h"
#include "guest_image.h"
#include "live_match.h"
#include "menu_documents.h"
#include "menu_flow.h"
#include "native_checks.h"
#include "online/identity.h"
#include "results_fight.h"
#include "session_log.h"
#include "title_runtime_support.h"
#include "updater/third_party/miniz/miniz.h"

namespace fs = std::filesystem;
namespace character = ssf2t::character;
namespace online = ssf2t::online;
using namespace ssf2t::test;

static constexpr uint32_t AddressIn(std::string_view function) {
  uint32_t address = 0;
  for (const char digit : function.substr(function.size() - 8)) {
    address = address << 4 | uint32_t(digit <= '9' ? digit - '0' : digit - 'A' + 10);
  }
  return address;
}
static void Through(bool update, uint32_t address, PPCFunc* port, PPCFunc* original, PPCContext& ctx, uint8_t* base);

// The port's hooks in their places, each behind a gate that a defect can change.
#pragma push_macro("REX_HOOK_RAW")
#undef REX_HOOK_RAW
#define REX_HOOK_RAW(name)                                                                                     \
  static void Port_##name(PPCContext& __restrict ctx, uint8_t* base);                                          \
  REX_DETAIL_HOOK_DEFINE(name) {                                                                               \
    Through(#name[0] == 't', AddressIn(#name), Port_##name, __imp__##name, ctx, base);                         \
  }                                                                                                            \
  static void Port_##name(PPCContext& __restrict ctx, uint8_t* base)
#include "../src/player_match_hook.cpp"
#include "../src/purchase_guard_hook.cpp"
#pragma pop_macro("REX_HOOK_RAW")

namespace {

enum class Defect {
  kNone,
  kPurchasePopupReturns,
  kPopupReturnsLater,
  kRefusedInviteStays,
  kNewInviteDropped,
  kErrorNotHandled,
  kLegitimateErrorSuppressed,
  kBackIgnored,
  kHeldButtonReopens,
  kRefusalOutlivesReconnection,
  kCancelBlocksRetry,
  kPurchaseFlowsLeft,
  kExitStillSells,
  kMarketplaceAfterSignIn,
  kOnlineErrorSells,
  kLocalMatchStillSells,
  kOfferAfterSignIn,
  kAcceptedStaysClosed,
  kLiveIgnored,
  kReturnsByItself,
  kReturnReasonLost,
  kResultsIgnored,
  kResultTwice,
  kWrongWinner,
  kSecretLost,
  kLobbyNotRestored,
  kSessionKept,
  kRematchKeepsState,
  kNextMatchBlocked,
  kWinnerStays,
  kFadeKept,
};
Defect g_menu_defect = Defect::kNone;
bool Has(Defect defect) { return g_menu_defect == defect; }

// Which install runs, and which menus. The port starts nothing without a license, so the last two show what the menus would
// do if one ever got through, today and as the game ships.
enum class Session { kLicensed, kOtherLayout, kUnlicensed, kShipped };
Session g_session = Session::kLicensed;

int g_frame = 0;
int g_late_popup = 0;  // the frame that raises the postponed purchase popup
bool g_refused = false;
bool g_guest_memory = true;
int g_unsafe_menus = 0;
int g_exits = 0;  // times the game was left for the dashboard
bool g_license_goes = false;  // the license is gone once the next sign-in is allowed
std::atomic<int> g_marketplace{0};
std::atomic<int> g_commands{0};
std::atomic<uint32_t> g_net_start_result{0};
int g_match_starts = 0;  // times the host asked the network to start the match
int g_start_presses = 0;  // times the lobby's own script took A
void (*g_network_ends)(uint8_t* base) = nullptr;  // of a lobby with players in it
constexpr int kLateFrames = 200;

// ---- The files the menus read, from the game's archive ----------------------------------------------------------

class GameArchive {
 public:
  bool Open(const fs::path& file) {
    in_.open(file, std::ios::binary);
    uint32_t header[2]{};
    in_.read(reinterpret_cast<char*>(header), sizeof header);
    if (!in_ || std::memcmp(header, "30GF", 4) != 0 || header[1] > 1u << 20) return false;
    entries_.resize(header[1]);
    in_.seekg(0x800);
    in_.read(reinterpret_cast<char*>(entries_.data()), std::streamsize(entries_.size() * sizeof(Entry)));
    return bool(in_);
  }

  static uint32_t Key(std::string name) {
    std::ranges::replace(name, '\\', '/');
    std::ranges::transform(name, name.begin(), [](unsigned char c) { return char(std::toupper(c)); });
    return uint32_t(mz_crc32(MZ_CRC32_INIT, reinterpret_cast<const uint8_t*>(name.data()), name.size()));
  }

  std::vector<uint8_t> Read(const std::string& name) {
    const auto entry = std::ranges::find(entries_, Key(name), &Entry::key);
    // The leaderboard and help articles are not menus.
    if (entry == entries_.end() || name.find("article") != std::string::npos) return {};
    std::vector<uint8_t> packed(entry->size);
    in_.clear();
    in_.seekg(entry->offset);
    in_.read(reinterpret_cast<char*>(packed.data()), std::streamsize(packed.size()));
    std::vector<uint8_t> file(size_t(32) << 20);
    auto size = mz_ulong(file.size());
    if (!in_ || mz_uncompress(file.data(), &size, packed.data(), mz_ulong(packed.size())) != MZ_OK) return {};
    file.resize(size);
    return file;
  }

 private:
  struct Entry {
    uint32_t key, offset, size, flags;
  };
  std::ifstream in_;
  std::vector<Entry> entries_;
};
GameArchive g_archive;

struct OpenFile {
  std::vector<uint8_t> bytes;
  size_t at = 0;
};
std::unordered_map<uint32_t, OpenFile> g_open_files;

constexpr uint32_t kFileBytes = 28, kFileSize = 8;

void OpenGameFile(PPCContext& ctx, uint8_t* base) {
  const uint32_t file = ctx.r3.u32;
  std::vector<uint8_t> bytes = g_archive.Read(reinterpret_cast<const char*>(GuestHost(base, ctx.r4.u32)));
  uint8_t* record = GuestPtr(base, file);
  std::memset(record, 0, kFileBytes);
  ctx.r3.u64 = bytes.empty() ? 0 : 1;
  if (bytes.empty()) return;
  StoreBE32(record, kFileSize, uint32_t(bytes.size()));
  g_open_files[file] = {std::move(bytes), 0};
}
void ReadGameFile(PPCContext& ctx, uint8_t* base) {
  const auto file = g_open_files.find(ctx.r3.u32);
  size_t size = 0;
  if (file != g_open_files.end()) {
    OpenFile& open = file->second;
    size = std::min<size_t>(ctx.r5.u32, open.bytes.size() - open.at);
    std::memcpy(GuestPtr(base, ctx.r4.u32), open.bytes.data() + open.at, size);
    open.at += size;
  }
  ctx.r3.u64 = size;
}

// ---- The screens: what they are told, without drawing --------------------------------------------------------

const uint32_t kPopUp = GameArchive::Key("PopUp"), kMainMenu = GameArchive::Key("MainMenu"),
               kMainMenuTrial = GameArchive::Key("MainMenuTrial"),
               kTitleScreen = GameArchive::Key("TitleScreen"), kMultiplayerGame = GameArchive::Key("MultiplayerGame"),
               kPlayerMatch = GameArchive::Key("PlayerMatch"), kCreatePlayerMatch = GameArchive::Key("CreatePlayerMatch"),
               kConfirmation = GameArchive::Key("ConfirmationPopup"),
               kSinglePlayerGame = GameArchive::Key("SinglePlayerGame"),
               kArcadeModeSelect = GameArchive::Key("ArcadeModeSelect"),
               kDifficultySelect = GameArchive::Key("DifficultySelect"),
               kTrainingModeSelect = GameArchive::Key("TrainingModeSelect"),
               kVersusModeSelect = GameArchive::Key("VersusModeSelect"),
               kLocalMatchLobby = GameArchive::Key("LocalMatchLobby"), kQuickMatch = GameArchive::Key("QuickMatch"),
               kUpsell = GameArchive::Key("Upsell"), kGameLobby = GameArchive::Key("GameLobby"),
               kInGame = GameArchive::Key("InGame"), kResultsScreen = GameArchive::Key("Results");

std::vector<uint32_t> g_screens;
std::vector<std::pair<int, const char*>> g_animations;  // the frame each one ends at, and the signal it sends
int g_popups = 0;
int g_offers = 0;  // times the screen that lists what the full game adds was shown

const std::map<uint32_t, const char*>& AnimationEnds() {
  static const std::map<uint32_t, const char*> ends = [] {
    std::map<uint32_t, const char*> made;
    for (const auto& [event, signal] : std::initializer_list<std::pair<const char*, const char*>>{
             {"PopUp_intro", "fadein_done"}, {"PopUp_outro", "fadeout_done"},
             {"ConfirmationPopup_intro", "fadein_done"}, {"ConfirmationPopup_outro", "fadeout_done"},
             {"MainMenu_outro", "outro_screen_transition_done"}, {"multitomain_trans", "outro_screen_transition_done"},
             {"upsell_outro", "outro_screen_transition_done"}, {"mainmenu_intro", "screen_transition_done"},
             {"upsell_intro", "screen_transition_done"}, {"multiplayergame_intro", "screen_transition_done"},
             {"multiplayergame_outro", "screen_transition_done"}, {"playermatch_intro", "screen_transition_done"},
             {"playermatch_outro", "screen_transition_done"}, {"CreatePlayerMatch_intro", "screen_transition_done"},
             {"CreatePlayerMatch_outro", "screen_transition_done"}, {"JoiningGame_intro", "screen_transition_done"},
             {"JoiningGame_outro", "screen_transition_done"}, {"SinglePlayerGame_intro", "screen_transition_done"},
             {"SinglePlayerGame_outro", "outro_screen_transition_done"},
             {"ArcadeModeSelect_intro", "screen_transition_done"}, {"DifficultySelect_intro", "screen_transition_done"},
             {"TrainingModeSelect_intro", "screen_transition_done"}, {"VersusModeSelect_intro", "screen_transition_done"},
             {"VersusModeSelect_outro", "screen_transition_done"},
             {"LocalMatchGameLobby_intro", "screen_transition_done"}, {"LegalOut", "LegalOut"},
             {"GameLobby_intro", "screen_transition_done"}, {"GameLobby_outro", "outro_screen_transition_done"},
             {"resultspage1_downoutro", "outro_screen_transition_done"}}) {
      made[GameArchive::Key(event)] = signal;
    }
    return made;
  }();
  return ends;
}
constexpr int kAnimationFrames = 6;

void Answer(PPCContext& ctx, bool value) {
  ctx.r3.u64 = value ? 1 : 0;
  ctx.f1.f64 = 0.0;
}
void PushScreen(PPCContext& ctx) {
  g_screens.push_back(ctx.r3.u32);
  g_popups += ctx.r3.u32 == kPopUp;
  g_offers += ctx.r3.u32 == kUpsell;
  Answer(ctx, false);
}
void PopScreen(PPCContext& ctx) {
  if (!g_screens.empty()) g_screens.pop_back();
  Answer(ctx, true);
}
void PopScreensUntil(PPCContext& ctx) {
  while (!g_screens.empty() && g_screens.back() != ctx.r3.u32) g_screens.pop_back();
  Answer(ctx, false);
}
void ClearScreens(PPCContext& ctx) {
  g_screens.clear();
  Answer(ctx, false);
}
void IsTopScreen(PPCContext& ctx) { Answer(ctx, !g_screens.empty() && g_screens.back() == ctx.r3.u32); }
void IsScreenShown(PPCContext& ctx) { Answer(ctx, std::ranges::find(g_screens, ctx.r3.u32) != g_screens.end()); }
void SendToScreens(PPCContext& ctx) {
  if (const auto end = AnimationEnds().find(ctx.r3.u32); end != AnimationEnds().end()) {
    g_animations.emplace_back(g_frame + kAnimationFrames, end->second);
  }
  Answer(ctx, false);
}

void RunInsteadOfTheGame(PPCContext& ctx, uint8_t* base);
void OpenLobby(PPCContext& ctx, uint8_t* base);
void LeaveLobby(PPCContext& ctx, uint8_t* base);
void JoinLobby(PPCContext& ctx, uint8_t* base);
void NoSearch(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = 0; }

void (*g_before_the_count)(uint8_t* base) = nullptr;  // in a live match, for a defect

void CountTheMatch(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
  if (Has(Defect::kResultsIgnored)) return;
  if (g_before_the_count) g_before_the_count(base);
  original(ctx, base);
  if (Has(Defect::kResultTwice)) original(ctx, base);
}

constexpr uint32_t kBackButton = 5;  // the scripts' BUTTON2
constexpr uint32_t kEmptyText = 0x8200354B;  // the name of an empty slot, in both images

}  // namespace

#define ON_BOTH(base013, tu023, call)               \
  REX_HOOK_RAW(base013_sub_##base013) { call; }     \
  REX_HOOK_RAW(tu023_sub_##tu023) { call; }
#define LEFT_OUT(base013, tu023) ON_BOTH(base013, tu023, ctx.r3.u64 = 0)
#define BLANK(base013, tu023) ON_BOTH(base013, tu023, Answer(ctx, false))

// The start of graphics, sound, achievements and of the screens' own file.
LEFT_OUT(823E9760, 823E9E98)
LEFT_OUT(823ED320, 823EDA10)
LEFT_OUT(82252638, 82252680)
LEFT_OUT(82434988, 824350C0)
LEFT_OUT(824478A8, 824480E8)
LEFT_OUT(82445D70, 824465B0)
LEFT_OUT(82451D80, 824528C0)
LEFT_OUT(82434D80, 824354B8)
LEFT_OUT(82434588, 82434CC0)
LEFT_OUT(823BB9E8, 823BB970)
LEFT_OUT(823BB440, 823BB3D0)
LEFT_OUT(823BB518, 823BB4A8)
LEFT_OUT(823BB520, 823BB4B0)
LEFT_OUT(824344C0, 82434BF8)
ON_BOTH(823E9478, 823E9BB0, RunInsteadOfTheGame(ctx, base))
ON_BOTH(823F2A18, 823F3188, OpenGameFile(ctx, base))
ON_BOTH(823F25C8, 823F2D38, ReadGameFile(ctx, base))
ON_BOTH(823F26E8, 823F2E58, g_open_files.erase(ctx.r3.u32))

ON_BOTH(8243E9A8, 8243F178, PushScreen(ctx))
ON_BOTH(8243EA38, 8243F208, PopScreen(ctx))
ON_BOTH(82441F10, 824426E0, PopScreensUntil(ctx))
ON_BOTH(8243EB50, 8243F320, ClearScreens(ctx))
ON_BOTH(82441EC8, 82442698, IsTopScreen(ctx))
ON_BOTH(8243EAA0, 8243F270, IsScreenShown(ctx))
ON_BOTH(82441828, 82441FF8, SendToScreens(ctx))
ON_BOTH(824418C0, 82442090, SendToScreens(ctx))
// Grids, elements, images, effects, sliders, texts and sounds.
BLANK(82442A10, 824431E0)
BLANK(82442AC0, 82443290)
BLANK(82442968, 82443138)
BLANK(824420D0, 824428A0)
BLANK(82442480, 82442C50)
BLANK(824422B0, 82442A80)
BLANK(82442058, 82442828)
BLANK(82442510, 82442CE0)
BLANK(8243F278, 8243FA48)
BLANK(8243EDB0, 8243F580)
BLANK(8243E168, 8243E938)
BLANK(8243E0D8, 8243E8A8)
BLANK(8243EF90, 8243F760)
BLANK(8243F158, 8243F928)
BLANK(8243ED08, 8243F4D8)
BLANK(8243EE80, 8243F650)
BLANK(8243EC10, 8243F3E0)
BLANK(8243E160, 8243E930)
BLANK(82435C78, 824363B8)
BLANK(82440B50, 82441320)
BLANK(82440C70, 82441440)
BLANK(824411E0, 824419B0)
BLANK(82441210, 824419E0)
BLANK(82440B20, 824412F0)
BLANK(82440EE0, 824416B0)
BLANK(824403B0, 82440B80)
BLANK(8243E3F0, 8243EBC0)
BLANK(8243E3E0, 8243EBB0)
BLANK(8243E3E8, 8243EBB8)
BLANK(8243E3D0, 8243EBA0)
BLANK(824407A0, 82440F70)
BLANK(82440738, 82440F08)
BLANK(82440038, 82440808)
BLANK(82440088, 82440858)
BLANK(82440040, 82440810)
BLANK(824413A0, 82441B70)
BLANK(823D5CE8, 823D63A8)

// Sign-in starts a per-user worker and the netcode, which need a network.
LEFT_OUT(823D8DE0, 823D94A8)
LEFT_OUT(82422E78, 82423668)
ON_BOTH(82422B68, 82423358, ctx.r3.u64 = g_net_start_result.load())
ON_BOTH(823C4348, 823C4950, LeaveLobby(ctx, base))
REX_EXTERN(__imp__base013_sub_823C4348);
REX_EXTERN(__imp__tu023_sub_823C4950);
// What the lobby asks of the network's own thread.
LEFT_OUT(8242B470, 8242BBD0)
LEFT_OUT(8242B4D0, 8242BC30)
LEFT_OUT(8242B6B0, 8242BE10)
LEFT_OUT(82425B58, 824262B8)
ON_BOTH(8242A6D8, 8242AE38, ++g_match_starts; ctx.r3.u64 = 0)
REX_EXTERN(__imp__base013_sub_823CBC08);
REX_EXTERN(__imp__tu023_sub_823CC1E8);
REX_HOOK_RAW(base013_sub_823CBC08) { ++g_start_presses, __imp__base013_sub_823CBC08(ctx, base); }
REX_HOOK_RAW(tu023_sub_823CC1E8) { ++g_start_presses, __imp__tu023_sub_823CC1E8(ctx, base); }
// The fight's music, files, particles and what it draws over the picture.
LEFT_OUT(82376908, 823769D8)
LEFT_OUT(823B7A68, 823B7A98)
LEFT_OUT(8242F980, 824300C0)
LEFT_OUT(823CEA98, 823CF078)
BLANK(823D1440, 823D1A20)
BLANK(823D01A0, 823D0780)
BLANK(823CEBB0, 823CF190)
REX_EXTERN(__imp__base013_sub_823C4FA0);
REX_EXTERN(__imp__tu023_sub_823C55B8);
REX_HOOK_RAW(base013_sub_823C4FA0) { CountTheMatch(ctx, base, __imp__base013_sub_823C4FA0); }
REX_HOOK_RAW(tu023_sub_823C55B8) { CountTheMatch(ctx, base, __imp__tu023_sub_823C55B8); }
// The profile the menus sign in with is read from a device.
ON_BOTH(823CBAC8, 823CC0A8, Answer(ctx, true))
BLANK(823C74E0, 823C7AD8)  // and its default difficulty
LEFT_OUT(823C87B8, 823C8DB0)  // the rules, which belong to a fight
// The slots, names, pictures and pads of the Local Match screen.
LEFT_OUT(823C7FC0, 823C85B8)
LEFT_OUT(823C8160, 823C8758)
BLANK(823CC7A8, 823CCD88)
BLANK(823CCDD8, 823CD3B8)
BLANK(823CD880, 823CDE60)
ON_BOTH(823CD580, 823CDB60, ctx.r3.u64 = kEmptyText)
ON_BOTH(823BB388, 823BB2E8, ++g_exits; ctx.r3.u64 = 0)

REX_EXTERN(__imp__XamShowMarketplaceUI) {
  (void)base;
  ++g_marketplace;
  ctx.r3.u64 = 0;
}

// Gives the states that sell the game other names of the same length, which the port's own edits do not know.
static void RenameOffers(char* text) {
  constexpr std::string_view kKnown = "psell_i0", kOther = "psold_i0";
  while ((text = std::strstr(text, kKnown.data()))) std::memcpy(text, kOther.data(), kOther.size());
}

// The menu flows are read as the port has the game read them, except where a session or a defect leaves them as shipped.
static void ParseFlow(PPCContext& ctx, uint8_t* base, PPCFunc* original, const char* guest) {
  char* text = reinterpret_cast<char*>(GuestPtr(base, ctx.r4.u32));
  const std::string_view head(text, strnlen(text, ssf2t::kMenuFlowHead));
  if (g_session == Session::kOtherLayout && !ssf2t::MenuFlowName(head).empty()) RenameOffers(text);
  const std::string_view flow = ssf2t::MenuFlowName(head);
  const bool as_shipped = g_session == Session::kShipped || Has(Defect::kPurchaseFlowsLeft) ||
                          (Has(Defect::kExitStillSells) && flow == "upsell_fsm") ||
                          (Has(Defect::kLocalMatchStillSells) && (flow == "upsell_fsm" || flow == "versus_mode_fsm")) ||
                          (Has(Defect::kOfferAfterSignIn) && (flow == "upsell_fsm" || flow == "multiplayer_game_fsm"));
  if (as_shipped || !ssf2t::ParseMenuFlow(ctx, base, original, guest)) original(ctx, base);
}
#define PARSE_XML(name, guest)  \
  REX_EXTERN(__imp__##name);    \
  REX_HOOK_RAW(name) { ParseFlow(ctx, base, __imp__##name, guest); }
PARSE_XML(base013_sub_82416E80, ssf2t::Base013PurchaseMenus::kName)
PARSE_XML(tu023_sub_82417548, ssf2t::TitleUpdate023PurchaseMenus::kName)

#define HANDLE_ERROR(name) \
  REX_EXTERN(__imp__##name); \
  REX_HOOK_RAW(name) { if (!Has(Defect::kErrorNotHandled)) __imp__##name(ctx, base); }
#define NEWLY_PRESSED(name)                                                                  \
  REX_EXTERN(__imp__##name);                                                                 \
  REX_HOOK_RAW(name) {                                                                       \
    if (Has(Defect::kBackIgnored) && ctx.r3.u32 == kBackButton) ctx.r3.u64 = 0;              \
    else __imp__##name(ctx, base);                                                           \
  }
HANDLE_ERROR(base013_sub_823C67C0)
HANDLE_ERROR(tu023_sub_823C6DE8)
NEWLY_PRESSED(base013_sub_823CB7F0)
NEWLY_PRESSED(tu023_sub_823CBDD0)

#define GAME_FUNCTION(base013, tu023) \
  REX_EXTERN(base013_sub_##base013);  \
  REX_EXTERN(tu023_sub_##tu023);
GAME_FUNCTION(823BCB60, 823BCAE8)
GAME_FUNCTION(823BBC50, 823BBBD8)
GAME_FUNCTION(823BBB40, 823BBAC8)
GAME_FUNCTION(823BC7A0, 823BC728)
GAME_FUNCTION(823F3BE8, 823F4358)
GAME_FUNCTION(823F3B90, 823F4300)
GAME_FUNCTION(82446458, 82446C98)
GAME_FUNCTION(824369F0, 82437130)
GAME_FUNCTION(823BC510, 823BC498)
GAME_FUNCTION(82436A08, 82437148)
GAME_FUNCTION(82435AD8, 82436218)
GAME_FUNCTION(824357D0, 82435F10)
GAME_FUNCTION(82435D78, 824364B8)
GAME_FUNCTION(823C6B40, 823C7168)
GAME_FUNCTION(823CB740, 823CBD20)
GAME_FUNCTION(823C9668, 823C9C60)
GAME_FUNCTION(82421060, 82421820)
GAME_FUNCTION(823EAEE8, 823EB5D8)
GAME_FUNCTION(839C23E0, 839C2B40)
GAME_FUNCTION(839C2790, 839C2EF0)
GAME_FUNCTION(839C2590, 839C2CF0)

namespace {

struct Build {
  const char* name;
  ssf2t::GuestVersion guest;
  const char* service_guest;
  std::array<std::pair<PPCFunc*, uint32_t>, 5> startup;
  PPCFunc *poll_pads, *read_buttons, *begin_messages, *run_flows, *end_messages, *run_screens, *newly_pressed;
  PPCFunc *signal, *set_controller_mask, *controller_used, *is_full_version, *take_invite, *set_error;
  PPCFunc *session_create, *session_leave, *session_delete;
  PPCFunc *raise_error, *refresh_users, *buy_full_version;  // without the port's hooks
  uint32_t flow_stack, message_queue, ui_input, error_title, net_manager;  // the first three point to their objects
  uint32_t full_version;  // the answer the game keeps once it is yes
};

const Build kBase013{
    ssf2t::Base013PlayerMatch::kName, ssf2t::GuestVersion::kBase013, online::kGuestBase013,
    {{{base013_sub_823BCB60, 0}, {base013_sub_823BBC50, 0}, {base013_sub_823BBB40, 0}, {base013_sub_823BC7A0, 1},
      {base013_sub_823F3BE8, 0}}},
    base013_sub_823F3B90, base013_sub_82446458, base013_sub_824369F0, base013_sub_823BC510, base013_sub_82436A08,
    base013_sub_82435AD8, base013_sub_824357D0,
    base013_sub_82435D78, base013_sub_823C6B40, base013_sub_823CB740, base013_sub_823C9668, base013_sub_82421060,
    base013_sub_823EAEE8,
    base013_sub_839C23E0, base013_sub_839C2790, base013_sub_839C2590,
    __imp__base013_sub_823EAEE8, __imp__base013_sub_8242B7E8, __imp__base013_sub_823C96C8,
    0x83C1A880, 0x8480BD80, ssf2t::Base013PlayerMatch::kUiInputPointer, ssf2t::Base013PlayerMatch::kErrorTitle,
    ssf2t::Base013PlayerMatch::kNetManager, 0x83E37F60};
const Build kTitleUpdate023{
    ssf2t::TitleUpdate023PlayerMatch::kName, ssf2t::GuestVersion::kTitleUpdate023, online::kGuestTu023,
    {{{tu023_sub_823BCAE8, 0}, {tu023_sub_823BBBD8, 0}, {tu023_sub_823BBAC8, 0}, {tu023_sub_823BC728, 1},
      {tu023_sub_823F4358, 0}}},
    tu023_sub_823F4300, tu023_sub_82446C98, tu023_sub_82437130, tu023_sub_823BC498, tu023_sub_82437148,
    tu023_sub_82436218, tu023_sub_82435F10,
    tu023_sub_824364B8, tu023_sub_823C7168, tu023_sub_823CBD20, tu023_sub_823C9C60, tu023_sub_82421820,
    tu023_sub_823EB5D8,
    tu023_sub_839C2B40, tu023_sub_839C2EF0, tu023_sub_839C2CF0,
    __imp__tu023_sub_823EB5D8, __imp__tu023_sub_8242BF48, __imp__tu023_sub_823C9CC0,
    0x83C1A900, 0x8480C2A0, ssf2t::TitleUpdate023PlayerMatch::kUiInputPointer,
    ssf2t::TitleUpdate023PlayerMatch::kErrorTitle, ssf2t::TitleUpdate023PlayerMatch::kNetManager, 0x83E38478};
const Build* g_build = nullptr;
rex::kernel::TitleRuntime* g_runtime = nullptr;

uint32_t CallGuest(PPCContext& ctx, uint8_t* base, PPCFunc* function, std::initializer_list<uint32_t> args = {},
                   double seconds = 0.0) {
  const PPCContext saved = ctx;
  ctx.r1.u32 -= 0x200;
  PPCRegister* registers[] = {&ctx.r3, &ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10};
  size_t index = 0;
  for (const uint32_t arg : args) registers[index++]->u64 = arg;
  ctx.f1.f64 = seconds;
  ctx.lr = 0;
  function(ctx, base);
  const uint32_t result = ctx.r3.u32;
  ctx = saved;
  return result;
}

// ---- The gates around the port's hooks ----------------------------------------------------------------------------

void LeaveInvitePending(PPCContext& __restrict, uint8_t*) {}

void OnSetError(PPCFunc* port, PPCContext& ctx, uint8_t* base) {
  ++g_commands;
  if (ctx.r3.u32 == ssf2t::kPopupErrorCode && Has(Defect::kLegitimateErrorSuppressed)) return;
  port(ctx, base);
}

void OnBuyFullVersion(PPCFunc* port, PPCFunc* original, PPCContext& ctx, uint8_t* base) {
  ++g_commands;
  if (Has(Defect::kPopupReturnsLater)) g_late_popup = g_frame + kLateFrames;
  (Has(Defect::kPurchasePopupReturns) ? original : port)(ctx, base);
}

template <typename G>
void OnRequestOnlineSignIn(PPCFunc* port, PPCFunc* original, PPCContext& ctx, uint8_t* base) {
  ++g_commands;
  const bool online_match = ctx.r3.s32 == 1;
  if (online_match && g_refused && Has(Defect::kRefusalOutlivesReconnection)) {
    ctx.r3.u64 = ssf2t::kPopupErrorCode;
    ctx.r4.u64 = ssf2t::kPopupErrorLevel;
    g_build->raise_error(ctx, base);
    ctx.r3.u64 = 0;
    return;
  }
  if (online_match && Has(Defect::kOnlineErrorSells)) {
    constexpr uint32_t kNotSignedIn = 14, kLevel = 100;  // what the game's own purchase says
    std::memset(base + G::kErrorTitle, 0, ssf2t::kErrorTitleBytes);
    CallGuest(ctx, base, g_build->raise_error, {kNotSignedIn, kLevel});
    ctx.r3.u64 = 0;
    return;
  }
  if (Has(Defect::kRefusedInviteStays)) {
    PlayerMatchHooks<G>::RequestOnlineSignIn(ctx, base, original, g_build->raise_error, g_build->refresh_users,
                                             LeaveInvitePending);
  } else {
    port(ctx, base);
  }
  if (online_match) g_refused = ctx.r3.u32 == 0;
  if (online_match && !g_refused && g_license_goes) base[g_build->full_version] = 0;
  if (online_match && Has(Defect::kAcceptedStaysClosed)) ctx.r3.u64 = 0;
  if (online_match && !g_refused && Has(Defect::kMarketplaceAfterSignIn)) {
    CallGuest(ctx, base, g_build->buy_full_version);
  }
  if (online_match && g_refused && Has(Defect::kNewInviteDropped)) {
    {
      std::lock_guard<std::mutex> lock(g_invite_mutex);
      g_delivered_invite.reset();
      g_invite.Cancel();
    }
    ssf2t::EndMatchInput("defect");
  }
}

// Only every other reading has the buttons, so holding one is a new press again and again.
void OnPadRead(PPCFunc* port, PPCContext& ctx, uint8_t* base) {
  const uint32_t state = ctx.r4.u32;
  port(ctx, base);
  if (Has(Defect::kHeldButtonReopens) && ctx.r3.u32 == 0 && state && g_frame % 2 != 0) {
    ssf2t::StoreBE16(GuestPtr(base, state), 4, 0);
  }
}

template <typename G>
void Gate(uint32_t address, PPCFunc* port, PPCFunc* original, PPCContext& ctx, uint8_t* base) {
  using Hooks = PlayerMatchHooks<G>;
  switch (address) {
    case G::kSetError: return OnSetError(port, ctx, base);
    case G::kRequestOnlineSignIn: return OnRequestOnlineSignIn<G>(port, original, ctx, base);
    case G::kInputGetState: return OnPadRead(port, ctx, base);
    case G::kCreateLobby: ++g_commands; return Hooks::CreateLobby(ctx, base, OpenLobby);
    case G::kJoinLobbyFromInvite: ++g_commands; return Hooks::JoinLobbyFromInvite(ctx, base, JoinLobby);
    case G::kQuickMatchUnranked: return Hooks::FindMatch(ctx, base, NoSearch);
    case G::kSigninState: return (Has(Defect::kLiveIgnored) ? original : port)(ctx, base);
    case G::kSetInOnlineZone:
      if (Has(Defect::kReturnReasonLost) && ctx.r3.u32 == 0) g_visit.End();
      [[fallthrough]];
    case G::kSessionDelete: return (Has(Defect::kCancelBlocksRetry) ? original : port)(ctx, base);
    default: return port(ctx, base);
  }
}

}  // namespace

static void Through(bool update, uint32_t address, PPCFunc* port, PPCFunc* original, PPCContext& ctx, uint8_t* base) {
  if (address == (update ? ssf2t::TitleUpdate023PurchaseMenus::kBuyFullVersion
                         : ssf2t::Base013PurchaseMenus::kBuyFullVersion)) {
    return OnBuyFullVersion(port, original, ctx, base);
  }
  if (update) Gate<ssf2t::TitleUpdate023PlayerMatch>(address, port, original, ctx, base);
  else Gate<ssf2t::Base013PlayerMatch>(address, port, original, ctx, base);
}

namespace {

// ---- The lobby: its session calls are the game's own, its network is not started ----------------------------------

bool g_lobby_open = false;
uint32_t g_lobby_memory = 0;

uint32_t LobbyMemory(uint8_t* base) {
  if (!g_lobby_memory) g_lobby_memory = g_runtime->GetGuestHeap().SystemHeapAlloc(256);
  std::memset(GuestPtr(base, g_lobby_memory), 0, 256);
  return g_lobby_memory;
}
void CreateSession(PPCContext& ctx, uint8_t* base, uint32_t flags, uint32_t info) {
  const uint32_t memory = LobbyMemory(base);
  CallGuest(ctx, base, g_build->session_create, {flags, 0, 2, 0, memory, info ? info : memory + 16, 0, memory + 96});
  g_lobby_open = true;
}
void OpenLobby(PPCContext& ctx, uint8_t* base) { CreateSession(ctx, base, ssf2t::kSessionCreateHost, 0); }
void LeaveLobby(PPCContext& ctx, uint8_t* base) {
  if (!std::exchange(g_lobby_open, false)) return;
  ++g_commands;
  CallGuest(ctx, base, g_build->session_leave, {0, 1, LobbyMemory(base), 0});
  CallGuest(ctx, base, g_build->session_delete, {0, 0});
  if (!g_network_ends) return;
  if (!Has(Defect::kSessionKept)) {
    CallGuest(ctx, base, g_build == &kTitleUpdate023 ? __imp__tu023_sub_823C4950 : __imp__base013_sub_823C4348);
  }
  g_network_ends(base);
  g_animations.emplace_back(g_frame + kAnimationFrames, "lobby_left");
}
void JoinLobby(PPCContext& ctx, uint8_t* base) {
  constexpr uint32_t kSessionInfo = 12;  // after the flag, in the game's copy of the invite
  const uint32_t flag = g_build->net_manager + ssf2t::kAcceptedInviteOffset;
  CreateSession(ctx, base, 0, flag + kSessionInfo);
  StoreBE32(base, flag, 0);
}

// ---- The online service, answering at once and in simulated time ---------------------------------------------------

std::string HexSession(int number) {
  char text[17];
  std::snprintf(text, sizeof text, "%016x", number);
  return text;
}

class LocalService {
 public:
  using Kind = online::ChannelEvent::Kind;

  int adverts = 0;          // matches announced so far
  bool advertised = false;  // one is open to other players
  int commands = 0;         // about matches
  std::string joined;       // the last session the game asked to join

  std::unique_ptr<online::LobbyChannel> Open() {
    line_ = std::make_shared<Line>();
    line_->push_back({down_ ? Kind::kClosed : Kind::kOpen, down_ ? "down" : ""});
    return std::make_unique<Channel>(*this, line_);
  }
  void SetDown(bool down) {
    down_ = down;
    if (down && line_) line_->push_back({Kind::kClosed, "cut"});
  }

  // Another player takes the match that is open, if there is one.
  void PeerJoins(const std::string& guest) {
    if (!advertised) return;
    advertised = false;
    Say("{\"ev\":\"match.created\",\"session\":\"" + HexSession(adverts) + "\",\"match\":\"m1\",\"role\":\"host\",\"guest\":\"" +
        guest + "\",\"build\":1,\"peer\":{\"player\":\"ABCD-2345\",\"name\":\"Friend\"}}");
  }
  void SendInvite(const std::string& id, const std::string& session, const std::string& guest) {
    Say("{\"ev\":\"invite\",\"invite\":{\"id\":\"" + id + "\",\"session\":\"" + session +
        "\",\"player\":\"ABCD-2345\",\"name\":\"Friend\",\"guest\":\"" + guest +
        "\",\"build\":1,\"slots\":2,\"rules\":{\"rounds\":2},\"qos\":\"abcd\",\"platform\":\"Windows\",\"version\":\"0.4.0\","
        "\"expires\":1}}");
  }

 private:
  using Line = std::deque<online::ChannelEvent>;

  class Channel final : public online::LobbyChannel {
   public:
    Channel(LocalService& service, std::shared_ptr<Line> line) : service_(service), line_(std::move(line)) {}
    bool Poll(online::ChannelEvent& out) override {
      if (line_->empty()) return false;
      out = std::move(line_->front());
      line_->pop_front();
      return true;
    }
    void Send(const std::string& text) override { service_.OnRequest(text); }
    bool SendBinary(std::vector<uint8_t>&&) override { return true; }
    void Close() override {}

   private:
    LocalService& service_;
    std::shared_ptr<Line> line_;
  };

  static std::string Field(const std::string& request, const std::string& name) {
    const std::string start = "\"" + name + "\":\"";
    const size_t at = request.find(start);
    if (at == std::string::npos) return {};
    const size_t from = at + start.size();
    return request.substr(from, request.find('"', from) - from);
  }

  void OnRequest(const std::string& request) {
    if (down_) return;
    const std::string op = Field(request, "op");
    std::string body, code = "ok";
    if (op == "hello") {
      const std::string player = Field(request, "player");
      body = ",\"player\":\"" + player + "\",\"name\":\"Player\",\"friend_code\":\"" + player + "\"";
    } else if (op == "friends.list") {
      body = ",\"friends\":[]";
    } else if (op == "friends.requests") {
      body = ",\"incoming\":[],\"outgoing\":[]";
    } else if (op == "pm.host") {
      ++commands;
      if (!std::exchange(advertised, true)) ++adverts;
      body = ",\"session\":\"" + HexSession(adverts) + "\"";
    } else if (op == "pm.cancel") {
      ++commands;
      advertised = false;
    } else if (op == "pm.join") {
      ++commands;
      joined = Field(request, "session");
      code = "not_found";
    }
    const size_t seq = request.find("\"seq\":");
    const int number = seq == std::string::npos ? 0 : std::atoi(request.c_str() + seq + 6);
    Say("{\"re\":" + std::to_string(number) + ",\"code\":\"" + code + "\"" + body + "}");
  }
  void Say(const std::string& text) { line_->push_back({Kind::kText, text}); }

  bool down_ = false;
  std::shared_ptr<Line> line_;
};
LocalService g_local;
std::unique_ptr<online::OnlineService> g_own_service;
online::OnlineService* g_service = nullptr;

void StartService() {
  online::ServiceConfig config;
  config.url = "wss://example.test/";
  config.guest = g_build->service_guest;
  config.version = "0.4.0";
  config.platform = "Windows";
  config.stun = "off";
  config.upnp = false;
  config.synchronous_probes = true;
  config.fight_telemetry = false;
  config.identity = [] {
    online::Identity identity;
    identity.token = std::string(64, 'a');
    identity.player_id = online::DerivePlayerId(identity.token);
    return identity;
  };
  config.open_channel = [](const std::string&) { return g_local.Open(); };
  config.test = [](const online::ConnectionTestRequest&) { return online::ConnectionReport{}; };
  g_own_service = std::make_unique<online::OnlineService>(std::move(config));
  g_service = g_own_service.get();
}

// ---- What the port logs --------------------------------------------------------------------------------------------

class LogLines final : public rex::log::ILogSink {
 public:
  void Write(const rex::log::Message& message) override {
    std::lock_guard<std::mutex> lock(mutex_);
    lines_.emplace_back(message.text);
  }
  void Flush() override {}

  void Clear() {
    REX_LOGGER().Flush();
    std::lock_guard<std::mutex> lock(mutex_);
    lines_.clear();
  }
  std::vector<std::string> With(std::string_view start) {
    REX_LOGGER().Flush();
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::string> found;
    std::ranges::copy_if(lines_, std::back_inserter(found), [start](const std::string& line) { return line.starts_with(start); });
    return found;
  }

 private:
  std::mutex mutex_;
  std::vector<std::string> lines_;
};
LogLines g_log;

// ---- The player's devices, on the SDK's input system --------------------------------------------------------------

struct Controller {
  std::atomic<bool> connected{true};
  std::atomic<uint16_t> buttons{0};
  std::atomic<uint64_t> revision{1};
};
Controller g_controller;

class ControllerDriver final : public rex::hid::IInputDriver {
 public:
  std::string_view GetName() const override { return "test-controller"; }
  rex::Result<void> Initialize(rex::IDriverContext&) override { return rex::Ok(); }
  void Shutdown() override {}
  rex::u64 GetDeviceRevision() const override { return g_controller.revision; }
  void EnumerateDevices(std::vector<rex::hid::PadDevice>& out) override {
    out.clear();
    if (!g_controller.connected) return;
    rex::hid::PadDevice device;
    device.id = kId;
    device.name = "test controller";
    out.push_back(std::move(device));
  }
  rex::Result<rex::hid::PadState> GetDeviceState(rex::hid::PadDeviceID id) override {
    if (!Here(id)) return Gone();
    rex::hid::PadState state;
    state.buttons = g_controller.buttons;
    return state;
  }
  rex::Result<rex::hid::PadCapabilities> GetDeviceCapabilities(rex::hid::PadDeviceID id) override {
    if (!Here(id)) return Gone();
    rex::hid::PadCapabilities capabilities;
    capabilities.supported.buttons = 0xFFFF;
    return capabilities;
  }
  rex::Result<void> SetDeviceVibration(rex::hid::PadDeviceID id, const rex::hid::PadVibration&) override {
    if (!Here(id)) return Gone();
    return rex::Ok();
  }

 private:
  static constexpr rex::hid::PadDeviceID kId{1};
  static bool Here(rex::hid::PadDeviceID id) { return id == kId && g_controller.connected; }
  static std::unexpected<rex::Error> Gone() {
    return std::unexpected(rex::Error(rex::ErrorCategory::kNotFound, "the test controller is not connected"));
  }
};

std::unique_ptr<rex::IDriver> CreateControllerDriver() { return std::make_unique<ControllerDriver>(); }

class ControllerProvider final : public rex::Module, public rex::IDriverModule {
 public:
  REX_MODULE_NAME("test-controller")
  REX_SERVES(rex::IDriverModule)

  std::span<const rex::DriverRegistration> GetDrivers() const override { return kDrivers; }

 private:
  static constexpr std::array<rex::DriverRegistration, 1> kDrivers = {
      rex::DriverRegistration{rex::DriverType::kInput, "test-controller", {}, &CreateControllerDriver}};
};

// The app's own input settings, with the test's controller in place of the PC's.
class InputApp final : public HeadlessApp {
 public:
  using HeadlessApp::HeadlessApp;
  rex::hid::IInputSystem& input() { return GetInput(); }

 protected:
  rex::AppSysRequirements GetRequirements() const override {
    rex::AppSysRequirements needs;
    needs.input = true;
    return needs;
  }
  rex::Result<void> OnConfigure(rex::SettingsRegistry& registry) override {
    ssf2t::RegisterSettingAliases(registry);
    REX_TRY_VOID(registry.Register(ssf2t::Settings()));
    (void)ssf2t::LoadSettingsFile(fs::path(SSF2T_SOURCE_DIR) / "config/ssf2t_hd_remix.toml", rex::SettingLayer::kTitle);
    return GetInput().GetSettings().drivers.SetText(rex::SettingLayer::kTitle, "test-controller");
  }
  void OnRegisterModules(std::vector<rex::IModule*>& modules) override {
    App::OnRegisterModules(modules);
    modules.push_back(&provider_);
  }

 private:
  ControllerProvider provider_;
};
rex::hid::IInputSystem* g_input = nullptr;

enum class Device { kKeyboard, kController };
constexpr Device kDevices[] = {Device::kKeyboard, Device::kController};
const char* NameOf(Device device) { return device == Device::kKeyboard ? "keyboard" : "controller"; }
Device Other(Device device) { return device == Device::kKeyboard ? Device::kController : Device::kKeyboard; }
constexpr int32_t kControllerUser = 1;

struct Button {
  const char* name;
  rex::VirtualKey key;
  uint16_t pad;
};
constexpr Button kA{"A", rex::VirtualKey::kSpace, rex::hid::kPadA};
constexpr Button kB{"B", rex::VirtualKey::kBack, rex::hid::kPadB};
constexpr Button kX{"X", rex::VirtualKey::kL, rex::hid::kPadX};
constexpr Button kY{"Y", rex::VirtualKey::kP, rex::hid::kPadY};
constexpr Button kEnter{"Enter", rex::VirtualKey::kReturn, rex::hid::kPadStart};
constexpr Button kEscape{"Escape", rex::VirtualKey::kEscape, 0};

// ---- The menus ----------------------------------------------------------------------------------------------------

constexpr char kSetup[] = "the scenario is set up";
constexpr char kQuiet[] = "nothing comes back in 600 frames after a dialog closes";
constexpr char kBuyReturns[] = "Y on the purchase screen returns to the menu without a popup";
constexpr char kBackLeaves[] = "A and B leave the purchase screen";
constexpr char kOtherButtons[] = "the other buttons, Enter and Escape change nothing in a dialog";
constexpr char kRefusalOnce[] = "a refused Online Match shows one popup, which A closes back to the menu";
constexpr char kOnce[] = "a held button answers one dialog, once";
constexpr char kReached[] = "Online Match reaches the Player Match";
constexpr char kReturns[] = "B returns to the menu before";
constexpr char kErrorsShown[] = "the game's own errors still show, and close";
constexpr char kRecovered[] = "Online Match is back when the service is";
constexpr char kWhoeverIsThere[] = "a popup answers the player who is there, not a controller that left";
constexpr char kControllerOnce[] = "a controller that leaves or returns answers and opens nothing";
constexpr char kInviteDropped[] = "a refused invite shows one popup and is dropped";
constexpr char kInviteJoined[] = "an invite accepted later is joined";
constexpr char kNewInviteKept[] = "an invite accepted while another is refused is not lost";
constexpr char kNothingLeft[] = "a cancelled attempt leaves nothing at the service";
constexpr char kRetry[] = "a cancelled attempt does not block the next one";
constexpr char kNotStarted[] = "an install without a license does not start";
constexpr char kNoSale[] = "no menu offers the game for sale";
constexpr char kNoMarketplace[] = "nothing opens the marketplace";
constexpr char kModesOpen[] = "every mode of Arcade, Training and Local Match opens";
constexpr char kFindMatch[] = "Find Match opens, and returns when it is cancelled or finds nobody";
constexpr char kToldOnline[] = "a refused Online Match names the online problem";
constexpr char kSafeWithoutMemory[] = "a menu file is read without its offers, also when the guest has no memory left";
constexpr char kUnsafeEnds[] = "a menu file that cannot be made safe ends the game, once";
constexpr char kExitAsks[] = "Exit Game asks to confirm";
constexpr char kExitLeaves[] = "Yes leaves the game and No returns to the menu";
constexpr char kOfferShown[] = "the shipped menus lead from Multiplayer to the screen that lists what the full game adds";
constexpr char kOfferReturns[] = "Y on that screen returns to the menu before, which opens it again";
constexpr char kNoOffer[] = "nothing on the way online shows that screen";
constexpr char kYDoesNothing[] = "Y does nothing on the way online, pressed, held or on another device";
constexpr char kStays[] = "Online Match stays open for 15 seconds without a button";
constexpr char kReasonLogged[] = "the log says once how each visit to Online Match ended";
constexpr char kNothingPrivate[] = "the lines about Online Match name no player";
constexpr char kOfferAllowed[] = "without the license the shipped menus show the offer right after an allowed sign-in";
constexpr char kReportLog[] = "that offer leaves the log lines of the report, with no Online Match entered";
constexpr char kOfferWaits[] = "the offer has no time limit";
constexpr char kOfferLeaves[] = "A and B lead from the offer to Multiplayer without a purchase";
constexpr char kLobbyOpens[] = "a match with two players opens the lobby";
constexpr char kNextMatch[] = "the lobby starts the match, and the next one";
constexpr char kFoughtToTheEnd[] = "the game fights the match up to its own end";
constexpr char kStartsClean[] = "a match starts without the winner of the one before";
constexpr char kSameEnd[] = "a rollback during the end of a match comes back to the same frame of it";
constexpr char kResultsShown[] = "the end of a match opens the Results, which stay";
constexpr char kCountedOnce[] = "a match counts once for each player";
constexpr char kRightWinner[] = "the win and the loss go to the right players";
constexpr char kRightFighter[] = "a match counts for the fighter who played it";
constexpr char kNotOffline[] = "an online match leaves the offline record as it was";
constexpr char kShownScore[] = "the Results show the score of the session";
constexpr char kNoTraps[] = "nothing on the way to the Results fails a check of the game";
constexpr char kLobbyBack[] = "the Results lead back to the lobby, which stays";
constexpr char kWaitsForPlayers[] = "a lobby without the other player stays open and starts nothing";
constexpr char kAsksToLeave[] = "B in the lobby asks before it leaves";
constexpr char kNothingOld[] = "nothing of a session is left after it";
constexpr char kMenusBack[] = "the menus are back after the session";
constexpr char kWindowCloses[] = "closing the window with a popup open ends the game";

constexpr int kQuietFrames = 600;
constexpr int kWaitFrames = 900;  // longer than the 12.5 seconds of report SSF2-7365LS
constexpr double kStep = 1.0 / 60;
constexpr uint32_t kMaskA = 128, kMaskB = 256;

struct Place {
  uint32_t flow = 0, state = 0, depth = 0;
  std::vector<uint32_t> screens;
  bool operator==(const Place&) const = default;
};

enum class Refusal { kOnlineOff, kServiceAway, kNetwork };
constexpr Refusal kRefusals[] = {Refusal::kOnlineOff, Refusal::kServiceAway, Refusal::kNetwork};
const char* NameOf(Refusal refusal) {
  return refusal == Refusal::kOnlineOff ? "online off" : refusal == Refusal::kServiceAway ? "service away" : "no network";
}

double g_clock = 0.0;  // the service's, which outlives a session

struct Menus {
  PPCContext& ctx;
  uint8_t* base;
  const Build& build = *g_build;
  Place main{};
  const char* choice = "";  // the item of the menu that A takes
  bool key_down = false;
  int invites = 0;
  uint32_t shown = 0;   // the screen the help bar was written for
  int inside = 0;       // frames in Online Match, for a defect

  uint32_t Word(uint32_t address) const { return LoadBE32(GuestHost(base, address), 0); }
  uint32_t Call(PPCFunc* function, std::initializer_list<uint32_t> args = {}, double seconds = 0.0) const {
    return CallGuest(ctx, base, function, args, seconds);
  }
  void Signal(const char* name) const { Call(build.signal, {GameArchive::Key(name), 0, 0}); }

  Place At() const {
    constexpr uint32_t kTop = 36, kFlows = 44, kFlowEntry = 12;
    const uint32_t stack = Word(build.flow_stack);
    const uint32_t top = Word(stack + kTop), flows = Word(stack + kFlows);
    Place place{0, top ? Word(top + 4) : 0, Word(stack), g_screens};
    for (uint32_t i = 0; i < 64 && place.flow == 0 && flows; ++i) {
      if (Word(flows + i * kFlowEntry + 4) == top) place.flow = Word(flows + i * kFlowEntry);
    }
    return place;
  }
  bool In(const char* flow) const { return At().flow == GameArchive::Key(flow); }
  uint32_t Top() const { return g_screens.empty() ? 0 : g_screens.back(); }
  uint32_t InviteFlag() const { return LoadBE32(base, build.net_manager + ssf2t::kAcceptedInviteOffset); }
  // Messages the flows have not taken yet.
  uint32_t Waiting() const {
    const uint32_t queue = Word(build.message_queue);
    return Word(queue + 8) - Word(queue + 4);
  }
  static int Commands() { return g_commands + g_local.commands; }
  std::string PopupTitle() const {
    const char* title = reinterpret_cast<const char*>(base + build.error_title);
    return std::string(title, strnlen(title, ssf2t::kErrorTitleBytes));
  }

  std::string Describe() const {
    static constexpr const char* kFlowNames[] = {"gameflow_fsm",      "multiplayer_game_fsm",   "upsell_fsm",
                                                 "error_message_fsm", "player_match_fsm",       "versus_mode_fsm",
                                                 "single_player_game_fsm", "results_page_fsm"};
    const Place place = At();
    const auto flow = std::ranges::find(kFlowNames, place.flow, [](const char* name) { return GameArchive::Key(name); });
    char text[200];
    std::snprintf(text, sizeof text, "frame %d: %s state %u, depth %u, %zu screens, %d popups, %d commands, %u messages, invite %u",
                  g_frame, flow == std::end(kFlowNames) ? "another flow" : *flow, place.state, place.depth,
                  place.screens.size(), g_popups, Commands(), Waiting(), InviteFlag());
    return text;
  }
  bool Check(bool ok, const char* what, const std::string& where) const {
    Expect(ok, what, std::string(build.name) + ", " + where);
    return ok;
  }

  // ---- Frames and buttons ----

  void Frame() {
    ++g_frame;
    g_clock += kStep;
    if (g_live) g_live->turn();
    else g_service->Update(g_clock);
    if (g_late_popup == g_frame) Call(build.raise_error, {ssf2t::kPopupErrorCode, ssf2t::kPopupErrorLevel});
    std::vector<const char*> ended;
    std::erase_if(g_animations, [&ended](const auto& animation) {
      if (animation.first > g_frame) return false;
      ended.push_back(animation.second);
      return true;
    });
    for (const char* signal : ended) Signal(signal);

    Call(build.poll_pads);
    Call(build.read_buttons);
    const uint32_t queue = Word(build.message_queue);
    Call(build.begin_messages, {queue});
    Call(build.run_flows, {0, 0}, kStep);
    Call(build.end_messages, {queue});
    const uint32_t ui = Word(build.ui_input);
    Call(build.run_screens, {ui}, kStep);
    AnswerButtons(ui);
    WriteHelpBar();
    if (Has(Defect::kReturnsByItself) && In("player_match_fsm") && ++inside == kQuietFrames) Signal("go_back");
  }
  void Frames(int count) {
    for (int i = 0; i < count; ++i) Frame();
  }

  void WriteHelpBar() {
    if (!Top() || Top() == shown) return;
    shown = Top();
    ssf2t::NoteMenuScreen(shown == kMultiplayerGame, build.name);
  }

  // What the scripts of the top screen do with A and B. The online lobby's script runs with its flow, so it is not here.
  void AnswerButtons(uint32_t ui) const {
    const uint32_t top = Top();
    const bool list = std::ranges::contains(
        std::array{kMultiplayerGame, kPlayerMatch, kCreatePlayerMatch, kSinglePlayerGame, kArcadeModeSelect,
                   kDifficultySelect, kTrainingModeSelect, kVersusModeSelect}, top);
    if (Call(build.newly_pressed, {ui, kMaskA})) {
      const bool main_menu = top == kMainMenu || top == kMainMenuTrial;
      const bool menu = main_menu || list || top == kConfirmation;
      const char* signal = top == kPopUp ? "continue" : top == kResultsScreen ? "exit_results" : menu ? choice : "";
      const auto give_menus = [this] { Call(build.set_controller_mask, {Call(build.controller_used)}); };
      if (*signal) {
        if (main_menu) give_menus();
        Signal(signal);
        if (top == kMultiplayerGame) give_menus();
      }
    }
    if (Call(build.newly_pressed, {ui, kMaskB}) && (list || top == kLocalMatchLobby)) Signal("go_back");
  }

  void Hold(const Button& button, Device device, bool down) {
    if (device == Device::kController) {
      g_controller.buttons = down ? button.pad : 0;
      return;
    }
    rex::InputEvent event;
    event.type = down ? rex::InputEvent::Type::kKeyDown : rex::InputEvent::Type::kKeyUp;
    event.key = button.key;
    event.repeat = down && std::exchange(key_down, down);
    key_down = down;
    g_input->OnInputEvent(event);
  }
  void Press(const Button& button, Device device, const char* item = "", int held = 2) {
    choice = item;
    for (int i = 0; i < held; ++i) {
      Hold(button, device, true);
      Frame();
    }
    Hold(button, device, false);
    Frames(40);
    choice = "";
  }
  static void Connect(bool connected) {
    g_controller.connected = connected;
    ++g_controller.revision;
  }

  bool Quiet(const std::string& after) {
    const Place place = At();
    const int popups = g_popups, commands = Commands();
    bool quiet = true;
    for (int i = 0; i < kQuietFrames && quiet; ++i) {
      Frame();
      quiet = At() == place && g_popups == popups && Commands() == commands && Waiting() == 0 && InviteFlag() == 0;
    }
    return Check(quiet, kQuiet, after);
  }

  // ---- The player's PC ----

  bool SignedIn() const {
    const online::OnlineProfile profile = g_service->Profile();
    return profile.signed_in && !profile.friend_code.empty();
  }
  bool SignIn() {
    constexpr int kMostWaits = 5000;  // of 6 ms: a real service answers in its own time
    for (int i = 0; g_live && i < kMostWaits && !SignedIn(); ++i) Frame(), g_live->wait();
    for (int i = 0; i < 20 && !SignedIn(); ++i) {
      g_clock += 61;  // past every retry delay
      Frame();
    }
    return Check(SignedIn(), kSetup, "the service signs the player in");
  }
  bool Refuse(Refusal refusal, bool on) {
    switch (refusal) {
      case Refusal::kOnlineOff:
        (void)ssf2t::Settings().online_enabled.Set(rex::SettingLayer::kRuntime, !on);
        g_service->Apply({!on, "Player"});
        break;
      case Refusal::kServiceAway: g_local.SetDown(on); break;
      case Refusal::kNetwork: g_net_start_result = on ? 1 : 0; return true;
    }
    Frame();
    return on ? Check(!SignedIn(), kSetup, std::string(NameOf(refusal))) : SignIn();
  }
  bool Start() {
    SetCrashScene("the game's startup");
    for (const auto& startup : build.startup) {
      Call(startup.first, {startup.second, 0});
      // The game prepares its fights between its memory and its menus.
      const bool memory = &startup == &build.startup.front();
      if (memory && g_fight_engine && !Check(g_fight_engine->boot(ctx, base, g_build == &kTitleUpdate023), kSetup, "the start of the fights")) {
        return false;
      }
    }
    const bool licensed = Call(build.is_full_version) != 0;
    if (!Check(licensed == (g_session < Session::kUnlicensed), kSetup, "the game runs with the license of its install")) return false;
    (void)ssf2t::Settings().online_enabled.Set(rex::SettingLayer::kRuntime, true);
    g_service->Apply({true, g_live ? g_live->name() : "Player"});
    for (int i = 0; i < 900 && Top() != kTitleScreen; ++i) Frame();
    if (!Check(Top() == kTitleScreen, kSetup, "the game reaches its title screen") || !SignIn()) return false;
    Frames(20);
    Press(kEnter, Device::kKeyboard);
    main = At();
    const rex::hid::InputSettings& input = g_input->GetSettings();
    const bool shipped = g_session == Session::kShipped;
    return Check(In("gameflow_fsm"), kSetup, "Enter opens the main menu") &&
           Check(Top() == (shipped ? kMainMenuTrial : kMainMenu), shipped ? kSetup : kNoSale, "the main menu") &&
           Check(input.mnk_mode.Get() && input.input_keyboard_own_user.Get(), kSetup, "the settings the port ships");
  }

  bool OpenMultiplayer(Device device, const std::string& where) {
    Press(kA, device, "accept_MultiplayerGame");
    return Check(In("multiplayer_game_fsm") && Top() == kMultiplayerGame, kReached, where + ", Multiplayer opens");
  }
  bool BackTo(const Place& place, Device device, const std::string& where) {
    for (int i = 0; i < 5 && At() != place; ++i) Press(kB, device);
    return Check(At() == place, kReturns, where);
  }
  // Online Match from the Multiplayer menu, and back to it.
  bool OnlineMatch(Device device, const char* check, const std::string& where) {
    const Place multiplayer = At();
    const int popups = g_popups;
    Press(kA, device, "accept_PlayerMatch");
    return Check(In("player_match_fsm") && Top() == kPlayerMatch && g_popups == popups, check, where) &&
           BackTo(multiplayer, device, where);
  }
  bool RefusedOnce(Device device, const Place& menu, const std::string& where) {
    const int popups = g_popups;
    Press(kA, device, "accept_PlayerMatch");
    if (!Check(In("error_message_fsm") && Top() == kPopUp && g_popups == popups + 1, kRefusalOnce, where)) return false;
    Press(kA, device);
    return Check(At() == menu && g_popups == popups + 1, kRefusalOnce, where + ", closed");
  }

  // ---- The scenarios. Each one starts and ends in the main menu ----

  bool PurchaseScreen() {
    for (const bool online : {false, true}) {
      if (!Refuse(Refusal::kOnlineOff, !online)) return false;
      for (const Device device : kDevices) {
        for (const Button& button : {kB, kA, kY}) {
          const std::string where = std::string("purchase screen, online ") + (online ? "on" : "off") + ", " + NameOf(device) +
                                    " " + button.name;
          Press(kA, device, "accept_UnlockFullGame");
          if (!Check(In("upsell_fsm"), kSetup, where)) return false;
          const Place screen = At();
          const int popups = g_popups;
          for (const Button& other : {kEscape, kEnter, kX}) Press(other, device);
          if (!Check(At() == screen && g_popups == popups, kOtherButtons, where)) return false;
          Press(button, device);
          const bool left = At() == main && g_popups == popups;
          if (!Check(left, button.name == kY.name ? kBuyReturns : kBackLeaves, where) || !Quiet(where)) return false;
        }
      }
    }
    return true;
  }

  bool HeldOnThePurchaseScreen() {
    for (const Device device : kDevices) {
      const std::string where = std::string("Y held on the purchase screen, ") + NameOf(device);
      Press(kA, device, "accept_UnlockFullGame");
      if (!Check(In("upsell_fsm"), kSetup, where)) return false;
      const int popups = g_popups;
      Press(kY, device, "", kQuietFrames);
      if (!Check(At() == main && g_popups == popups, kOnce, where) || !Quiet(where)) return false;
    }
    return true;
  }

  bool HeldButtons() {
    for (const Device device : kDevices) {
      const std::string where = std::string("held on the ") + NameOf(device);
      if (!OpenMultiplayer(device, where)) return false;
      const Place multiplayer = At();
      Refuse(Refusal::kNetwork, true);
      const int popups = g_popups;
      Press(kA, device, "accept_PlayerMatch");
      if (!Check(In("error_message_fsm"), kSetup, where)) return false;
      Press(kA, device, "accept_PlayerMatch", kQuietFrames);
      if (!Check(At() == multiplayer && g_popups == popups + 1, kOnce, where + ", A")) return false;
      if (!Quiet(where + ", released")) return false;
      Refuse(Refusal::kNetwork, false);
      if (!OnlineMatch(device, kReached, where) || !BackTo(main, device, where)) return false;
    }
    return true;
  }

  bool RefusedOnlineMatch() {
    for (const Device device : kDevices) {
      if (!OpenMultiplayer(device, NameOf(device))) return false;
      const Place multiplayer = At();
      for (const Refusal refusal : kRefusals) {
        const std::string where = std::string(NameOf(refusal)) + ", " + NameOf(device);
        if (!Refuse(refusal, true)) return false;
        const int popups = g_popups;
        Press(kA, device, "accept_PlayerMatch");
        const std::string title = PopupTitle();
        const bool told = refusal == Refusal::kNetwork ||
                          title == ssf2t::Tr(refusal == Refusal::kOnlineOff ? ssf2t::kOnlineOffTitle
                                                                            : ssf2t::kOnlineUnavailableTitle);
        if (!Check(In("error_message_fsm") && g_popups == popups + 1, kRefusalOnce, where)) return false;
        if (!Check(told, kToldOnline, where)) return false;
        const Place popup = At();
        for (const Button& other : {kEscape, kEnter, kB, kX, kY}) Press(other, device);
        if (!Check(At() == popup && g_popups == popups + 1, kOtherButtons, where)) return false;
        if (!Quiet(where + ", with the popup open")) return false;
        Press(kA, device);
        if (!Check(At() == multiplayer && g_popups == popups + 1, kRefusalOnce, where + ", closed")) return false;
        if (!Quiet(where) || !RefusedOnce(device, multiplayer, where + ", again")) return false;
        if (!Refuse(refusal, false) || !Quiet(where + ", over")) return false;
        if (!OnlineMatch(device, kReached, where + ", over")) return false;
      }
      if (!BackTo(main, device, NameOf(device))) return false;
    }
    return true;
  }

  bool LegitimateErrors() {
    struct Error {
      uint32_t code, level;
    };
    for (const Error error : {Error{1, 100}, {2, 100}, {3, 100}, {4, 100}, {5, 100}, {14, 100}, {15, 100}, {16, 100}, {1, 300}}) {
      const std::string where = "error " + std::to_string(error.code) + ", level " + std::to_string(error.level);
      const int popups = g_popups;
      Call(build.set_error, {error.code, error.level});
      Frames(40);
      if (!Check(In("error_message_fsm") && g_popups == popups + 1, kErrorsShown, where)) return false;
      Press(kA, ssf2t::MatchInputUser() == kControllerUser ? Device::kController : Device::kKeyboard);
      if (!Check(At() == main && g_popups == popups + 1, kErrorsShown, where + ", closed")) return false;
    }
    return Quiet("the errors");
  }

  bool ServiceRecovers() {
    for (const Device device : kDevices) {
      const std::string where = std::string("the service comes back, ") + NameOf(device);
      if (!OpenMultiplayer(device, where)) return false;
      const Place multiplayer = At();
      if (!Refuse(Refusal::kServiceAway, true)) return false;
      if (!RefusedOnce(device, multiplayer, where) || !Quiet(where + ", away")) return false;
      if (!BackTo(main, device, where) || !Quiet(where + ", away, main menu")) return false;
      if (!Refuse(Refusal::kServiceAway, false) || !Quiet(where)) return false;
      if (!OpenMultiplayer(device, where) || !OnlineMatch(device, kRecovered, where)) return false;
      if (!BackTo(main, device, where)) return false;
    }
    return true;
  }

  // The controller owned the last online match; the keyboard is the one that asks now.
  bool AnotherPlayerAsks() {
    const std::string where = "the controller left";
    const Device keyboard = Device::kKeyboard, controller = Device::kController;
    if (!OpenMultiplayer(controller, where) || !OnlineMatch(controller, kReached, where)) return false;
    if (!BackTo(main, controller, where)) return false;
    if (!Check(ssf2t::MatchInputUser() == kControllerUser, kSetup, "the controller owns the match")) return false;
    Connect(false);
    if (!OpenMultiplayer(keyboard, where)) return false;
    const Place multiplayer = At();
    Refuse(Refusal::kNetwork, true);
    const int popups = g_popups;
    Press(kA, keyboard, "accept_PlayerMatch");
    if (!Check(In("error_message_fsm"), kSetup, where)) return false;
    Press(kA, keyboard);
    if (!Check(At() == multiplayer && g_popups == popups + 1, kWhoeverIsThere, where) || !Quiet(where)) return false;
    Refuse(Refusal::kNetwork, false);
    Connect(true);
    if (!Quiet("the controller is back")) return false;
    return OnlineMatch(controller, kReached, "the controller is back") && BackTo(main, controller, where);
  }

  bool ControllerLeavesAndReturns() {
    const Device controller = Device::kController, keyboard = Device::kKeyboard;
    const std::string where = "a popup and the controller";
    if (!OpenMultiplayer(controller, where)) return false;
    const Place multiplayer = At();
    Refuse(Refusal::kNetwork, true);
    int popups = g_popups;
    Press(kA, controller, "accept_PlayerMatch");
    if (!Check(In("error_message_fsm"), kSetup, where)) return false;
    const Place popup = At();
    for (const bool connected : {false, true}) {
      Connect(connected);
      Frames(30);
      if (!Check(At() == popup && g_popups == popups + 1, kControllerOnce, where)) return false;
    }
    Hold(kA, controller, true);
    Frames(2);
    Connect(false);
    choice = "accept_PlayerMatch";
    Frames(60);
    if (!Check(At() == multiplayer && g_popups == popups + 1, kControllerOnce, where + ", unplugged while A is held")) return false;
    Hold(kA, controller, false);
    Connect(true);
    Frames(40);
    choice = "";
    if (!Check(At() == multiplayer && g_popups == popups + 1, kControllerOnce, where + ", returned") || !Quiet(where)) return false;

    popups = g_popups;
    Press(kA, controller, "accept_PlayerMatch");
    Connect(false);
    Frames(5);
    Press(kA, keyboard);
    if (!Check(At() == multiplayer && g_popups == popups + 1, kWhoeverIsThere, where + ", keyboard") || !Quiet(where)) return false;
    Connect(true);
    Refuse(Refusal::kNetwork, false);
    return OnlineMatch(controller, kReached, where) && BackTo(main, controller, where);
  }

  bool CancelledAttempts() {
    const Device device = Device::kKeyboard;
    if (!OpenMultiplayer(device, "cancel")) return false;
    Press(kA, device, "accept_PlayerMatch");
    const Place player_match = At();
    if (!Check(In("player_match_fsm"), kReached, "cancel")) return false;
    for (int attempt = 1; attempt <= 3; ++attempt) {
      const std::string where = "attempt " + std::to_string(attempt);
      Press(kA, device, "accept_CreatePlayerMatch");
      const Place create = At();
      const int adverts = g_local.adverts;
      Press(kA, device, "create_match");
      if (!Check(g_local.advertised && g_local.adverts == adverts + 1 && At() != create, kRetry, where)) return false;
      Press(kB, device);
      if (!Check(At() == create, kReturns, where)) return false;
      g_local.PeerJoins(build.service_guest);
      if (!Quiet(where + ", cancelled") || !BackTo(player_match, device, where)) return false;
    }
    if (!Check(!g_local.advertised && !g_service->Assignment() && g_service->snapshot().player_match.session.empty(),
               kNothingLeft, "cancel")) {
      return false;
    }

    Press(kA, device, "accept_CreatePlayerMatch");
    const Place create = At();
    Press(kA, device, "create_match");
    const int popups = g_popups;
    Signal("lobby_join_error");
    Frames(40);
    if (!Check(Top() == kPopUp && g_popups == popups + 1, kErrorsShown, "a match that cannot be created")) return false;
    Press(kA, device);
    if (!Check(At() == player_match && g_popups == popups + 1, kErrorsShown, "a match that cannot be created, closed")) return false;
    if (!Quiet("a match that cannot be created")) return false;

    Press(kA, device, "accept_CreatePlayerMatch");
    Press(kA, device, "create_match");
    Frames(1100);
    if (!Check(At() == create, kReturns, "a match the game gives up on")) return false;
    return Quiet("a match the game gives up on") && BackTo(main, device, "cancel") &&
           Check(!g_local.advertised, kNothingLeft, "the main menu");
  }

  // ---- Invites ----

  std::string InviteArrives(const std::string& session) {
    const std::string id = "i" + std::to_string(++invites);
    g_local.SendInvite(id, session, build.service_guest);
    Frame();
    return id;
  }
  std::string InviteArrives() { return InviteArrives(HexSession(0x1000 + invites)); }
  // The port's invite prompt, up to the notice that the game gets.
  std::optional<online::PlayerMatchAd> Accept(const std::string& id, ssf2t::InputSource source) const {
    const auto invite = g_service->AcceptInvite(id);
    if (Check(invite.has_value(), kSetup, "the invite is accepted")) ssf2t::DeliverAcceptedInvite(*invite, source);
    return invite;
  }
  // The game's own handler of that notice, which its network loop calls.
  void GameTakesInvite() const { Call(build.take_invite, {uint32_t(ssf2t::MatchInputUser())}); }

  bool Joins(const std::string& session, const char* check, const std::string& where) {
    const int popups = g_popups;
    g_local.joined.clear();
    GameTakesInvite();
    Frames(60);
    return Check(In("player_match_fsm") && g_popups == popups && InviteFlag() == 0 && g_local.joined == session, check, where);
  }

  bool RefusedInvites() {
    for (const Device device : kDevices) {
      const ssf2t::InputSource source =
          device == Device::kController ? ssf2t::InputSource::kController : ssf2t::InputSource::kKeyboard;
      for (const Refusal refusal : {Refusal::kServiceAway, Refusal::kNetwork}) {
        const std::string where = std::string("invite, ") + NameOf(refusal) + ", " + NameOf(device);
        if (refusal == Refusal::kNetwork && !OpenMultiplayer(device, where)) return false;
        const Place home = At();
        const int popups = g_popups;
        const auto invite = Accept(InviteArrives(), source);
        if (!invite) return false;
        ssf2t::DeliverAcceptedInvite(*invite, source);  // Accept pressed twice
        GameTakesInvite();
        if (!Check(InviteFlag() != 0, kSetup, where) || !Refuse(refusal, true)) return false;
        Frames(40);
        if (!Check(In("error_message_fsm") && g_popups == popups + 1 && InviteFlag() == 0, kInviteDropped, where)) return false;
        Press(kA, Other(device));
        if (!Check(At() == home && g_popups == popups + 1, kInviteDropped, where + ", closed") || !Quiet(where)) return false;

        // The same friend asks again, then another one.
        if (!Refuse(refusal, false) || !Quiet(where + ", over")) return false;
        for (const std::string& session : {invite->session, HexSession(0x2000 + invites)}) {
          const auto next = Accept(InviteArrives(session), source);
          if (!next || !Joins(next->session, kInviteJoined, where)) return false;
          if (!BackTo(home, device, where) || !Quiet(where + ", back")) return false;
        }
        if (!BackTo(main, device, where)) return false;
      }
    }
    return true;
  }

  bool InviteDuringRefusal() {
    const std::string where = "two invites", first = InviteArrives(), second = InviteArrives();
    const Place home = At();
    const int popups = g_popups;
    if (!Accept(first, ssf2t::InputSource::kController)) return false;
    GameTakesInvite();
    Refuse(Refusal::kNetwork, true);
    const auto newer = Accept(second, ssf2t::InputSource::kKeyboard);
    if (!newer) return false;
    Frames(40);
    if (!Check(In("error_message_fsm") && g_popups == popups + 1 && InviteFlag() == 0, kInviteDropped, where)) return false;
    Refuse(Refusal::kNetwork, false);
    Press(kA, Device::kKeyboard);
    if (!Check(At() == home && g_popups == popups + 1, kInviteDropped, where + ", closed")) return false;
    if (!Joins(newer->session, kNewInviteKept, where)) return false;
    return BackTo(main, Device::kKeyboard, where) && Quiet(where);
  }

  bool ManyVisits() {
    for (int visit = 0; visit < 10; ++visit) {
      const Device device = kDevices[visit % 2];
      const std::string where = "visit " + std::to_string(visit + 1);
      if (!OpenMultiplayer(device, where) || !OnlineMatch(device, kReached, where)) return false;
      if (!BackTo(main, device, where)) return false;
    }
    return Quiet("ten visits");
  }

  // ---- What used to be locked in the trial ----

  bool Opens(uint32_t screen, Device device, const char* item, const std::string& where) {
    Press(kA, device, item);
    return Check(Top() == screen, kModesOpen, where + ", " + item);
  }
  bool SinglePlayer() {
    for (const Device device : kDevices) {
      const std::string where = NameOf(device);
      if (!Opens(kSinglePlayerGame, device, "accept_SinglePlayerGame", where)) return false;
      const Place single = At();
      if (!Opens(kArcadeModeSelect, device, "accept_ArcadeModeSelect", where)) return false;
      const Place arcade = At();
      for (const char* mode : {"accept_arcademode1", "accept_arcademode2", "accept_arcademode3", "accept_arcademode4"}) {
        if (!Opens(kDifficultySelect, device, mode, where) || !BackTo(arcade, device, where + ", " + mode)) return false;
      }
      if (!BackTo(single, device, where + ", Arcade")) return false;
      if (!Opens(kTrainingModeSelect, device, "accept_TrainingModeSelect", where)) return false;
      if (!BackTo(single, device, where + ", Training") || !BackTo(main, device, where)) return false;
    }
    return Quiet("Arcade and Training");
  }

  // Without a license the game keeps two of its modes closed, and stays in the menu that has them.
  bool LocalMatch() {
    for (const Device device : kDevices) {
      const std::string where = NameOf(device);
      if (!OpenMultiplayer(device, where)) return false;
      const Place multiplayer = At();
      if (!Opens(kVersusModeSelect, device, "accept_VersusModeSelect", where)) return false;
      const Place versus = At();
      for (const char* mode : {"accept_versusmode1", "accept_versusmode2"}) {
        if (!Opens(kLocalMatchLobby, device, mode, where) || !BackTo(versus, device, where + ", " + mode)) return false;
      }
      for (const char* mode : {"accept_versusmode3", "accept_versusmode4"}) {
        if (g_session == Session::kUnlicensed) {
          Press(kA, device, mode);
          if (!Check(At() == versus, kNoSale, where + ", " + mode)) return false;
        } else if (!Opens(kLocalMatchLobby, device, mode, where) || !BackTo(versus, device, where + ", " + mode)) {
          return false;
        }
      }
      if (!BackTo(multiplayer, device, where + ", Local Match") || !BackTo(main, device, where)) return false;
    }
    return Quiet("Local Match");
  }

  bool FindMatch() {
    for (const Device device : kDevices) {
      const std::string where = NameOf(device);
      if (!OpenMultiplayer(device, where)) return false;
      const Place multiplayer = At();
      Press(kA, device, "accept_PlayerMatch");
      const Place player_match = At();
      if (!Check(In("player_match_fsm") && Top() == kPlayerMatch, kReached, where)) return false;
      for (const bool nobody : {false, true}) {
        Press(kA, device, "accept_QuickMatch");
        if (!Check(In("player_match_fsm") && Top() == kQuickMatch, kFindMatch, where)) return false;
        if (nobody) Signal("no_lobbies_found");
        Frames(10);
        Press(kB, device);
        if (!Check(At() == player_match, kFindMatch, where + (nobody ? ", nobody" : ", cancelled"))) return false;
      }
      if (!BackTo(multiplayer, device, where) || !BackTo(main, device, where)) return false;
    }
    return Quiet("Find Match");
  }

  // The only screen between Multiplayer and a match that reads like news and answers to Y, in the menus as shipped.
  bool OfferFromMultiplayer() {
    for (const Device device : kDevices) {
      const std::string where = std::string("shipped menus, ") + NameOf(device);
      if (!OpenMultiplayer(device, where)) return false;
      const Place multiplayer = At();
      Press(kA, device, "accept_PlayerMatch");
      if (!Check(At() == multiplayer, kSetup, where + ", Online Match stays closed")) return false;
      if (!Opens(kVersusModeSelect, device, "accept_VersusModeSelect", where)) return false;
      const Place versus = At();
      for (const bool online : {false, true}) {
        if (!Refuse(Refusal::kOnlineOff, !online)) return false;
        for (const char* mode : {"accept_versusmode3", "accept_versusmode4"}) {
          for (const int held : {2, kQuietFrames}) {
            const std::string visit = where + ", " + mode + (online ? ", online" : ", offline") + (held > 2 ? ", Y held" : "");
            const int popups = g_popups;
            Press(kA, device, mode);
            if (!Check(In("upsell_fsm") && Top() == kUpsell, kOfferShown, visit)) return false;
            Press(kY, device, "", held);
            if (!Check(At() == versus && g_popups == popups, kOfferReturns, visit) || !Quiet(visit)) return false;
          }
        }
      }
      if (!BackTo(multiplayer, device, where) || !BackTo(main, device, where)) return false;
    }
    return true;
  }

  bool YDoesNothing(const std::string& where) {
    const Place place = At();
    const int popups = g_popups;
    for (const Device device : kDevices) {
      for (const int held : {2, 60}) Press(kY, device, "", held);
    }
    return Check(At() == place && g_popups == popups, kYDoesNothing, where);
  }
  // Takes an item and holds Y while the next menu opens.
  void TakeThenHoldY(Device device, const char* item) {
    choice = item;
    Hold(kA, device, true);
    Frames(2);
    Hold(kA, device, false);
    Press(kY, device, "", 60);
  }

  // Without a license Online Match and two modes of Local Match stay closed.
  bool YOnTheWayOnline() {
    const bool licensed = g_session < Session::kUnlicensed;
    const int offers = g_offers;
    for (int visit = 0; visit < 10; ++visit) {
      const Device device = kDevices[visit % 2];
      const std::string where = "Y, visit " + std::to_string(visit + 1) + ", " + NameOf(device);
      if (!YDoesNothing(where + ", main menu")) return false;
      TakeThenHoldY(device, "accept_MultiplayerGame");
      if (!Check(In("multiplayer_game_fsm") && Top() == kMultiplayerGame, kReached, where + ", Multiplayer")) return false;
      const Place multiplayer = At();
      if (!YDoesNothing(where + ", Multiplayer")) return false;
      if (licensed && visit % 3 == 1) {
        if (!Refuse(Refusal::kServiceAway, true) || !RefusedOnce(device, multiplayer, where)) return false;
        if (!Refuse(Refusal::kServiceAway, false)) return false;
      }

      TakeThenHoldY(device, "accept_PlayerMatch");
      if (licensed) {
        if (!Check(In("player_match_fsm") && Top() == kPlayerMatch, kReached, where)) return false;
        if (!YDoesNothing(where + ", Player Match") || !BackTo(multiplayer, device, where)) return false;
      } else if (!Check(At() == multiplayer, kNoSale, where + ", Online Match")) {
        return false;
      }

      if (!Opens(kVersusModeSelect, device, "accept_VersusModeSelect", where)) return false;
      const Place versus = At();
      if (!YDoesNothing(where + ", Local Match")) return false;
      Press(kA, device, "accept_versusmode3");
      if (!Check(g_offers == offers && Top() == (licensed ? kLocalMatchLobby : kVersusModeSelect), kNoOffer, where)) return false;
      if (!BackTo(versus, device, where) || !BackTo(multiplayer, device, where) || !BackTo(main, device, where)) return false;
    }
    return Check(g_offers == offers, kNoOffer, "ten visits") && Quiet("ten visits with Y");
  }

  // ---- What the log says about a visit to Online Match ----

  bool Enters(Device device, const std::string& where) {
    g_log.Clear();
    Press(kA, device, "accept_PlayerMatch");
    return Check(In("player_match_fsm") && Top() == kPlayerMatch, kReached, where) &&
           Check(g_log.With("online_match enter ").size() == 1 && g_log.With("online_match ended ").empty(), kReasonLogged,
                 where + ", entered");
  }
  bool Ended(const std::string& how, const std::string& where) const {
    const std::vector<std::string> ended = g_log.With("online_match ended ");
    const bool told = ended.size() == 1 && ended[0].starts_with("online_match ended " + how) && ended[0].ends_with(build.name);
    if (!Check(told, kReasonLogged, where + ": " + (ended.empty() ? "no line" : ended.back()))) return false;
    const std::string code = g_service->Profile().friend_code;
    const std::vector<std::string> lines = g_log.With("online_match ");
    return Check(std::ranges::none_of(lines, [&code](const std::string& line) { return !code.empty() && line.contains(code); }),
                 kNothingPrivate, where);
  }

  // No friends, nobody else in the lobby and no router that opens a port, as on the PC of the report.
  bool VisitsAreExplained() {
    for (const Device device : kDevices) {
      const std::string where = std::string("visit, ") + NameOf(device);
      if (!OpenMultiplayer(device, where) || !Enters(device, where)) return false;
      const Place player_match = At();
      const int popups = g_popups;
      Frames(kWaitFrames);
      if (!Check(At() == player_match && g_popups == popups, kStays, where)) return false;
      Press(kB, device);
      const Place multiplayer = At();
      if (!Check(In("multiplayer_game_fsm") && Top() == kMultiplayerGame, kReturns, where)) return false;
      if (!Ended("reason=player last_error=none service=online find=0 create=0 license=1 ", where)) return false;

      if (!Enters(device, where + ", both items")) return false;
      Press(kA, device, "accept_QuickMatch");
      if (!Check(Top() == kQuickMatch, kFindMatch, where)) return false;
      Press(kB, device);
      Press(kA, device, "accept_CreatePlayerMatch");
      if (!Check(Top() == kCreatePlayerMatch, kReached, where + ", Create Match")) return false;
      if (!BackTo(multiplayer, device, where + ", both items")) return false;
      if (!Ended("reason=player last_error=none service=online find=1 create=1 license=1 ", where + ", both items")) return false;

      if (!Enters(device, where + ", an error")) return false;
      Call(build.set_error, {ssf2t::kNetErrorCode, ssf2t::kPopupErrorLevel});
      Frames(40);
      if (!Check(In("error_message_fsm"), kErrorsShown, where)) return false;
      Press(kA, device);
      if (!BackTo(multiplayer, device, where + ", an error")) return false;
      if (!Ended("reason=player last_error=error_1 service=online ", where + ", an error")) return false;

      if (!Enters(device, where + ", the service goes")) return false;
      if (!Refuse(Refusal::kServiceAway, true)) return false;
      Frames(60);
      if (!BackTo(multiplayer, device, where + ", the service goes")) return false;
      const std::vector<std::string> away = g_log.With("online_match ended reason=player last_error=none ");
      if (!Check(away.size() == 1 && !away[0].contains("service=online"), kReasonLogged, where + ", the service goes")) return false;
      if (!RefusedOnce(device, multiplayer, where)) return false;
      if (!Check(g_log.With("online_match refused ").size() == 1 && g_log.With("online_match ended ").size() == 1, kReasonLogged,
                 where + ", refused")) {
        return false;
      }
      if (!Refuse(Refusal::kServiceAway, false) || !Enters(device, where + ", the service is back")) return false;
      if (!BackTo(multiplayer, device, where)) return false;

      if (!Opens(kVersusModeSelect, device, "accept_VersusModeSelect", where) || !BackTo(multiplayer, device, where)) return false;
      if (!Ended("reason=player ", where + ", Local Match after it") || !BackTo(main, device, where)) return false;
    }
    return true;
  }

  bool TenVisitsAreExplained() {
    g_log.Clear();
    return ManyVisits() && Check(g_log.With("online_match ended reason=player last_error=none ").size() == 10 &&
                                     g_log.With("online_match ended ").size() == 10,
                                 kReasonLogged, "ten visits");
  }

  // An error that takes the player out of the online menus.
  bool ThrownOutIsExplained() {
    const Device device = Device::kKeyboard;
    constexpr uint32_t kLeaveLevel = 300;
    if (!OpenMultiplayer(device, "thrown out") || !Enters(device, "thrown out")) return false;
    Call(build.set_error, {ssf2t::kNetErrorCode, kLeaveLevel});
    Frames(40);
    Press(kA, device);
    for (int i = 0; i < kQuietFrames && !In("gameflow_fsm"); ++i) Frame();
    return Check(In("gameflow_fsm"), kErrorsShown, "thrown out") &&
           Ended("reason=main_menu last_error=error_1 service=online ", "thrown out");
  }

  // The license is there when the sign-in is allowed and gone right after it.
  void TakeOnlineMatchAndLoseTheLicense(Device device) {
    g_log.Clear();
    base[build.full_version] = 1;
    g_license_goes = true;
    Press(kA, device, "accept_PlayerMatch");
    g_license_goes = false;
  }
  bool AllowedAndNotEntered() const {
    return g_log.With("online sign-in request branch=allow").size() == 1 && g_log.With("online sign-in request popup=none").size() == 1 &&
           g_log.With("online_match enter ").empty();
  }

  bool OfferAfterAnAllowedSignIn() {
    for (const Device device : kDevices) {
      const std::string where = std::string("shipped menus, ") + NameOf(device);
      if (!OpenMultiplayer(device, where)) return false;
      const Place multiplayer = At();
      for (const Button& button : {kB, kA}) {
        const std::string visit = where + ", " + button.name;
        TakeOnlineMatchAndLoseTheLicense(device);
        if (!Check(In("upsell_fsm") && Top() == kUpsell, kOfferAllowed, visit)) return false;
        if (!Check(AllowedAndNotEntered(), kReportLog, visit) || !Ended("reason=not_opened last_error=none service=online ", visit)) return false;
        const Place offer = At();
        const int popups = g_popups, commands = Commands();
        Frames(kWaitFrames);
        if (!Check(At() == offer, kOfferWaits, visit)) return false;
        Press(button, device);
        if (!Check(At() == multiplayer && g_popups == popups && Commands() == commands && g_marketplace == 0, kOfferLeaves, visit)) return false;
      }
      if (!BackTo(main, device, where)) return false;
    }
    return true;
  }

  // The same with the menus of today, which never get this far: the port starts nothing without a license.
  bool NoOfferAfterAnAllowedSignIn() {
    for (const Device device : kDevices) {
      const std::string where = std::string("the license goes, ") + NameOf(device);
      if (!OpenMultiplayer(device, where)) return false;
      const Place multiplayer = At();
      const int offers = g_offers, popups = g_popups;
      TakeOnlineMatchAndLoseTheLicense(device);
      if (!Check(g_offers == offers && g_popups == popups, kNoOffer, where)) return false;
      if (!Check(At() == multiplayer && AllowedAndNotEntered(), kReturns, where) || !BackTo(main, device, where)) return false;
      if (!Ended("reason=not_opened last_error=none service=online ", where)) return false;
    }
    return true;
  }

  // The items of the menus that need a license leave the player where they are.
  bool NothingForSale() {
    for (const Device device : kDevices) {
      const std::string where = std::string("no license, ") + NameOf(device);
      for (const char* item : {"accept_SinglePlayerGame", "accept_UnlockFullGame"}) {
        Press(kA, device, item);
        if (!Check(At() == main, kNoSale, where + ", " + item)) return false;
      }
      if (!OpenMultiplayer(device, where)) return false;
      const Place multiplayer = At();
      const int popups = g_popups;
      Press(kA, device, "accept_PlayerMatch");
      if (!Check(At() == multiplayer && g_popups == popups, kNoSale, where + ", Online Match")) return false;
      if (!BackTo(main, device, where) || !Quiet(where)) return false;
    }
    return true;
  }

  // ---- The menu files as the game reads them ----

  static void CountUnsafeMenus() {
    ssf2t::SetUnsafeMenuHandler([] { ++g_unsafe_menus; });
  }
  static void KeepText(PPCContext& ctx, uint8_t* base) {
    g_read = reinterpret_cast<const char*>(GuestHost(base, ctx.r4.u32));
    ctx.r3.u64 = ctx.r4.u32 + g_read.size();
  }
  // The position the parser returns, from the start of the game's own text.
  uint32_t Read(const std::string& text) const {
    auto& heap = g_runtime->GetGuestHeap();
    const uint32_t size = uint32_t(text.size() + 1), address = heap.SystemHeapAlloc(size);
    std::memcpy(GuestPtr(base, address), text.c_str(), size);
    PPCContext call = ctx;
    call.r3.u64 = 0;
    call.r4.u64 = address;
    ssf2t::SetGuestXmlAllocator(g_guest_memory ? nullptr : [](uint32_t) { return 0u; });
    ParseFlow(call, base, KeepText, build.name);
    ssf2t::SetGuestXmlAllocator(nullptr);
    heap.SystemHeapFree(address);
    return call.r3.u32 - address;
  }
  bool MenuFiles() {
    const auto documents = FlowDocuments(fs::path(SSF2T_SOURCE_DIR) / "game/extracted/flog_x360.fpg");
    for (const std::string_view name : ssf2t::kPurchaseFlows) {
      const auto document = documents.find(std::string(name));
      if (!Check(document != documents.end(), kSetup, std::string(name))) return false;
      for (const bool memory : {true, false}) {
        g_guest_memory = memory;
        const uint32_t end = Read(document->second);
        g_guest_memory = true;
        const bool changed = g_read != document->second;
        const bool safe = ssf2t::RemovePurchaseStates(g_read) == ssf2t::PurchaseRemoval::kNone;
        if (!Check(changed && safe && end == document->second.size(), kSafeWithoutMemory,
                   std::string(name) + (memory ? "" : ", no memory"))) {
          return false;
        }
      }
    }
    const std::string& whole = documents.at("upsell_fsm");
    const std::string cut_short = whole.substr(0, whole.rfind("</FSM>"));
    const int before = g_unsafe_menus;
    CountUnsafeMenus();
    for (int time = 0; time < 2; ++time) {
      Read(cut_short);
      if (!Check(g_read == cut_short && g_unsafe_menus == before + 1, kUnsafeEnds, "a file cut short")) return false;
    }
    return true;
  }
  static inline std::string g_read;

  // ---- Exit Game ----

  bool AsksToLeave(Device device, const std::string& where, int held = 2) {
    Press(kA, device, "accept_ReturnToArcade", held);
    return Check(In("upsell_fsm") && Top() == kConfirmation, kExitAsks, where);
  }
  bool Leaves(Device device, const std::string& where) {
    for (const bool yes : {false, true}) {
      if (!AsksToLeave(device, where)) return false;
      const int exits = g_exits, popups = g_popups;
      Press(kA, device, yes ? "accept_Yes" : "accept_No");
      if (!Check(At() == main && g_popups == popups && g_exits == exits + (yes ? 1 : 0), kExitLeaves,
                 where + (yes ? ", Yes" : ", No"))) {
        return false;
      }
    }
    return Quiet(where);
  }

  bool ExitGame() {
    for (const Device device : kDevices) {
      const std::string where = std::string("exit, ") + NameOf(device);
      if (!Leaves(device, where + ", online")) return false;
      if (!AsksToLeave(device, where + ", held", kQuietFrames)) return false;
      const int exits = g_exits;
      Press(kA, device, "accept_No", kQuietFrames);
      if (!Check(At() == main && g_exits == exits, kExitLeaves, where + ", No held")) return false;
    }
    return true;
  }

  bool ExitGameWhateverOnlineDoes() {
    for (const Device device : kDevices) {
      for (const Refusal refusal : kRefusals) {
        const std::string where = std::string("exit, ") + NameOf(refusal) + ", " + NameOf(device);
        if (!Refuse(refusal, true) || !Leaves(device, where)) return false;
        if (!OpenMultiplayer(device, where) || !RefusedOnce(device, At(), where)) return false;
        if (!BackTo(main, device, where) || !Leaves(device, where + ", after a refusal")) return false;
        if (!Refuse(refusal, false)) return false;
      }
      // The service drops and returns while the game asks.
      const std::string where = std::string("exit, reconnecting, ") + NameOf(device);
      if (!AsksToLeave(device, where)) return false;
      const Place asked = At();
      if (!Refuse(Refusal::kServiceAway, true) || !Refuse(Refusal::kServiceAway, false)) return false;
      if (!Check(At() == asked, kExitAsks, where)) return false;
      Press(kA, device, "accept_No");
      if (!Check(At() == main, kExitLeaves, where)) return false;

      const std::string invite = InviteArrives();
      if (!Leaves(device, std::string("exit, an invite waits, ") + NameOf(device))) return false;
      g_service->DeclineInvite(invite);
      if (!Quiet("a declined invite")) return false;
    }
    return ExitGameAfterOnline();
  }
  bool ExitGameAfterOnline() {
    const Device device = Device::kController;
    if (!OpenMultiplayer(device, "exit after online") || !OnlineMatch(device, kReached, "exit after online")) return false;
    return BackTo(main, device, "exit after online") && Leaves(device, "exit after online");
  }

  // ---- The end of an online match, in results_lobby.h ----

  bool ResultsAsHost();
  bool ResultsAsGuest();
  bool ResultsTwice();
  bool ResultsFought();
  bool ResultsFoughtTwice();
  bool ResultsOtherLeaves();
  bool ResultsNoRematch();
  bool ResultsConnectionLost();
  bool PlaysWithAFriend();  // in results_live.h

  // The window closes from the host's thread while the menus keep running.
  void StayInAPopup(std::atomic<bool>& open) {
    if (OpenMultiplayer(Device::kKeyboard, "window close")) {
      Refuse(Refusal::kNetwork, true);
      Press(kA, Device::kKeyboard, "accept_PlayerMatch");
      open = In("error_message_fsm");
    }
    while (open) {
      Frame();
      rex::kernel::KernelThread::SleepFor(std::chrono::milliseconds(1));
    }
  }
};

}  // namespace

#include "results_lobby.h"

#include "results_live.h"

namespace {

struct Scenario {
  const char* name;
  bool (Menus::*walk)();
  Session session = Session::kLicensed;
};
constexpr Scenario kPurchase{"the purchase screen", &Menus::PurchaseScreen, Session::kShipped};
constexpr Scenario kHeldPurchase{"Y held on the purchase screen", &Menus::HeldOnThePurchaseScreen,
                                 Session::kShipped};
constexpr Scenario kHeld{"held buttons", &Menus::HeldButtons};
constexpr Scenario kRefused{"a refused Online Match", &Menus::RefusedOnlineMatch};
constexpr Scenario kErrors{"the game's errors", &Menus::LegitimateErrors};
constexpr Scenario kService{"the service recovers", &Menus::ServiceRecovers};
constexpr Scenario kAnother{"another player asks", &Menus::AnotherPlayerAsks};
constexpr Scenario kLeaves{"the controller leaves and returns", &Menus::ControllerLeavesAndReturns};
constexpr Scenario kCancel{"cancelled attempts", &Menus::CancelledAttempts};
constexpr Scenario kInvites{"refused invites", &Menus::RefusedInvites};
constexpr Scenario kTwoInvites{"an invite during a refusal", &Menus::InviteDuringRefusal};
constexpr Scenario kVisits{"many visits", &Menus::ManyVisits};
constexpr Scenario kSingle{"Arcade and Training", &Menus::SinglePlayer};
constexpr Scenario kLocal{"Local Match", &Menus::LocalMatch};
constexpr Scenario kFind{"Find Match", &Menus::FindMatch};
constexpr Scenario kExit{"Exit Game", &Menus::ExitGame};
constexpr Scenario kExitOnline{"Exit Game, whatever online does", &Menus::ExitGameWhateverOnlineDoes};
constexpr Scenario kFiles{"the menu files", &Menus::MenuFiles};
constexpr Scenario kOtherSingle{"another layout, Arcade and Training", &Menus::SinglePlayer, Session::kOtherLayout};
constexpr Scenario kOtherLocal{"another layout, Local Match", &Menus::LocalMatch, Session::kOtherLayout};
constexpr Scenario kOtherVisits{"another layout, many visits", &Menus::ManyVisits, Session::kOtherLayout};
constexpr Scenario kOtherExit{"another layout, Exit Game", &Menus::ExitGame, Session::kOtherLayout};
constexpr Scenario kUnsold{"no license, nothing for sale", &Menus::NothingForSale, Session::kUnlicensed};
constexpr Scenario kUnsoldLocal{"no license, Local Match", &Menus::LocalMatch, Session::kUnlicensed};
constexpr Scenario kUnsoldExit{"no license, Exit Game", &Menus::ExitGame, Session::kUnlicensed};
constexpr Scenario kScenarios[] = {kHeld,       kRefused, kErrors, kService,  kAnother,      kLeaves,     kCancel,
                                   kInvites,    kTwoInvites, kVisits, kSingle, kLocal,       kFind,       kExit,
                                   kExitOnline, kFiles,   kOtherSingle, kOtherLocal, kOtherVisits, kOtherExit,
                                   kUnsold,     kUnsoldLocal, kUnsoldExit, kPurchase, kHeldPurchase};

constexpr Scenario kOffer{"Y on the screen that lists what the full game adds", &Menus::OfferFromMultiplayer, Session::kShipped};
constexpr Scenario kPlainY{"Y on the way online", &Menus::YOnTheWayOnline};
constexpr Scenario kUnsoldY{"no license, Y on the way online", &Menus::YOnTheWayOnline, Session::kUnlicensed};
constexpr Scenario kNewsReport[] = {kPlainY, kUnsoldY, kOffer};

constexpr Scenario kExplained{"what the log says of a visit", &Menus::VisitsAreExplained};
constexpr Scenario kTenExplained{"what the log says of ten visits", &Menus::TenVisitsAreExplained};
constexpr Scenario kThrownOut{"what the log says when an error ends the visit", &Menus::ThrownOutIsExplained};
constexpr Scenario kLicenseGoes{"the license goes after the sign-in", &Menus::NoOfferAfterAnAllowedSignIn, Session::kUnlicensed};
constexpr Scenario kOfferAllowedIn{"the offer after an allowed sign-in", &Menus::OfferAfterAnAllowedSignIn, Session::kShipped};
constexpr Scenario kOnlineReport[] = {kExplained, kTenExplained, kThrownOut, kLicenseGoes, kOfferAllowedIn};

constexpr Scenario kResultsHost{"the results of the host's matches", &Menus::ResultsAsHost};
constexpr Scenario kResultsGuest{"the results of the guest's matches", &Menus::ResultsAsGuest};
constexpr Scenario kResultsTwo{"the results of two matches", &Menus::ResultsTwice};
constexpr Scenario kResultsOther{"the other player leaves on the results", &Menus::ResultsOtherLeaves};
constexpr Scenario kResultsRefused{"a refused rematch", &Menus::ResultsNoRematch};
constexpr Scenario kResultsLost{"the connection is lost on the results", &Menus::ResultsConnectionLost};
constexpr Scenario kResultsReport[] = {kResultsHost, kResultsGuest, kResultsOther, kResultsRefused, kResultsLost};

constexpr Scenario kFought{"matches the game fights, their results and the lobby", &Menus::ResultsFought};
constexpr Scenario kFoughtTwo{"two matches the game fights", &Menus::ResultsFoughtTwice};
constexpr Scenario kFoughtReport[] = {kFought};

constexpr Scenario kLiveReport[] = {{"matches with a friend", &Menus::PlaysWithAFriend}};

struct Report {
  const char* option;
  const char* folder;
  std::span<const Scenario> scenarios;
};
constexpr Report kReports[] = {{"--report=SSF2-EU6TA6", "news", kNewsReport}, {"--report=SSF2-7365LS", "online", kOnlineReport},
                                {"--report=results", "results", kResultsReport}, {"--report=fought", "fought", kFoughtReport}};
std::span<const Scenario> g_scenarios = kScenarios;

// A walk ends at its first failed check, which has to be the one named here.
struct Counterproof {
  DefectCase<Defect> proof;
  Scenario scenario;
  bool restarts = false;  // the menus are read when the title starts, so the defect needs a start of its own
};
const Counterproof kCounterproofs[] = {
    {{Defect::kPurchasePopupReturns, "purchase-popup-returns", {kBuyReturns}, {}}, kPurchase},
    {{Defect::kPopupReturnsLater, "popup-returns-later", {kQuiet}, {}}, kPurchase},
    {{Defect::kBackIgnored, "back-ignored", {kBackLeaves}, {}}, kPurchase},
    {{Defect::kErrorNotHandled, "error-not-handled", {kRefusalOnce}, {}}, kRefused},
    {{Defect::kLegitimateErrorSuppressed, "legitimate-error-suppressed", {kErrorsShown}, {}}, kErrors},
    {{Defect::kHeldButtonReopens, "held-button-reopens", {kOnce}, {}}, kHeld},
    {{Defect::kRefusalOutlivesReconnection, "refusal-outlives-reconnection", {kRecovered}, {}}, kService},
    {{Defect::kCancelBlocksRetry, "cancel-blocks-retry", {kRetry}, {}}, kCancel},
    {{Defect::kRefusedInviteStays, "refused-invite-stays", {kInviteDropped}, {}}, kInvites},
    {{Defect::kNewInviteDropped, "new-invite-dropped", {kNewInviteKept}, {}}, kTwoInvites},
    {{Defect::kPurchaseFlowsLeft, "purchase-flows-left", {kNoSale}, {}}, kUnsold, true},
    {{Defect::kExitStillSells, "exit-still-sells", {kExitAsks}, {}}, kUnsoldExit, true},
    {{Defect::kMarketplaceAfterSignIn, "marketplace-after-sign-in", {kNoMarketplace}, {}}, kVisits},
    {{Defect::kOnlineErrorSells, "online-error-sells", {kToldOnline}, {}}, kRefused},
    {{Defect::kPurchasePopupReturns, "news-popup-returns", {kOfferReturns}, {}}, kOffer},
    {{Defect::kLocalMatchStillSells, "news-returns", {kNoOffer}, {}}, kUnsoldY, true},
    {{Defect::kRefusalOutlivesReconnection, "online-stays-closed", {kReached}, {}}, kPlainY},
    {{Defect::kOfferAfterSignIn, "offer-after-sign-in", {kNoOffer}, {}}, kLicenseGoes, true},
    {{Defect::kAcceptedStaysClosed, "accepted-stays-closed", {kReached}, {}}, kExplained},
    {{Defect::kLiveIgnored, "live-ignored", {kReached}, {}}, kExplained},
    {{Defect::kReturnsByItself, "returns-by-itself", {kStays}, {}}, kExplained},
    {{Defect::kReturnReasonLost, "return-reason-lost", {kReasonLogged}, {}}, kExplained},
    {{Defect::kResultsIgnored, "results-ignored", {kCountedOnce}, {}}, kResultsTwo},
    {{Defect::kResultTwice, "result-twice", {kCountedOnce}, {}}, kResultsTwo},
    {{Defect::kWrongWinner, "wrong-winner", {kRightWinner}, {}}, kResultsTwo},
    {{Defect::kSecretLost, "secret-lost", {kRightFighter}, {}}, kResultsTwo},
    {{Defect::kLobbyNotRestored, "lobby-not-restored", {kLobbyBack}, {}}, kResultsTwo},
    {{Defect::kSessionKept, "session-kept", {kNothingOld}, {}}, kResultsTwo},
    {{Defect::kRematchKeepsState, "rematch-keeps-state", {kStartsClean}, {}}, kResultsTwo},
    {{Defect::kNextMatchBlocked, "next-match-blocked", {kNextMatch}, {}}, kResultsTwo},
    {{Defect::kResultsIgnored, "fought-results-ignored", {kCountedOnce}, {}}, kFoughtTwo},
    {{Defect::kWrongWinner, "fought-wrong-winner", {kRightWinner}, {}}, kFoughtTwo},
    {{Defect::kWinnerStays, "fought-winner-stays", {kResultsShown}, {}}, kFoughtTwo},
    {{Defect::kFadeKept, "fought-fade-kept", {kSameEnd}, {}}, kFoughtTwo},
};
const Counterproof* g_case = nullptr;
int g_baseline_failures = 0;

Menus* g_menus = nullptr;
std::atomic<bool> g_finished{false};
std::atomic<bool> g_popup_open{false};
size_t g_walked = 0;

// How far the process that closes its window got, for the one that started it.
fs::path g_facts;
constexpr const char* kStages[] = {"started", "menu", "popup", "closing"};
void Reached(const char* stage) {
  static std::string reached;
  if (g_facts.empty()) return;
  reached += std::string(stage) + "=1\n";
  WriteText(g_facts, reached);
}

bool Walk(Menus& menus, const Scenario& scenario) {
  std::printf("%s\n", scenario.name);
  SetCrashScene(std::string(g_build->name) + ", " + scenario.name);
  const bool walked = (menus.*scenario.walk)() && menus.Check(g_marketplace == 0, kNoMarketplace, scenario.name);
  g_walked += walked;
  return walked;
}

// False when the menus fail without the defect.
bool BringInTheDefect() {
  if (g_failures || !g_walked) return false;
  std::printf("with the defect %s\n", g_case->proof.name);
  g_menu_defect = g_case->proof.defect;
  g_defective = true;
  return true;
}

void WalkMenus(Menus& menus) {
  const bool started = menus.Start();
  if (!g_defective) g_baseline_failures = g_failures;
  if (!started || !menus.Check(g_unsafe_menus == 0, kUnsafeEnds, "the menus of this session")) return;
  if (!g_facts.empty()) {
    Reached("menu");
    return menus.StayInAPopup(g_popup_open);
  }
  if (!g_case) {
    for (const Scenario& scenario : g_scenarios) {
      if (scenario.session == g_session && !Walk(menus, scenario)) return;
    }
    return;
  }
  Walk(menus, g_case->scenario);
  if (g_defective) return;
  g_baseline_failures = g_failures;
  if (g_case->restarts || !BringInTheDefect()) return;
  Walk(menus, g_case->scenario);
}

void RunInsteadOfTheGame(PPCContext& ctx, uint8_t* base) {
  Menus menus{ctx, base};
  g_menus = &menus;
  g_describe = [] { return g_menus->Describe(); };
  WalkMenus(menus);
  g_describe = nullptr;
  g_finished = true;
  for (;;) rex::kernel::KernelThread::SleepFor(std::chrono::milliseconds(5));
}

bool Prepare(const fs::path& game, const fs::path& install, bool update) {
  if (!MakeInstall(game, install, update)) return false;
  std::error_code ec;
  fs::create_hard_link(game / "flog_x360.fpg", install / "flog_x360.fpg", ec);
  if (ec) fs::create_symlink(game / "flog_x360.fpg", install / "flog_x360.fpg", ec);
  if (g_session >= Session::kUnlicensed) WriteText(install / ssf2t::kLicenseRecord, "license_mask=0\n");
  g_screens.clear();
  g_animations.clear();
  g_open_files.clear();
  g_lobby_open = false;
  g_lobby_memory = 0;
  g_finished = false;
  return !ec;
}

// One run of the title, started as the app starts it. The app refuses an install without a license, whose session is then
// started past that refusal.
bool RunSession(rex::kernel::RecompiledModule& code, const fs::path& install) {
  auto runtime = MakeTitleRuntime(code);
  const std::u8string root = install.u8string();
  if (!runtime || !runtime->GetTitlePaths().game_root.SetText(rex::SettingLayer::kRuntime,
                                                              std::string(root.begin(), root.end()))) {
    return false;
  }
  g_runtime = runtime.get();
  const auto launch = [&runtime] {
    auto result = runtime->Load();
    SetCrashScene("the game's own startup, before its main");
    return result ? runtime->Launch() : std::move(result);
  };
  g_unsafe_menus = 0;
  Menus::CountUnsafeMenus();
  bool refused = false;
  auto started = ssf2t::StartTitle(install, launch, [&refused](const ssf2t::GameCheck&) -> rex::Result<void> {
    refused = true;
    return rex::Err(rex::ErrorCategory::kRuntime, "the install was refused");
  });
  if (g_session >= Session::kUnlicensed) {
    Expect(refused, kNotStarted, g_build->name);
    if (!refused) return false;
    started = launch();
  }
  if (!started) {
    std::printf("%s\n", started.error().message.c_str());
    return false;
  }
  Reached("started");
  while (!g_finished && !g_popup_open) std::this_thread::sleep_for(std::chrono::milliseconds(5));
  if (g_popup_open) {
    Reached("popup");
    Reached("closing");
    // What the app does when its window is closed.
    ssf2t::DiscardSessionLogBeforeHardExit();
    ssf2t::HardExit(0);
  }
  runtime->Unload(rex::kernel::TitleUnloadReason::kAppStop);
  return true;
}

constexpr char kDefectOption[] = "--defect=", kWindowOption[] = "--close-window=";

void CloseTheWindow(const std::string& mode, const fs::path& folder) {
  const fs::path facts = folder / "closed.txt";
  std::error_code ec;
  fs::create_directories(folder, ec);
  fs::remove(facts, ec);
  ProcessTree game({mode, kWindowOption + facts.string()});
  WaitUntil([&game] { return game.Ended().has_value(); }, std::chrono::minutes(3));
  const std::optional<int> code = game.Ended();
  auto reached = ReadFacts(facts);
  std::string where = mode + ", exit code " + (code ? std::to_string(*code) : "none");
  const auto missed = std::ranges::find_if(kStages, [&reached](const char* stage) { return reached[stage] != 1; });
  const bool every_stage = missed == std::end(kStages);
  if (!every_stage) where += std::string(", never got to: ") + *missed;
  const bool ended = WaitUntil([&game] { return game.Running() == 0; }, std::chrono::seconds(10));
  if (!ended) where += ", processes left";
  Expect(code == 0 && every_stage && ended, kWindowCloses, where);
}

}  // namespace

namespace ssf2t {

#ifndef SSF2T_LIVE_MATCH
online::OnlineService& Online() { return *g_service; }
bool character::UltraFightersEnabled() { return true; }
#endif

// The lobby's packet log is not part of this test.
void ResetLobbyTelemetry() {}

}  // namespace ssf2t

int main(int argc, char** argv) {
  NoCrashDialogs();
  SetCrashScene("the start of the runtime");
  KeepCrashScene();
  const std::string mode = argc > 1 ? argv[1] : "", option = argc > 2 ? argv[2] : "";
  if (mode == "base013") g_build = &kBase013;
  if (mode == "tu023") g_build = &kTitleUpdate023;
  for (const Counterproof& known : kCounterproofs) {
    if (option == std::string(kDefectOption) + known.proof.name) g_case = &known;
  }
  if (g_live) {
    if (const int code = g_live->open(argc, argv)) return code;
    g_scenarios = kLiveReport;
  }
  if (option.starts_with(kWindowOption)) g_facts = option.substr(std::strlen(kWindowOption));
  const bool window_closes = !g_facts.empty();
  const auto report = std::ranges::find_if(kReports, [&option](const Report& known) { return option == known.option; });
  const bool one_report = g_live || report != std::end(kReports);
  if (one_report && !g_live) g_scenarios = report->scenarios;
  if (!g_build || (!g_live && (argc > 3 || (argc > 2 && !g_case && !window_closes && !one_report)))) {
    std::printf("usage: %s base013|tu023 [%s | %s | %s | %s<name>], where <name> is one of:\n", argv[0], kReports[0].option,
                kReports[1].option, kReports[2].option, kDefectOption);
    for (const Counterproof& known : kCounterproofs) std::printf("  %s\n", known.proof.name);
    return 2;
  }

  const bool update = g_build == &kTitleUpdate023;
  const fs::path game = fs::path(SSF2T_SOURCE_DIR) / "game/extracted";
  if (!GameFilesAreHere(game, update) || !g_archive.Open(game / "flog_x360.fpg")) {
    std::printf("not run: the game files are not on this machine\n");
    if (g_live) g_live->say("@no_game_files");
    return 77;
  }

  const std::string player = g_live ? "-" + g_live->name() : "";
  InputApp app(("ssf2t_menu_engine_tests" + player).c_str());
  if (!app.Start() || !rex::ppc::AddRecompiledCode(REX_RECOMPILED_CODE())) return SetupFailed("runtime modules");
  g_input = &app.input();
  const auto log_guard = REX_LOGGER().AddSink(g_log);
  if (g_live) g_service = &ssf2t::Online();
  else StartService();
  const fs::path folder = rex::platform::GetExecutableFolder() / "menu-engine-tmp";
  const char* run = g_case ? g_case->proof.name : window_closes ? "window" : g_live ? "live" : one_report ? report->folder : "none";
  const fs::path install = folder / (mode + "-" + run + player + (g_live ? "-" + RunTag() : ""));

  FailIfStuck(std::chrono::seconds(window_closes ? 150 : g_live ? 900 : 540));
  for (const Session session : {Session::kLicensed, Session::kOtherLayout, Session::kUnlicensed, Session::kShipped}) {
    const bool wanted = g_case          ? g_case->scenario.session == session
                        : window_closes ? session == Session::kLicensed
                                        : std::ranges::contains(g_scenarios, session, &Scenario::session);
    if (!wanted) continue;
    g_session = session;
    do {
      if (!Prepare(game, install, update)) return SetupFailed("an install of the game");
      if (!RunSession(ssf2t::GuestImage(g_build->guest), install)) return SetupFailed("the title did not start");
    } while (g_case && g_case->restarts && !g_defective && BringInTheDefect());
  }
  rex::GetSettingsRegistry().Unregister(ssf2t::Settings());
  if (g_live) g_live->close();
  Expect(app.Shutdown() == 0, kSetup, "the app shuts down cleanly");
  g_own_service.reset();
  if (!g_case && !window_closes) {
    Expect(g_walked == g_scenarios.size(), kSetup, mode + ", every scenario ran");
    if (!one_report) CloseTheWindow(mode, folder / (mode + "-closed"));
  }

  std::printf("%s: %d checks, %d failures\n", mode.c_str(), g_checks, g_failures);
  if (g_live) {
    std::error_code ignored;
    fs::remove_all(install, ignored);
    if (g_failures == 0) g_live->say("@bye");
  }
  return Verdict(g_case ? &g_case->proof : nullptr, g_baseline_failures);
}
