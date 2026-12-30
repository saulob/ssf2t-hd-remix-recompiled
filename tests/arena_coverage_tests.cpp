// Bug report SSF2-AMZHP5: the game's sixteen stages, drawn by the recompiled scene code of both images with the player's
// own files, and what of a 16:9 picture they cover with Fight Area at Original and at Fill 16:9. No device, no window.
//
// Run: ssf2t_arena_coverage_tests base013|tu023 [--report]
//      ssf2t_arena_coverage_defect_tests base013|tu023 [--report-before | --defect=<name>]

#include <atomic>
#include <functional>
#include <mutex>
#include <optional>
#include <string_view>

#include "defect_switch.h"
#include "fight_arena.h"
#include "fight_area.h"
#include "fight_area_state.h"
#include "netplay/guest_simulation.h"
#include "open_art.h"
#include "stage_picture.h"
#include "title_update_image.h"

namespace fs = std::filesystem;
using namespace ssf2t::test;
using ssf2t::GuestHost;
using ssf2t::LoadBE32;
using ssf2t::StoreBE16;

// The fighter select's cells, which the port draws through the same call and a fight does not have.
namespace ssf2t::character {
void PlaceRosterQuad(const PPCContext&, uint8_t*) {}
}  // namespace ssf2t::character

REX_EXTERN(__imp__base013_sub_823B5290);
REX_EXTERN(__imp__tu023_sub_823B52C0);
REX_EXTERN(base013_sub_82181AA8);
REX_EXTERN(tu023_sub_82181AB8);
REX_EXTERN(base013_sub_82250AD8);
REX_EXTERN(tu023_sub_82250B20);
REX_EXTERN(base013_sub_82250948);
REX_EXTERN(tu023_sub_82250990);
REX_EXTERN(base013_sub_823B5E60);
REX_EXTERN(tu023_sub_823B5E90);
REX_EXTERN(base013_sub_823EBB28);
REX_EXTERN(tu023_sub_823EC218);
REX_EXTERN(base013_sub_82177590);
REX_EXTERN(tu023_sub_821775B0);
REX_EXTERN(base013_sub_823E90C0);
REX_EXTERN(tu023_sub_823E97F8);

namespace {

constexpr char kSetup[] = "the fight starts and the game reads its stage";
constexpr char kNames[] = "all sixteen stages load, under the names the log gives them";
constexpr char kFraming[] = "Original keeps the game's own framing";
constexpr char kCovered[] = "every open place of the wider picture is a place of the art that Original shows open as well";
constexpr char kClasses[] = "black art and what shows through a layer are no holes, and a hole is one";
constexpr char kEdges[] = "the first and the last columns open no other place at any camera position and resolution";
constexpr char kFilter[] = "the art has a single level, so 16x filtering reads no more of it than the game's own";
constexpr char kInside[] = "inside the original framing both settings draw the same pixels";
constexpr char kMotion[] = "a layer Fill moves goes on with the camera, close to its own speed and without a jump";
constexpr char kSuper[] = "the scene of a super keeps the window, the fighters and its own darkness";
constexpr char kKept[] = "everything Original draws is drawn the same, at the same size and in the same order";
constexpr char kSlides[] = "the window keeps its width and slides evenly with the camera";
constexpr char kTogether[] = "fighters, ground and layers slide together";
constexpr char kGround[] = "the ground goes on at its own scale and stays inside its texture";
constexpr char kReaches[] = "the ground reaches both sides of the picture";
constexpr char kLayers[] = "a layer stays until it has left the picture";
constexpr char kCombat[] = "a real fight goes the same way with either setting";
constexpr char kRolledBack[] = "a fight that goes back and plays on ends up the same with either setting";
constexpr char kInCombat[] = "the edges stay covered through a real fight";
constexpr char kElsewhere[] = "nothing slides outside the scene of a fight";
constexpr char kLogged[] = "the log's state follows what was drawn";

struct ArenaBuild {
  const FightBuild& fight;
  PPCFunc *load_stage, *scene, *follow_fighters, *publish_camera, *screen_adjust, *projection_setup, *masks, *rollback;
  uint32_t projection, vertex_at, camera, frame, stage_table, layers;
  uint32_t fight_active, widescreen, widescreen_mode, device;
  std::array<uint32_t, 2> draws;  // where the list of draws lies
  uint32_t paces;                 // the steps so far, which the game does not count online
  uint32_t fighters_height;       // the smoothed height of the two fighters, which the window follows up
};

template <typename G, typename Netplay>
constexpr ArenaBuild MakeBuild(const FightBuild& fight, std::array<PPCFunc*, 8> code, std::array<uint32_t, 7> data) {
  return {fight,   code[0], code[1], code[2], code[3], code[4], code[5],
          code[6], code[7], data[0], data[1], data[2], data[3], data[4], data[5],
          G::kFightActiveFlag, G::kWidescreenDisplayFlag, G::kWidescreenMode, G::kDevicePointer,
          {Netplay::kDrawListLow, Netplay::kDrawListHigh}, Netplay::kPaceCounter, data[6]};
}
const ArenaBuild kBase = MakeBuild<ssf2t::Base013Fight, ssf2t::netplay::Base013Netplay>(
    kFightBase013,
    {__imp__base013_sub_823B5290, base013_sub_82181AA8, base013_sub_82250AD8, base013_sub_82250948, base013_sub_823B5E60,
     base013_sub_823EBB28, base013_sub_82177590, base013_sub_823E90C0},
    {0x83E5D940, 0x83E3D8FC, 0x83BE84D8, 0x83E37F78, 0x83A38808, 0x83E384C0, 0x83E38140});
const ArenaBuild kUpdate = MakeBuild<ssf2t::TitleUpdate023Fight, ssf2t::netplay::TitleUpdate023Netplay>(
    kFightTitleUpdate023,
    {__imp__tu023_sub_823B52C0, tu023_sub_82181AB8, tu023_sub_82250B20, tu023_sub_82250990, tu023_sub_823B5E90,
     tu023_sub_823EC218, tu023_sub_821775B0, tu023_sub_823E97F8},
    {0x83E5DE60, 0x83E3DE1C, 0x83BE8558, 0x83E38490, 0x83A38880, 0x83E389E0, 0x83E38658});

constexpr uint32_t kStageCount = 16;
constexpr int kLastCamera = 384;           // the game's camera goes from 0 to here
constexpr int kMostHeight = 16;            // that a fight lifts it to
constexpr uint32_t kCameraHeight = 54;     // of the game's block
constexpr uint32_t kEffectScene = 46;      // of the game's block, not 0 while an effect takes the place of the stage
constexpr uint32_t kLiveEffects = 284;     // of an effect manager, which does the same
constexpr uint32_t kScrollU = 20, kScrollV = 24, kLayerTexture = 56;  // of a layer
constexpr uint32_t kDeviceBytes = 0x40000, kVertexBytes = 0x40000;
constexpr uint8_t kFullMeter = 0x30;
// Where the looping pictures of the effects are, which the game's rollback saves leave out.
constexpr uint32_t kEffectLoops = 0x83C19D20, kEffectLoopBytes = 0x220;
constexpr float kLayerSpace = 1920.0f, kFightSpace = 640.0f, kSideBar = 16.0f;

// One call of the game's draw, in its own units, with the window it was drawn through.
struct Drawn {
  const StageTexture* texture = nullptr;
  uint32_t primitive = 0;
  std::vector<PictureVertex> vertices;  // x and y in the units of the window
  double left = 0, width = 0;
  StageDraw picture;

  bool IsGround() const { return primitive == 13; }
  double Low() const { return std::ranges::min(vertices, {}, &PictureVertex::x).x; }
  double High() const { return std::ranges::max(vertices, {}, &PictureVertex::x).x; }
  double Slide() const { return left * double(kFightSpace) / width; }
};
using Picture = std::vector<Drawn>;

const ArenaBuild* g_build = nullptr;
GameArchive g_archive;
bool g_stage_files = false;
std::string g_file;
std::map<uint32_t, std::unique_ptr<StageTexture>> g_textures;
uint32_t g_bound = 0;
Picture g_picture;
std::vector<double> g_sprite_slides;  // of the windows the fighters were drawn through
std::map<uint32_t, int> g_steps;      // between the positions of Original's camera that a stage's holes took
int g_effect_pictures = 0;            // the game asked for of its effects

std::string GuestText(uint8_t* base, uint32_t at) { return reinterpret_cast<const char*>(GuestHost(base, at)); }
double GuestFloat(uint8_t* base, uint32_t at) { return double(std::bit_cast<float>(LoadBE32(GuestHost(base, at), 0))); }

// A texture object with the size the game asks for; the test keeps the texels.
uint32_t LoadTexture(PPCContext& ctx, uint8_t* base) {
  auto texture = std::make_unique<StageTexture>();
  texture->name = GuestText(base, ctx.r3.u32);
  if (!DecodeStageTexture(g_archive.File("textures/" + texture->name + ".texture.x360"), *texture)) return 0;
  const uint32_t holder = g_heap.next;
  g_heap.next += 0x100;
  const int sizes[] = {texture->height, texture->width, texture->height, texture->width};
  for (uint32_t i = 0; i < std::size(sizes); ++i) StoreBE16(GuestHost(base, holder + 6 + 2 * i), 0, uint16_t(sizes[i]));
  g_textures[holder + 4] = std::move(texture);
  return holder;
}

struct Window {
  double left, width;
};

Window GuestWindow(uint8_t* base) {
  const double scale = GuestFloat(base, g_build->projection), offset = GuestFloat(base, g_build->projection + 12);
  return {(-1 - offset) / scale, 2 / scale};
}

void Capture(uint8_t* base, uint32_t primitive, uint32_t count, uint32_t data, uint32_t stride) {
  const auto matrix = [&](uint32_t i) { return GuestFloat(base, g_build->projection + 4 * i); };
  Drawn drawn;
  const Window window = GuestWindow(base);
  drawn.primitive = primitive, drawn.left = window.left, drawn.width = window.width;
  std::vector<PictureVertex> placed;
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t at = data + i * stride;
    const double x = GuestFloat(base, at), y = GuestFloat(base, at + 4);
    const bool textured = stride == ssf2t::kQuadVertexStride;
    const PictureVertex vertex{x, y, textured ? GuestFloat(base, at + 16) : 0, textured ? GuestFloat(base, at + 20) : 0,
                               LoadBE32(GuestHost(base, at + 12), 0)};
    drawn.vertices.push_back(vertex);
    placed.push_back(vertex);
    placed.back().x = (matrix(0) * x + matrix(1) * y + matrix(3) + 1) / 2;
    placed.back().y = (1 - (matrix(4) * x + matrix(5) * y + matrix(7))) / 2;
  }
  if (const auto found = g_textures.find(g_bound); found != g_textures.end()) drawn.texture = found->second.get();
  drawn.picture.texture = drawn.texture;
  std::vector<std::array<PictureVertex, 3>>& triangles = drawn.picture.triangles;
  if (primitive == 6) {
    for (size_t i = 0; i + 2 < placed.size(); ++i) triangles.push_back({placed[i], placed[i + 1], placed[i + 2]});
  } else if (primitive == 13) {
    for (size_t i = 0; i + 3 < placed.size(); i += 4) {
      triangles.push_back({placed[i], placed[i + 1], placed[i + 2]});
      triangles.push_back({placed[i], placed[i + 2], placed[i + 3]});
    }
  }
  g_picture.push_back(std::move(drawn));
}

// strtok, which keeps its place in data of the C library that no thread has here.
uint32_t NextToken(uint8_t* base, uint32_t text, uint32_t marks) {
  static uint32_t rest = 0;
  if (text != 0) rest = text;
  const std::string ends = GuestText(base, marks);
  const auto at = [&] { return char(*GuestHost(base, rest)); };
  while (at() != 0 && ends.find(at()) != std::string::npos) ++rest;
  if (at() == 0) return 0;
  const uint32_t token = rest;
  while (at() != 0 && ends.find(at()) == std::string::npos) ++rest;
  if (at() != 0) *GuestHost(base, rest++) = 0;
  return token;
}

void OpenStageFile(PPCContext& ctx, uint8_t* base) {
  const std::vector<uint8_t> bytes = g_archive.File(GuestText(base, ctx.r4.u32));
  g_file.assign(bytes.begin(), bytes.end());
  ctx.r3.u64 = !bytes.empty();
}

void ReadStageFile(PPCContext& ctx, uint8_t* base) {
  std::memcpy(GuestHost(base, ctx.r4.u32), g_file.data(), g_file.size());
  ctx.r3.u64 = 1;
}

}  // namespace

// The game's file, texture and draw calls, answered from the archive and written down.
#define FOR_STAGE_FILES(name, answer) \
  REX_EXTERN(__imp__##name);          \
  REX_HOOK_RAW(name) {                \
    if (g_stage_files) {              \
      answer;                         \
    } else {                          \
      __imp__##name(ctx, base);       \
    }                                 \
  }
#define STAGE_FILES(open_file, file_size, read_file, close_file, next_token) \
  FOR_STAGE_FILES(open_file, OpenStageFile(ctx, base))                       \
  FOR_STAGE_FILES(file_size, ctx.r3.u64 = g_file.size())                     \
  FOR_STAGE_FILES(read_file, ReadStageFile(ctx, base))                       \
  FOR_STAGE_FILES(close_file, ctx.r3.u64 = 1)                                \
  FOR_STAGE_FILES(next_token, ctx.r3.u64 = NextToken(base, ctx.r3.u32, ctx.r4.u32))
STAGE_FILES(base013_sub_823F2A18, base013_sub_823F2760, base013_sub_823F25C8, base013_sub_823F26E8, base013_sub_839FFA40)
STAGE_FILES(tu023_sub_823F3188, tu023_sub_823F2ED0, tu023_sub_823F2D38, tu023_sub_823F2E58, tu023_sub_83A001A0)

#define STAGE_DRAWS(bind_texture, set_viewport, draw, draw_fighter, draw_part)                                  \
  REX_HOOK_RAW(bind_texture) { g_bound = ctx.r3.u32; }                                                          \
  REX_HOOK_RAW(set_viewport) {}                                                                                 \
  REX_HOOK_RAW(draw) { Capture(base, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32); }                         \
  REX_HOOK_RAW(draw_fighter) { g_sprite_slides.push_back(GuestWindow(base).left * kFightSpace / GuestWindow(base).width); } \
  LEFT_OUT(draw_part)
// The effects' own drawing, which needs their particles and a device.
#define EFFECT_DRAWS(begin, camera, draw, end) \
  LEFT_OUT(begin)                              \
  LEFT_OUT(camera)                             \
  REX_HOOK_RAW(draw) { ++g_effect_pictures; }  \
  LEFT_OUT(end)
EFFECT_DRAWS(base013_sub_823FFD68, base013_sub_824344C0, base013_sub_824341E8, base013_sub_823FF268)
EFFECT_DRAWS(tu023_sub_82400418, tu023_sub_82434BF8, tu023_sub_82434920, tu023_sub_823FF918)
STAGE_DRAWS(base013_sub_823F8550, base013_sub_823E9500, base013_sub_839AB698, base013_sub_82181270, base013_sub_8217D870)
STAGE_DRAWS(tu023_sub_823F8CC0, tu023_sub_823E9C38, tu023_sub_839ABDF8, tu023_sub_82181280, tu023_sub_8217D890)

namespace {

struct Defect {
  const char* name;
  std::vector<uint32_t> stages;  // where the checks run
  bool combat = false;
  bool only_the_update = false;
};
constexpr char kOpenEnds[] = "the open ends are part of the picture and of its edges";
const DefectCase<Defect> kDefects[] = {
    {{"ground_ends_early", {1, 7}}, "ground_ends_early", {kCovered, kReaches}, {}, {kEdges}, kOpenEnds},
    {{"ground_one_column_short", {1, 7}}, "ground_one_column_short", {kReaches}, {}, {kEdges, kCovered}, kOpenEnds},
    {{"update_left_out", {7}, false, true}, "update_left_out", {kCovered, kReaches}, {}, {kEdges}, kOpenEnds},
    {{"ground_stretched", {1}}, "ground_stretched", {kKept}, {}, {kGround, kReaches}, "the stretched ground is the ground itself"},
    {{"ground_repeats", {1, 7}}, "ground_repeats", {kGround}},
    {{"ground_bends", {1, 7}}, "ground_bends", {kGround}},
    {{"stage_ends_uncovered", {3, 8, 11}}, "stage_ends_uncovered", {kEdges}, {}, {kCovered}, "the edge is part of the picture"},
    {{"far_layer_ends", {12}}, "far_layer_ends", {kCovered, kEdges}},
    {{"far_layer_ends", {0}}, "high_sky_ends", {kCovered}},
    {{"far_layer_drifts", {12}}, "far_layer_drifts", {kKept, kMotion}},
    {{"layers_dropped", {4, 5, 9}}, "layers_dropped", {kLayers}, {}, {kCovered, kEdges}, "a dropped layer can be all there is"},
    {{"layer_misplaced", {4, 5, 9}}, "layer_misplaced", {kKept}, {}, {kLayers, kCovered, kEdges}, "it stands where another one is missing"},
    {{"window_stretched", {1}}, "window_stretched", {kSlides}, {},
     {kTogether, kCovered, kEdges, kLayers, kReaches, kKept, kGround}, "every place in the picture follows the window"},
    {{"wrong_way", {3, 7}}, "wrong_way", {kSlides}, {},
     {kCovered, kEdges, kLayers, kReaches, kKept, kGround}, "the picture then ends outside the stage"},
    {{"option_ignored", {0}}, "option_ignored", {kFraming, kSuper}, {}, {kLogged}, "the scene then fills with either setting"},
    {{"everywhere", {0}}, "everywhere", {kElsewhere}},
    {{"camera_moved", {0}, true}, "camera_moved", {kCombat, kRolledBack}, {}, {kInCombat, kSetup}, "the fighters then stand elsewhere"},
    {{"wish_logged", {0}}, "wish_logged", {kLogged}},
    {{"stage_not_logged", {0, 1}}, "stage_not_logged", {kLogged}},
    {{"far_wall_late", {11}}, "far_wall_late", {kCovered}, {}, {kEdges}, "the wall ends at the edge of the picture"},
    {{"far_layer_jumps", {12}}, "far_layer_jumps", {kMotion}, {}, {kLayers}, "the sky is then gone from where it was"},
    {{"far_layer_bends", {12}}, "far_layer_bends", {kMotion}},
    {{"clamp_jumps", {2}}, "clamp_jumps", {kSlides}},
    {{"ground_misaligned", {1, 7}}, "ground_misaligned", {kGround}},
    {{"super_framed", {0}}, "super_framed", {kSuper}},
    {{"super_unslid", {0}}, "super_unslid", {kSuper, kLogged}},
    {{"hole_moved", {8}}, "hole_moved", {kCovered}, {}, {kEdges}, kOpenEnds},
    {{"hole_compensated", {8}}, "hole_compensated", {kCovered}},
    {{"line_across", {0}}, "line_across", {kCovered, kEdges, kInside}},
    {{"line_down", {0}}, "line_down", {kCovered, kEdges}},
    {{"between_positions", {0}}, "between_positions", {kCovered}},
    {{"lower_layer_gone", {0}}, "lower_layer_gone", {kCovered, kInside}, {}, {kEdges}, kOpenEnds},
    {{"interior_changed", {0}}, "interior_changed", {kInside}},
    {{"fractional_scale", {0}}, "fractional_scale", {kEdges}},
    {{"transparency_opens", {0}}, "transparency_opens", {kClasses}, {}, {kCovered, kEdges, kInside}, "every layer of the art has such places"},
    {{"black_art_opens", {0}}, "black_art_opens", {kClasses}, {}, {kCovered, kEdges, kInside}, "the stage has black art of its own"},
    {{"rollback_incomplete", {0}, true}, "rollback_incomplete", {kRolledBack}, {}, {kInCombat, kSetup}, "the fighters then stand elsewhere"},
};
const DefectCase<Defect>* g_case = nullptr;
int g_baseline_failures = 0;
bool g_report = false;

std::string Where(uint32_t stage, int camera, const std::string& more = {}) {
  return std::string(g_build->fight.name) + ", " + ssf2t::ArenaStageName(uint8_t(stage)) + ", camera " +
         std::to_string(camera) + (more.empty() ? "" : ", " + more);
}

// Runs work(0..count) on a few threads.
template <typename Work>
void InParallel(size_t count, Work&& work) {
  std::atomic<size_t> next{0};
  std::vector<std::thread> threads;
  for (unsigned i = 0; i < std::clamp(std::thread::hardware_concurrency(), 1u, 6u); ++i) {
    threads.emplace_back([&] {
      for (size_t at; (at = next.fetch_add(1)) < count;) work(at);
    });
  }
  for (std::thread& thread : threads) thread.join();
}

constexpr PictureSize kGuest{1280, 720};
// Its first and last columns are where the outermost MSAA samples of a 2560 pixels wide picture lie.
constexpr PictureSize kSamples{20480, 720};

// A layer the port moves: from `least` to `most` units of 1920 to the right of its place, and whether Original shows it there.
struct MovedLayer {
  uint32_t stage;
  const char* name;
  double least, most;
  bool in_original;
};
constexpr MovedLayer kMovedLayers[] = {{0, "sky", -18, 0, true}, {11, "far_BG_R", -5.2, 0, false}, {12, "Far_BG", 0, 72, true}};

// Two parts of a stage's art that leave a gap between them, which Original shows wherever no nearer layer hides it.
struct OwnGap {
  uint32_t stage;
  const char *upper, *lower;
};
constexpr OwnGap kOwnGaps[] = {{14, "Cliff_side", "railing"}, {15, "Mid_BG_01", "Ground"}};

bool Named(const StageTexture* texture, std::string_view name) {
  return texture && texture->name.ends_with(name) && texture->name[texture->name.size() - name.size() - 1] == '\\';
}

const MovedLayer* Moved(uint32_t stage, const Drawn& drawn) {
  const auto found = std::ranges::find_if(
      kMovedLayers, [&](const MovedLayer& moved) { return moved.stage == stage && Named(drawn.texture, moved.name); });
  return found == std::end(kMovedLayers) ? nullptr : &*found;
}

struct Scene {
  bool fill = true;
  int camera = 0, height = 0;
  uint32_t frame = 0;
  bool in_the_air = false;  // both fighters, so high that the window is at its upper limit
};

class ArenaTests {
 public:
  ArenaTests(PPCContext& ctx, uint8_t* base) : arena_{g_build->fight, ctx, base} {}

  bool Boot() { return arena_.Boot(); }

  void Run() {
    Classes();
    if (!g_case || g_case->defect.combat) Combat();
    if (g_case && g_case->defect.combat) return;
    const bool ready = EnterFight(1);
    Expect(ready, kSetup, g_build->fight.name);
    if (!ready) return;
    for (uint32_t stage = 0; stage < kStageCount; ++stage) {
      if (g_case && std::ranges::find(g_case->defect.stages, stage) == g_case->defect.stages.end()) continue;
      if (!LoadStage(stage)) {
        Expect(false, kNames, Where(stage, 0));
        continue;
      }
      if (g_report) {
        Report(stage);
      } else {
        Name(stage);
        Draws(stage);
        Moves(stage);
        if (Needs(g_case, {kCovered, kEdges})) Covers(stage);
        if (Needs(g_case, {kInside})) Inside(stage);
        Supers(stage);
        Logs(stage);
      }
      DropStage();
    }
  }

 private:
  uint8_t* base() const { return arena_.base; }

  // Also after a fight: the game clears where it was before the next one.
  bool EnterMatch(uint32_t seed) {
    for (uint32_t word = 0; word < 12; ++word) arena_.Half(arena_.block + word * 2, 0);
    arena_.Word(arena_.fight.game_state, arena_.block);
    arena_.Call(arena_.fight.seed, {seed, 0, 0});
    arena_.Byte(arena_.fight.style, kRemix), arena_.Byte(arena_.fight.mode, kLocalMatch);
    arena_.Byte(arena_.block + kSidesInPlay, 3), arena_.Byte(arena_.block + kDifficulty, 3);
    for (int side = 0; side < 2; ++side) {
      const uint32_t fighter = arena_.Fighter(side);
      arena_.Byte(fighter + kSide, uint8_t(side)), arena_.Byte(fighter + kCharacter, kRyu);
      arena_.Byte(fighter + kHumanFlag, 1), arena_.Byte(fighter + kJoined, 1);
      arena_.Half(fighter + kOpponent, uint16_t(kFighterBlock[1 - side]));
    }
    arena_.LoadFighters();
    arena_.Call(arena_.fight.enter_fight);
    arena_.Half(arena_.block + kSubPhase, 4);
    arena_.Call(arena_.fight.step);
    return arena_.StartRound(seed);
  }

  bool EnterFight(uint32_t seed) {
    arena_.Restart();
    if (!EnterMatch(seed)) return false;
    g_load_texture = LoadTexture;
    arena_.Call(g_build->screen_adjust);
    arena_.Byte(g_build->widescreen, 1), arena_.Word(g_build->widescreen_mode, 1);
    device_ = g_heap.next;
    g_heap.next += kDeviceBytes + kVertexBytes;
    std::memset(arena_.At(device_), 0, kDeviceBytes + kVertexBytes);
    arena_.Word(g_build->device, device_);
    return true;
  }

  bool LoadStage(uint32_t stage) {
    mark_ = g_heap.next;
    g_loader_runs = arena_.scratch + 0x80;
    g_loading = g_stage_files = true;
    arena_.Call(g_build->load_stage, {stage});
    g_loading = g_stage_files = false;
    scroll_.clear();
    for (const uint32_t layer : Layers()) scroll_[layer] = {arena_.Word(layer + kScrollU), arena_.Word(layer + kScrollV)};
    return arena_.Word(ssf2t::kHdStage) == stage && !g_textures.empty() && !scroll_.empty();
  }

  void DropStage() {
    g_textures.clear();
    std::memset(arena_.At(mark_), 0, g_heap.next - mark_);
    g_heap.next = mark_;
  }

  std::vector<uint32_t> Layers() const {
    constexpr uint32_t kNext = 60;
    std::vector<uint32_t> layers;
    for (uint32_t at = arena_.Word(g_build->layers); at != 0 && at != 0xFFFFFFFF; at = arena_.Word(at + kNext)) layers.push_back(at);
    return layers;
  }

  // The stage as it was loaded: some layers move on with every picture.
  Picture Draw(const Scene& scene) {
    for (const auto& [layer, at] : scroll_) arena_.Word(layer + kScrollU, at[0]), arena_.Word(layer + kScrollV, at[1]);
    ssf2t::SetFightAreaFill(scene.fill);
    arena_.Half(g_build->camera, uint16_t(scene.camera));
    arena_.Half(arena_.block + kCameraHeight, uint16_t(scene.height));
    arena_.Word(g_build->frame, scene.frame);
    const uint32_t height = arena_.Word(g_build->fighters_height);
    if (scene.in_the_air) arena_.Word(g_build->fighters_height, std::bit_cast<uint32_t>(1000.0f));
    Picture picture = DrawAsIs();
    if (scene.in_the_air) arena_.Word(g_build->fighters_height, height);
    if (scene.fill && !picture.empty()) Damage(picture, scene.camera);
    return picture;
  }

  // What the counterproofs do to the finished picture of Fill, in pixels of 1280x720. The game's draws stay as they are.
  static void Damage(Picture& picture, [[maybe_unused]] int camera) {
    [[maybe_unused]] const auto spot = [&](int x, int y, int wide, int high, bool opens) {
      const double across = kGuest.width, down = kGuest.height;
      picture.back().picture.spots.push_back({x / across, y / down, (x + wide) / across, (y + high) / down, opens});
    };
    if (DEFECT(hole_moved)) spot(1272, 542, 8, 5, false), spot(1272, 442, 8, 5, true);
    if (DEFECT(hole_compensated)) spot(1272, 542, 8, 5, false), spot(1256, 300, 8, 5, true);
    if (DEFECT(line_across)) spot(0, 300, kGuest.width, 1, true);
    if (DEFECT(line_down)) spot(kGuest.width - 1, 0, 1, kGuest.height, true);
    if (DEFECT(between_positions) && camera == 205) spot(4, 100, 2, 9, true);
    if (DEFECT(lower_layer_gone)) picture.front().picture.triangles.clear();
    if (DEFECT(interior_changed)) {
      for (auto& triangle : picture.front().picture.triangles) {
        for (PictureVertex& vertex : triangle) vertex.colour = 0xFFC0C0C0;
      }
    }
  }

  // As many pixels are open as without the counterproof's holes, so that only where they are tells them apart.
  void SameNumber(uint32_t stage) {
    Picture picture = Draw({});
    const Columns band = Revealed(picture, kGuest)[1];
    const size_t damaged = OpenPixels(InPicture(picture), kGuest, band).size();
    picture.back().picture.spots.clear();
    const size_t healthy = OpenPixels(InPicture(picture), kGuest, band).size();
    Expect(damaged == healthy && healthy > 0, kSetup, Where(stage, 0, std::to_string(damaged) + " open pixels, not " + std::to_string(healthy)));
  }

  // One row of made up art with a pixel of every kind. Behind the grille Original shows the first veil's place open, but not the second
  // one's; the third veil's place is open there as well, but not that of the grille behind it.
  static void Classes() {
    const auto texture = [](const char* name, Texel texel) {
      StageTexture made;
      made.name = name, made.width = 144, made.height = 4;
      made.texels.assign(size_t(made.width * made.height), texel);
      return made;
    };
    const StageTexture wall = texture("wall", {90, 80, 70, 255}), night = texture("night", {0, 0, 0, 255}),
                       grille = texture("grille", {200, 200, 200, 0}), veil = texture("veil", {90, 80, 70, 128});
    constexpr PictureSize kRow{18, 1};
    const auto across = [&](const StageTexture& art, int from, int to) {
      const double left = double(from) / kRow.width, right = double(to) / kRow.width;
      const PictureVertex a{left, 0, left, 0, 0xFFFFFFFF}, b{right, 0, right, 0, 0xFFFFFFFF},
          c{right, 1, right, 1, 0xFFFFFFFF}, d{left, 1, left, 1, 0xFFFFFFFF};
      return StageDraw{.texture = &art, .triangles = {{a, b, c}, {a, c, d}}, .spots = {}};
    };
    const std::vector<StageDraw> picture{across(wall, 0, 4),     across(night, 4, 6),    across(wall, 7, 9),      across(grille, 2, 4),
                                         across(grille, 6, 10),  across(wall, 12, 13),   across(wall, 14, 15),    across(wall, 16, 17),
                                         across(grille, 17, 18), across(veil, 13, 14),   across(veil, 15, 16),    across(veil, 17, 18),
                                         across(grille, 13, 14), across(grille, 15, 16)};
    const Columns all{0, kRow.width};
    OpenArt original;
    original.Add({6, 0, {{&grille, 52, 2, 8, 4}}});
    original.Add({0, 0, {{&veil, 108, 2, 8, 4}, {&grille, 20, 2, 8, 4}}});
    original.Add({0, 0, {{&grille, 20, 2, 8, 4}, {&veil, 140, 2, 8, 4}}});
    const std::vector<OpenPixel> open = OpenPixels(picture, kRow, all), newly = NewlyOpen(open, original, picture, kRow);
    using enum Shown;
    const std::vector<Shown> wanted{kArt, kArt, kOverAnother, kOverAnother, kBlackArt, kBlackArt,
                                    kAsOriginal, kOverAnother, kOverAnother, kNewlyOpen, kNoArt, kNoArt,
                                    kArt, kAsOriginal, kArt, kNewlyOpen, kArt, kNewlyOpen};
    const std::vector<Shown> shown = Classify(picture, kRow, all, open, newly);
    const auto differs = std::ranges::mismatch(shown, wanted).in1 - shown.begin();
    Expect(shown == wanted, kClasses, "column " + std::to_string(differs));
  }

  Picture DrawAsIs() {
    arena_.Word(g_build->vertex_at, device_ + kDeviceBytes);
    arena_.Word(g_build->vertex_at - 4, device_ + kDeviceBytes + kVertexBytes);
    g_picture.clear(), g_sprite_slides.clear();
    arena_.Call(g_build->scene);
    return std::move(g_picture);
  }

  void Name(uint32_t stage) {
    const auto letters = [](std::string_view text) {
      std::string kept;
      for (const char c : text) {
        if (std::isalnum(uint8_t(c))) kept += char(std::tolower(uint8_t(c)));
      }
      return kept;
    };
    const fs::path file = [&] {
      std::string path = GuestText(base(), arena_.Word(g_build->stage_table + 4 * stage));
      std::ranges::replace(path, '\\', '/');
      return fs::path(path);
    }();
    for (const auto& [at, texture] : g_textures) Expect(!texture->mips, kFilter, Where(stage, 0, texture->name));
    Expect(letters(ssf2t::ArenaStageName(uint8_t(stage))).ends_with(letters(file.stem().string())), kNames,
           Where(stage, 0, file.string()));
  }

  // What the draws of the two settings have in common, position by position.
  void Draws(uint32_t stage) {
    std::optional<Picture> last;
    std::vector<double> slides;
    for (int camera = 0; camera <= kLastCamera; ++camera) {
      const std::string where = Where(stage, camera);
      const Picture original = Draw({.fill = false, .camera = camera});
      Framing(original, where);
      Picture fill = Draw({.camera = camera});
      const double slide = fill.empty() ? 1e9 : fill.front().Slide();
      slides.push_back(slide);
      Expect(!fill.empty() && std::abs(slide) < 19 && (camera != 0 || slide > 0) && (camera != kLastCamera || slide < 0), kSlides,
             where + ", slide " + std::to_string(slide));
      Together(fill, slide, where);
      std::vector<const Drawn*> added = Added(stage, original, fill, where);
      GoesOn(original, fill, added, where);
      Expect(std::ranges::all_of(added, [](const Drawn* layer) { return layer->High() < 0 || layer->Low() > double(kLayerSpace); }), kKept,
             where + ", a layer is drawn that Original shows elsewhere");
      if (last) Stays(*last, fill, where);
      last = std::move(fill);
    }
    const double step = (slides.back() - slides.front()) / kLastCamera;
    for (int camera = 1; camera <= kLastCamera; ++camera) {
      const double moved = slides[size_t(camera)] - slides[size_t(camera) - 1];
      Expect(std::abs(moved - step) < 1e-3, kSlides, Where(stage, camera, "slides " + std::to_string(moved) + ", not " + std::to_string(step)));
    }
  }

  static void Framing(const Picture& original, const std::string& where) {
    bool framed = !original.empty();
    for (const Drawn& drawn : original) {
      framed &= std::abs(drawn.left) < 1e-2 && (std::abs(drawn.width - kLayerSpace) < 0.1 || std::abs(drawn.width - kFightSpace) < 0.1);
      if (!drawn.IsGround()) continue;
      const Edge horizon = GroundOf(original, drawn.texture).horizon;
      framed &= std::abs(horizon.low - kSideBar) < 1e-2 && std::abs(horizon.high - (kFightSpace - kSideBar)) < 1e-2;
    }
    Expect(framed, kFraming, where);
  }

  static void Together(const Picture& fill, double slide, const std::string& where) {
    bool together = !g_sprite_slides.empty(), wide = true;
    for (const Drawn& drawn : fill) {
      together &= std::abs(drawn.Slide() - slide) < 1e-2;
      wide &= std::abs(drawn.width - kLayerSpace) < 0.1 || std::abs(drawn.width - kFightSpace) < 0.1;
    }
    for (const double sprites : g_sprite_slides) together &= std::abs(sprites - slide) < 1e-2;
    Expect(together, kTogether, where);
    Expect(wide, kSlides, where + ", another width");
  }

  // The same draw, `delay` units further right.
  static bool Same(const Drawn& a, const Drawn& b, double delay) {
    if (a.texture != b.texture || a.vertices.size() != b.vertices.size()) return false;
    for (size_t i = 0; i < a.vertices.size(); ++i) {
      const PictureVertex &x = a.vertices[i], &y = b.vertices[i];
      if (std::abs(x.x + delay - y.x) > 1e-2 || std::abs(x.y - y.y) > 1e-2 || std::abs(x.u - y.u) > 1e-4 || std::abs(x.v - y.v) > 1e-4 ||
          x.colour != y.colour) {
        return false;
      }
    }
    return true;
  }

  // The draws of `fill` that `original` does not have; the others must all be there, in their order.
  static std::vector<const Drawn*> Added(uint32_t stage, const Picture& original, const Picture& fill, const std::string& where) {
    std::vector<const Drawn*> added;
    size_t at = 0;
    for (const Drawn& drawn : fill) {
      double delay = 0;
      if (const MovedLayer* moved = Moved(stage, drawn); moved && at < original.size() && original[at].texture == drawn.texture) {
        delay = std::clamp(drawn.Low() - original[at].Low(), moved->least, moved->most);
      }
      if (at < original.size() && Same(original[at], drawn, delay)) {
        ++at;
      } else {
        added.push_back(&drawn);
      }
    }
    Expect(at == original.size(), kKept, where + ", draw " + std::to_string(at) + " of " + std::to_string(original.size()));
    return added;
  }

  // Where the ground's texture lies along one of its two edges.
  struct Edge {
    double y = 0, low = 1e9, high = -1e9, u_low = 0, u_high = 0;
    double U(double x) const { return u_low + (x - low) * (u_high - u_low) / (high - low); }
  };
  static Edge EdgeAt(const std::vector<const Drawn*>& parts, double y) {
    Edge edge{.y = y};
    for (const Drawn* part : parts) {
      for (const PictureVertex& vertex : part->vertices) {
        if (std::abs(vertex.y - y) > 1e-3) continue;
        if (vertex.x < edge.low) edge.low = vertex.x, edge.u_low = vertex.u;
        if (vertex.x > edge.high) edge.high = vertex.x, edge.u_high = vertex.u;
      }
    }
    return edge;
  }
  // A ground, or a ceiling, in the parts the game draws it in. The short edge is the one at the horizon.
  struct Ground {
    Edge horizon, front;
  };
  static Ground GroundOf(const Picture& picture, const StageTexture* texture) {
    std::vector<const Drawn*> parts;
    double top = 1e9, low = -1e9;
    for (const Drawn& drawn : picture) {
      if (!drawn.IsGround() || drawn.texture != texture) continue;
      parts.push_back(&drawn);
      for (const PictureVertex& vertex : drawn.vertices) top = std::min(top, vertex.y), low = std::max(low, vertex.y);
    }
    const Edge first = EdgeAt(parts, top), last = EdgeAt(parts, low);
    return first.high - first.low < last.high - last.low ? Ground{first, last} : Ground{last, first};
  }

  static void GoesOn(const Picture& original, const Picture& fill, std::vector<const Drawn*>& added, const std::string& where) {
    std::set<const StageTexture*> textures;
    for (const Drawn& drawn : original) {
      if (drawn.IsGround()) textures.insert(drawn.texture);
    }
    for (const StageTexture* texture : textures) {
      const Ground ground = GroundOf(original, texture), wider = GroundOf(fill, texture);
      const double left = fill.front().Slide(), right = left + double(kFightSpace);
      std::string wrong;
      for (const Drawn* piece : added) {
        if (!piece->IsGround() || piece->texture != texture) continue;
        for (const PictureVertex& vertex : piece->vertices) {
          for (const Edge& edge : {ground.horizon, ground.front}) {
            if (std::abs(vertex.y - edge.y) > 1e-3 || std::abs(vertex.u - edge.U(vertex.x)) < 5e-4) continue;
            wrong = "another scale or place, " + std::to_string(vertex.x) + " has " + std::to_string(vertex.u) + " not " +
                    std::to_string(edge.U(vertex.x));
          }
          if (std::abs(vertex.y - ground.horizon.y) < 1e-3 && vertex.x > left && vertex.x < right && (vertex.u < 0 || vertex.u > 1)) {
            wrong = "outside the texture";
          }
        }
      }
      if (std::abs(wider.horizon.U(ground.horizon.low) - ground.horizon.u_low) > 5e-4) wrong = "the ground itself has another scale";
      Expect(wrong.empty(), kGround,
             where + ", " + wrong + ", from " + std::to_string(wider.horizon.low) + " to " + std::to_string(wider.horizon.high));
      Expect(wider.horizon.low < left + 1e-2 && wider.horizon.high > right - 1e-2, kReaches,
             where + ", from " + std::to_string(wider.horizon.low) + " to " + std::to_string(wider.horizon.high));
    }
    std::erase_if(added, [](const Drawn* piece) { return piece->IsGround(); });
  }

  // Between two camera positions a layer may only come or go by the step it moves.
  static void Stays(const Picture& before, const Picture& after, const std::string& where) {
    constexpr double kFarthestStep = 12;
    const auto visible = [](const Drawn& drawn) {
      return std::min(drawn.High(), drawn.left + drawn.width) - std::max(drawn.Low(), drawn.left);
    };
    const auto has = [&](const Picture& picture, const Drawn& layer) {
      return std::ranges::any_of(picture, [&](const Drawn& other) {
        return other.texture == layer.texture && std::abs(other.Low() - layer.Low()) < kFarthestStep &&
               std::abs((other.High() - other.Low()) - (layer.High() - layer.Low())) < 1e-2 &&
               std::abs(other.vertices[0].y - layer.vertices[0].y) < 1e-2;
      });
    };
    for (const auto& [here, there] : {std::pair{&before, &after}, std::pair{&after, &before}}) {
      for (const Drawn& layer : *here) {
        if (layer.IsGround() || visible(layer) < kFarthestStep || has(*there, layer)) continue;
        Expect(false, kLayers, where + ", " + (layer.texture ? layer.texture->name : "") + " with " + std::to_string(visible(layer)) + " units");
      }
    }
    Expect(true, kLayers, where);
  }

  // Where the layer Fill moves stands at every camera position, against where the game's own numbers put it.
  void Moves(uint32_t stage) {
    const auto moved = std::ranges::find(kMovedLayers, stage, &MovedLayer::stage);
    if (moved == std::end(kMovedLayers)) return;
    constexpr uint32_t kLayerX = 4, kLayerDepth = 36;
    double x = 0, speed = 0;
    for (const uint32_t layer : Layers()) {
      const auto texture = g_textures.find(arena_.Word(layer + kLayerTexture) + 4);
      if (texture == g_textures.end() || !Named(texture->second.get(), moved->name)) continue;
      x = int32_t(arena_.Word(layer + kLayerX)), speed = (double(arena_.Word(layer + kLayerDepth)) - kLayerSpace) / kLastCamera;
    }
    Expect(speed > 0, kSetup, Where(stage, 0, moved->name));
    const auto place = [&](int camera) -> std::optional<double> {
      for (const Drawn& drawn : Draw({.camera = camera})) {
        if (Named(drawn.texture, moved->name)) return drawn.Low();
      }
      return std::nullopt;
    };
    std::vector<std::optional<double>> places;
    std::optional<double> last_step;
    for (int camera = 0; camera <= kLastCamera; ++camera) {
      places.push_back(place(camera));
      if (!places.back()) continue;
      const double offset = *places.back() - (x - speed * camera);
      Expect(offset > moved->least - 1e-2 && offset < moved->most + 1e-2, kMotion, Where(stage, camera, "moved by " + std::to_string(offset)));
      if (camera == 0 || !places[size_t(camera) - 1]) continue;
      const double step = *places[size_t(camera) - 1] - *places.back();
      Expect(step > 0.65 * speed && step < 1.15 * speed, kMotion,
             Where(stage, camera, "goes " + std::to_string(step) + ", its own speed is " + std::to_string(speed)));
      Expect(!last_step || std::abs(step - *last_step) < 0.03, kMotion,
             Where(stage, camera, "from " + std::to_string(last_step.value_or(0)) + " to " + std::to_string(step)));
      last_step = step;
    }
    // Turns, a shaken camera, a crossing and a new round in the middle: only the camera's position counts.
    for (const int camera : {384, 383, 384, 192, 0, 1, 0, 130, 129, 131, 128, 132, 110, 109, 200, 198, 202, 199, 384, 0, 192}) {
      const std::optional<double> again = place(camera), first = places[size_t(camera)];
      Expect(again.has_value() == first.has_value() && (!again || std::abs(*again - *first) < 1e-3), kMotion, Where(stage, camera, "on the way back"));
    }
  }

  struct Shot {
    Scene scene;
    PictureSize size;
    int columns;  // at each side; 0 is all that Original never shows
    bool smooth = false;
  };

  static std::vector<StageDraw> InPicture(const Picture& picture) {
    std::vector<StageDraw> draws;
    for (const Drawn& drawn : picture) draws.push_back(drawn.picture);
    return draws;
  }

  // The part of a picture that lies outside the original framing.
  static std::array<Columns, 2> Revealed(const Picture& picture, PictureSize size) {
    const double slide = picture.front().Slide(), scale = size.width / double(kFightSpace);
    return {{{0, std::max(0, int(std::ceil((kSideBar - slide) * scale)))},
             {std::min(size.width, int(std::floor((kFightSpace - kSideBar - slide) * scale))), size.width}}};
  }

  // What decides where the rows of a picture fall on the art.
  struct View {
    uint32_t frame;
    int height, rows;
    bool smooth, in_the_air;
    auto operator<=>(const View&) const = default;
  };
  static View ViewOf(const Shot& shot) { return {shot.scene.frame, shot.scene.height, shot.size.height, shot.smooth, shot.scene.in_the_air}; }

  static OpenArt::Parts OwnGapOf(uint32_t stage) {
    OpenArt::Parts parts{};
    const auto gap = std::ranges::find(kOwnGaps, stage, &OwnGap::stage);
    for (const auto& [at, texture] : g_textures) {
      if (gap == std::end(kOwnGaps)) break;
      if (Named(texture.get(), gap->upper)) parts[0] = texture.get();
      if (Named(texture.get(), gap->lower)) parts[1] = texture.get();
    }
    return parts;
  }

  // The places of the stage's art that Original shows open on some rows, at these positions of its camera.
  void AddOriginal(std::map<View, OpenArt>& arts, const std::map<View, std::vector<int>>& rows, std::span<const int> cameras) {
    struct Look {
      const View* view;
      const std::vector<int>* rows;
      std::vector<StageDraw> picture;
      std::vector<OpenPixel> open;
    };
    std::vector<Look> looks;
    for (const auto& [view, wanted] : rows) {
      for (const int camera : cameras) {
        const Scene scene{.fill = false, .camera = camera, .height = view.height, .frame = view.frame, .in_the_air = view.in_the_air};
        looks.push_back({&view, &wanted, InPicture(Draw(scene)), {}});
      }
    }
    const int bar = int(kSideBar) * kGuest.width / int(kFightSpace);
    InParallel(looks.size(), [&](size_t i) {
      Look& look = looks[i];
      look.open = OpenPixels(look.picture, {kGuest.width, look.view->rows}, {bar, kGuest.width - bar}, look.view->smooth, *look.rows);
    });
    InParallel(rows.size(), [&](size_t which) {
      OpenArt& art = arts.at(*looks[which * cameras.size()].view);
      for (size_t i = which * cameras.size(); i < (which + 1) * cameras.size(); ++i) {
        for (const OpenPixel& pixel : looks[i].open) art.Add(pixel);
      }
    });
  }

  // All the open pixels of the shots, and those of them that Original shows nowhere.
  struct Gaps {
    std::vector<OpenPixel> open, newly;
  };
  std::vector<Gaps> FindGaps(uint32_t stage, std::span<const Shot> shots) {
    std::vector<std::vector<StageDraw>> pictures;
    std::vector<std::array<Columns, 2>> sides;
    for (const Shot& shot : shots) {
      const Picture picture = Draw(shot.scene);
      pictures.push_back(InPicture(picture));
      if (DEFECT(fractional_scale) && shot.size.width % 640 != 0) {
        pictures.back().back().spots.push_back({1 - 1.0 / shot.size.width, 0, 1, 1, true});
      }
      sides.push_back(shot.columns == 0 ? Revealed(picture, shot.size)
                                        : std::array<Columns, 2>{{{0, shot.columns}, {shot.size.width - shot.columns, shot.size.width}}});
    }
    std::vector<Gaps> gaps(shots.size());
    InParallel(shots.size(), [&](size_t i) {
      for (const Columns& columns : sides[i]) {
        if (columns.first >= columns.last) continue;
        for (OpenPixel& pixel : OpenPixels(pictures[i], shots[i].size, columns, shots[i].smooth)) gaps[i].open.push_back(std::move(pixel));
      }
    });
    for (Gaps& gap : gaps) gap.newly = gap.open;
    // Few positions of Original explain most of it; all of them only what is left.
    std::map<View, OpenArt> arts;
    std::set<int> seen;
    for (const int step : {16, 4, 1}) {
      std::map<View, std::vector<int>> rows;
      for (size_t i = 0; i < shots.size(); ++i) {
        if (gaps[i].newly.empty()) continue;
        std::vector<int>& wanted = rows[ViewOf(shots[i])];
        for (const OpenPixel& pixel : gaps[i].open) wanted.push_back(pixel.y);
        arts.try_emplace(ViewOf(shots[i]), OwnGapOf(stage));
      }
      for (auto& [view, wanted] : rows) {
        std::ranges::sort(wanted);
        wanted.erase(std::ranges::unique(wanted).begin(), wanted.end());
      }
      if (rows.empty()) break;
      // With a defect, what the positions that explain the healthy picture leave over comes from the defect.
      if (g_defect.empty()) {
        g_steps[stage] = std::min(g_steps.try_emplace(stage, step).first->second, step);
      } else if (!g_report && (!g_steps.contains(stage) || step < g_steps[stage])) {
        break;
      }
      std::vector<int> cameras;
      for (int camera = 0; camera <= kLastCamera; camera += step) {
        if (seen.insert(camera).second) cameras.push_back(camera);
      }
      AddOriginal(arts, rows, cameras);
      InParallel(shots.size(), [&](size_t i) {
        if (!gaps[i].newly.empty()) gaps[i].newly = NewlyOpen(gaps[i].open, arts.at(ViewOf(shots[i])), pictures[i], shots[i].size);
      });
    }
    return gaps;
  }

  // The art has holes of its own. The wider picture may show those, at whatever place they have there, and no others.
  void Covers(uint32_t stage) {
    std::vector<Shot> shots;
    for (const int height : {0, kMostHeight}) {
      for (int camera = 0; camera <= kLastCamera; ++camera) shots.push_back({{.camera = camera, .height = height}, kGuest, 0});
    }
    for (int height = 1; height < kMostHeight; ++height) {
      for (int camera = 0; camera <= kLastCamera; camera += 48) shots.push_back({{.camera = camera, .height = height}, kGuest, 0});
    }
    const auto top = [&](bool in_the_air) {
      const Picture picture = Draw({.in_the_air = in_the_air});
      return picture.empty() || picture.back().picture.triangles.empty() ? 0.0 : picture.back().picture.triangles[0][0].y;
    };
    Expect(top(true) - top(false) > 0.1, kSetup, Where(stage, 0, "the window follows two fighters in the air"));
    for (const int height : {0, kMostHeight}) {
      for (int camera = 0; camera <= kLastCamera; camera += 4) {
        shots.push_back({{.camera = camera, .height = height, .in_the_air = true}, kGuest, 0});
      }
    }
    for (const uint32_t frame : AnimationFrames()) {
      for (int camera = 0; camera <= kLastCamera; camera += 32) shots.push_back({{.camera = camera, .frame = frame}, kGuest, 0});
    }
    for (const int camera : {0, 1, 2, 3, 64, 109, 128, 147, 191, 192, 193, 320, 381, 382, 383, 384}) {
      shots.push_back({{.camera = camera}, kSamples, 3});
      for (const PictureSize size : {PictureSize{640, 360}, {960, 540}, {1600, 900}, {1920, 1080}, {2560, 1440},
                                     {2880, 1620}, {3840, 2160}, {5120, 2880}}) {
        for (const bool smooth : {false, true}) {
          if (smooth || size.width != 3840) shots.push_back({{.camera = camera}, size, 3, smooth});
        }
      }
    }
    if (DEFECT(hole_moved) || DEFECT(hole_compensated)) SameNumber(stage);
    const std::vector<Gaps> gaps = FindGaps(stage, shots);
    std::map<std::string, std::string> open;  // the cameras of every kind of picture that fails
    for (size_t i = 0; i < shots.size(); ++i) {
      const auto& [scene, size, columns, smooth] = shots[i];
      const std::vector<OpenPixel>& newly = gaps[i].newly;
      const std::string view = "height " + std::to_string(scene.height) + (scene.in_the_air ? " in the air" : "") + ", frame " +
                               std::to_string(scene.frame) + ", " + std::to_string(size.width) + " wide" + (smooth ? ", smoothed" : "");
      std::string found;
      if (!newly.empty()) {
        const OpenPixel& first = newly.front();
        const std::string art = first.art.empty() ? " without any art" : " on " + first.art.front().texture->name;
        const std::string pixels = std::to_string(newly.size()) + " pixels, the first at " + std::to_string(first.x) + ", " + std::to_string(first.y);
        found = ": " + pixels + art;
        open[view + art] += "; camera " + std::to_string(scene.camera) + ": " + pixels;
      }
      Expect(newly.empty(), columns == 0 ? kCovered : kEdges, Where(stage, scene.camera, view + found));
    }
    if (g_defective) return;
    for (const auto& [view, cameras] : open) {
      std::printf("    %s, %s%s\n", ssf2t::ArenaStageName(uint8_t(stage)), view.c_str(), cameras.c_str());
    }
  }

  // Fill's draws through the window of the original framing. A layer it moves for all to see is put back first.
  void Inside(uint32_t stage) {
    std::vector<int> cameras{1, 2, 109, 129, 130, 131, 147, 383};
    for (int camera = 0; camera <= kLastCamera; camera += 32) cameras.push_back(camera);
    std::vector<std::array<std::vector<StageDraw>, 2>> pictures;
    for (const int camera : cameras) {
      std::array<std::vector<StageDraw>, 2> both;
      const Picture original = Draw({.fill = false, .camera = camera}), fill = Draw({.camera = camera});
      for (const Picture* picture : {&original, &fill}) {
        for (const Drawn& drawn : *picture) {
          // Off the pixels' own grid, where a rounding could go either way.
          double right = drawn.left / drawn.width + 1.37e-4;
          const MovedLayer* moved = Moved(stage, drawn);
          if (moved && moved->in_original && picture == &fill) {
            const auto own = std::ranges::find(original, drawn.texture, &Drawn::texture);
            if (own != original.end()) right -= (drawn.Low() - own->Low()) / drawn.width;
          }
          StageDraw draw = drawn.picture;
          for (auto& triangle : draw.triangles) {
            for (PictureVertex& vertex : triangle) vertex.x += right;
          }
          both[picture == &fill].push_back(std::move(draw));
        }
      }
      pictures.push_back(std::move(both));
    }
    std::vector<int> different(cameras.size());
    InParallel(cameras.size(), [&](size_t i) {
      const int bar = int(kSideBar) * kGuest.width / int(kFightSpace);
      std::array<StageCanvas, 2> canvas{StageCanvas(kGuest.width, kGuest.height, bar, kGuest.width - bar),
                                        StageCanvas(kGuest.width, kGuest.height, bar, kGuest.width - bar)};
      for (size_t which = 0; which < 2; ++which) {
        for (const StageDraw& draw : pictures[i][which]) canvas[which].Draw(draw);
      }
      for (size_t at = 0; at < canvas[0].pixels.size(); ++at) {
        const PicturePixel &a = canvas[0].pixels[at], &b = canvas[1].pixels[at];
        constexpr float kEven = 0.02f;
        different[i] += std::abs(a.r - b.r) > kEven || std::abs(a.g - b.g) > kEven || std::abs(a.b - b.b) > kEven || std::abs(a.open - b.open) > kEven;
      }
    });
    for (size_t i = 0; i < cameras.size(); ++i) {
      Expect(different[i] == 0, kInside, Where(stage, cameras[i], std::to_string(different[i]) + " pixels differ"));
    }
  }

  // An effect takes the place of the stage, as when a super ends a round: the game asks for its picture instead of the
  // layers, on black, and draws the fighters through the same window as before and after.
  void Supers(uint32_t stage) {
    const uint32_t effects = arena_.fight.effect_managers[0] + kLiveEffects;
    const auto bars = [&] {
      g_picture.clear();
      arena_.Call(g_build->masks);
      return g_picture.size();
    };
    for (const int camera : {0, 1, 109, 147, 192, 383, kLastCamera}) {
      for (const bool fill : {false, true}) {
        const std::string where = Where(stage, camera, fill ? "Fill 16:9" : "Original");
        const Picture before = Draw({.fill = fill, .camera = camera});
        const std::vector<double> fighters = g_sprite_slides;
        const size_t bars_before = bars();
        Expect(bars_before == (fill ? 0u : 2u), kSuper, where + ", " + std::to_string(bars_before) + " side bars");
        for (const auto& [scene, live] : {std::pair<uint8_t, uint32_t>{0xFF, 0}, {0, 1}, {0xFF, 1}}) {
          arena_.Byte(arena_.block + kEffectScene, scene), arena_.Word(effects, live);
          g_effect_pictures = 0;
          const Picture during = Draw({.fill = fill, .camera = camera});
          const bool same_fighters = std::ranges::equal(g_sprite_slides, fighters, [](double a, double b) { return std::abs(a - b) < 1e-3; });
          Expect(during.empty() && g_effect_pictures == 1 && same_fighters && !fighters.empty() && bars() == bars_before, kSuper,
                 where + ", " + std::to_string(during.size()) + " draws of the stage, " + std::to_string(g_effect_pictures) + " of the effect");
          Expect(ssf2t::g_fight_area_state.view().use == (fill ? ssf2t::FightAreaUse::kFill : ssf2t::FightAreaUse::kOriginal), kLogged,
                 where + ", during a super");
          arena_.Byte(arena_.block + kEffectScene, 0), arena_.Word(effects, 0);
        }
        const Picture after = Draw({.fill = fill, .camera = camera});
        Expect(std::ranges::equal(before, after, [](const Drawn& a, const Drawn& b) { return a.left == b.left && Same(a, b, 0); }), kSuper,
               where + ", the stage comes back as it was");
      }
    }
  }

  // One frame of every picture of the stage's animated layers.
  std::vector<uint32_t> AnimationFrames() const {
    constexpr uint32_t kCount = 44, kDuration = 48, kMostFrames = 40;
    std::set<uint32_t> frames;
    for (const uint32_t layer : Layers()) {
      const uint32_t count = arena_.Word(layer + kCount), duration = arena_.Word(layer + kDuration);
      if (duration <= 1 || duration >= 10000) continue;
      for (uint32_t i = 0; i < std::min(count, kMostFrames); ++i) frames.insert(i * duration);
    }
    std::vector<uint32_t> chosen(frames.begin(), frames.end());
    if (chosen.size() > kMostFrames) {
      std::vector<uint32_t> spread;
      for (uint32_t i = 0; i < kMostFrames; ++i) spread.push_back(chosen[i * chosen.size() / kMostFrames]);
      chosen = spread;
    }
    return chosen;
  }

  void Logs(uint32_t stage) {
    using Use = ssf2t::FightAreaUse;
    const auto shows = [&](Use use, const char* where) {
      const ssf2t::ArenaView view = ssf2t::g_fight_area_state.view();
      Expect(view.use == use && view.stage == stage && view.style == arena_.Byte(arena_.fight.style), kLogged,
             Where(stage, 0, std::string(where) + ": " + ssf2t::FightAreaUseText(view.use) + ", " + ssf2t::ArenaStageName(view.stage)));
    };
    Draw({.fill = false});
    shows(Use::kOriginal, "Original");
    Draw({});
    shows(Use::kFill, "Fill 16:9");
    Expect(ssf2t::g_fight_area_state.view().ground_continues && ssf2t::g_fight_area_state.view().layers_continue, kLogged,
           Where(stage, 0, "the game's code is known"));
    arena_.Byte(arena_.fight.style, kClassic);
    Draw({});
    shows(Use::kFill, "Classic");
    arena_.Byte(arena_.fight.style, kRemix);

    arena_.Byte(g_build->widescreen, 0);
    const Picture narrow = Draw({});
    shows(Use::kNotWidescreen, "a 4:3 display");
    const Picture narrow_original = Draw({.fill = false});
    arena_.Byte(g_build->widescreen, 1);
    Expect(std::ranges::equal(narrow, narrow_original, [](const Drawn& a, const Drawn& b) { return a.left == b.left && Same(a, b, 0); }),
           kElsewhere, Where(stage, 0, "a 4:3 display"));

    // The interface is drawn outside the scene, through the same projection code.
    for (const bool active : {true, false}) {
      arena_.Byte(g_build->fight_active, active);
      std::array<double, 2> left{};
      for (const bool fill : {false, true}) {
        ssf2t::SetFightAreaFill(fill);
        PPCContext& ctx = arena_.ctx;
        const PPCContext saved = ctx;
        ctx.f1.f64 = kFightSpace, ctx.f2.f64 = 480;
        arena_.Call(g_build->projection_setup);
        ctx = saved;
        left[size_t(fill)] = GuestWindow(base()).left;
      }
      Expect(left[0] == left[1], kElsewhere, Where(stage, 0, active ? "the interface of a fight" : "a menu"));
    }
    const uint32_t drawn = ssf2t::g_fight_area_state.pictures();
    Draw({});
    Expect(ssf2t::g_fight_area_state.pictures() == drawn, kLogged, Where(stage, 0, "a menu is no arena"));
    arena_.Byte(g_build->fight_active, 1);
  }

  struct Fought {
    std::vector<uint64_t> states;
    int least_camera = 1 << 20, most_camera = -1, most_height = 0, camera_turns = 0, swaps = 0;
    int supers = 0, super_hits = 0, super_blocks = 0, super_misses = 0, rollbacks = 0, moving_rollbacks = 0;
    bool knocked_out = false, super_knockout = false, new_round = false, rematch = false;
    size_t open = 0;
    std::string open_at;
    bool ready = false;
  };

  // All the game's own rollback saves of a fight, but for where in the list of draws a fighter goes, and the camera.
  uint64_t FightState() const {
    std::vector<uint8_t> state(arena_.At(arena_.block), arena_.At(arena_.block) + ssf2t::netplay::kArenaSaveSize);
    for (size_t at = 0; at < state.size(); at += 4) {
      const uint32_t word = LoadBE32(state.data() + at, 0);
      if (word >= g_build->draws[0] && word < g_build->draws[1]) ssf2t::StoreBE32(state.data() + at, 0, 0);
    }
    return Hash(state, Hash({arena_.At(g_build->camera - 16), 40}, 1));
  }

  static uint64_t Hash(std::span<const uint8_t> bytes, uint64_t hash) {
    for (size_t at = 0; at + 8 <= bytes.size(); at += 8) {
      uint64_t word;
      std::memcpy(&word, bytes.data() + at, 8);
      hash = (hash ^ word) * 0x9E3779B97F4A7C15ull;
      hash ^= hash >> 32;
    }
    return hash;
  }

  // The game's own save and load of a fight, as the port's online matches use them.
  class Rollback {
   public:
    explicit Rollback(const FightArena& arena) : arena_(arena) {
      using namespace ssf2t::netplay;
      const GuestCalls calls{g_build->rollback, arena.fight.step};
      if (g_build == &kBase) {
        game_ = std::make_unique<GuestSimulation<Base013Netplay>>(arena.ctx, arena.base, calls);
      } else {
        game_ = std::make_unique<GuestSimulation<TitleUpdate023Netplay>>(arena.ctx, arena.base, calls);
      }
      if (arena.Word(arena.fight.boot_buffer) == 1) {  // no buffer yet since the game's boot
        arena.Word(arena.fight.boot_buffer, g_heap.next);
        g_heap.next += kArenaSaveSize;
      }
    }
    bool Save() { return OnOwnStack([&] { return game_->Save(moment_); }); }
    bool Load() {
      const uint32_t x = arena_.Fighter(0) + kX;
      const uint16_t guessed = arena_.Half(x);
      const bool done = OnOwnStack([&] { return game_->Load(moment_); });
      if (DEFECT(rollback_incomplete)) arena_.Half(x, guessed);
      return done;
    }

   private:
    template <typename Work>
    bool OnOwnStack(Work&& work) const {
      const PPCContext saved = arena_.ctx;
      arena_.ctx.r1.u32 -= 0x200;
      const bool done = work();
      arena_.ctx = saved;
      return done;
    }

    const FightArena& arena_;
    std::unique_ptr<ssf2t::netplay::Simulation> game_;
    std::vector<uint8_t> moment_;
  };

  // The same pads with either setting, the stage drawn after every step. With rollbacks the fight also plays on with wrong
  // pads every now and then, is drawn, and goes back.
  Fought Fight(bool fill, bool rollbacks) {
    Fought fought;
    fought.ready = EnterFight(1) && LoadStage(0);
    if (!fought.ready) return fought;
    ssf2t::SetFightAreaFill(fill);
    std::vector<std::vector<StageDraw>> pictures;
    int side = 0, last_camera = -1, last_turn = 0;
    const auto advance = [&](uint16_t first, uint16_t second) {
      arena_.Half(arena_.block + kPadWord[0], first), arena_.Half(arena_.block + kPadWord[1], second);
      for (PPCFunc* part : {arena_.fight.step, g_build->follow_fighters, g_build->publish_camera}) arena_.Call(part);
      arena_.Word(g_build->frame, arena_.Word(g_build->frame) + 1);
      return DrawAsIs();
    };
    const auto camera_now = [&] { return int(int16_t(arena_.Half(g_build->camera))); };
    const auto health = [&](int who) { return int(int16_t(arena_.Half(arena_.Fighter(who) + kHealth))); };
    Rollback rollback(arena_);
    constexpr int kEvery = 19, kDepth = 7;
    const auto wrong_guess = [&](uint16_t first, uint16_t second) {
      const uint32_t frame = arena_.Word(g_build->frame), paces = arena_.Word(g_build->paces);
      const std::span<uint8_t> loops(arena_.At(arena_.Variable(kEffectLoops)), kEffectLoopBytes);
      const std::vector<uint8_t> loops_before(loops.begin(), loops.end());
      const int camera = camera_now();
      bool done = rollback.Save();
      const bool to_the_right = fought.rollbacks % 2 != 0;
      for (int i = 0; i < kDepth; ++i) {
        advance(uint16_t(first ^ (to_the_right ? kRight : kLeft)), uint16_t(second ^ (to_the_right ? kRight : kLeft)));
      }
      fought.moving_rollbacks += camera_now() != camera;
      done &= rollback.Load();
      arena_.Word(g_build->frame, frame), arena_.Word(g_build->paces, paces);
      std::ranges::copy(loops_before, loops.begin());
      arena_.Call(g_build->publish_camera);
      fought.rollbacks += done;
    };
    const auto step = [&](uint16_t first, uint16_t second, int frames) {
      for (int i = 0; i < frames; ++i) {
        if (rollbacks && fought.states.size() % kEvery == kEvery - 1) wrong_guess(first, second);
        const int meter = arena_.Byte(arena_.Fighter(0) + kMeter);
        pictures.push_back(InPicture(advance(first, second)));
       fought.states.push_back(FightState());
        fought.supers += meter == kFullMeter && arena_.Byte(arena_.Fighter(0) + kMeter) == 0;
        const int camera = camera_now(), turn = last_camera < 0 ? 0 : camera - last_camera;
        fought.camera_turns += turn != 0 && last_turn != 0 && (turn > 0) != (last_turn > 0);
        if (turn != 0) last_turn = turn;
        last_camera = camera;
        fought.least_camera = std::min(fought.least_camera, camera), fought.most_camera = std::max(fought.most_camera, camera);
        fought.most_height = std::max<int>(fought.most_height, int16_t(arena_.Half(arena_.block + kCameraHeight)));
        const int now = int16_t(arena_.Half(arena_.Fighter(0) + kX)) < int16_t(arena_.Half(arena_.Fighter(1) + kX)) ? 1 : -1;
        fought.swaps += side != 0 && now != side;
        side = now;
        fought.knocked_out |= health(1) < 0;
      }
    };
    constexpr uint16_t kPunch = 0x40, kKick = 0x400;
    const auto ahead = [&] { return side > 0 ? kRight : kLeft; };
    const auto fireball = [&](int rest = 70) {
      const uint16_t to = ahead();
      step(kDown, 0, 3), step(kDown | to, 0, 3), step(to, 0, 3), step(to | kPunch, 0, 3), step(0, 0, rest);
    };
    // The other side's health a super of the first one takes. A jump may be on its way when it arrives.
    const auto super = [&](uint16_t other, int jump_after = 0) {
      const uint16_t to = ahead();
      const int before = health(1);
      arena_.Byte(arena_.Fighter(0) + kMeter, kFullMeter);
      for (int i = 0; i < 2; ++i) step(kDown, other, 3), step(kDown | to, other, 3), step(to, other, 3);
      step(to | kPunch, other, 3);
      if (jump_after > 0) step(0, 0, jump_after), step(0, kUp, 4);
      step(0, other, 150);
      return before - health(1);
    };
    step(kLeft, kLeft, 420);
    step(0, kUp | kLeft, 4), step(0, 0, 60);
    step(kRight, kLeft, 60), step(kRight | kUp, 0, 4), step(0, 0, 60);
    step(kRight, kRight, 420);
    step(kUp, kUp, 60), step(kUp | kLeft, kUp | kRight, 60);
    for (int i = 0; i < 4; ++i) step(kLeft, kLeft, 110), step(kRight, kRight, 110);
    step(kPunch, kKick, 3), step(0, 0, 40), step(kLeft, kRight, 60);
    fireball(), fireball();
    constexpr int kMostThroughAGuard = 12;
    fought.super_hits += super(0) > kMostThroughAGuard;
    const int guarded = super(kDown | ahead());
    fought.super_blocks += guarded > 0 && guarded <= kMostThroughAGuard;
    super(kUp);
    step(kLeft, ahead(), 60);
    for (const int jump_after : {10, 20, 30, 40, 50}) {
      arena_.Half(arena_.Fighter(1) + kHealth, uint16_t(kFullHealth));
      fought.super_misses += super(0, jump_after) == 0;
    }
    arena_.Half(arena_.Fighter(1) + kHealth, 1);
    for (int i = 0; i < 4 && !fought.knocked_out; ++i) fireball();
    step(0, 0, 240);
    fought.new_round = arena_.StartRound(2);
    step(kRight, kLeft, 60), step(kLeft, kLeft, 200);
    fought.knocked_out = false;
    arena_.Half(arena_.Fighter(1) + kHealth, 5);
    const int supers = fought.supers;
    for (int i = 0; i < 3 && !fought.knocked_out; ++i) super(0);
    fought.super_knockout = fought.knocked_out && fought.supers > supers;
    step(0, 0, 300);
    fought.rematch = EnterMatch(3);
    step(kRight, kLeft, 80), step(kLeft, kRight, 40), step(kRight, kRight, 200), step(kLeft, kLeft, 100), fireball();

    std::vector<size_t> open(pictures.size());
    InParallel(pictures.size(), [&](size_t i) {
      const int bar = fill ? 0 : 32;
      for (const int from : {bar, kGuest.width - bar - 2}) open[i] += OpenPixels(pictures[i], kGuest, {from, from + 2}).size();
    });
    for (size_t i = 0; i < open.size(); ++i) {
      if (open[i] > fought.open) fought.open = open[i], fought.open_at = "step " + std::to_string(i);
    }
    DropStage();
    return fought;
  }

  void Combat() {
    const Fought original = Fight(false, false), fill = Fight(true, false), again = Fight(true, true);
    const std::string where = g_build->fight.name;
    Expect(original.ready && fill.ready && again.ready, kSetup, where);
    const auto same = [&](const Fought& other, const char* check) {
      const auto differs = std::ranges::mismatch(original.states, other.states).in1 - original.states.begin();
      Expect(original.states == other.states, check, where + ", step " + std::to_string(differs) + " of " + std::to_string(original.states.size()));
    };
    same(fill, kCombat), same(again, kRolledBack);
    std::printf("  fight of %zu steps: camera %d..%d with %d turns, up to %d high, %d side swaps, "
                "%d supers (%d hit, %d blocked, %d missed), knockout by super %d, "
                "next round %d, rematch %d, %d rollbacks, %d of them with a moving camera\n",
                fill.states.size(), fill.least_camera, fill.most_camera, fill.camera_turns, fill.most_height, fill.swaps, fill.supers, fill.super_hits,
                fill.super_blocks, fill.super_misses, fill.super_knockout, fill.new_round, fill.rematch, again.rollbacks, again.moving_rollbacks);
    Expect(fill.least_camera == 0 && fill.most_camera == kLastCamera && fill.camera_turns > 3 &&
               fill.most_height > kMostHeight / 2 && fill.swaps > 0, kSetup,
           where + ", the fight reaches both limits, turns the camera, jumps and swaps sides");
    Expect(fill.supers >= 4 && fill.super_hits > 0 && fill.super_blocks > 0 && fill.super_misses > 0 &&
               fill.super_knockout && fill.new_round && fill.rematch, kSetup,
           where + ", supers hit, are blocked, miss and end a round, and the fight goes on");
    Expect(again.rollbacks > 100 && again.moving_rollbacks > 20, kSetup, where + ", the fight goes back while the camera moves");
    Expect(fill.open == 0 && again.open == 0, kInCombat, where + ", " + fill.open_at + again.open_at);
  }

  // What the part Original never shows holds at 1280x720, over every camera position.
  void Report(uint32_t stage) {
    std::vector<Picture> pictures;
    std::vector<Shot> shots;
    for (int camera = 0; camera <= kLastCamera; ++camera) {
      shots.push_back({{.camera = camera}, kGuest, 0});
      pictures.push_back(Draw(shots.back().scene));
    }
    const std::vector<Gaps> gaps = FindGaps(stage, shots);
    std::vector<std::map<Shown, long>> rows(pictures.size());
    InParallel(pictures.size(), [&](size_t i) {
      for (const Columns& columns : Revealed(pictures[i], kGuest)) {
        if (columns.first >= columns.last) continue;
        for (const Shown shown : Classify(InPicture(pictures[i]), kGuest, columns, gaps[i].open, gaps[i].newly)) ++rows[i][shown];
      }
    });
    const auto show = [&](Shown shown) {
      long total = 0, most = 0;
      size_t at = 0;
      for (size_t i = 0; i < rows.size(); ++i) {
        total += rows[i][shown];
        if (rows[i][shown] > most) most = rows[i][shown], at = i;
      }
      return std::to_string(total) + " / " + std::to_string(total / long(rows.size())) + " / " + std::to_string(most) +
             (most > 0 ? " at " + std::to_string(at) : "");
    };
    std::printf("| %s | %zu cameras | black art %s | over another layer %s | open as in Original %s | newly open %s | no art %s |\n",
                ssf2t::ArenaStageName(uint8_t(stage)), rows.size(), show(Shown::kBlackArt).c_str(), show(Shown::kOverAnother).c_str(),
                show(Shown::kAsOriginal).c_str(), show(Shown::kNewlyOpen).c_str(), show(Shown::kNoArt).c_str());
  }

  FightArena arena_;
  uint32_t device_ = 0, mark_ = 0;
  std::map<uint32_t, std::array<uint32_t, 2>> scroll_;
};

REX_FUNC(Harness) {
  ArenaTests tests(ctx, base);
  const bool booted = tests.Boot();
  Expect(booted, kSetup, std::string(g_build->fight.name) + ": the game's boot");
  if (!booted) return;
  if (g_case) {
    std::printf("the same checks without the defect\n");
    tests.Run();
    g_baseline_failures = g_failures;
    if (g_failures != 0) return;
    std::printf("with the defect\n");
    g_defect = g_case->defect.name;
    g_defective = true;
  }
  tests.Run();
}

}  // namespace

int main(int argc, char** argv) {
  NoCrashDialogs();
  const std::string image = argc > 1 ? argv[1] : "", option = argc > 2 ? argv[2] : "";
  if (image == "base013") g_build = &kBase;
  if (image == "tu023") g_build = &kUpdate;
  g_report = option == "--report";
#if defined(SSF2T_HAS_DEFECTS)
  if (option == "--report-before") g_report = true, g_defect = "before";
  for (const DefectCase<Defect>& known : kDefects) {
    if (option == std::string("--defect=") + known.name) g_case = &known;
  }
#endif
  if (!g_build || argc > 3 || (argc > 2 && !g_case && !g_report)) {
    std::printf("usage: %s base013|tu023 [option], where the option is --report or, with the defects, --report-before or --defect=<name>:\n", argv[0]);
    for (const DefectCase<Defect>& known : kDefects) std::printf("  %s\n", known.name);
    return 2;
  }
  const fs::path source = SSF2T_SOURCE_DIR;
  const bool update = g_build == &kUpdate;
  if (!GameFilesAreHere(source / "game/extracted", update) || !g_archive.Open(source / "game/extracted/flog_x360.fpg")) {
    std::printf("not run: the game files are not on this machine\n");
    return 77;
  }
  FailIfStuck(std::chrono::seconds(540));

  HeadlessApp app("ssf2t_arena_coverage_tests");
  if (!app.Start() || !rex::ppc::AddRecompiledCode(REX_RECOMPILED_CODE())) return SetupFailed("runtime modules");
  const fs::path install =
      rex::platform::GetExecutableFolder() / "arena-coverage-tmp" / (image + "-" + (g_case ? g_case->name : g_report ? "report" : "none"));
  if (!MakeInstall(source / "game/extracted", install, update)) return SetupFailed("a copy of the game's executable");
  if (!RunHarness(g_build->fight.guest, Harness, install)) return SetupFailed("the title did not load");
  const bool clean = app.Shutdown() == 0;
  std::error_code ec;
  fs::remove_all(install, ec);

  std::printf("%s: %d checks, %d failures\n", image.c_str(), g_checks, g_failures);
  if (!clean) return SetupFailed("the app did not shut down cleanly");
  if (g_report) return 0;
  return Verdict(g_case, g_baseline_failures);
}
