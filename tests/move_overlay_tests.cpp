// Move overlay tests: the label for each fighter state and the special-move names. Pure logic, no game files.
// Run: ssf2t_move_overlay_tests

#include <cstdio>
#include <string>
#include <vector>

#include "game_font.h"
#include "move_overlay.h"

using namespace ssf2t;

namespace {

int g_failures = 0;
int g_checks = 0;

#define CHECK(cond)                                                 \
  do {                                                              \
    ++g_checks;                                                     \
    if (!(cond)) {                                                  \
      ++g_failures;                                                 \
      std::printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
    }                                                               \
  } while (0)

constexpr int kRyu = 0;
constexpr int kHonda = 1;
constexpr int kKen = 4;

FighterAction Action(uint8_t state, uint8_t step = 0) {
  FighterAction a;
  a.character = kRyu;
  a.state = state;
  a.step = step;
  return a;
}

FighterAction Normal(uint8_t stance, uint8_t button, uint8_t strength) {
  FighterAction a = Action(kStateNormal);
  a.stance = stance;
  a.button = button;
  a.strength = strength;
  return a;
}

FighterAction Special(int character, uint8_t move) {
  FighterAction a = Action(kStateSpecial);
  a.character = character;
  a.move = move;
  return a;
}

// A .rf table with 'A' and 'V' and the kerning pair A,V of -3, laid out like the game's fonts.
std::vector<uint8_t> TwoGlyphFont() {
  std::vector<uint8_t> rf(0x90 + 2 * 16 + 6, 0);
  rf[8] = 2;
  const uint8_t a[16] = {'A', 0, 10, 0, 20, 0, 0, 0, 34, 56, 0, 14, 33, 31, 0, 1};
  const uint8_t v[16] = {'V', 0, 50, 0, 20, 0, 0, 0, 32, 56, 0xFE, 14, 33, 31, 0, 0};
  std::copy(a, a + 16, rf.begin() + 0x90);
  std::copy(v, v + 16, rf.begin() + 0xA0);
  const uint8_t pair[6] = {'A', 0, 'V', 0, 0xFD, 0xFF};
  std::copy(pair, pair + 6, rf.begin() + 0xB0);
  return rf;
}

// A 2x1 SG28XT03 texture: a transparent white texel and an opaque grey one.
std::vector<uint8_t> TwoTexelTexture(const std::string& name) {
  std::vector<uint8_t> file = {'S', 'G', '2', '8', 'X', 'T', '0', '3'};
  file.resize(20, 0);
  file.insert(file.end(), name.begin(), name.end());
  file.push_back(0);
  file.resize((file.size() + 3) & ~size_t(3), 0);
  const uint8_t fields[13] = {2, 0, 0, 0, 0, 2, 0, 1, 0, 0, 0, 0, 1};
  file.insert(file.end(), fields, fields + 13);
  const uint8_t texels[4] = {0x0F, 0xFF, 0xF8, 0x88};
  file.insert(file.end(), texels, texels + 4);
  return file;
}

}  // namespace

int main() {
  // The game font reader.
  const auto font = ParseGameFont(TwoGlyphFont());
  CHECK(font && font->glyphs.size() == 2);
  if (font) {
    const GameFont::Glyph& v = font->glyphs.at('V');
    CHECK(v.x == 50 && v.y == 20 && v.width == 33 && v.height == 31 && v.left == -2 && v.top == 14 && v.advance == 32);
    CHECK(GameTextWidth(*font, "AV") == 34 - 3 + 32);
    CHECK(GameTextWidth(*font, "A?V") == 34 - 3 + 32);  // a missing glyph is skipped
  }
  CHECK(!ParseGameFont(std::vector<uint8_t>(0x40, 0)));
  const auto texture = DecodeFontTexture(TwoTexelTexture("C:\\RF font\\HelveticaBold60-0"), "HelveticaBold60-0");
  CHECK(texture && texture->width == 2 && texture->height == 1);
  if (texture) {
    CHECK((texture->rgba == std::vector<uint8_t>{255, 255, 255, 0, 136, 136, 136, 255}));
  }
  CHECK(!DecodeFontTexture(TwoTexelTexture("OtherFont-0"), "HelveticaBold60-0"));

  CHECK(MoveLabel(Action(0)).empty());  // standing or walking
  CHECK(MoveLabel(Action(6)).empty());  // recovering or getting up
  CHECK(MoveLabel(Action(kStateCrouch)) == "Crouching");
  CHECK(MoveLabel(Action(kStateBlock)) == "Blocking");
  CHECK(MoveLabel(Action(kStateHit, kHitStunStep)) == "Hit");
  CHECK(MoveLabel(Action(kStateHit, 4)) == "Knocked down");
  CHECK(MoveLabel(Action(kStateJump)) == "Jumping");
  CHECK(MoveLabel(Action(99)).empty());

  FighterAction jump_attack = Normal(4, kKickButton, 4);
  jump_attack.state = kStateJump;
  jump_attack.step = kJumpAttackStep;
  CHECK(MoveLabel(jump_attack) == "Jumping HK");

  CHECK(MoveLabel(Normal(0, 0, 0)) == "Standing LP");
  CHECK(MoveLabel(Normal(0, 0, 2)) == "Standing MP");
  CHECK(MoveLabel(Normal(kCrouchStance, kKickButton, 0)) == "Crouching LK");
  CHECK(MoveLabel(Normal(kCrouchStance, 0, 4)) == "Crouching HP");

  // Ryu's HD Remix special ids, checked in the game.
  CHECK(MoveLabel(Special(kRyu, 0)) == "Hadoken");
  CHECK(MoveLabel(Special(kRyu, 2)) == "Hurricane Kick");
  CHECK(MoveLabel(Special(kRyu, 4)) == "Shoryuken");
  CHECK(MoveLabel(Special(kRyu, 6)) == "Red Hadoken");
  CHECK(MoveLabel(Special(kRyu, 8)) == "Super");
  // Ken's HD Remix special ids, checked in the game. The special kicks are qcf + LK, MK or HK.
  CHECK(MoveLabel(Special(kKen, 0)) == "Hadoken");
  CHECK(MoveLabel(Special(kKen, 2)) == "Hurricane Kick");
  CHECK(MoveLabel(Special(kKen, 4)) == "Shoryuken");
  CHECK(MoveLabel(Special(kKen, 6)) == "Super");
  CHECK(MoveLabel(Special(kKen, 8)) == "Special Kick 2");
  CHECK(MoveLabel(Special(kKen, 10)) == "Special Kick 1");
  CHECK(MoveLabel(Special(kKen, 12)) == "Special Kick 3");
  CHECK(MoveLabel(Special(kKen, 14)) == "Special");
  // Unknown ids and unmapped characters show "Special".
  CHECK(MoveLabel(Special(kRyu, 10)) == "Special");
  CHECK(MoveLabel(Special(kRyu, 3)) == "Special");
  CHECK(MoveLabel(Special(kRyu, 200)) == "Special");
  // The other characters' ids, checked in the game.
  CHECK(MoveLabel(Special(kHonda, 0)) == "Torpedo");
  CHECK(MoveLabel(Special(kHonda, 8)) == "Ochio Throw");
  CHECK(MoveLabel(Special(2, 12)) == "Hop");                 // Blanka
  CHECK(MoveLabel(Special(3, 4)) == "Super");                // Guile
  CHECK(MoveLabel(Special(10, 12)) == "Alt Dashing Upper");  // Balrog
  CHECK(MoveLabel(Special(11, 12)) == "Flip Kick");          // Vega
  CHECK(MoveLabel(Special(15, 6)) == "Jackknife Maximum");   // Dee Jay
  CHECK(MoveLabel(Special(16, 0)) == "Special");             // Akuma, unmapped
  CHECK(SpecialName(-1, 0).empty());
  CHECK(SpecialName(online::kCharacterCount, 0).empty());

  std::printf("%d/%d checks passed\n", g_checks - g_failures, g_checks);
  return g_failures == 0 ? 0 : 1;
}
