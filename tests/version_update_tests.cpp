// The way from v0.4.0 to this version: what the updater finds, downloads, installs and leaves alone. No network, window or
// restarted program. Built twice: with the updater of this tree, and with the one v0.4.0 shipped (tests/public_updater).
//
// Run: ssf2t_version_update_tests | ssf2t_public_updater_tests
//      ssf2t_version_update_defect_tests --defect=<name> | ssf2t_public_updater_tests --defect=<name>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include <trg/download.h>

#include "defect_proof.h"
#include "defect_switch.h"
#include "native_checks.h"
#include "platform.h"
#include "port_version.h"
#include "retired_runtime.h"
#include "update_config.h"
#include "updater/install_transaction.h"
#include "updater/sha256.h"
#include "updater/third_party/miniz/miniz.h"
#include "updater/update_paths.h"
#include "updater/update_zip.h"

namespace fs = std::filesystem;
using namespace ssf2t::test;
using namespace trg::update;

// update_config.cpp needs this one function of the whole platform layer.
std::filesystem::path ssf2t::PathFromUtf8(const std::string& utf8) { return trg::update::PathFromUtf8(utf8); }

namespace {

constexpr char kBuilt[] = "the updater under test is the version it should be";
constexpr char kOffered[] = "v0.4.0 is offered this version, with this platform's package";
constexpr char kOrder[] = "versions follow their numbers, not their text";
constexpr char kRefused[] = "a release that is not a complete version is never offered";
constexpr char kPackages[] = "a release without this platform's package is never offered";
constexpr char kDownloaded[] = "a complete download is ready to install";
constexpr char kDamaged[] = "an interrupted, short or damaged download is refused";
constexpr char kRecovered[] = "a download that failed works when it is tried again";
constexpr char kInstalled[] = "the installation holds the new files";
constexpr char kKept[] = "saves, settings, identity and game files stay as they were";
constexpr char kProtected[] = "a package that holds a player's file is refused";
constexpr char kRestored[] = "an update that fails half way leaves the old version whole";
constexpr char kRetired[] = "only the released files of the old runtime are removed";
constexpr char kShown[] = "players read every version before 0.50 as it is, 0.5.0 too";

constexpr char kDownloads[] = "https://github.com/saulob/ssf2t-hd-remix-recompiled/releases/download/";
#if defined(_WIN32)
constexpr char kPackageEnd[] = "-windows-x64.zip";
constexpr char kChecksumEnd[] = "-windows-x64.sha256";
constexpr char kForeignEnd[] = "-x86_64.AppImage";
#else
constexpr char kPackageEnd[] = "-x86_64.AppImage";
constexpr char kChecksumEnd[] = "-x86_64.sha256";
constexpr char kForeignEnd[] = "-windows-x64.zip";
#endif

const fs::path g_folder = fs::temp_directory_path() / ("ssf2t_version_update_" + RunTag());

// What the scripted GitHub serves: file name -> contents, and how a transfer ends early.
std::map<std::string, std::string> g_served;
enum class Transfer { kWhole, kInterrupted, kShort };
Transfer g_transfer = Transfer::kWhole;

bool Defect(std::string_view name) { return g_defect == name; }

void Write(const fs::path& path, std::string_view content) {
  std::error_code ignored;
  fs::create_directories(path.parent_path(), ignored);
  std::ofstream(path, std::ios::binary | std::ios::trunc).write(content.data(), std::streamsize(content.size()));
}

std::string Read(const fs::path& path) {
  std::ifstream file(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

std::string Zip(const std::map<std::string, std::string>& files) {
  mz_zip_archive zip{};
  if (!mz_zip_writer_init_heap(&zip, 0, 0)) return {};
  for (const auto& [name, content] : files) {
    if (!mz_zip_writer_add_mem(&zip, name.c_str(), content.data(), content.size(), MZ_BEST_COMPRESSION)) return {};
  }
  void* data = nullptr;
  size_t size = 0;
  if (!mz_zip_writer_finalize_heap_archive(&zip, &data, &size)) return {};
  std::string result(static_cast<const char*>(data), size);
  mz_free(data);
  mz_zip_writer_end(&zip);
  return result;
}

const std::map<std::string, std::string> kNewFiles = {
    {"ssf2t_hd_remix.exe", "program 0.5"}, {"trg-updater.exe", "helper 0.5"}, {"ssf2t_hd_remix.toml", "defaults 0.5"},
    {"rexcore.dll", "runtime 0.16.1"},      {"README.txt", "read me 0.5"},     {"assets/characters/evil_ryu_assets.bin", "art"},
    {"SDL3.dll", "sdl"},                    {"LICENSE", "license"},              {"licenses/THIRD-PARTY-LICENSES.txt", "licenses"},
    {"assets/launcher/header-art.png", "header"},
};

std::string PackageName(const std::string& version, const char* end = kPackageEnd) {
  if (Defect("package_renamed")) return "SSF2THDRemix-" + version + end;
  return "SSF2THDRemix-v" + version + end;
}

std::string Package(const std::string& version) {
#if defined(_WIN32)
  std::map<std::string, std::string> files;
  for (const auto& [name, content] : kNewFiles) files["SSF2THDRemix-v" + version + "-windows-x64/" + name] = content;
  return Zip(files);
#else
  return "#!/bin/sh\n# AppImage " + version + "\nexit 0\n";
#endif
}

struct Asset {
  std::string name;
  std::string content;
  bool digest = true;
};

std::string ReleaseJson(const std::string& tag, const std::vector<Asset>& assets, const char* more = "") {
  std::string json = "{\"tag_name\":\"" + tag + "\",\"draft\":false,\"prerelease\":false" + more +
                     ",\"html_url\":\"https://github.com/saulob/ssf2t-hd-remix-recompiled/releases/tag/" + tag + "\",\"assets\":[";
  for (size_t i = 0; i < assets.size(); ++i) {
    const Asset& asset = assets[i];
    json += std::string(i ? "," : "") + "{\"name\":\"" + asset.name + "\",\"browser_download_url\":\"" + kDownloads + tag + "/" +
            asset.name + "\",\"size\":" + std::to_string(asset.content.size()) +
            (asset.digest ? ",\"digest\":\"sha256:" + Sha256Hex(asset.content) + "\"" : "") + "}";
  }
  return json + "]}";
}

std::vector<Asset> Assets(const std::string& version) {
  return {{PackageName(version), Package(version)},
          {PackageName(version, kChecksumEnd), Sha256Hex(Package(version)) + "  " + PackageName(version) + "\n"},
          {PackageName(version, kForeignEnd), "another platform"}};
}

// The updater as the launcher makes it, on a release file.
std::unique_ptr<UpdateController> Updater(const std::string& installed, const std::string& json) {
  const fs::path file = g_folder / "release.json";
  Write(file, json);
  UpdateConfig config = ssf2t::MakeUpdateConfig(g_folder / "install");
  config.current_version = installed;
  config.release_json_override = file;
  config.install_supported = true;
  config.log = nullptr;
  return std::make_unique<UpdateController>(std::move(config));
}

void Wait(UpdateController& updater) {
  const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(20);
  for (; updater.Busy() && std::chrono::steady_clock::now() < end; std::this_thread::sleep_for(std::chrono::milliseconds(2))) {
    updater.Poll();
  }
  updater.Poll();
}

UpdateSnapshot Check(const std::string& installed, const std::string& json, bool manual = true) {
  const auto updater = Updater(installed, json);
  updater->StartCheck(manual);
  Wait(*updater);
  return updater->snapshot();
}

const std::string kVersion = SSF2T_NEXT_VERSION;

std::string Tag() { return Defect("tag_of_two_numbers") ? "v0.5" : "v" + kVersion; }

void Offers() {
  Expect(ssf2t::MakeUpdateConfig(g_folder / "install").current_version == SSF2T_PORT_VERSION, kBuilt, SSF2T_PORT_VERSION);
  const UpdateSnapshot found = Check("0.4.0", ReleaseJson(Tag(), Assets(kVersion)));
  Expect(found.state == UpdateState::kAvailable && found.latest_version == kVersion &&
             found.asset_name == "SSF2THDRemix-v" + kVersion + kPackageEnd,
         kOffered, found.error);

  struct Step {
    const char* installed;
    const char* released;
    bool offered;
  };
  for (const Step& step : {Step{"0.4.0", "0.5.0", true}, Step{"0.5.0", "0.5.0", false}, Step{"0.5.0", "0.5.1", true},
                           Step{"0.5.0", "0.6.0", true}, Step{"0.5.0", "0.10.0", true}, Step{"0.5.0", "0.50.0", true},
                           Step{"0.5.0", "1.0.0", true}, Step{"0.5.0", "0.4.0", false}, Step{"0.5.1", "0.5.0", false},
                           Step{"0.10.0", "0.5.0", false}, Step{"0.50.0", "0.5.0", false}, Step{"1.0.0", "0.5.0", false}}) {
    const std::string name = "SSF2THDRemix-v" + std::string(step.released) + kPackageEnd;
    const UpdateSnapshot seen = Check(step.installed, ReleaseJson("v" + std::string(step.released), {{name, "package"}}));
    Expect(seen.state == (step.offered ? UpdateState::kAvailable : UpdateState::kNoUpdate), kOrder,
           std::string(step.installed) + " to " + step.released);
  }
}

void Refusals() {
  const std::vector<Asset> assets = Assets("0.5.0");
  for (const char* tag : {"v0.5", "0.5", "v0.5.0.0", "v0.05.0", "v0.5.", "0.5.x", "release", "v", ""}) {
    Expect(Check("0.4.0", ReleaseJson(tag, assets)).state == UpdateState::kFailed, kRefused, tag);
    Expect(Check("0.4.0", ReleaseJson(tag, assets), false).state == UpdateState::kIdle, kRefused, std::string(tag) + " at start");
  }
  Expect(Check("0.4.0", ReleaseJson("v0.5.0-rc1", assets)).state == UpdateState::kNoUpdate, kRefused, "a release candidate");
  const std::string whole = ReleaseJson("v0.5.0", assets);
  for (const size_t length : {size_t(0), size_t(1), whole.size() / 2, whole.size() - 1}) {
    Expect(Check("0.4.0", whole.substr(0, length)).state == UpdateState::kFailed, kRefused, "a reply cut at " + std::to_string(length));
  }
  Expect(Check("0.4.0", "{\"assets\":[]}").state == UpdateState::kFailed, kRefused, "a reply without a tag");

  const Asset foreign = {std::string("SSF2THDRemix-v0.5.0") + kForeignEnd, "another platform"};
  Expect(Check("0.4.0", ReleaseJson("v0.5.0", {foreign})).state == UpdateState::kFailed, kPackages, "another platform only");
  Expect(Check("0.4.0", ReleaseJson("v0.5.0", {})).state == UpdateState::kFailed, kPackages, "nothing uploaded yet");
  Expect(Check("0.4.0", ReleaseJson("v0.5.0", {{std::string("SSF2THDRemix-v0.5") + kPackageEnd, "x"}})).state == UpdateState::kFailed,
         kPackages, "a package of another name");
}

UpdateState Download(UpdateController& updater) {
  updater.StartDownload();
  Wait(updater);
  return updater.snapshot().state;
}

void Downloads() {
  const std::string name = std::string("SSF2THDRemix-v0.5.0") + kPackageEnd;
  const std::string checksum = std::string("SSF2THDRemix-v0.5.0") + kChecksumEnd;
  const std::string package = Package("0.5.0");
  const std::string sum = Sha256Hex(package) + "  " + name + "\n";
  const auto start = [&](const std::vector<Asset>& assets) {
    auto updater = Updater("0.4.0", ReleaseJson("v0.5.0", assets));
    updater->StartCheck(true);
    Wait(*updater);
    return updater;
  };
  g_transfer = Transfer::kWhole;
  g_served = {{name, package}, {checksum, sum}};
  Expect(Download(*start({{name, package}, {checksum, sum}})) == UpdateState::kReadyToRestart, kDownloaded, "digest of the service");
  Expect(Download(*start({{name, package, false}, {checksum, sum, false}})) == UpdateState::kReadyToRestart, kDownloaded, "checksum file");
  Expect(Download(*start({{name, package, false}})) == UpdateState::kFailed, kDamaged, "no checksum at all");

  std::string changed = package;
  changed[10] = char(changed[10] ^ 1);  // in a ZIP, the time of the first file: only the checksum tells
  const std::pair<const char*, Transfer> ways[] = {
      {"interrupted", Transfer::kInterrupted}, {"short", Transfer::kShort}, {"one byte changed", Transfer::kWhole}};
  for (const auto& [how, transfer] : ways) {
    const auto updater = start({{name, package}, {checksum, sum}});
    g_transfer = transfer;
    g_served[name] = transfer == Transfer::kWhole ? changed : package;
    Expect(Download(*updater) == UpdateState::kFailed, kDamaged, how);
    g_transfer = Transfer::kWhole;
    g_served[name] = package;
    if (updater->snapshot().state == UpdateState::kFailed) {
      updater->Retry();
      Wait(*updater);
    }
    Expect(updater->snapshot().state == UpdateState::kReadyToRestart, kRecovered, how);
  }
}

// An installation of v0.4.0 with everything a player has in it.
const std::map<std::string, std::string> kPlayer = {
    {"user_data/settings.toml", "ssf2t_language = \"pt-BR\"\nonline_name = \"Player\"\n# written by 0.4.0\n"},
    {"user_data/online_identity.json", "{\"secret\":\"fixture\"}"},
    {"user_data/bug_reports.json", "{\"reports\":[]}"},
    {"user_data/584108A4/savegames.dat", std::string("save\0data", 9)},
    {"user_data/584108A4/profile.bin", "achievements"},
    {"game/default.xex", "base"},
    {"game/default.xexp", "title update"},
    {"game/extracted/flog_x360.fpg", "game data"},
    {"logs/ssf2t_hd_remix_001.log", "log"},
    {"cache/584108A4/pipeline.bin", "shaders"},
    {"my notes.txt", "mine"},
};
const std::map<std::string, std::string> kOldFiles = {
    {"ssf2t_hd_remix.exe", "program 0.4.0"}, {"trg-updater.exe", "helper 0.4.0"}, {"ssf2t_hd_remix.toml", "defaults 0.4.0"},
    {"rexruntime.dll", "runtime 0.10"},      {"rexgpu-xenos.dll", "graphics 0.10"}, {"README.txt", "read me 0.4.0"},
};

bool Holds(const fs::path& install, const std::map<std::string, std::string>& files) {
  for (const auto& [name, content] : files) {
    if (Read(install / PathFromUtf8(name)) != content) return false;
  }
  return true;
}

struct Update {
  fs::path install;
  UpdateJob job;
};

// The ZIP unpacked and listed as the updater does it, for the installation in `folder`.
Update Prepare(const std::string& folder, const std::string& extra = {}) {
  const fs::path root = g_folder / PathFromUtf8(folder);
  std::error_code ignored;
  fs::remove_all(root, ignored);
  Update update{root / "SSF2 HD", {}};
  for (const auto* files : {&kOldFiles, &kPlayer}) {
    for (const auto& [name, content] : *files) Write(update.install / PathFromUtf8(name), content);
  }
  std::map<std::string, std::string> packed;
  for (const auto& [name, content] : kNewFiles) packed["SSF2THDRemix-v0.5.0-windows-x64/" + name] = content;
  Write(root / "update.zip", Zip(packed));
  std::string error;
  fs::path content;
  std::string manifest;
  if (ExtractZip(root / "update.zip", root / "staging", {}, error) &&
      ResolveStagingRoot(root / "staging", {"ssf2t_hd_remix.exe"}, content, error)) {
    for (const std::string& name : ListStagingFiles(content, error)) manifest += name + "\n";
  }
  if (!extra.empty()) {
    Write(content / PathFromUtf8(extra), "from the package");
    manifest += extra + "\n";
  }
  Write(root / "manifest.txt", manifest);
  update.job.parent_pid = 1;
  update.job.install_dir = update.install;
  update.job.staging_dir = content;
  update.job.backup_dir = root / "backup";
  update.job.manifest_file = root / "manifest.txt";
  update.job.restart_executable = update.install / "ssf2t_hd_remix.exe";
  update.job.log_file = root / "update.log";
  return update;
}

void Installs() {
  for (const char* folder : {"plain", "with spaces", "A\xC3\xA7\xC3\xA3o \xE6\xA0\xBC\xE9\x97\x98"}) {
    const Update update = Prepare(folder);
    const InstallOutcome outcome = InstallFiles(update.job, {}, false);
    Expect(outcome.status == InstallStatus::kSuccess && Holds(update.install, kNewFiles), kInstalled, std::string(folder) + ": " + outcome.error);
    Expect(Holds(update.install, kPlayer), kKept, folder);
  }

  for (const char* file : {"user_data/settings.toml", "user_data/584108A4/savegames.dat", "game/default.xex"}) {
    const Update update = Prepare("protected", file);
    const InstallOutcome outcome = InstallFiles(update.job, {}, false);
    Expect(outcome.status == InstallStatus::kInvalidJob && Holds(update.install, kPlayer) && Holds(update.install, kOldFiles), kProtected, file);
  }

  for (size_t stop = 0; stop < kNewFiles.size(); ++stop) {
    const Update update = Prepare("half way");
    size_t replaced = 0;
    InstallOptions options;
    options.replace = [&](const fs::path& from, const fs::path& to) {
      std::error_code error;
      if (replaced++ == stop) return false;
      fs::rename(from, to, error);
      return !error;
    };
    const InstallOutcome outcome = InstallFiles(update.job, options, false);
    Expect(outcome.status == InstallStatus::kInstallFailedRolledBack && Holds(update.install, kOldFiles) &&
               Holds(update.install, kPlayer) && !fs::exists(update.install / "rexcore.dll"),
           kRestored, "stopped at file " + std::to_string(stop + 1));
  }
}

void Leftovers() {
  const fs::path folder = g_folder / "leftovers";
  const ssf2t::RetiredFiles released = {{"rexruntime", Sha256Hex("runtime 0.10")}, {"rexgpu-xenos", Sha256Hex("graphics 0.10")}};
  Write(folder / "rexruntime.dll", "runtime 0.10");
  Write(folder / "rexgpu-xenos.dll", "a file of the player");
  Write(folder / "rexcore.dll", "runtime 0.16.1");
  Expect(ssf2t::RemoveRetiredRuntime(folder, released) == std::vector<std::string>{"rexruntime.dll"} && !fs::exists(folder / "rexruntime.dll") &&
             Read(folder / "rexgpu-xenos.dll") == "a file of the player" && fs::exists(folder / "rexcore.dll"),
         kRetired, "a released file and one with other contents");
  Expect(ssf2t::RemoveRetiredRuntime(folder, released).empty() && ssf2t::RemoveRetiredRuntime(folder / "missing").empty(), kRetired, "again");
  for (const auto& [name, hash] : ssf2t::RetiredRuntimeFiles()) {
    Expect(IsValidSha256(hash) && !name.contains('.'), kRetired, name);
  }
}

void Names() {
  const std::pair<const char*, const char*> shown[] = {
      {"0.50.0", "0.50"}, {"0.50.1", "0.50.1"}, {"0.51.0", "0.51"}, {"1.0.0", "1.0"}, {"0.4.0", "0.4.0"}, {"0.5.0", "0.5.0"},
      {"0.3.1", "0.3.1"}, {"0.50", "0.50"},     {"", ""},           {"dev", "dev"},   {"0.50.0-rc1", "0.50.0-rc1"}};
  for (const auto& [version, text] : shown) Expect(ssf2t::PublicVersion(version) == text, kShown, version);
}

void Everything() {
  Offers();
  Refusals();
  Downloads();
  Installs();
  Leftovers();
  Names();
}

const DefectProof kDefects[] = {
#if defined(SSF2T_HAS_DEFECTS)
    {"numbers_compared_as_text", {kOrder}},
    {"damaged_package_accepted", {kDamaged}},
    {"player_files_replaced", {kProtected}},
    {"failed_update_left_half", {kRestored}},
    {"player_file_removed", {kRetired}},
    {"old_versions_shortened", {kShown}},
#else
    {"tag_of_two_numbers", {kOffered}},
    {"package_renamed", {kOffered}},
#endif
};

bool MakeFolder() {
  std::error_code error;
  fs::create_directories(g_folder / "temp", error);
#if defined(_WIN32)
  const bool set = _putenv_s("TMP", (g_folder / "temp").string().c_str()) == 0;
#else
  const bool set = setenv("TMPDIR", (g_folder / "temp").c_str(), 1) == 0;
#endif
  return !error && set;
}

int Main(std::string_view asked) {
  if (asked.empty()) {
    Everything();
    std::printf("the updater of %s: %d checks, %d failures\n", SSF2T_PORT_VERSION, g_checks, g_failures);
    return g_checks > 0 && g_failures == 0 ? 0 : 1;
  }
  for (const DefectProof& known : kDefects) {
    if (asked != "--defect=" + std::string(known.name)) continue;
    return ProveDefect(known, [] {
      g_defective = !g_defect.empty();
      Everything();
    }, g_failed);
  }
  return SetupFailed("no such defect in this build");
}

}  // namespace

// The scripted GitHub, in place of the launcher's own network code.
namespace trg {

std::string HttpGet(const std::string& url, std::string& out, Task*, const HttpOptions& options) {
  const auto file = g_served.find(url.substr(url.rfind('/') + 1));
  if (!options.allow_url || !options.allow_url(url) || file == g_served.end()) return "not found";
  out = file->second;
  return {};
}

std::string DownloadFile(Task&, const std::string& url, const std::string& utf8_path, const HttpOptions& options) {
  const auto file = g_served.find(url.substr(url.rfind('/') + 1));
  if (!options.allow_url || !options.allow_url(url) || file == g_served.end()) return "not found";
  const std::string& content = file->second;
  Write(trg::update::PathFromUtf8(utf8_path), g_transfer == Transfer::kWhole ? content : content.substr(0, content.size() / 2));
  return g_transfer == Transfer::kInterrupted ? "The connection was lost." : "";
}

}  // namespace trg

int main(int argc, char** argv) {
  NoCrashDialogs();
  FailIfStuck(std::chrono::seconds(240));
  const int result = MakeFolder() ? Main(argc > 1 ? argv[1] : "") : SetupFailed("a temporary folder");
  std::error_code ignored;
  fs::remove_all(g_folder, ignored);
  return result;
}
