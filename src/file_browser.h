#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace ssf2t {

enum class PickKind { kFile, kFolder };

// Whether the installer can read this file. Called on a worker thread, for regular files only.
using CompatibleFile = std::function<bool(const std::filesystem::path&)>;

struct FolderEntry {
  std::filesystem::path name;  // exactly as the file system has it
  std::string label;           // the same name, safe to draw
  bool folder = false;
  bool hidden = false;
  bool compatible = false;
  uint64_t size = 0;
};

struct Place {
  std::string label;
  std::filesystem::path path;
  bool translated = false;  // the label is English text with a translation, not a name
};

// Where the shortcuts are looked for. Tests point it at a folder of their own.
struct PlaceSources {
  std::filesystem::path root = "/";
  std::filesystem::path home;
  std::filesystem::path program;
};
PlaceSources SystemPlaces();

// The places that exist now, most useful first.
std::vector<Place> FindPlaces(const PlaceSources& sources);

enum class ReadState { kReady, kMissing, kDenied, kDisconnected, kFailed };

// Called once a folder is opened and after each entry read; an error it returns is handled as one of the system's.
using ReadFault = std::function<std::error_code(const std::filesystem::path& folder, size_t entries_read)>;

struct PathReading {
  ReadState state = ReadState::kFailed;
  std::filesystem::path path;
  bool folder = false;
  bool compatible = false;             // of a file
  std::vector<FolderEntry> entries;    // of a folder: folders first, then by name
  bool partial = false;                // some entries of a folder are missing
  std::error_code error;               // why the reading failed or is partial
  ReadState skipped = ReadState::kReady;  // why an earlier candidate was passed over
};
PathReading ReadPath(const std::filesystem::path& path, const CompatibleFile& compatible, const std::atomic<bool>& stop,
                     const ReadFault& fault = {});

// What the player typed or pasted as a path: quotes, a file:// address, ~ and relative paths are understood.
std::filesystem::path PathFromTyped(std::string_view typed, const std::filesystem::path& folder,
                                    const std::filesystem::path& home);

std::string DisplayName(const std::filesystem::path& name);
std::string FormatFileSize(uint64_t bytes);

// The built-in picker without its window: where it is, what it lists and what is selected. File system calls run on
// worker threads that are left behind when they block, so a dead mount never stops the launcher.
class FileBrowser {
 public:
  struct Options {
    PickKind kind = PickKind::kFile;
    CompatibleFile compatible;
    PlaceSources places;
    std::filesystem::path start;  // empty: the first place that can be read
    ReadFault fault;
    std::function<void(const std::error_code&, bool partial)> on_error;
  };

  explicit FileBrowser(Options options);
  ~FileBrowser();
  FileBrowser(const FileBrowser&) = delete;
  FileBrowser& operator=(const FileBrowser&) = delete;

  void Poll();  // every frame

  void GoTo(const std::filesystem::path& path);
  void GoToTyped(std::string_view typed);
  void GoUp();
  void GoBack();
  void Refresh();
  bool can_go_up() const { return folder_.has_relative_path(); }
  bool can_go_back() const { return !back_.empty(); }

  void SetShowHidden(bool show);
  void SetShowAll(bool show);
  bool show_hidden() const { return show_hidden_; }
  bool show_all() const { return show_all_; }

  void Select(size_t row);
  void Move(int rows);  // stops at both ends
  void Activate();      // enters the selected folder or chooses the selected file
  void Confirm();       // the Open button: in a folder pick, chooses the folder shown

  const std::filesystem::path& folder() const { return folder_; }
  const std::vector<Place>& places() const { return places_; }
  size_t row_count() const { return rows_.size(); }
  const FolderEntry& row(size_t index) const { return entries_[rows_[index]]; }
  std::optional<size_t> selected() const { return selected_; }
  bool reading() const { return reading_ != nullptr; }
  const char* message() const;  // English text to translate, or null
  const char* notice() const;   // shown with the listing when it is incomplete

  // Set once: the player's choice, checked again just before.
  const std::optional<std::filesystem::path>& chosen() const { return chosen_; }

 private:
  enum class Step { kGo, kBack, kRefresh, kStart, kConfirm };
  struct Reading;
  struct PlacesReading;

  void Start(std::vector<std::filesystem::path> candidates, Step step);
  void Show(PathReading reading);
  void FilterRows(const std::filesystem::path& keep);
  std::filesystem::path SelectedName() const;

  Options options_;
  std::filesystem::path folder_;
  std::vector<std::filesystem::path> back_;
  std::vector<FolderEntry> entries_;
  std::vector<size_t> rows_;
  std::vector<Place> places_;
  std::optional<size_t> selected_;
  std::optional<std::filesystem::path> chosen_;
  const char* problem_ = nullptr;
  bool show_hidden_ = false;
  bool show_all_ = false;
  bool partial_ = false;
  std::shared_ptr<Reading> reading_;
  std::shared_ptr<PlacesReading> places_reading_;
};

}  // namespace ssf2t
