#include <cstring>
#include <string>
#include <string_view>

#include <rex/logging/log_category.h>
#include <rex/ppc/hook.h>

#include "character/character_moves.h"
#include "character/evil_ryu_results.h"
#include "character/ultra_ending.h"
#include "character/ultra_fighters.h"
#include "character/versus_cpu.h"
#include "guest_memory.h"
#include "menu_documents.h"
#include "online_match_visit.h"
#include "online_menu.h"
#include "player_match_guest.h"
#include "skip_intro.h"
#include "title_update_image.h"

namespace {

uint8_t* GuestPtr(uint8_t* base, uint32_t address) { return const_cast<uint8_t*>(ssf2t::GuestHost(base, address)); }

bool g_multiplayer_patched = false;
bool g_in_multiplayer = false;
bool g_in_game_lobby = false;

bool StartsLikeScreenSet(const char* text) {
  for (int i = 0; i < 8 && text[i]; ++i) {
    if (text[i] == '<') return std::strncmp(text + i, "<UIScreenSet>", 13) == 0;
  }
  return false;
}

// A script document opens with the XML declaration, then <scripts>.
bool StartsLikeScripts(const char* text) {
  constexpr size_t kHead = 128;
  const void* end = std::memchr(text, '\0', kHead);
  const size_t size = end ? size_t(static_cast<const char*>(end) - text) : kHead;
  return std::string_view(text, size).find("<scripts>") != std::string_view::npos;
}

bool StartsLikeDescriptors(const char* text) {
  constexpr std::string_view kOpen = "<UIElementDescriptors>";
  return std::strncmp(text, kOpen.data(), kOpen.size()) == 0;
}

void LogMultiplayerItems(const char* guest) {
  const int removed = g_multiplayer_patched ? 0 : 1;
  REXLOG_INFO("multiplayer menu items local=1 online=1 ranked={} tournament={} guest={}", removed, removed,
              guest);
}

template <typename G>
struct OnlineMenuHooks {
  // TiXmlDocument::Parse(this, text, location, encoding).
  static void ParseXml(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
    const uint32_t text = ctx.r4.u32;
    const char* guest_text = text ? reinterpret_cast<const char*>(GuestPtr(base, text)) : nullptr;
    if (guest_text && StartsLikeScreenSet(guest_text)) {
      const auto patch = ssf2t::PatchScreenSet(guest_text);
      std::string moves_xml = patch ? patch->xml : std::string(guest_text);
      const bool ultra = ssf2t::character::UltraFightersEnabled();
      const bool moves = ultra && ssf2t::character::PatchCharacterMovesScreen(moves_xml);
      const bool results = ultra && ssf2t::character::PatchResultsScreen(moves_xml);
      const bool ending = ultra && ssf2t::character::PatchEndingScreen(moves_xml);
      if (moves || results || ending) {
        REXLOG_INFO("ultra fighter screens patched moves={} results={} ending={} guest={}", moves, results, ending,
                    G::kName);
      }
      if ((!patch && !moves && !results && !ending) || !ssf2t::ParseGuestXml(ctx, base, original, moves_xml)) {
        REXLOG_INFO("multiplayer menu layout original guest={}", G::kName);
        original(ctx, base);
        return;
      }
      if (!patch) return;
      g_multiplayer_patched = patch->multiplayer;
      LogMultiplayerItems(G::kName);
      REXLOG_INFO("online_match menu items find=1 custom={} create=1 guest={}",
                  patch->player_match ? 0 : 1, G::kName);
      REXLOG_INFO("create_player_match players control removed={} guest={}", patch->create_match,
                  G::kName);
      REXLOG_INFO("leaderboards menu entry removed main={} pause={} training_pause={} guest={}", patch->main_menu,
                  patch->pause_menu, patch->pause_training, G::kName);
      REXLOG_INFO("network smoothing row removed={} reason=the port's rollback sets its own delay guest={}",
                  patch->network_smoothing, G::kName);
      return;
    }
    if (guest_text && StartsLikeScripts(guest_text)) {
      const auto patch = ssf2t::PatchLobbyScripts(guest_text);
      std::string scripts = patch ? patch->xml : std::string(guest_text);
      const bool ultra = ssf2t::character::UltraFightersEnabled();
      const bool moves = ultra && ssf2t::character::PatchCharacterMovesScripts(scripts);
      const bool results = ultra && ssf2t::character::PatchResultsScripts(scripts);
      const bool lobby_input = ssf2t::character::PatchLobbyCpuScript(scripts);
      const bool lobby_footer = ssf2t::character::PatchLobbyFooterScript(scripts);
      const bool versus_cpu = lobby_input || lobby_footer;
      if ((patch || moves || results || versus_cpu) && ssf2t::ParseGuestXml(ctx, base, original, scripts)) {
        if (patch) {
          REXLOG_INFO("game_lobby actions removed gamer_card={} players_list={} slot_help={} guest={}",
                      patch->gamer_card, patch->players_list, patch->slot_help, G::kName);
        }
        REXLOG_INFO("scripts patched moves={} results={} versus_cpu={} guest={}", moves, results, versus_cpu,
                    G::kName);
        return;
      }
    }
    if (guest_text && ssf2t::character::UltraFightersEnabled() && StartsLikeDescriptors(guest_text)) {
      std::string descriptors = guest_text;
      const bool grid = ssf2t::character::PatchResultsGrid(descriptors);
      const bool animations = ssf2t::character::PatchResultsAnimations(descriptors);
      const bool ending = ssf2t::character::PatchEndingAnimations(descriptors);
      if ((grid || animations || ending) && ssf2t::ParseGuestXml(ctx, base, original, descriptors)) {
        REXLOG_INFO("ultra fighter descriptors patched grid={} animations={} ending={} guest={}", grid, animations,
                    ending, G::kName);
        return;
      }
    }
    if (!ssf2t::ParseMenuFlow(ctx, base, original, G::kName)) original(ctx, base);
  }

  static void LoadHelpText(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
    original(ctx, base);
    const ssf2t::HelpTextPatch patch = ssf2t::PatchHelpText(base + G::kHelpTextTable);
    REXLOG_INFO("multiplayer menu help rows multiplayer={} player_match={} create_player_match={} guest={}",
                patch.multiplayer, patch.player_match, patch.create_match, G::kName);
    REXLOG_INFO("leaderboards menu help rows main={} pause={} training_pause={} guest={}", patch.main_menu,
                patch.pause_menu, patch.pause_training, G::kName);
    REXLOG_INFO("network smoothing help row removed={} guest={}", patch.network_smoothing, G::kName);
  }

  // Runs on each help-bar refresh; logs only when the Multiplayer or Game Lobby screen becomes the current one.
  static void ScreenMainText(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
    original(ctx, base);
    const uint32_t multiplayer = ssf2t::HelpTextScreenText(base + G::kHelpTextTable, ssf2t::kMultiplayerScreen);
    const bool in_multiplayer = multiplayer && ctx.r3.u32 == multiplayer;
    if (in_multiplayer && !g_in_multiplayer) {
      REXLOG_INFO("multiplayer menu enter guest={}", G::kName);
      LogMultiplayerItems(G::kName);
    }
    g_in_multiplayer = in_multiplayer;
    ssf2t::NoteMenuScreen(in_multiplayer, G::kName);
    const uint32_t lobby = ssf2t::HelpTextScreenText(base + G::kHelpTextTable, ssf2t::kGameLobbyScreen);
    const bool in_lobby = lobby && ctx.r3.u32 == lobby;
    if (in_lobby != g_in_game_lobby) {
      REXLOG_INFO("post_fight game_lobby {} guest={}", in_lobby ? "entered" : "left", G::kName);
    }
    g_in_game_lobby = in_lobby;
  }
};

static_assert(ssf2t::Base013SkipIntro::kXmlDocumentParse == ssf2t::Base013PlayerMatch::kXmlDocumentParse);
static_assert(ssf2t::TitleUpdate023SkipIntro::kXmlDocumentParse == ssf2t::TitleUpdate023PlayerMatch::kXmlDocumentParse);

using Base = OnlineMenuHooks<ssf2t::Base013PlayerMatch>;
using Update = OnlineMenuHooks<ssf2t::TitleUpdate023PlayerMatch>;

}  // namespace

REX_EXTERN(__imp__base013_sub_82416E80);
REX_EXTERN(__imp__base013_sub_823D4150);
REX_EXTERN(__imp__base013_sub_823D44F8);
REX_HOOK_RAW(base013_sub_82416E80) { Base::ParseXml(ctx, base, __imp__base013_sub_82416E80); }
REX_HOOK_RAW(base013_sub_823D4150) { Base::LoadHelpText(ctx, base, __imp__base013_sub_823D4150); }
REX_HOOK_RAW(base013_sub_823D44F8) { Base::ScreenMainText(ctx, base, __imp__base013_sub_823D44F8); }

#if SSF2T_TITLE_UPDATE_IMAGE
REX_EXTERN(__imp__tu023_sub_82417548);
REX_EXTERN(__imp__tu023_sub_823D4820);
REX_EXTERN(__imp__tu023_sub_823D4BC8);
REX_HOOK_RAW(tu023_sub_82417548) { Update::ParseXml(ctx, base, __imp__tu023_sub_82417548); }
REX_HOOK_RAW(tu023_sub_823D4820) { Update::LoadHelpText(ctx, base, __imp__tu023_sub_823D4820); }
REX_HOOK_RAW(tu023_sub_823D4BC8) { Update::ScreenMainText(ctx, base, __imp__tu023_sub_823D4BC8); }
#endif
