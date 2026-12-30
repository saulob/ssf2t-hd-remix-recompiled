#pragma once

// The end of an online match in the game's own menus, for menu_engine_tests.cpp: the lobby, the start of a match, its
// result, the Results screen, the way back to the lobby and the next match. The menu flows, the message handler, the
// slots, the match record, the screens after a fight and the start and end of a match are the game's. The fight, the
// drawing and the other player are not: the walk writes what the fight and the network would have left, except in the
// program that links results_fight.cpp, where the game also fights the match.

GAME_FUNCTION(823C56E8, 823C5D10)
GAME_FUNCTION(8224ACF8, 8224AD40)
GAME_FUNCTION(823EB9B0, 823EC0A0)
GAME_FUNCTION(8223DCF0, 8223DE18)
GAME_FUNCTION(824246D0, 82424E30)
GAME_FUNCTION(823C2200, 823C27A8)
GAME_FUNCTION(823BDA08, 823BD9C0)
GAME_FUNCTION(823C7C40, 823C8238)
GAME_FUNCTION(823C05E0, 823C0A98)
GAME_FUNCTION(82422A78, 82423268)
GAME_FUNCTION(82452338, 82452E78)
GAME_FUNCTION(823C7C58, 823C8250)
GAME_FUNCTION(82421CC8, 82422488)

namespace {

struct ResultsBuild {
  PPCFunc *handle_message, *match_over, *fight_screens, *leave_fight, *insert_player, *in_lobby, *players, *game_started, *ready_up;
  PPCFunc *own_player, *own_slot, *can_start, *is_first;  // the steps of ToggleReady, read in a failure
  uint32_t winner, characters[2], work, fight_memory, more_fight_memory, state_word;
  uint32_t local_records, session_records, shown_records, record_bytes, record_texts;
  uint32_t slots, own_address, mode;
};
const ResultsBuild kResultsBase013{
    base013_sub_823C56E8, base013_sub_8224ACF8, base013_sub_8223DCF0, base013_sub_823EB9B0, base013_sub_824246D0,
    base013_sub_823C2200, base013_sub_823BDA08, base013_sub_823C7C40,
    base013_sub_823C05E0, base013_sub_82422A78, base013_sub_82452338, base013_sub_823C7C58, base013_sub_82421CC8,
    0x83C133F4, {0x83C133F0, 0x83C133EC}, 0x83CD52DC, 0x83E09CC0, 0x83E09CC4, 0x83C1A820,
    0x83C235D0, 0x83C23A90, 0x83C22248, 608, 444, 0x8481A240, 0x847D2408, 0x83CA294F};
const ResultsBuild kResultsTitleUpdate023{
    tu023_sub_823C5D10, tu023_sub_8224AD40, tu023_sub_8223DE18, tu023_sub_823EC0A0, tu023_sub_82424E30,
    tu023_sub_823C27A8, tu023_sub_823BD9C0, tu023_sub_823C8238,
    tu023_sub_823C0A98, tu023_sub_82423268, tu023_sub_82452E78, tu023_sub_823C8250, tu023_sub_82422488,
    0x83C13474, {0x83C13470, 0x83C1346C}, 0x83CD57F4, 0x83E0A1D8, 0x83E0A1DC, 0x83C1A8A0,
    0x83C23690, 0x83C23DC8, 0x83C222C8, 616, 448, 0x8481A760, 0x847D2928, 0x83CA2E67};

// The texts of the score, which the game takes when it starts its network. The start of these tests leaves that out.
void GiveTheRecordsTheirTexts(uint8_t* base, const ResultsBuild& game) {
  constexpr uint32_t kPlayers = 8, kSides = 2, kTexts = 34, kTextBytes = 12;
  constexpr uint32_t kBytes = (kPlayers + kSides) * kTexts * kTextBytes;
  uint32_t text = g_runtime->GetGuestHeap().SystemHeapAlloc(kBytes);
  std::memset(GuestPtr(base, text), 0, kBytes);
  const auto give = [&](uint32_t records, uint32_t count) {
    for (uint32_t i = 0; i < count * kTexts; ++i, text += kTextBytes) {
      const uint32_t record = records + i / kTexts * game.record_bytes;
      StoreBE32(GuestPtr(base, record + game.record_texts), i % kTexts * 4, text);
    }
  };
  give(game.session_records, kPlayers);
  give(game.local_records, kSides);
}

struct Fighter {
  const char* name;
  uint32_t guest;
  character::FighterIdentity identity = character::FighterIdentity::kGuest;
  int book = -1;  // of an extra fighter
};
const Fighter kRyuPlays{"Ryu", character::kRyuGuestCharacter};
const Fighter kKenPlays{"Ken", character::kKenGuestCharacter};
const Fighter kAkumaPlays{"Akuma", character::kAkumaGuestCharacter};
const Fighter kEvilPlays{"Evil Ryu", character::kRyuGuestCharacter, character::FighterIdentity::kEvilRyu, 0};
const Fighter kViolentPlays{"Violent Ken", character::kKenGuestCharacter, character::FighterIdentity::kViolentKen, 1};

constexpr int kDraw = -1;

#define OUT_AT_THE_END(base013, tu023)                                                                       \
  REX_EXTERN(__imp__base013_sub_##base013);                                                                  \
  REX_EXTERN(__imp__tu023_sub_##tu023);                                                                      \
  REX_HOOK_RAW(base013_sub_##base013) { if (!g_fight_ends) __imp__base013_sub_##base013(ctx, base); }        \
  REX_HOOK_RAW(tu023_sub_##tu023) { if (!g_fight_ends) __imp__tu023_sub_##tu023(ctx, base); }

}  // namespace

OUT_AT_THE_END(823CE430, 823CEA10)
OUT_AT_THE_END(8237EBA0, 8237EC70)
OUT_AT_THE_END(821E4FF0, 821E5110)

// The screens of a real fight wait for the game's tasks, some of them inside the frame pump. Told that the frame draws
// nothing, the pump runs the tasks itself.
#define TASKS_OF_A_FIGHT(name)  \
  REX_EXTERN(__imp__##name);    \
  REX_HOOK_RAW(name) { if (!g_fight_ends || g_fight_runs) __imp__##name(ctx, base); }
#define NOT_DRAWN(name)         \
  REX_EXTERN(__imp__##name);    \
  REX_HOOK_RAW(name) { if (!g_fight_ends && !g_fight_runs) __imp__##name(ctx, base); }

TASKS_OF_A_FIGHT(base013_sub_823A9968)
TASKS_OF_A_FIGHT(tu023_sub_823A9958)
NOT_DRAWN(base013_sub_823EDB18)
NOT_DRAWN(tu023_sub_823EE208)
#ifndef SSF2T_LIVE_MATCH  // netplay_hook.cpp has these there
namespace { int g_pumps = 0; }
#define FRAME_PUMP(name)        \
  REX_EXTERN(__imp__##name);    \
  REX_HOOK_RAW(name) {          \
    ++g_pumps;                  \
    if (!g_fight_ends || g_fight_runs) __imp__##name(ctx, base); \
    --g_pumps;                  \
  }
#define NET_ACTIVE(name)        \
  REX_EXTERN(__imp__##name);    \
  REX_HOOK_RAW(name) {          \
    __imp__##name(ctx, base);   \
    if (g_fight_runs && g_pumps > 0) ctx.r3.u64 = 1; \
  }
FRAME_PUMP(base013_sub_82252B90)
FRAME_PUMP(tu023_sub_82252BD8)
NET_ACTIVE(base013_sub_8241CC08)
NET_ACTIVE(tu023_sub_8241D2E0)
#endif

namespace {

struct Match {
  Fighter fighters[2];
  int winner;
  FightEnd end = FightEnd::kKnockout;
};

class ResultsWalk {
 public:
  explicit ResultsWalk(Menus& menus)
      : menus_(menus), game_(g_build == &kTitleUpdate023 ? kResultsTitleUpdate023 : kResultsBase013) {
    if (!g_scratch) g_scratch = g_runtime->GetGuestHeap().SystemHeapAlloc(kScratchBytes);
    std::memset(GuestPtr(menus_.base, g_scratch), 0, kScratchBytes);
    // The game takes these when it starts its graphics.
    if (!menus_.Word(game_.fight_memory)) {
      if (!g_fight_memory) g_fight_memory = g_runtime->GetGuestHeap().SystemHeapAlloc(kFightBytes);
      std::memset(GuestPtr(menus_.base, g_fight_memory), 0, kFightBytes);
      Put(game_.fight_memory, g_fight_memory);
      Put(game_.more_fight_memory, g_fight_memory + kFightBytes / 2);
    }
    if (!menus_.Word(game_.work)) Put(game_.work, menus_.Word(game_.fight_memory));
    if (!menus_.Word(game_.session_records + game_.record_texts)) GiveTheRecordsTheirTexts(menus_.base, game_);
    if (!menus_.Word(game_.own_address)) Put(game_.own_address, g_scratch + kOwnAddressBlock);
    g_network_ends = [](uint8_t* base) { EmptyTable(base); };
  }
  ~ResultsWalk() { g_network_ends = nullptr; }

  bool Matches(bool host, std::span<const Match> matches, const std::string& where) {
    if (!OpensTheLobby(host, where)) return false;
    for (size_t i = 0; i < matches.size(); ++i) {
      const std::string which = where + ", match " + std::to_string(i + 1) + ", " + matches[i].fighters[0].name + " and " +
                                matches[i].fighters[1].name;
      if (!Fights(host, matches[i], which) || !Confirms(which)) return false;
    }
    return LeavesTheLobby(where);
  }

  // The same matches, fought by the game up to the screen of the winner.
  bool Fought(std::span<const Match> matches, const std::string& where) {
    fought_ = Check(g_fight_engine != nullptr, kSetup, where + ", this program fights");
    return fought_ && Matches(true, matches, where);
  }

  // The other player goes away on the Results screen, and another one comes.
  bool OtherPlayerLeaves() {
    const std::string where = "the other player leaves";
    if (!OpensTheLobby(true, where) || !Fights(true, {{kRyuPlays, kKenPlays}, 0}, where)) return false;
    Seat(true, 1);
    if (!Confirms(where)) return false;
    const int starts = g_match_starts;
    menus_.Press(kA, Device::kKeyboard);
    if (!Check(g_match_starts == starts && AtLobby(), kWaitsForPlayers, where)) return false;
    Seat(true, 2);
    Baseline();
    return Fights(true, {{kKenPlays, kRyuPlays}, 1}, where + ", another one comes") && Confirms(where + ", another one comes") &&
           LeavesTheLobby(where);
  }

  // The rematch is refused: the player asks to leave, stays, and then leaves; the next lobby starts from nothing.
  bool RematchRefused() {
    const std::string where = "no rematch";
    if (!OpensTheLobby(true, where) || !Fights(true, {{kEvilPlays, kViolentPlays}, 0}, where) || !Confirms(where)) return false;
    menus_.Press(kB, Device::kKeyboard);
    if (!Check(menus_.Top() == kConfirmation, kAsksToLeave, where + ", asked")) return false;
    menus_.Press(kA, Device::kKeyboard, "accept_No");
    if (!Check(AtLobby(), kAsksToLeave, where + ", stays") || !LeavesTheLobby(where)) return false;
    return OpensTheLobby(true, where + ", another lobby") &&
           Fights(true, {{kRyuPlays, kViolentPlays}, 1}, where + ", another lobby") &&
           Confirms(where + ", another lobby") && LeavesTheLobby(where + ", another lobby");
  }

  // The connection is lost on the Results screen, and on the way from it to the lobby.
  bool ConnectionLost() {
    for (const bool leaving : {false, true}) {
      const std::string where = leaving ? "the connection is lost on the way back" : "the connection is lost on the results";
      if (!OpensTheLobby(true, where) || !Fights(true, {{kAkumaPlays, kRyuPlays}, 0}, where)) return false;
      if (leaving) menus_.Signal("exit_results"), menus_.Frames(2);
      constexpr uint32_t kLeaveLevel = 300;
      menus_.Call(menus_.build.set_error, {ssf2t::kNetErrorCode, kLeaveLevel});
      menus_.Frames(40);
      menus_.Press(kA, Device::kKeyboard);
      for (int i = 0; i < kQuietFrames && !menus_.In("gameflow_fsm"); ++i) menus_.Frame();
      if (!Check(menus_.In("gameflow_fsm"), kMenusBack, where) || !Score(where) || !NothingOld(where)) return false;
    }
    return true;
  }

 protected:
  static constexpr uint32_t kScratchBytes = 0x1000, kFightBytes = 0x10000, kPlayerBlock = 0x100, kOwnAddressBlock = 0x200;
  static constexpr uint32_t kAddressOffset = 384;  // of this console's address, in the network's memory
  static constexpr uint32_t kFlags = 0x4744, kConnected = 0x4740, kInSession = 1, kBusy = 8;  // of the net manager
  static constexpr uint32_t kPublicSlots = 80, kUsedSlots = 88, kOrder = 228, kEntries = 264, kEntryBytes = 80, kCount = 904;
  static constexpr uint32_t kXuid = 8, kAddress = 16, kAddressBytes = 36, kUser = 53, kReady = 55, kName = 60;
  static constexpr uint32_t kMatchesWon = 8, kMatchesLost = 12, kWins = 20, kLosses = 88, kRows = 17;
  static constexpr uint32_t kWinnerSide = 1354, kNobodyWon = 1350;  // of the fight
  static constexpr uint32_t kScreen = 4, kStep = 8, kPictureGone = 1664;
  static constexpr uint16_t kWinnerScreen = 8, kLastScreen = 14;
  static constexpr uint8_t kOnlineMode = 3;

  static inline uint32_t g_scratch = 0, g_fight_memory = 0;

  bool Check(bool ok, const char* what, const std::string& where) const { return menus_.Check(ok, what, where); }
  void Put(uint32_t address, uint32_t value) const { StoreBE32(GuestPtr(menus_.base, address), 0, value); }
  void PutByte(uint32_t address, uint8_t value) const { *GuestPtr(menus_.base, address) = value; }
  bool AtLobby() const { return menus_.In("player_match_fsm") && menus_.Top() == kGameLobby; }

  // ---- The other player and the network -------------------------------------------------------------------------

  static uint32_t Table() { return g_build->net_manager + ssf2t::kPlayerTableOffset; }
  static void EmptyTable(uint8_t* base) {
    std::memset(GuestPtr(base, Table()), 0, kCount + 4);
    std::memset(GuestPtr(base, Table() + kOrder), 0xFF, 8 * 4);
    for (uint32_t id = 0; id < 8; ++id) *GuestPtr(base, Table() + kEntries + id * kEntryBytes) = 0xFF;
    StoreBE32(GuestPtr(base, g_build->net_manager + kFlags), 0, 0);
  }

  void Insert(uint32_t id, bool own) const {
    const uint32_t player = g_scratch + kPlayerBlock;
    uint8_t* entry = GuestPtr(menus_.base, player);
    std::memset(entry, 0, kEntryBytes);
    entry[kXuid + 7] = uint8_t(id + 1);
    std::memset(entry + kAddress, own ? 0xA1 : 0xB2, kAddressBytes);
    entry[kUser] = own ? uint8_t(menus_.Word(user_index_)) : 0xFF;
    std::memcpy(entry + kName, own ? "Player" : "Friend", 6);
    const uint32_t slot = menus_.Call(game_.insert_player, {Table(), player, id});
    Check(slot == id, kSetup, "the player table takes a player");
  }

  // The players the network reports, the host first, and the slots the host gives them.
  void Seat(bool host, uint32_t players) {
    std::memset(GuestPtr(menus_.base, menus_.Word(game_.own_address) + kAddressOffset), 0xA1, kAddressBytes);
    const uint32_t own_ready = Table() + kEntries + (host ? 0 : 1) * kEntryBytes + kReady;
    const uint8_t was_ready = menus_.Call(game_.in_lobby) ? *GuestPtr(menus_.base, own_ready) : 0;
    EmptyTable(menus_.base);
    Put(Table() + kPublicSlots, 2);
    Put(g_build->net_manager + kConnected, 1);
    Put(g_build->net_manager + kFlags, kInSession);
    for (uint32_t id = 0; id < players; ++id) Insert(id, (id == 0) == host);
    PutByte(own_ready, was_ready);

    uint8_t message[100] = {};
    for (uint32_t id = 0; id < 8; ++id) {
      uint8_t* seat = message + 4 + id * 12;
      for (uint32_t at = 0; at < 8; ++at) seat[at] = *GuestPtr(menus_.base, Record(id) + kMatchesWon + at);
      seat[9] = id < players ? uint8_t(id) : 0xFF;
    }
    Deliver(message);
  }
  void Deliver(std::span<const uint8_t> message) const {
    std::memcpy(GuestPtr(menus_.base, g_scratch), message.data(), message.size());
    menus_.Call(game_.handle_message, {g_scratch, uint32_t(message.size())});
  }
  void OtherPlayerIsReady(bool host) const {
    PutByte(Table() + kEntries + (host ? 1 : 0) * kEntryBytes + kReady, 1);
  }

  // ---- What the game counts --------------------------------------------------------------------------------------

  uint32_t Record(uint32_t player) const { return game_.session_records + player * game_.record_bytes; }

  struct Counts {
    uint32_t won = 0, lost = 0, rows_won[kRows] = {}, rows_lost[kRows] = {}, book_won[2] = {}, book_lost[2] = {};
    bool operator==(const Counts&) const = default;
  };
  Counts Read(uint32_t player, uint32_t record) const {
    Counts counts;
    counts.won = menus_.Word(record + kMatchesWon), counts.lost = menus_.Word(record + kMatchesLost);
    for (uint32_t row = 0; row < kRows; ++row) {
      counts.rows_won[row] = menus_.Word(record + kWins + row * 4);
      counts.rows_lost[row] = menus_.Word(record + kLosses + row * 4);
    }
    for (int host = 0; host < 2; ++host) {
      const character::HostResultsBook& book = character::GlobalHostResults(host);
      counts.book_won[host] = uint32_t(book.wins(int(player))), counts.book_lost[host] = uint32_t(book.losses(int(player)));
    }
    return counts;
  }
  uint32_t LocalRecord(uint32_t side) const { return game_.local_records + side * game_.record_bytes; }
  void Baseline() {
    for (uint32_t side = 0; side < 2; ++side) {
      expected_[side] = Read(side, Record(side));
      offline_[side] = Read(side, LocalRecord(side));
    }
  }
  void Expected(const Match& match) {
    for (int side = 0; match.winner != kDraw && side < 2; ++side) {
      const Fighter& fighter = match.fighters[side];
      Counts& counts = expected_[side];
      const bool won = side == match.winner;
      ++(won ? counts.won : counts.lost);
      if (fighter.book >= 0) ++(won ? counts.book_won : counts.book_lost)[fighter.book];
      else ++(won ? counts.rows_won : counts.rows_lost)[fighter.guest];
    }
  }

  bool Score(const std::string& where) const {
    for (uint32_t side = 0; side < 2; ++side) {
      const Counts& expected = expected_[side];
      const Counts counts = Read(side, Record(side));
      const std::string whose = where + ", player " + std::to_string(side + 1) + ": " + std::to_string(counts.won) + " won, " +
                                std::to_string(counts.lost) + " lost";
      if (!Check(counts.won + counts.lost == expected.won + expected.lost, kCountedOnce, whose)) return false;
      if (!Check(counts.won == expected.won, kRightWinner, whose)) return false;
      if (!Check(counts == expected, kRightFighter, whose)) return false;
      Counts offline = Read(side, LocalRecord(side));
      std::copy(offline_[side].book_won, offline_[side].book_won + 2, offline.book_won);
      std::copy(offline_[side].book_lost, offline_[side].book_lost + 2, offline.book_lost);
      if (!Check(offline == offline_[side], kNotOffline, whose)) return false;
    }
    return true;
  }
  // The screen reads a copy, which the game makes when a match ends.
  bool Shown(const std::string& where) const {
    for (uint32_t side = 0; side < 2; ++side) {
      const uint32_t shown = game_.shown_records + side * game_.record_bytes;
      if (!Check(Read(side, shown) == Read(side, Record(side)), kShownScore, where)) return false;
    }
    return true;
  }
  // What the screen wrote for each fighter: his wins, then his losses.
  bool Written(const std::string& where) const {
    for (uint32_t side = 0; side < 2; ++side) {
      const uint32_t shown = game_.shown_records + side * game_.record_bytes;
      const Counts counts = Read(side, shown);
      for (uint32_t i = 0; i < kRows * 2; ++i) {
        const uint32_t count = i % 2 ? counts.rows_lost[i / 2] : counts.rows_won[i / 2];
        const char* text = reinterpret_cast<const char*>(GuestPtr(menus_.base, menus_.Word(shown + game_.record_texts + i * 4)));
        if (!Check(*text && uint32_t(std::atoi(text)) == count, kShownScore, where + ", player " + std::to_string(side + 1) + ", text " + std::to_string(i))) return false;
      }
    }
    return Check(g_log.With("tw/td trap hit").empty(), kNoTraps, where);
  }

  // ---- The steps ------------------------------------------------------------------------------------------------

  bool OpensTheLobby(bool host, const std::string& where) {
    const Device device = Device::kKeyboard;
    if (!menus_.OpenMultiplayer(device, where)) return false;
    menus_.Press(kA, device, "accept_PlayerMatch");
    menus_.Press(kA, device, "accept_CreatePlayerMatch");
    menus_.Press(kA, device, "create_match");
    if (!Check(g_lobby_open && !AtLobby(), kSetup, where + ", the match is announced")) return false;
    Seat(host, 2);
    Baseline();
    menus_.Frames(60);
    return Check(AtLobby() && menus_.Call(game_.players) == 2, kLobbyOpens, where);
  }

  std::string StartPath() const {
    const uint32_t user = menus_.Word(user_index_);
    const uint32_t own = menus_.Call(game_.own_player, {user});
    const auto text = [](uint32_t value) { return std::to_string(int32_t(value)); };
    return ", user " + text(user) + ", own " + text(own != 0) + ", slot " + text(menus_.Call(game_.own_slot, {game_.slots, own})) +
           ", can start " + text(menus_.Call(game_.can_start)) + ", first " + text(menus_.Call(game_.is_first, {own}) & 0xFF);
  }

  // What the game's start depends on, named in a failure.
  std::string StartSeen(int presses) const {
    const auto ready = [this](uint32_t id) { return std::to_string(*GuestPtr(menus_.base, Table() + kEntries + id * kEntryBytes + kReady)); };
    return ": presses " + std::to_string(g_start_presses - presses) + ", ready " + ready(0) + "/" + ready(1) + ", flags " +
           std::to_string(menus_.Word(g_build->net_manager + kFlags)) + ", players " + std::to_string(menus_.Call(game_.players)) +
           ", at lobby " + std::to_string(AtLobby()) + ", started " + std::to_string(menus_.Call(game_.game_started)) + StartPath();
  }

  bool Starts(bool host, const std::string& where) {
    const uint32_t before = menus_.Word(game_.winner);
    OtherPlayerIsReady(host);
    if (host) {
      const int starts = g_match_starts;
      menus_.Call(game_.ready_up);
      const int presses = g_start_presses;
      menus_.Press(kA, Device::kKeyboard);
      if (!Check(g_start_presses == presses + 1 && g_match_starts == starts + 1, kNextMatch, where + ", " + std::to_string(g_match_starts - starts) + " starts" + StartSeen(presses))) return false;
      const uint8_t everyone_is_ready[] = {4, 0, 0, 0};
      Deliver(everyone_is_ready);
    } else {
      uint8_t start[20] = {5};
      std::memset(start + 12, 0xFF, 8);
      start[12] = 0, start[13] = 1;
      Deliver(start);
    }
    if (Has(Defect::kRematchKeepsState) && matches_ > 0) Put(game_.winner, before);
    menus_.Frames(60);
    if (!Check(menus_.In("player_match_fsm") && menus_.Top() == kInGame && menus_.Call(game_.game_started) != 0, kNextMatch, where + ", in game" + StartSeen(g_start_presses))) {
      return false;
    }
    return Check(menus_.Word(game_.winner) == uint32_t(kDraw), kStartsClean, where);
  }

  bool Fights(bool host, const Match& match, const std::string& where) {
    if (!Starts(host, where)) return false;
    character::ResetIdentities();
    const uint32_t work = menus_.Word(game_.work);
    for (int side = 0; side < 2; ++side) {
      Put(game_.characters[side], match.fighters[side].guest);
      character::SetRequestedIdentity(side, match.fighters[side].identity);
    }
    if (fought_) {
      SetCrashScene(where + ", the fight");
      const uint8_t seats[] = {uint8_t(match.fighters[0].guest), uint8_t(match.fighters[1].guest)};
      const bool ended = g_fight_engine->fight({{seats[0], seats[1]}, match.winner, match.end});
      if (!ended) g_fight_engine->leave();
      if (!Check(ended, kFoughtToTheEnd, where)) return false;
      SetCrashScene(where + ", after the fight");
    } else {
      PutByte(work + kWinnerSide, match.winner == kDraw ? 0 : uint8_t(match.winner));
      PutByte(work + kNobodyWon, match.winner == kDraw);
      menus_.Call(game_.match_over);
    }
    if (Has(Defect::kWrongWinner) && match.winner != kDraw) Put(game_.winner, uint32_t(1 - match.winner));
    if (Has(Defect::kSecretLost)) character::ResetIdentities();

    return LeavesTheFight(where) && ShowsTheResults(match, where);
  }

  // After the game left the fight.
  bool ShowsTheResults(const Match& match, const std::string& where) {
    if (Has(Defect::kNextMatchBlocked)) {
      Put(g_build->net_manager + kFlags, menus_.Word(g_build->net_manager + kFlags) | kBusy);
    }
    ++matches_;
    Expected(match);
    menus_.Frames(20);
    if (!Check(menus_.In("results_page_fsm") && menus_.Top() == kResultsScreen, kResultsShown, where)) return false;
    if (!Score(where) || !Shown(where) || !Written(where)) return false;
    // The network tells the same end again.
    menus_.Call(game_.leave_fight);
    menus_.Frames(kQuietFrames);
    return Check(menus_.In("results_page_fsm") && menus_.Top() == kResultsScreen, kResultsShown, where + ", 600 frames later") &&
           Score(where + ", 600 frames later");
  }

  uint16_t Half(uint32_t address) const { return ssf2t::LoadBE16(GuestPtr(menus_.base, address), 0); }

  // The end of a match the game fought, by its own tasks: the fades, the winner and his words, and the way out.
  bool PlaysTheEnd(const std::string& where) {
    const uint32_t work = menus_.Word(game_.work);
    const EndDefect defect = Has(Defect::kWinnerStays) ? EndDefect::kWinnerStays
                             : Has(Defect::kFadeKept)  ? EndDefect::kFadeKept
                                                       : EndDefect::kNone;
    constexpr int kMostFrames = 1500;
    bool same = true, last = false;
    int frame = 0;
    g_fight_ends = true;
    for (; same && frame < kMostFrames && menus_.Word(game_.state_word) != 0; ++frame) {
      same = g_fight_engine->step(defect);
      last = last || Half(work + kScreen) == kLastScreen;
    }
    g_fight_ends = false;
    const std::string seen = where + ", " + std::to_string(frame) + " frames after the match, screen " + std::to_string(Half(work + kScreen)) +
                             ", phase " + std::to_string(Half(work + kStep)) + ", step " + std::to_string(Half(work + kStep + 4)) +
                             ", fade " + std::to_string(Half(work + kPictureGone));
    g_fight_engine->leave();
    return Check(same, kSameEnd, seen) && Check(last && menus_.Word(game_.state_word) == 0, kResultsShown, seen);
  }

  // The game's own screens after a fight. The winner's picture is not drawn, so the walk says when it is gone.
  bool LeavesTheFight(const std::string& where) {
    if (fought_) return PlaysTheEnd(where);
    const uint32_t work = menus_.Word(game_.work);
    const auto step = [this] { menus_.Call(game_.fight_screens); };
    PutByte(game_.mode, kOnlineMode);
    if (!Check(Half(work + kScreen) == kWinnerScreen && Half(work + kStep) == 0, kResultsShown, where + ", the winner's screen")) return false;
    g_fight_ends = true;
    for (int frame = 0; frame < 60; ++frame) step();
    const bool waits = Half(work + kScreen) == kWinnerScreen && menus_.Word(game_.state_word) != 0;
    ssf2t::StoreBE16(GuestPtr(menus_.base, work + kPictureGone), 0, 1);
    step();
    const bool last = Half(work + kScreen) == kLastScreen;
    for (int frame = 0; last && frame < 10 && menus_.Word(game_.state_word) != 0; ++frame) step();
    g_fight_ends = false;
    return Check(waits && last && menus_.Word(game_.state_word) == 0, kResultsShown, where + ", from the winner's screen on");
  }

  bool Confirms(const std::string& where) {
    if (Has(Defect::kLobbyNotRestored)) Put(game_.state_word, 1);
    menus_.Press(kA, Device::kKeyboard);
    menus_.Frames(40);
    if (!Check(AtLobby() && menus_.Call(game_.game_started) == 0, kLobbyBack, where)) return false;
    const Place lobby = menus_.At();
    menus_.Frames(kQuietFrames);
    return Check(menus_.At() == lobby, kLobbyBack, where + ", 600 frames later") && Score(where + ", in the lobby");
  }

  bool NothingOld(const std::string& where) const {
    return Check(!g_lobby_open && menus_.Word(game_.slots) == 0 && menus_.Call(game_.in_lobby) == 0 &&
                     menus_.Call(game_.players) == 0,
                 kNothingOld, where);
  }

  bool LeavesTheLobby(const std::string& where) {
    menus_.Press(kB, Device::kKeyboard);
    if (!Check(menus_.Top() == kConfirmation, kAsksToLeave, where + ", asked")) return false;
    menus_.Press(kA, Device::kKeyboard, "accept_Yes");
    menus_.Frames(60);
    if (!Check(menus_.In("player_match_fsm") && menus_.Top() == kPlayerMatch, kAsksToLeave, where) || !NothingOld(where)) return false;
    for (int i = 0; i < 5 && !menus_.In("gameflow_fsm"); ++i) menus_.Press(kB, Device::kKeyboard);
    menus_.Frames(20);
    return Check(menus_.In("gameflow_fsm") && menus_.Top() == kMainMenu, kMenusBack, where);
  }

  Menus& menus_;
  const ResultsBuild& game_;
  const uint32_t user_index_ = g_build == &kTitleUpdate023 ? ssf2t::TitleUpdate023PlayerMatch::kUserIndex
                                                          : ssf2t::Base013PlayerMatch::kUserIndex;
  Counts expected_[2], offline_[2];
  bool fought_ = false;
  int matches_ = 0;
};

const Match kHostMatches[] = {{{kRyuPlays, kKenPlays}, 0},         {{kKenPlays, kAkumaPlays}, 1},
                              {{kEvilPlays, kViolentPlays}, 0},    {{kViolentPlays, kEvilPlays}, 0},
                              {{kEvilPlays, kEvilPlays}, 1},       {{kRyuPlays, kKenPlays}, kDraw},
                              {{kViolentPlays, kAkumaPlays}, 1},   {{kEvilPlays, kKenPlays}, kDraw}};
const Match kGuestMatches[] = {{{kRyuPlays, kViolentPlays}, 1}, {{kEvilPlays, kKenPlays}, 0}};
const Match kFoughtMatches[] = {{{kRyuPlays, kKenPlays}, 0},
                                {{kEvilPlays, kViolentPlays}, 1, FightEnd::kOnTime},
                                {{kRyuPlays, kKenPlays}, kDraw, FightEnd::kDoubleKnockout},
                                {{kViolentPlays, kEvilPlays}, 1}};
const Match kTwoMatches[] = {{{kEvilPlays, kKenPlays}, 0}, {{kRyuPlays, kViolentPlays}, 1}};

}  // namespace

bool Menus::ResultsAsHost() { return ResultsWalk(*this).Matches(true, kHostMatches, "the host's matches"); }
bool Menus::ResultsAsGuest() { return ResultsWalk(*this).Matches(false, kGuestMatches, "the guest's matches"); }
bool Menus::ResultsFought() { return ResultsWalk(*this).Fought(kFoughtMatches, "matches the game fights"); }
bool Menus::ResultsFoughtTwice() {
  return ResultsWalk(*this).Fought(std::span(kFoughtMatches).first(2), "two matches the game fights");
}
bool Menus::ResultsTwice() { return ResultsWalk(*this).Matches(true, kTwoMatches, "two matches"); }
bool Menus::ResultsOtherLeaves() { return ResultsWalk(*this).OtherPlayerLeaves(); }
bool Menus::ResultsNoRematch() { return ResultsWalk(*this).RematchRefused(); }
bool Menus::ResultsConnectionLost() { return ResultsWalk(*this).ConnectionLost(); }
