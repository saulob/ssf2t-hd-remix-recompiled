// The built-in file picker without its window, over real folders: listing, order, filters, navigation, typed paths,
// places and failures.
// Run: ssf2t_file_browser_tests

#include <atomic>
#include <memory>

#include "file_browser.h"
#include "picker_test.h"
#include "platform.h"
#include "scoped_environment.h"
#include "stfs.h"

#if !defined(_WIN32)
#include <grp.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

using namespace ssf2t;
using namespace picker_test;

namespace {

fs::path U8(const char8_t* text) { return fs::path(std::u8string(text)); }

struct Session {
  FileBrowser browser;

  explicit Session(const fs::path& start, PickKind kind = PickKind::kFile, PlaceSources places = {}, ReadFault fault = {})
      : browser({kind, stfs::IsPackageFile, places.home.empty() ? PlaceSources{start, start, start} : places, start,
                 std::move(fault)}) {
    Settle();
  }
  void Settle() {
    Check(WaitFor([&] { return !browser.reading() && !browser.places().empty(); }, [&] { browser.Poll(); }),
          "a folder is read in time");
  }
  std::string Rows() const {
    std::string rows;
    for (size_t i = 0; i < browser.row_count(); ++i) rows += (i ? "|" : "") + browser.row(i).label;
    return rows;
  }
  bool SelectName(const fs::path& name) {
    for (size_t i = 0; i < browser.row_count(); ++i) {
      if (browser.row(i).name != name) continue;
      browser.Select(i);
      return true;
    }
    return false;
  }
  std::string Selected() const { return browser.selected() ? browser.row(*browser.selected()).label : std::string(); }
  std::string Message() const { return browser.message() ? browser.message() : ""; }
  void Refresh() {
    browser.Refresh();
    Settle();
  }
  void Enter(const fs::path& name) {
    Check(SelectName(name), "the entry to open is listed");
    browser.Activate();
    Settle();
  }
};

void TestListingAndFilters() {
  const TempTree tree;
  tree.Folder("beta");
  tree.Folder("Alpha");
  tree.Folder(".cache");
  tree.Package("Zebra");
  tree.Package("apple");
  tree.Package(".hidden package");
  tree.File("readme.txt");
  tree.File("LIVE but short", "LIVE");
  Session s(tree.root());
  Check(s.Rows() == "Alpha|beta|apple|Zebra", "folders come first, then packages, in alphabetical order");
  s.browser.SetShowAll(true);
  Check(s.Rows() == "Alpha|beta|apple|LIVE but short|readme.txt|Zebra", "All files lists the other files too");
  s.browser.SetShowAll(false);
  s.browser.SetShowHidden(true);
  Check(s.Rows() == ".cache|Alpha|beta|.hidden package|apple|Zebra", "hidden files are listed on request");

  s.SelectName("Zebra");
  s.browser.SetShowHidden(false);
  Check(s.Selected() == "Zebra", "changing a filter keeps the selection");
}

void TestNavigation() {
  const TempTree tree;
  const fs::path inner = tree.Folder(fs::path("one") / "two words");
  tree.Folder("another");
  Session s(tree.root());
  Check(!s.browser.can_go_back(), "there is nothing to go back to at the start");
  s.Enter("one");
  s.Enter("two words");
  Check(s.browser.folder() == inner, "opening a folder shows it");
  Check(s.Message() == "Folder is empty", "an empty folder says so");
  s.browser.GoUp();
  s.Settle();
  Check(s.browser.folder() == tree.root() / "one" && s.Selected() == "two words", "going up selects the folder that was left");
  s.browser.GoBack();
  s.Settle();
  Check(s.browser.folder() == inner, "going back returns to the folder before");
  s.browser.GoBack();
  s.Settle();
  s.browser.GoBack();
  s.Settle();
  Check(s.browser.folder() == tree.root() && !s.browser.can_go_back(), "going back ends where the picker started");

  s.browser.Move(1000);
  Check(s.Selected() == "one", "moving past the end stops at the last entry");
  s.browser.Move(-1000);
  Check(s.Selected() == "another", "moving past the start stops at the first entry");

  tree.Folder("zeta");
  s.browser.Refresh();
  s.Settle();
  Check(s.Rows() == "another|one|zeta", "refresh finds new entries");
}

void TestChoosing() {
  const TempTree tree;
  const fs::path name = U8(u8"Jogos com espaço é ação");
  const fs::path file = U8(u8"Pacote Édition ü.live");
  const fs::path package = tree.Package(name / file);
  tree.File("notes.txt");
  Session s(tree.root());
  s.Enter(name);
  Check(s.Rows() == Utf8(file), "a Unicode name is listed");
  s.browser.Activate();
  s.Settle();
  Check(s.browser.chosen() == package, "the chosen path is exact, with spaces and accents");

  Session wrong(tree.root());
  wrong.browser.SetShowAll(true);
  wrong.Enter("notes.txt");
  Check(!wrong.browser.chosen() && wrong.Message() == "This file is not an Xbox 360 package.", "an incompatible file is refused");

  Session gone(tree.root() / name);
  Remove(package);
  gone.browser.Activate();
  gone.Settle();
  Check(!gone.browser.chosen() && gone.Message() == "This file or folder does not exist.", "a file that vanished is refused");
  Remove(tree.root() / name);
  gone.browser.Refresh();
  gone.Settle();
  Check(gone.browser.folder() == tree.root() && !gone.Message().empty(), "refresh leaves a folder that vanished");
}

void TestFolderPick() {
  const TempTree tree;
  const fs::path target = tree.Folder("target");
  tree.Package("package");
  Session s(tree.root(), PickKind::kFolder);
  Check(s.Rows() == "target", "a folder pick lists folders only");
  s.Enter("target");
  Check(!s.browser.chosen(), "opening a folder does not choose it");
  s.browser.Confirm();
  s.Settle();
  Check(s.browser.chosen() == target, "a folder pick chooses the folder shown");

  Session gone(tree.root(), PickKind::kFolder);
  gone.Enter("target");
  Remove(target);
  gone.browser.Confirm();
  gone.Settle();
  Check(!gone.browser.chosen() && gone.Message() == "This file or folder does not exist.", "a folder that vanished is not chosen");
}

void TestTypedPaths() {
  const TempTree tree;
  const fs::path package = tree.Package(fs::path("my games") / "game.live");
  const fs::path folder = package.parent_path(), home = tree.root();
  Check(PathFromTyped("  \"" + Utf8(package) + "\"  ", home, home) == package, "quotes and spaces around a path are dropped");
  Check(PathFromTyped("my games/", home, home) == folder, "a relative path starts at the folder shown");
  Check(PathFromTyped("my games/../my games/./game.live", home, home) == package, "dots are resolved");
  Check(PathFromTyped("~/my games", "/elsewhere", home) == folder, "~ is the home folder");
  Check(PathFromTyped("", folder, home) == folder, "an empty path stays where it is");
#if !defined(_WIN32)
  Check(PathFromTyped("file:///tmp/a%20b", home, home) == "/tmp/a b", "a file address is understood");
  Check(PathFromTyped("/", home, home) == "/", "the root is a path");
#endif
  Session s(tree.root());
  s.browser.GoToTyped(Utf8(package));
  s.Settle();
  Check(s.browser.chosen() == package, "a typed package is chosen");
  Session missing(tree.root());
  missing.browser.GoToTyped("not here");
  missing.Settle();
  Check(missing.browser.folder() == tree.root() && missing.Message() == "This file or folder does not exist.",
        "a wrong path leaves the folder shown");
}

void TestPlaces() {
  const TempTree tree;
  tree.Folder("userdata/roms/xbox360");
  tree.Folder("media/USB DISK");
  tree.Folder("run/media/player/SD card");
  tree.Folder("mnt/nas share");
  const fs::path home = tree.Folder("home/player");
  tree.Folder("home/player/Transferidos");
  tree.File("home/player/.config/user-dirs.dirs", "# comment\nXDG_DOWNLOAD_DIR=\"$HOME/Transferidos\"\nXDG_DESKTOP_DIR=\"$HOME/\"\n");
  std::map<std::string, fs::path> places;
  std::string order;
  for (const Place& place : FindPlaces({tree.root(), home, {}})) {
    places[place.label] = place.path;
    order += place.label + "|";
  }
  Check(order.starts_with("/userdata/roms/xbox360|/userdata/roms|/userdata|"), "the Batocera folders come first");
  Check(places["USB DISK"] == tree.root() / "media/USB DISK" && places["SD card"] == tree.root() / "run/media/player/SD card" &&
            places["nas share"] == tree.root() / "mnt/nas share",
        "external drives and shares are places");
  Check(places["Downloads"] == home / "Transferidos", "the Downloads folder is the one the desktop names");
  Check(places.contains("/") && places.contains("/home") && places.contains("Home folder"), "the root and home are places");

  const TempTree plain;
  const fs::path other = plain.Folder("home/other");
  for (const Place& place : FindPlaces({plain.root(), other, {}})) {
    Check(fs::exists(place.path) && !place.label.starts_with("/userdata"), "a place that does not exist is not offered");
  }
  Session s({}, PickKind::kFile, {tree.root(), home, {}});
  Check(s.browser.folder() == tree.root() / "userdata/roms/xbox360", "the picker starts in the Xbox 360 folder of Batocera");
}

void TestUserFolder() {
  const TempTree tree;
  const fs::path home = tree.Folder("home") / U8(u8"Jo\u00E3o\u5C71\u7530");
  fs::create_directories(home / "Downloads");
  const std::u8string utf8 = home.u8string();
#if defined(_WIN32)
  const char* variable = "USERPROFILE";
#else
  const char* variable = "HOME";
#endif
  const test::ScopedEnvironment user(variable, std::string(utf8.begin(), utf8.end()));
  const PlaceSources sources = SystemPlaces();
  Check(sources.home == home, "a user name outside the code page keeps its folder");
  bool downloads = false;
  for (const Place& place : FindPlaces({tree.root(), sources.home, {}})) downloads = downloads || place.path == home / "Downloads";
  Check(downloads, "its Downloads folder is a place");
}

void TestLargeFolder() {
  const TempTree tree;
  for (int i = 0; i < 3000; ++i) tree.File("file " + std::to_string(i));
  tree.Package("the package");
  Session s(tree.root());
  Check(s.Rows() == "the package", "a package is found among thousands of files");
  s.browser.SetShowAll(true);
  Check(s.browser.row_count() == 3001, "thousands of files are listed");
}

void TestReadingWritesNothing() {
  const TempTree tree;
  const fs::path mount = tree.Folder("mount");
  tree.Folder("mount/usr/bin");
  tree.Package("mount/usr/package");
  SetEnvironment("APPDIR", mount.string());
  const auto before = tree.Snapshot();
  {
    Session s(mount);
    s.Enter("usr");
    s.SelectName("package");
    s.browser.Activate();
    s.Settle();
  }
  const auto after = tree.Snapshot();
  SetEnvironment("APPDIR", "");
  for (const auto& [path, size] : after) {
    if (!before.contains(path)) std::printf("  written: %s\n", path.filename().string().c_str());
  }
  Check(after == before, "browsing writes nothing, so a read-only mount is safe");
}

using Armed = std::shared_ptr<std::atomic<bool>>;

// A simulated failure: while armed, reading `folder` fails after `entries` entries.
ReadFault FailAt(const fs::path& folder, size_t entries, std::error_code error, const Armed& armed) {
  return [=](const fs::path& read, size_t done) {
    return *armed && read == folder && done == entries ? error : std::error_code();
  };
}

std::error_code Simulated(std::errc error) { return std::make_error_code(error); }

fs::path Games(const TempTree& tree) {
  for (int i = 0; i < 6; ++i) tree.Package(fs::path("games") / ("game " + std::to_string(i)));
  tree.Package(fs::path("other") / "another");
  return tree.root() / "games";
}

void TestPartialListing() {
  const TempTree tree;
  const fs::path games = Games(tree);
  const Armed armed = std::make_shared<std::atomic<bool>>(true);
  Session s(tree.root(), PickKind::kFile, {}, FailAt(games, 3, Simulated(std::errc::interrupted), armed));
  s.Enter("games");
  Check(s.browser.folder() == games && s.browser.row_count() == 3, "the entries read before an error are kept");
  Check(s.browser.notice() != nullptr, "a listing cut short says so");
  *armed = false;
  s.Refresh();
  Check(s.browser.row_count() == 6 && !s.browser.notice(), "Refresh reads the whole folder again");

  Session lost(tree.root(), PickKind::kFile, {}, FailAt(games, 2, Simulated(std::errc::no_such_device), std::make_shared<std::atomic<bool>>(true)));
  lost.Enter("games");
  Check(lost.browser.row_count() == 2 && lost.browser.notice(), "a device lost during the reading is reported");

  // Not simulated: the folder is really removed under the reader.
  Session removed(tree.root(), PickKind::kFile, {}, [games](const fs::path& read, size_t done) {
    std::error_code ignored;
    if (read == games && done == 2) fs::remove_all(games, ignored);
    return std::error_code();
  });
  removed.Enter("games");
  Check(removed.browser.notice() || removed.Message() == "This file or folder does not exist.",
        "a folder removed while it is read is not shown as complete");
}

void TestReadFailures() {
  const TempTree tree;
  const fs::path games = Games(tree);
  const struct {
    std::error_code error;
    const char* message;
    const char* what;
  } failures[] = {
      {Simulated(std::errc::permission_denied), "Access denied", "a refused folder says so (simulated)"},
      {Simulated(std::errc::no_such_file_or_directory), "This file or folder does not exist.", "a folder gone before the first entry says so"},
      {Simulated(std::errc::io_error), "The device is not responding. It may have been disconnected.", "a lost device says so"},
#if defined(_WIN32)
      {{1167, std::system_category()}, "The device is not responding. It may have been disconnected.", "a disconnected Windows device says so"},
#endif
      {Simulated(std::errc::interrupted), "This file or folder could not be read.", "another error says the folder could not be read"},
  };
  for (const auto& failure : failures) {
    Session s(tree.root(), PickKind::kFile, {}, FailAt(games, 0, failure.error, std::make_shared<std::atomic<bool>>(true)));
    s.Enter("games");
    Check(s.browser.folder() == tree.root() && s.Message() == failure.message && !s.browser.notice(), failure.what);
    s.Enter("other");
    Check(s.browser.row_count() == 1 && s.Message().empty(), "another folder opens after an error");
  }

  const Armed armed = std::make_shared<std::atomic<bool>>(false);
  Session s(tree.root(), PickKind::kFile, {}, FailAt(games, 0, Simulated(std::errc::no_such_device), armed));
  s.Enter("games");
  *armed = true;
  s.Refresh();
  Check(s.browser.folder() == tree.root() && s.Message() == "The device is not responding. It may have been disconnected.",
        "Refresh leaves a lost device and says why");

  Session partial(tree.root(), PickKind::kFile, {}, FailAt(games, 3, Simulated(std::errc::io_error), std::make_shared<std::atomic<bool>>(true)));
  partial.Enter("games");
  Check(partial.browser.row_count() == 3, "a partial listing has rows to select");
  if (partial.browser.row_count() != 3) return;
  const fs::path selected = partial.browser.row(0).name;
  Remove(games / selected);
  partial.browser.Activate();
  partial.Settle();
  Check(!partial.browser.chosen() && partial.Message() == "This file or folder does not exist.",
        "an entry of a partial listing is checked again before it is chosen");
  partial.browser.GoUp();
  partial.Settle();
  Check(partial.browser.folder() == tree.root() && !partial.browser.notice(), "leaving a partial listing drops its notice");
}

// Holds the reading of `folder` until opened.
struct Held {
  std::atomic<bool> closed{true};
  std::atomic<int> waiting{0}, calls{0};
};

ReadFault Hold(const fs::path& folder, const std::shared_ptr<Held>& held) {
  return [=](const fs::path& read, size_t) {
    if (read != folder) return std::error_code();
    if (++held->calls == 1) {
      ++held->waiting;
      while (held->closed) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return std::error_code();
  };
}

void TestPendingReads() {
  const TempTree tree;
  const fs::path games = Games(tree);
  {
    const auto held = std::make_shared<Held>();
    {
      Session s(tree.root(), PickKind::kFile, {}, Hold(games, held));
      s.browser.GoTo(games);
      Check(WaitFor([&] { return held->waiting == 1; }, [] {}) && s.browser.reading(), "a slow folder is read off the caller's thread");
      s.browser.GoTo(tree.root() / "other");
      s.Settle();
      held->closed = false;
      Check(WaitFor([&] { return held.use_count() == 2; }, [&] { s.browser.Poll(); }), "a superseded reading ends");
      s.browser.Poll();
      Check(s.browser.folder() == tree.root() / "other" && s.Rows() == "another", "a late answer does not replace the folder shown");
      Check(held->calls == 1, "a superseded reading stops at once");
    }
    held->closed = false;
  }
  {
    const auto held = std::make_shared<Held>();
    {
      Session s(tree.root(), PickKind::kFile, {}, Hold(games, held));
      s.browser.GoTo(games);
      Check(WaitFor([&] { return held->waiting == 1; }, [] {}), "a reading is pending");
    }
    held->closed = false;
    Check(WaitFor([&] { return held.use_count() == 1; }, [] {}), "a reading whose browser is gone ends");
  }
}

void TestNames() {
  Check(DisplayName("a\nb\tc") == "a b c", "control characters are not drawn");
  Check(FormatFileSize(512) == "512 B" && FormatFileSize(1536) == "1.5 KB" && FormatFileSize(30ull << 20) == "30 MB",
        "sizes are readable");
}

#if !defined(_WIN32)
void TestLinks() {
  const TempTree tree;
  const fs::path package = tree.Package("real/package");
  fs::create_symlink(package, tree.root() / "link");
  fs::create_directory_symlink(tree.root() / "real", tree.root() / "folder link");
  fs::create_symlink(tree.root() / "nowhere", tree.root() / "broken");
  Session s(tree.root());
  Check(s.Rows() == "folder link|real|link", "links are listed as what they point to");
  s.browser.SetShowAll(true);
  s.Enter("broken");
  Check(!s.browser.chosen() && s.Message() == "This file or folder does not exist.", "a broken link is refused");
  s.Enter("folder link");
  Check(s.Rows() == "package", "a linked folder opens");

  const std::string raw = "bad \xFF name";
  tree.Package(raw);
  Session bytes(tree.root());
  Check(bytes.SelectName(raw) && bytes.Selected() == "bad ? name", "a name that is not UTF-8 is shown safely");
  bytes.browser.Activate();
  bytes.Settle();
  Check(bytes.browser.chosen() == tree.root() / raw, "a name that is not UTF-8 is kept byte for byte");
}

// What the player sees on opening `name`, in a browser of its own.
bool Shows(const fs::path& root, const char* name, const std::string& message, bool partial) {
  FileBrowser browser({PickKind::kFile, stfs::IsPackageFile, {root, root, root}, root});
  const auto settle = [&] { return WaitFor([&] { return !browser.reading(); }, [&] { browser.Poll(); }); };
  if (!settle()) return false;
  browser.GoTo(root / name);
  if (!settle()) return false;
  return (message.empty() || (browser.message() && message == browser.message())) && (browser.notice() != nullptr) == partial;
}

// Permissions do not stop root, so it checks in a child that has become nobody.
template <class Work>
bool Unprivileged(const Work& work) {
  if (geteuid() != 0) return work();
  const pid_t child = fork();
  if (child == 0) {
    if (setgroups(0, nullptr) != 0 || setgid(65534) != 0 || setuid(65534) != 0) _exit(2);
    _exit(work() ? 0 : 1);
  }
  int status = 0;
  return child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

void TestDenied() {
  const TempTree tree("/tmp");  // the runner's own temporary folder is closed to other users
  const fs::path open = tree.Folder("open"), locked = tree.Folder("locked"), listed = tree.Folder("listed");
  tree.Package("listed/package");
  using fs::perms;
  const perms readable = perms::owner_read | perms::group_read | perms::others_read;
  const perms searchable = readable | perms::owner_exec | perms::group_exec | perms::others_exec;
  fs::permissions(tree.root(), searchable | perms::owner_write);
  fs::permissions(open, searchable);
  fs::permissions(listed, readable);  // names can be listed, entries cannot be reached
  fs::permissions(locked, perms::none);
  const fs::path root = tree.root();
  Check(Unprivileged([&] { return Shows(root, "open", "Folder is empty", false); }), "the unprivileged reader reaches an open folder");
  Check(Unprivileged([&] { return Shows(root, "locked", "Access denied", false); }),
        "a folder without permission says so (real permissions)");
  Check(Unprivileged([&] { return Shows(root, "listed", "", true); }),
        "a folder whose entries are out of reach is listed as incomplete (real permissions)");
  fs::permissions(locked, perms::owner_all);
  fs::permissions(listed, perms::owner_all);
}
#endif

}  // namespace

int main() {
  SetEnvironment("APPDIR", "");
  return Run("file browser", {
      {"listing", TestListingAndFilters},
      {"navigation", TestNavigation},
      {"choosing", TestChoosing},
      {"folder pick", TestFolderPick},
      {"typed paths", TestTypedPaths},
      {"places", TestPlaces},
      {"user folder", TestUserFolder},
      {"large folder", TestLargeFolder},
      {"mount", TestReadingWritesNothing},
      {"names", TestNames},
      {"partial listing", TestPartialListing},
      {"read failures", TestReadFailures},
      {"pending reads", TestPendingReads},
#if !defined(_WIN32)
      {"links", TestLinks},
      {"denied", TestDenied},
#endif
  });
}
