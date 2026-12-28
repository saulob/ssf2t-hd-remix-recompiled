// What XamContentCreate of the runtime mounts when the game's call is carried out later: the root name of the call,
// whatever the game's buffer holds by then. The functions are copied into the test as the patches leave them, over a
// content manager in memory. ssf2t_save_content_tests runs the same through the game and the real runtime.

#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <rex/kernel/thread_registry.h>
#include <rex/kernel/types/content.h>
#include <rex/kernel/types/io.h>
#include <rex/kernel/types/status.h>
#include <rex/memory/mapped_ptr.h>
#include <rex/result.h>
#include <rex/utility.h>
#include <rex/types.h>

#include "sdk_component.h"

using ssf2t::test::Check;

namespace {

constexpr char kPending[] = "an overlapped call returns at once and answers later";
constexpr char kRoot[] = "the content is mounted under the root name of the call";
constexpr char kKept[] = "existing content that cannot be deleted is opened, not lost";
constexpr char kResults[] = "missing, existing and refused content answer as the console does";
constexpr char kNoRest[] = "content whose header cannot be written leaves nothing behind";

}  // namespace

#undef REXXAM_DEBUG
#define REXXAM_DEBUG(...) (void)0
#undef REXXAM_WARN
#define REXXAM_WARN(...) (void)0
#undef REX_ASSERT_ALWAYS
#define REX_ASSERT_ALWAYS(...) (void)0
#undef REX_UNHANDLED_CASE
#define REX_UNHANDLED_CASE(...) (void)0

namespace rex::xam {

using kernel::XCONTENT_AGGREGATE_DATA;

class IContentManager {
 public:
  bool HasContent(u64, const XCONTENT_AGGREGATE_DATA& data) { return stored.contains(data.GetFileName()); }
  Result<void> DeleteContent(u64, const XCONTENT_AGGREGATE_DATA& data) {
    if (undeletable) return Refused();
    stored.erase(data.GetFileName());
    return Ok();
  }
  Result<void> CloseContent(std::string_view root) {
    if (!mounted.erase(std::string(root))) return Refused();
    return Ok();
  }
  Result<void> CreateContent(std::string_view root, u64 xuid, const XCONTENT_AGGREGATE_DATA& data) {
    if (HasContent(xuid, data) || mounted.contains(std::string(root))) {
      return Err(kernel::XResultError(kernel::X_ERROR_ALREADY_EXISTS));
    }
    stored[data.GetFileName()] = "new";
    mounted[std::string(root)] = data.GetFileName();
    return Ok();
  }
  Result<u32> OpenContent(std::string_view root, u64, const XCONTENT_AGGREGATE_DATA& data) {
    mounted[std::string(root)] = data.GetFileName();
    return u32(1);
  }
  Result<void> WriteContentHeaderFile(u64, const XCONTENT_AGGREGATE_DATA&) {
    if (header_refused) return Refused();
    return Ok();
  }

  std::map<std::string, std::string> stored, mounted;
  bool undeletable = false, header_refused = false;

 private:
  static rex::Error MakeError() { return kernel::XResultError(kernel::X_ERROR_ACCESS_DENIED); }
  static decltype(Err(std::declval<rex::Error>())) Refused() { return Err(MakeError()); }
};

struct Profile {
  static u64 GetXUID() { return 0xB13EBABEBABEBABE; }
};
struct FakeXam {
  IContentManager content;
  Profile profile;
  IContentManager& GetContentManager() { return content; }
  Profile& GetUserProfile() { return profile; }
};
FakeXam g_xam;
FakeXam& CurrentXAM() { return g_xam; }

struct Dispatcher {
  std::deque<rex::MoveOnlyFunction<kernel::CompletionOptions()>> later;
  void CompleteDeferred(u32, rex::MoveOnlyFunction<kernel::CompletionOptions()> work) { later.push_back(std::move(work)); }
};
struct {
  Dispatcher overlapped_dispatcher;
} g_title;
auto& CurrentTitle() { return g_title; }

#include "create_content.inc"

}  // namespace rex::xam

namespace {

using namespace rex::kernel;
using rex::xam::g_title;
using rex::xam::g_xam;

enum Flags : rex::u32 { kFlagNew = 1, kFlagReplace, kFlagOpen, kFlagOpenOrCreate, kFlagTruncate };

// The game's memory for one call: the root name lives in a buffer it uses again.
struct Call {
  char root[32] = {};
  XCONTENT_DATA data{};
  rex::be_u32 disposition{0}, license{0};
  XOVERLAPPED overlapped{};

  rex::u32 Create(const char* root_name, const char* file, rex::u32 flags, bool later) {
    std::snprintf(root, sizeof root, "%s", root_name);
    data.device_id = 1;
    data.content_type = XContentType::kSavedGame;
    data.SetFileName(file);
    return rex::xam::CreateAndMountContent(MappedString(root, 0x1000), MappedVoid(&data, 0x2000), sizeof(XCONTENT_DATA), flags,
                                           MappedU32(&disposition, 0x3000), MappedU32(&license, 0x3004),
                                           later ? MappedVoid(&overlapped, 0x4000) : MappedVoid());
  }
};

rex::u32 Answer() {
  if (g_title.overlapped_dispatcher.later.empty()) return ~0u;
  const CompletionOptions done = g_title.overlapped_dispatcher.later.front()();
  g_title.overlapped_dispatcher.later.pop_front();
  return done.result;
}

void Reset() { g_xam.content = {}; }

void TestRoot() {
  Reset();
  for (const rex::u32 flags : {kFlagNew, kFlagReplace, kFlagOpenOrCreate}) {
    Reset();
    Call call;
    Check(call.Create("save", "SAVE", flags, true) == X_ERROR_IO_PENDING, kPending);
    std::memcpy(call.root, "gone", 4);
    Check(Answer() == X_ERROR_SUCCESS, kResults);
    Check(g_xam.content.mounted == std::map<std::string, std::string>{{"save", "SAVE"}}, kRoot);
  }
  // One buffer for several calls before the first is carried out, as a loop over the saves does.
  Reset();
  Call call;
  for (const char* name : {"one", "two", "three"}) call.Create(name, name, kFlagReplace, true);
  for (int i = 0; i < 3; ++i) Answer();
  const std::map<std::string, std::string> wanted{{"one", "one"}, {"two", "two"}, {"three", "three"}};
  Check(g_xam.content.mounted == wanted, kRoot);
}

void TestResults() {
  Reset();
  Call call;
  Check(call.Create("save", "SAVE", kFlagOpen, false) == X_ERROR_PATH_NOT_FOUND, kResults);
  Check(call.Create("save", "SAVE", kFlagTruncate, false) == X_ERROR_PATH_NOT_FOUND, kResults);
  Check(call.Create("save", "SAVE", kFlagNew, false) == X_ERROR_SUCCESS && call.disposition == 1u, kResults);
  Check(call.Create("other", "SAVE", kFlagNew, false) == X_ERROR_ALREADY_EXISTS, kResults);
  Check(call.Create("save", "SAVE", kFlagReplace, false) == X_ERROR_SUCCESS && call.disposition == 1u, kResults);
  Check(call.Create("read", "SAVE", kFlagOpen, false) == X_ERROR_SUCCESS && call.disposition == 2u && call.license == 1u, kResults);

  Reset();
  g_xam.content.stored["SAVE"] = "old";
  g_xam.content.undeletable = true;
  Check(call.Create("save", "SAVE", kFlagReplace, false) == X_ERROR_SUCCESS && call.disposition == 2u &&
            g_xam.content.stored["SAVE"] == "old" && g_xam.content.mounted.contains("save"), kKept);

  Reset();
  g_xam.content.header_refused = true;
  Check(call.Create("save", "SAVE", kFlagReplace, false) == X_ERROR_ACCESS_DENIED, kResults);
  Check(g_xam.content.stored.empty() && g_xam.content.mounted.empty(), kNoRest);
}

}  // namespace

int main() {
  ssf2t::test::Watchdog watchdog(std::chrono::seconds(60));
  TestRoot();
  TestResults();
  return ssf2t::test::Finish("content_root", {},
                             {{"root_read_late", {kRoot}}, {"undeletable_lost", {kKept}}, {"header_failure_leaves_content", {kNoRest}}});
}
