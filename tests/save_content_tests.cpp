// The game's own save calls on the real runtime, in a folder of the test alone: where the files go when the call is carried
// out later, a restart, the other game version, a save folder as ReXGlue 0.16.0 wrote it, and the errors. The player's
// saves are never opened. No window, sound or network. Exits 77 without the game files.
// Run: ssf2t_save_content_tests base013|tu023 [--defect=<name in kDefects>]

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <rex/kernel/export.h>
#include <rex/kernel/types/content.h>
#include <rex/path_settings.h>
#include <rex/ppc/hook.h>

#include "child_process.h"
#include "crash_scene.h"
#include "fight_arena.h"

// XContentCreate as the game links it: user, root name, content, flags, disposition, license mask, overlapped.
extern "C" REX_FUNC(base013_sub_839C3F10);
extern "C" REX_FUNC(tu023_sub_839C4670);

using namespace ssf2t::test;
namespace fs = std::filesystem;

namespace {

constexpr char kAnswer[] = "a save call that is carried out later answers with success";
constexpr char kRoot[] = "the save is mounted under the root name of the call, whatever the buffer holds later";
constexpr char kPlace[] = "the files are in the folder of the profile, this game and the saved games, and only there";
constexpr char kBytes[] = "a save holds what the game wrote";
constexpr char kSaved[] = "after a restart either game version reads what was written";
constexpr char kOlder[] = "a save as ReXGlue 0.16.0 wrote it opens with its bytes";
constexpr char kResults[] = "missing, existing, empty and refused saves answer as the console does";
constexpr char kDamaged[] = "a damaged header does not hide a save";
constexpr char kKeyboard[] = "the on-screen keyboard answers with the text of the call";

enum class Defect { kNone, kRootReadLate, kOtherTitle, kKeyboardReadLate };
const DefectCase<Defect> kDefects[] = {
    {Defect::kRootReadLate, "root-read-late", {kRoot}, {kAnswer, kPlace, kResults, kKeyboard}},
    {Defect::kOtherTitle, "other-title", {kPlace}, {kAnswer, kRoot, kResults, kKeyboard}},
    {Defect::kKeyboardReadLate, "keyboard-read-late", {kKeyboard}, {kAnswer, kRoot, kPlace, kResults}},
};
const DefectCase<Defect>* g_case = nullptr;
Defect g_defect = Defect::kNone;
int g_baseline_failures = 0;

constexpr uint32_t kTitle = 0x584108A4, kOtherTitleId = 0x584108A5;
constexpr uint32_t kSuccess = 0, kPathNotFound = 3, kAlreadyExists = 183, kIoPending = 997;
constexpr uint32_t kCreateNew = 1, kCreateAlways = 2, kOpenExisting = 3;
constexpr uint32_t kReadWriteAccess = 0xC0100000, kSynchronous = 0x20, kFileOpen = 1, kFileCreate = 2;
constexpr uint32_t kOverlappedSize = 28, kScratch = 0x40000;

fs::path g_user;
bool g_reading = false;
PPCFunc* g_create = nullptr;

std::string ReadFile(const fs::path& path) {
  std::ifstream file(path, std::ios::binary);
  std::ostringstream text;
  text << file.rdbuf();
  return text.str();
}
void WriteFile(const fs::path& path, std::string_view bytes) {
  fs::create_directories(path.parent_path());
  std::ofstream(path, std::ios::binary).write(bytes.data(), std::streamsize(bytes.size()));
}

// The folder of the signed-in profile, the only one with this game in it.
fs::path ProfileFolder() {
  std::error_code ec;
  for (const auto& entry : fs::directory_iterator(g_user, ec)) {
    if (entry.path().filename().string().size() == 16 && fs::exists(entry.path() / "584108A4", ec)) return entry.path();
  }
  return {};
}
fs::path SaveFolder(const std::string& name) { return ProfileFolder() / "584108A4" / "00000001" / name; }
fs::path HeaderFile(const std::string& name) { return ProfileFolder() / "584108A4" / "Headers" / "00000001" / (name + ".header"); }

size_t FilesNamed(std::string_view name) {
  size_t found = 0;
  std::error_code ec;
  for (const auto& entry : fs::recursive_directory_iterator(g_user, ec)) found += entry.path().filename().string() == name;
  return found;
}

PPCFunc* Export(rex::kernel::ExportModule module, std::string_view name) {
  for (const auto& entry : rex::kernel::GetExports(module)) {
    if (entry.name == name) return entry.fn;
  }
  return nullptr;
}

// Calls the guest functions as the game does, with memory taken from the thread's own stack.
struct Guest {
  PPCContext& ctx;
  uint8_t* base;
  uint32_t next = ctx.r1.u32 - kScratch, end = ctx.r1.u32 - 0x1000;

  void Word(uint32_t address, uint32_t value) const {
    value = __builtin_bswap32(value);
    std::memcpy(base + address, &value, 4);
  }
  uint32_t Word(uint32_t address) const {
    return __builtin_bswap32(__atomic_load_n(reinterpret_cast<const uint32_t*>(base + address), __ATOMIC_ACQUIRE));
  }
  uint32_t Alloc(uint32_t size) {
    const uint32_t address = (next + 15) & ~15u;
    next = address + size;
    if (next > end) std::printf("setup failed: the scratch memory is too small\n"), std::exit(1);
    std::memset(base + address, 0, size);
    return address;
  }
  uint32_t Text(std::string_view text, uint32_t room = 0) {
    const uint32_t address = Alloc(std::max(room, uint32_t(text.size()) + 1));
    std::memcpy(base + address, text.data(), text.size());
    return address;
  }
  uint32_t WideText(std::u16string_view text) {
    const uint32_t address = Alloc(uint32_t(text.size() + 1) * 2);
    for (size_t i = 0; i < text.size(); ++i) {
      const uint16_t unit = __builtin_bswap16(uint16_t(text[i]));
      std::memcpy(base + address + i * 2, &unit, 2);
    }
    return address;
  }
  uint32_t Call(PPCFunc* function, std::initializer_list<uint64_t> arguments) {
    if (!function) return ~0u;
    const PPCContext saved = ctx;
    PPCRegister* const registers[] = {&ctx.r3, &ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10};
    ctx.r1.u64 = saved.r1.u32 - kScratch - 0x1000;
    size_t index = 0;
    for (const uint64_t value : arguments) {
      if (index < 8) {
        registers[index]->u64 = value;
      } else {
        const uint64_t swapped = __builtin_bswap64(value);
        std::memcpy(base + ctx.r1.u32 + 0x50 + (index - 8) * 8, &swapped, 8);
      }
      ++index;
    }
    function(ctx, base);
    const uint32_t result = ctx.r3.u32;
    ctx = saved;
    return result;
  }
  uint32_t Xam(std::string_view name, std::initializer_list<uint64_t> arguments) {
    return Call(Export(rex::kernel::ExportModule::kXAM, name), arguments);
  }
  uint32_t Kernel(std::string_view name, std::initializer_list<uint64_t> arguments) {
    return Call(Export(rex::kernel::ExportModule::kXboxkrnl, name), arguments);
  }

  uint32_t Content(const std::string& file) {
    const uint32_t address = Alloc(sizeof(rex::kernel::XCONTENT_AGGREGATE_DATA));
    auto* data = new (base + address) rex::kernel::XCONTENT_AGGREGATE_DATA{};
    data->device_id = 1;
    data->content_type = rex::kernel::XContentType::kSavedGame;
    data->SetDisplayName(u"Options");
    data->SetFileName(file);
    data->title_id = kTitle;
    return address;
  }
  uint32_t Overlapped() {
    const uint32_t address = Alloc(kOverlappedSize);
    Word(address, kIoPending);
    return address;
  }
  uint32_t Wait(uint32_t overlapped) const {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (Word(overlapped) == kIoPending && std::chrono::steady_clock::now() < deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return Word(overlapped);
  }
  uint32_t Create(uint32_t root, const std::string& file, uint32_t flags, uint32_t overlapped = 0) {
    return Call(g_create, {0, root, Content(file), flags, 0, 0, overlapped});
  }
  uint32_t Close(const std::string& root) { return Xam("XamContentClose", {Text(root), 0}); }

  // A handle to a file of a mounted save, or 0.
  uint32_t Open(const std::string& path, uint32_t disposition) {
    const uint32_t name = Alloc(8), attributes = Alloc(16), handle = Alloc(4);
    Word(name, uint32_t(path.size()) << 16 | uint32_t(path.size() + 1));
    Word(name + 4, Text(path));
    Word(attributes + 4, name);
    const uint32_t status = Kernel("NtCreateFile", {handle, kReadWriteAccess, attributes, Alloc(8), 0, 0, 3, disposition, kSynchronous});
    return status == 0 ? Word(handle) : 0;
  }
  bool Write(uint32_t handle, const std::string& bytes) {
    const uint32_t status = Alloc(8);
    const bool written = Kernel("NtWriteFile", {handle, 0, 0, 0, status, Text(bytes), bytes.size(), 0}) == 0 && Word(status + 4) == bytes.size();
    return Kernel("NtClose", {handle}) == 0 && written;
  }
  std::string Read(uint32_t handle) {
    const uint32_t status = Alloc(8), buffer = Alloc(256);
    const uint32_t result = Kernel("NtReadFile", {handle, 0, 0, 0, status, buffer, 256, 0});
    Kernel("NtClose", {handle});
    return result == 0 ? std::string(reinterpret_cast<const char*>(base + buffer), Word(status + 4)) : "";
  }
  // The bytes of a save the way the game loads it: opened at once, read, closed.
  std::string Load(const std::string& file) {
    if (Create(Text("load"), file, kOpenExisting) != kSuccess) return "not opened";
    const uint32_t handle = Open("load:\\data.bin", kFileOpen);
    const std::string bytes = handle ? Read(handle) : "no file";
    Close("load");
    return bytes;
  }
};

// Keeps the thread that carries the calls out busy, 100 ms for each request, and checks the answers afterwards.
struct Keyboard {
  Keyboard(Guest& guest, bool late) : guest(guest) {
    const std::u16string texts[] = {u"RYU", u"Jo\u00E3o", u"\u5C0F\u6797", u"", u"longer than the buffer"};
    for (const std::u16string& text : texts) {
      Request request{text.substr(0, kLength - 1), guest.WideText(text), guest.Alloc(kLength * 2), guest.Overlapped()};
      if (late) Overwrite(request.text);
      Expect(guest.Xam("XamShowKeyboardUI", {0, 0, request.text, 0, 0, request.buffer, kLength, request.overlapped}) == kIoPending,
             kResults, "the on-screen keyboard");
      Overwrite(request.text);
      requests.push_back(request);
    }
  }
  void Check() {
    for (const Request& request : requests) {
      guest.Wait(request.overlapped);
      std::u16string answer;
      for (uint32_t i = 0; i < kLength; ++i) {
        uint16_t unit = 0;
        std::memcpy(&unit, guest.base + request.buffer + i * 2, 2);
        if (!unit) break;
        answer += char16_t(__builtin_bswap16(unit));
      }
      Expect(answer == request.expected, kKeyboard, "a text of " + std::to_string(request.expected.size()) + " letters");
    }
  }

 private:
  static constexpr uint32_t kLength = 12;
  struct Request {
    std::u16string expected;
    uint32_t text, buffer, overlapped;
  };
  // Any text but an empty one, whose buffer has no room.
  void Overwrite(uint32_t text) const {
    if (guest.base[text] | guest.base[text + 1]) guest.base[text + 1] ^= 1;
  }
  Guest& guest;
  std::vector<Request> requests;
};

void WriteSave(Guest& guest, const std::string& file, const std::string& bytes, uint32_t root, const std::string& name, uint32_t overlapped) {
  Expect(guest.Wait(overlapped) == kSuccess, kAnswer, file);
  const uint32_t handle = guest.Open(name + ":\\data.bin", kFileCreate);
  Expect(handle != 0, kRoot, file);
  if (!handle) {
    guest.Close(std::string(reinterpret_cast<const char*>(guest.base + root)));
    return;
  }
  Expect(guest.Write(handle, bytes), kBytes, file);
  Expect(guest.Close(name) == kSuccess, kResults, "closing " + file);
}

void TestSaves(Guest& guest, const std::string& prefix) {
  Keyboard keyboard(guest, g_defect == Defect::kKeyboardReadLate);
  // The calls wait behind the keyboard, and the game's buffer is used again before the first is carried out.
  const std::string first = prefix + " Save 1", bytes = "first " + prefix;
  const uint32_t root = guest.Text("save", 16), overlapped = guest.Overlapped();
  if (g_defect == Defect::kRootReadLate) std::memcpy(guest.base + root, "gone", 4);
  uint32_t answer = 0;
  if (g_defect == Defect::kOtherTitle) {
    const uint32_t content = guest.Content(first);
    reinterpret_cast<rex::kernel::XCONTENT_AGGREGATE_DATA*>(guest.base + content)->title_id = kOtherTitleId;
    answer = guest.Xam("XamContentCreateInternal", {root, content, kCreateAlways, 0, 0, 0, 0, overlapped});
  } else {
    answer = guest.Create(root, first, kCreateAlways, overlapped);
  }
  Expect(answer == kIoPending, kAnswer, first);
  std::memcpy(guest.base + root, "gone", 4);
  WriteSave(guest, first, bytes, root, "save", overlapped);
  keyboard.Check();
  if (!g_failed.contains(kRoot)) {
    Expect(ReadFile(SaveFolder(first) / "data.bin") == bytes && fs::exists(HeaderFile(first)), kPlace, first);
  }

  // Four calls at once that share one buffer for their names.
  Keyboard busy(guest, false);
  uint32_t waits[4] = {};
  const uint32_t shared = guest.Text("", 16);
  for (int i = 0; i < 4; ++i) {
    std::snprintf(reinterpret_cast<char*>(guest.base + shared), 16, "root%d", i);
    waits[i] = guest.Overlapped();
    Expect(guest.Create(shared, prefix + " Slot " + std::to_string(i), kCreateAlways, waits[i]) == kIoPending, kAnswer, "four calls");
  }
  for (int i = 0; i < 4; ++i) {
    const std::string name = prefix + " Slot " + std::to_string(i);
    WriteSave(guest, name, name, shared, "root" + std::to_string(i), waits[i]);
    Expect(ReadFile(SaveFolder(name) / "data.bin") == name, kPlace, name);
  }
}

void TestResults(Guest& guest) {
  const uint32_t root = guest.Text("save", 16);
  Expect(guest.Create(root, "Missing", kOpenExisting) == kPathNotFound, kResults, "a missing save");
  Expect(guest.Create(root, "Again", kCreateNew) == kSuccess && guest.Write(guest.Open("save:\\data.bin", kFileCreate), "old"), kResults, "a new save");
  Expect(guest.Close("save") == kSuccess, kResults, "a new save");
  Expect(guest.Create(root, "Again", kCreateNew) == kAlreadyExists, kResults, "a save that exists");
  Expect(guest.Create(root, "Again", kCreateAlways) == kSuccess && guest.Open("save:\\data.bin", kFileOpen) == 0, kResults, "a save replaced");
  Expect(guest.Write(guest.Open("save:\\data.bin", kFileCreate), "replaced") && guest.Close("save") == kSuccess, kResults, "a save replaced");
  Expect(guest.Load("Again") == "replaced", kBytes, "a save replaced");
  Expect(guest.Create(root, "Empty", kCreateAlways) == kSuccess && guest.Close("save") == kSuccess, kResults, "an empty save");
  Expect(fs::is_directory(SaveFolder("Empty")) && fs::is_empty(SaveFolder("Empty")), kPlace, "an empty save");
  Expect(guest.Load("Empty") == "no file", kResults, "an empty save");

  // A folder where the header must go: the save is refused and leaves nothing.
  fs::create_directories(HeaderFile("Refused"));
  Expect(guest.Create(root, "Refused", kCreateAlways) != kSuccess && !fs::exists(SaveFolder("Refused")), kResults, "a refused save");

  WriteFile(HeaderFile("Again"), "short");
  Expect(guest.Load("Again") == "replaced", kDamaged, "a header cut short");

  // The folder and header an earlier program left: raw content data, profile and title included.
  rex::kernel::XCONTENT_AGGREGATE_DATA header{};
  header.device_id = 1;
  header.content_type = rex::kernel::XContentType::kSavedGame;
  header.SetDisplayName(u"Options");
  header.SetFileName("Older");
  header.xuid = std::stoull(ProfileFolder().filename().string(), nullptr, 16);
  header.title_id = kTitle;
  WriteFile(HeaderFile("Older"), {reinterpret_cast<const char*>(&header), sizeof header});
  WriteFile(SaveFolder("Older") / "data.bin", "from 0.16.0");
  Expect(guest.Load("Older") == "from 0.16.0", kOlder, "a save of an older program");
  Expect(FilesNamed("data.bin") == 7, kPlace, "every file of every save");
}

void TestAfterRestart(Guest& guest) {
  Expect(guest.Load("A Save 1") == "first A", kSaved, "A Save 1");
  for (int i = 0; i < 4; ++i) {
    const std::string name = "A Slot " + std::to_string(i);
    Expect(guest.Load(name) == name, kSaved, name);
  }
  Expect(guest.Load("Again") == "replaced", kSaved, "Again");
  Expect(guest.Load("Older") == "from 0.16.0", kOlder, "after the restart");
  Expect(guest.Load("Empty") == "no file", kSaved, "Empty");
}

REX_FUNC(SaveHarness) {
  Guest guest{ctx, base};
  if (g_reading) {
    TestAfterRestart(guest);
  } else {
    TestSaves(guest, "A");
    if (!g_case) TestResults(guest);
    g_baseline_failures = g_failures;
    if (g_case && g_failures == 0) {
      std::printf("with the defect\n");
      g_defective = true;
      g_defect = g_case->defect;
      guest.next = ctx.r1.u32 - kScratch;
      TestSaves(guest, "B");
    }
  }
  std::fflush(stdout);
}

fs::path WorkFolder(const std::string& token) { return rex::platform::GetExecutableFolder() / "save-content-tmp" / token; }

// One run of the game: "child:<write or read>:<image>:<defect or none>:<token>".
int RunChild(const std::vector<std::string>& part) {
  g_reading = part[1] == "read";
  const bool update = part[2] == "tu023";
  for (const DefectCase<Defect>& known : kDefects) {
    if (part[3] == known.name) g_case = &known;
  }
  g_create = update ? tu023_sub_839C4670 : base013_sub_839C3F10;
  FailIfStuck(std::chrono::seconds(200));
  SetCrashScene(part[1] + " " + part[2]);
  KeepCrashScene();
  const fs::path work = WorkFolder(part[4]);
  g_user = work / fs::path(u8"Dados do usu\u00E1rio \u4FDD\u5B58");
  std::error_code ec;
  fs::create_directories(g_user, ec);

  HeadlessApp app("ssf2t_save_content_tests");
  // The folder cannot change once the app has started, and nothing may reach the player's own.
  const std::u8string user = g_user.u8string();
  if (!app.Start({"--app.user_root=" + std::string(user.begin(), user.end())}) || !rex::ppc::AddRecompiledCode(REX_RECOMPILED_CODE())) {
    return SetupFailed("runtime modules");
  }
  if (REX_PATHS().user_root.Get() != g_user) return SetupFailed("the folder of the saves");
  const fs::path install = work / ("game-" + part[1]);
  if (!MakeInstall(fs::path(SSF2T_SOURCE_DIR) / "game/extracted", install, update)) return SetupFailed("a copy of the game's executable");
  const auto version = update ? ssf2t::GuestVersion::kTitleUpdate023 : ssf2t::GuestVersion::kBase013;
  if (!RunHarness(version, SaveHarness, install)) return SetupFailed("the title did not load");
  const bool clean = app.Shutdown() == 0;
  std::printf("%s %s: %d checks, %d failures\n", part[1].c_str(), part[2].c_str(), g_checks, g_failures);
  if (!clean) return SetupFailed("the app did not shut down cleanly");
  return Verdict(g_case, g_baseline_failures);
}

}  // namespace

int main(int argc, char** argv) {
  NoCrashDialogs();
  const std::string image = argc > 1 ? argv[1] : "", option = argc > 2 ? argv[2] : "";
  if (image.starts_with("child:")) {
    std::vector<std::string> part;
    std::istringstream text(image);
    for (std::string word; std::getline(text, word, ':');) part.push_back(word);
    return part.size() == 5 ? RunChild(part) : 2;
  }
  std::string defect = "none";
  for (const DefectCase<Defect>& known : kDefects) {
    if (option == std::string("--defect=") + known.name) defect = known.name;
  }
  if ((image != "base013" && image != "tu023") || argc > 3 || (argc > 2 && defect == "none")) {
    std::printf("usage: %s base013|tu023 [--defect=<name>], where <name> is one of:\n", argv[0]);
    for (const DefectCase<Defect>& known : kDefects) std::printf("  %s\n", known.name);
    return 2;
  }
  const fs::path game = fs::path(SSF2T_SOURCE_DIR) / "game/extracted";
  if (!GameFilesAreHere(game, image == "tu023")) {
    std::printf("not run: the game files are not on this machine\n");
    return 77;
  }
  const std::string other = image == "tu023" ? "base013" : GameFilesAreHere(game, true) ? "tu023" : "base013";
  const std::string token = image + "-" + defect + "-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
  const auto run = [&](const std::string& phase, const std::string& version) {
    const std::string mode = "child:" + phase + ":" + version + ":" + defect + ":" + token;
    const ChildResult result = RunChildProcess(argv[0], mode.c_str(), std::chrono::seconds(240));
    if (!result.Exited(0)) std::printf("%s with %s: %s\n", phase.c_str(), version.c_str(), result.Describe().c_str());
    return result.Exited(0);
  };
  bool passed = run("write", image);
  if (passed && defect == "none") passed = run("read", other);
  std::error_code ec;
  fs::remove_all(WorkFolder(token), ec);
  return passed ? 0 : 1;
}
