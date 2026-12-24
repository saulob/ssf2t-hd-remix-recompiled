#include "file_browser.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <system_error>
#include <thread>
#include <utility>

#include "platform.h"
#include "trg/file_dialog.h"

namespace ssf2t {
namespace {

namespace fs = std::filesystem;

constexpr size_t kMaxDrives = 16;

fs::path EnvironmentPath(const char* name) {
  const char* value = std::getenv(name);
  return value ? fs::path(value) : fs::path();
}

bool IsFolder(const fs::path& path) {
  std::error_code ec;
  return !path.empty() && fs::is_directory(path, ec);
}

// Lower case and without the accents of Latin letters, so that names sort the way people read them.
std::string SortKey(const std::string& utf8) {
  static constexpr char kLatin[] = "aaaaaaaceeeeiiiidnooooo*ouuuuyts";  // U+00C0..U+00DF and U+00E0..U+00FF
  std::string key;
  for (size_t i = 0; i < utf8.size(); ++i) {
    const unsigned char c = static_cast<unsigned char>(utf8[i]);
    if (c >= 'A' && c <= 'Z') {
      key += static_cast<char>(c + 32);
    } else if (c == 0xC3 && i + 1 < utf8.size()) {
      key += kLatin[static_cast<unsigned char>(utf8[++i]) & 0x1F];
    } else {
      key += static_cast<char>(c);
    }
  }
  return key;
}

void SortEntries(std::vector<FolderEntry>& entries) {
  std::vector<std::pair<std::string, size_t>> order;
  order.reserve(entries.size());
  for (size_t i = 0; i < entries.size(); ++i) order.emplace_back(SortKey(entries[i].label), i);
  std::sort(order.begin(), order.end(), [&](const auto& a, const auto& b) {
    const bool folder_a = entries[a.second].folder, folder_b = entries[b.second].folder;
    if (folder_a != folder_b) return folder_a;
    if (a.first != b.first) return a.first < b.first;
    return entries[a.second].name < entries[b.second].name;
  });
  std::vector<FolderEntry> sorted;
  sorted.reserve(entries.size());
  for (const auto& [key, index] : order) sorted.push_back(std::move(entries[index]));
  entries = std::move(sorted);
}

bool DeviceLost(const std::error_code& ec) {
  for (const std::errc lost : {std::errc::io_error, std::errc::no_such_device, std::errc::no_such_device_or_address,
                               std::errc::not_connected}) {
    if (ec == lost) return true;
  }
#if defined(_WIN32)
  // ERROR_NOT_READY, ERROR_DEV_NOT_EXIST, ERROR_NETNAME_DELETED, ERROR_DEVICE_NOT_CONNECTED
  const int code = ec.value();
  return ec.category() == std::system_category() && (code == 21 || code == 55 || code == 64 || code == 1167);
#else
  return ec.value() == ESTALE;
#endif
}

// Whether an entry's error hides something, unlike a broken or circular link.
bool Withheld(const std::error_code& ec) {
#if defined(_WIN32)
  return DeviceLost(ec);  // some system files of a drive's root always refuse
#else
  return DeviceLost(ec) || ec == std::errc::permission_denied;
#endif
}

const char* FailureText(ReadState state) {
  switch (state) {
    case ReadState::kDenied: return "Access denied";
    case ReadState::kMissing: return "This file or folder does not exist.";
    case ReadState::kDisconnected: return "The device is not responding. It may have been disconnected.";
    default: return "This file or folder could not be read.";
  }
}

ReadState StateOf(const std::error_code& ec) {
  if (DeviceLost(ec)) return ReadState::kDisconnected;
  if (ec == std::errc::permission_denied || ec == std::errc::operation_not_permitted) return ReadState::kDenied;
  if (ec == std::errc::no_such_file_or_directory || ec == std::errc::not_a_directory) return ReadState::kMissing;
  return ReadState::kFailed;
}

// The length of the UTF-8 sequence at `at`, or 0 when it is not valid.
size_t SequenceLength(std::string_view text, size_t at) {
  const unsigned char c = static_cast<unsigned char>(text[at]);
  const size_t length = c < 0x80 ? 1 : c >= 0xC2 && c < 0xE0 ? 2 : c >= 0xE0 && c < 0xF0 ? 3 : c >= 0xF0 && c < 0xF5 ? 4 : 0;
  if (length == 0 || at + length > text.size()) return 0;
  for (size_t i = 1; i < length; ++i) {
    if ((static_cast<unsigned char>(text[at + i]) & 0xC0) != 0x80) return 0;
  }
  return length;
}

// The folder ~/.config/user-dirs.dirs names, or home/`fallback`.
fs::path UserFolder(const fs::path& home, const std::string& key, const char* fallback) {
  std::ifstream in(home / ".config" / "user-dirs.dirs");
  const std::string start = key + "=\"";
  for (std::string line; std::getline(in, line);) {
    if (!line.starts_with(start)) continue;
    std::string value = line.substr(start.size());
    value.resize(std::min(value.find('"'), value.size()));
    if (value == "$HOME" || value == "$HOME/") break;  // how a folder is switched off
    if (value.starts_with("$HOME/")) return home / PathFromUtf8(value.substr(6));
    if (value.starts_with("/")) return PathFromUtf8(value);
  }
  return home / fallback;
}

std::vector<fs::path> FoldersIn(const fs::path& parent) {
  std::vector<fs::path> folders;
  std::error_code ec;
  for (fs::directory_iterator it(parent, ec), end; !ec && it != end; it.increment(ec)) {
    if (IsFolder(it->path())) folders.push_back(it->path());
  }
  std::sort(folders.begin(), folders.end());
  return folders;
}

template <class Work>
bool RunDetached(Work work) {
  try {
    std::thread(std::move(work)).detach();
    return true;
  } catch (const std::system_error&) {
    return false;
  }
}

}  // namespace

// -------------------------------------------------------------- places --

PlaceSources SystemPlaces() {
  PlaceSources sources;
  sources.home = EnvironmentPath("HOME");
  if (fs::path::preferred_separator == '\\') {
    sources.root.clear();
    sources.home = EnvironmentPath("USERPROFILE");
  }
  return sources;
}

std::vector<Place> FindPlaces(const PlaceSources& sources) {
  std::vector<Place> places;
  const auto add = [&places](std::string label, const fs::path& path, bool translated) {
    if (!IsFolder(path)) return;
    for (const Place& place : places) {
      if (place.path == path) return;
    }
    places.push_back({std::move(label), path, translated});
  };
  const auto add_system = [&](const char* path) { add(std::string("/") + path, sources.root / path, false); };

  if (!sources.root.empty()) {
    for (const char* path : {"userdata/roms/xbox360", "userdata/roms", "userdata"}) add_system(path);
  }
  if (!sources.home.empty()) {
    add("Downloads", UserFolder(sources.home, "XDG_DOWNLOAD_DIR", "Downloads"), true);
    add("Desktop", UserFolder(sources.home, "XDG_DESKTOP_DIR", "Desktop"), true);
    add("Documents", UserFolder(sources.home, "XDG_DOCUMENTS_DIR", "Documents"), true);
    add("Home folder", sources.home, true);
  }
  add("Launcher folder", sources.program, true);
  if (sources.root.empty()) {
    for (char letter = 'A'; letter <= 'Z'; ++letter) {
      const std::string drive = std::string(1, letter) + ":\\";
      add(drive, drive, false);
    }
    return places;
  }

  // Drives are mounted in /media/<label>, /media/<user>/<label>, /run/media/<user>/<label> or /mnt/<label>.
  std::vector<fs::path> drives = FoldersIn(sources.root / "mnt");
  for (const fs::path& path : FoldersIn(sources.root / "media")) {
    if (path.filename() != sources.home.filename()) {
      drives.push_back(path);
      continue;
    }
    for (const fs::path& drive : FoldersIn(path)) drives.push_back(drive);
  }
  for (const fs::path& user : FoldersIn(sources.root / "run/media")) {
    for (const fs::path& drive : FoldersIn(user)) drives.push_back(drive);
  }
  drives.resize(std::min(drives.size(), kMaxDrives));
  for (const fs::path& drive : drives) add(DisplayName(drive.filename()), drive, false);
  for (const char* path : {"media", "mnt", "run/media", "home"}) add_system(path);
  add("/", sources.root, false);
  return places;
}

// ------------------------------------------------------------- reading --

PathReading ReadPath(const fs::path& path, const CompatibleFile& compatible, const std::atomic<bool>& stop,
                     const ReadFault& fault) {
  PathReading reading;
  reading.path = path;
  std::error_code ec;
  const fs::file_status status = fs::status(path, ec);
  if (!fs::exists(status)) {
    reading.state = ec ? StateOf(ec) : ReadState::kMissing;
    reading.error = ec;
    return reading;
  }
  if (!fs::is_directory(status)) {
    // Opening a pipe or a device could block or have an effect.
    if (!fs::is_regular_file(status)) return reading;
    std::ifstream in(path, std::ios::binary);
    reading.state = in ? ReadState::kReady : ReadState::kDenied;
    reading.compatible = in && (!compatible || compatible(path));
    return reading;
  }

  reading.folder = true;
  fs::directory_iterator it(path, ec);
  if (!ec && fault) ec = fault(path, 0);
  if (ec) {
    reading.state = StateOf(ec);
    reading.error = ec;
    return reading;
  }
  std::error_code withheld;
  for (const fs::directory_iterator end; it != end && !stop;) {
    std::error_code entry_error;
    FolderEntry entry;
    entry.name = it->path().filename();
    entry.label = DisplayName(entry.name);
    entry.hidden = entry.label.starts_with(".");
    const fs::file_status target = it->status(entry_error);  // follows links
    entry.folder = fs::is_directory(target);
    if (fs::is_regular_file(target)) {
      entry.size = it->file_size(entry_error);
      if (entry_error) entry.size = 0;
      entry.compatible = !compatible || compatible(it->path());
    }
    if (entry_error && Withheld(entry_error)) withheld = entry_error;
    reading.entries.push_back(std::move(entry));
    it.increment(ec);
    if (!ec && fault) ec = fault(path, reading.entries.size());
    if (ec) break;
  }
  // A folder removed or unmounted while it is read can end the listing without an error.
  if (!ec && !fs::is_directory(path, ec) && !ec) ec = std::make_error_code(std::errc::no_such_file_or_directory);
  if (!ec) ec = withheld;
  SortEntries(reading.entries);
  reading.error = ec;
  if (ec && reading.entries.empty()) {
    reading.state = StateOf(ec);
  } else {
    reading.state = ReadState::kReady;
    reading.partial = bool(ec);
  }
  return reading;
}

fs::path PathFromTyped(std::string_view typed, const fs::path& folder, const fs::path& home) {
  const auto trim = [&typed] {
    while (!typed.empty() && static_cast<unsigned char>(typed.front()) <= ' ') typed.remove_prefix(1);
    while (!typed.empty() && static_cast<unsigned char>(typed.back()) <= ' ') typed.remove_suffix(1);
  };
  trim();
  if (typed.size() >= 2 && typed.front() == typed.back() && (typed.front() == '"' || typed.front() == '\'')) {
    typed = typed.substr(1, typed.size() - 2);
    trim();
  }
  if (typed.empty()) return folder;
  fs::path path;
  if (typed.starts_with("file://")) {
    path = PathFromUtf8(trg::dialog::PathFromFileUri(std::string(typed)));
    if (path.empty()) return {};
  } else if (typed == "~" || typed.starts_with("~/")) {
    path = home / PathFromUtf8(std::string(typed.substr(std::min<size_t>(2, typed.size()))));
  } else {
    path = PathFromUtf8(std::string(typed));
  }
  path = (folder / path).lexically_normal();
  return path.has_filename() || !path.has_relative_path() ? path : path.parent_path();
}

std::string DisplayName(const fs::path& name) {
  std::string raw;
  try {
    raw = Utf8(name);
  } catch (const std::system_error&) {
    return "?";
  }
  std::string text;
  for (size_t i = 0; i < raw.size();) {
    const size_t length = SequenceLength(raw, i);
    if (length == 0) {
      text += '?';
      ++i;
    } else if (length == 1 && (static_cast<unsigned char>(raw[i]) < ' ' || raw[i] == 0x7F)) {
      text += ' ';
      ++i;
    } else {
      text.append(raw, i, length);
      i += length;
    }
  }
  return text;
}

std::string FormatFileSize(uint64_t bytes) {
  static constexpr const char* kUnits[] = {"KB", "MB", "GB", "TB"};
  if (bytes < 1024) return std::to_string(bytes) + " B";
  double size = double(bytes) / 1024;
  size_t unit = 0;
  for (; size >= 1024 && unit + 1 < std::size(kUnits); ++unit) size /= 1024;
  char text[32];
  std::snprintf(text, sizeof text, size < 10 ? "%.1f %s" : "%.0f %s", size, kUnits[unit]);
  return text;
}

// ------------------------------------------------------------- browser --

struct FileBrowser::Reading {
  Step step = Step::kGo;
  std::atomic<bool> stop{false};
  std::mutex mutex;
  std::optional<PathReading> result;
};

struct FileBrowser::PlacesReading {
  std::mutex mutex;
  std::optional<std::vector<Place>> result;
};

FileBrowser::FileBrowser(Options options) : options_(std::move(options)) {
  places_reading_ = std::make_shared<PlacesReading>();
  RunDetached([shared = places_reading_, sources = options_.places] {
    std::vector<Place> places = FindPlaces(sources);
    const std::lock_guard lock(shared->mutex);
    shared->result = std::move(places);
  });

  const PlaceSources& places = options_.places;
  std::vector<fs::path> candidates;
  const auto add = [&candidates](const fs::path& path) {
    if (!path.empty()) candidates.push_back(path);
  };
  add(options_.start);
  if (!places.root.empty()) {
    for (const char* path : {"userdata/roms/xbox360", "userdata/roms", "userdata"}) add(places.root / path);
  }
  if (!places.home.empty()) add(places.home / "Downloads");
  add(places.home);
  add(places.program);
  add(places.root);
  Start(std::move(candidates), Step::kStart);
}

FileBrowser::~FileBrowser() {
  if (reading_) reading_->stop = true;
}

// Reads the first candidate that can be read; when none can, reports the first.
void FileBrowser::Start(std::vector<fs::path> candidates, Step step) {
  if (reading_) reading_->stop = true;
  problem_ = nullptr;
  reading_ = std::make_shared<Reading>();
  reading_->step = step;
  const bool started = RunDetached([shared = reading_, candidates = std::move(candidates), compatible = options_.compatible,
                                    fault = options_.fault] {
    std::optional<PathReading> first;
    for (const fs::path& path : candidates) {
      PathReading reading = ReadPath(path, compatible, shared->stop, fault);
      if (shared->stop) return;
      const bool ready = reading.state == ReadState::kReady;
      if (first && ready) reading.skipped = first->state;
      if (!first || ready) first = std::move(reading);
      if (ready) break;
    }
    const std::lock_guard lock(shared->mutex);
    shared->result = first ? std::move(*first) : PathReading{};
  });
  if (!started) reading_->result = PathReading{};
}

void FileBrowser::Poll() {
  if (places_reading_) {
    const std::shared_ptr<PlacesReading> shared = places_reading_;
    const std::lock_guard lock(shared->mutex);
    if (shared->result) {
      places_ = std::move(*shared->result);
      places_reading_.reset();
    }
  }
  if (!reading_) return;
  const std::shared_ptr<Reading> shared = reading_;
  std::optional<PathReading> result;
  {
    const std::lock_guard lock(shared->mutex);
    result = std::move(shared->result);
    shared->result.reset();
  }
  if (result) Show(std::move(*result));
}

// A path that cannot be opened leaves the folder shown as it is, with a message.
void FileBrowser::Show(PathReading reading) {
  const Step step = reading_->step;
  reading_.reset();
  if (reading.error && (step != Step::kStart || reading.partial) && options_.on_error) options_.on_error(reading.error, reading.partial);
  if (reading.state != ReadState::kReady) {
    problem_ = FailureText(reading.state);
    return;
  }
  if (step == Step::kConfirm && reading.folder) {
    chosen_ = reading.path;
    return;
  }
  if (!reading.folder) {
    if (options_.kind == PickKind::kFolder) {
      problem_ = "Select a folder, not a file.";
    } else if (!reading.compatible) {
      problem_ = "This file is not an Xbox 360 package.";
    } else {
      chosen_ = reading.path;
    }
    return;
  }

  fs::path keep;
  if (reading.path == folder_) {
    keep = SelectedName();
  } else {
    // Going up selects the folder that was left.
    const fs::path left = folder_.lexically_relative(reading.path);
    if (!folder_.empty() && !left.empty() && *left.begin() != "..") keep = *left.begin();
    if (step == Step::kBack && !back_.empty()) back_.pop_back();
    if (step == Step::kGo && !folder_.empty()) back_.push_back(folder_);
  }
  if (step == Step::kRefresh && reading.path != folder_) problem_ = FailureText(reading.skipped);
  partial_ = reading.partial;
  folder_ = reading.path;
  entries_ = std::move(reading.entries);
  FilterRows(keep);
}

void FileBrowser::FilterRows(const fs::path& keep) {
  rows_.clear();
  selected_.reset();
  for (size_t i = 0; i < entries_.size(); ++i) {
    const FolderEntry& entry = entries_[i];
    if (entry.hidden && !show_hidden_) continue;
    if (!entry.folder && (options_.kind == PickKind::kFolder || (!entry.compatible && !show_all_))) continue;
    if (entry.name == keep) selected_ = rows_.size();
    rows_.push_back(i);
  }
  if (!selected_ && !rows_.empty()) selected_ = 0;
}

fs::path FileBrowser::SelectedName() const { return selected_ ? row(*selected_).name : fs::path(); }

void FileBrowser::GoTo(const fs::path& path) { Start({path}, Step::kGo); }

void FileBrowser::GoToTyped(std::string_view typed) { GoTo(PathFromTyped(typed, folder_, options_.places.home)); }

void FileBrowser::GoUp() {
  if (can_go_up()) GoTo(folder_.parent_path());
}

void FileBrowser::GoBack() {
  if (can_go_back()) Start({back_.back()}, Step::kBack);
}

void FileBrowser::Refresh() {
  std::vector<fs::path> candidates = {folder_};
  while (candidates.back().has_relative_path()) candidates.push_back(candidates.back().parent_path());
  Start(std::move(candidates), Step::kRefresh);
}

void FileBrowser::SetShowHidden(bool show) {
  const fs::path keep = SelectedName();
  show_hidden_ = show;
  FilterRows(keep);
}

void FileBrowser::SetShowAll(bool show) {
  const fs::path keep = SelectedName();
  show_all_ = show;
  FilterRows(keep);
}

void FileBrowser::Select(size_t row) {
  if (row < rows_.size()) selected_ = row;
}

void FileBrowser::Move(int rows) {
  if (rows_.empty()) return;
  const long long last = static_cast<long long>(rows_.size()) - 1;
  selected_ = static_cast<size_t>(std::clamp(static_cast<long long>(selected_.value_or(0)) + rows, 0LL, last));
}

void FileBrowser::Activate() {
  if (selected_) GoTo(folder_ / row(*selected_).name);
}

void FileBrowser::Confirm() {
  if (options_.kind == PickKind::kFile) {
    Activate();
  } else if (!folder_.empty()) {
    Start({folder_}, Step::kConfirm);
  }
}

const char* FileBrowser::notice() const {
  if (!partial_) return nullptr;
  return "Some files could not be displayed. The device may have been disconnected or the folder may no longer be "
         "accessible. Use Refresh to try again.";
}

const char* FileBrowser::message() const {
  if (reading_) return "Reading folder...";
  if (problem_) return problem_;
  if (folder_.empty() || !rows_.empty()) return nullptr;
  for (const FolderEntry& entry : entries_) {
    if (!entry.hidden || show_hidden_) {
      return options_.kind == PickKind::kFolder ? "There are no folders here." : "There are no Xbox 360 packages here.";
    }
  }
  return "Folder is empty";
}

}  // namespace ssf2t
