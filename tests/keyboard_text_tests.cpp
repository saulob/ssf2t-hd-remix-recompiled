// The on-screen keyboard without a window: it answers later, with the default text the game gave at the call. The function
// (XamShowKeyboardUI of the runtime) is copied into the test as the patches leave it. No game of the port calls it today.

#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <rex/assert.h>
#include <rex/kernel/types/status.h>
#include <rex/memory/endian.h>
#include <rex/memory/mapped_ptr.h>
#include <rex/string/text.h>
#include <rex/types.h>

#include "sdk_component.h"

using ssf2t::test::Check;

namespace {

constexpr char kPending[] = "the call returns at once and answers later";
constexpr char kText[] = "the answer is the text the game gave at the call";
constexpr char kBounds[] = "the answer ends inside the game's buffer";
constexpr char kNothing[] = "no default text gives an empty answer";
constexpr char kNoBuffer[] = "a call without a buffer is refused";
constexpr char kPrompt[] = "a cancelled prompt leaves the buffer alone, and an accepted one fills it";

}  // namespace

#undef REXXAM_DEBUG
#define REXXAM_DEBUG(...) (void)0
#undef REX_ASSERT
#define REX_ASSERT(...) (void)0

namespace rex::xam {

namespace ui {
struct PromptResult {
  bool canceled = false;
  u32 button = 0;
  std::string text;
};
struct PromptConfig {
  std::string title, body;
  std::vector<std::string> buttons;
  bool text_input = false;
  std::string default_text;
  u32 max_length = 0;
};
}  // namespace ui

using Close = std::function<kernel::X_RESULT(const ui::PromptResult&, u32&, u32&)>;

std::deque<std::function<kernel::X_RESULT()>> g_later;
Close g_close;
ui::PromptConfig g_prompt;
bool g_window = false;
bool g_headless = true;

struct {
  struct {
    static const void* TranslateVirtual(u32) { return u"\0"; }
  } membase;
} g_title;
auto& CurrentTitle() { return g_title; }

struct Setting {
  bool Get() const { return g_headless; }
};
struct {
  Setting setting;
  const Setting* headless = &setting;
} g_settings;
auto& GetXAMSettings() { return g_settings; }
bool HasWindow() { return g_window; }

kernel::X_RESULT XAMDispatchHeadless(const std::function<kernel::X_RESULT()>& run, u32 overlapped) {
  if (!overlapped) return run();
  g_later.push_back(run);
  return kernel::X_ERROR_IO_PENDING;
}
kernel::X_RESULT XAMDispatchPrompt(ui::PromptConfig config, Close close, u32) {
  g_prompt = std::move(config);
  g_close = std::move(close);
  return kernel::X_ERROR_IO_PENDING;
}

#include "show_keyboard.inc"

}  // namespace rex::xam

namespace {

using rex::kernel::X_ERROR_IO_PENDING;
using rex::kernel::X_ERROR_SUCCESS;

constexpr size_t kGuard = 8;
constexpr char16_t kGuardUnit = 0xCDCD;

// A request of the game: its text, and a buffer with guard units behind it.
struct Request {
  Request(std::u16string_view text, bool has_text, size_t length)
      : given(text), has_text(has_text), length(length), text_buffer(text.begin(), text.end()), answer(length + kGuard, kGuardUnit) {
    for (char16_t& unit : text_buffer) unit = char16_t(__builtin_bswap16(unit));
    expected.assign(text_buffer.begin(), text_buffer.end());
    text_buffer.push_back(0);
    if (expected.size() >= length) expected.resize(length ? length - 1 : 0);
  }
  rex::u32 Show(rex::u32 overlapped) {
    return rex::xam::XamShowKeyboardUI_entry(0, 0, has_text ? MappedWString(text_buffer.data(), 0x1000) : MappedWString(), {}, {},
                                             MappedWString(answer.data(), 0x2000), rex::u32(length),
                                             MappedVoid(&answer, overlapped));
  }
  void Overwrite() { std::fill(text_buffer.begin(), text_buffer.end() - 1, char16_t(0x5800)); }
  std::u16string Answer() const { return length ? std::u16string(answer.data(), std::u16string_view(answer.data(), length).find(u'\0')) : u""; }
  void CheckAnswer() const {
    if (has_text) Check(Answer() == expected, kText);
    else Check(std::u16string(answer.data(), length) == std::u16string(length, u'\0'), kNothing);
    bool intact = true;
    for (size_t i = length; i < answer.size(); ++i) intact = intact && answer[i] == kGuardUnit;
    Check(intact, kBounds);
  }

  std::u16string given, expected;
  bool has_text;
  size_t length;
  std::vector<char16_t> text_buffer, answer;
};

void AnswerAll() {
  while (!rex::xam::g_later.empty()) {
    Check(rex::xam::g_later.front()() == X_ERROR_SUCCESS, kPending);
    rex::xam::g_later.pop_front();
  }
}

void TestHeadless() {
  const std::u16string texts[] = {u"", u"RYU", u"Jo\u00E3o \u00C7\u00E3o", u"\u5C0F\u6797 \U0001F3AE", std::u16string(300, u'A')};
  for (const size_t length : {1u, 2u, 16u, 256u}) {
    for (const std::u16string& text : texts) {
      Request request(text, true, length);
      Check(request.Show(1) == X_ERROR_IO_PENDING, kPending);
      request.Overwrite();
      AnswerAll();
      request.CheckAnswer();
    }
    Request nothing(u"", false, length);
    nothing.Show(1);
    AnswerAll();
    nothing.CheckAnswer();
  }
  // Several requests before the first answer, again and again from the same buffer.
  std::vector<std::unique_ptr<Request>> requests;
  for (int i = 0; i < 8; ++i) requests.push_back(std::make_unique<Request>(texts[size_t(i) % 4], true, 32));
  for (int turn = 0; turn < 3; ++turn) {
    for (auto& request : requests) request->Show(1);
    if (turn == 2) for (auto& request : requests) request->Overwrite();
    AnswerAll();
    for (auto& request : requests) request->CheckAnswer();
  }
  // A text the game frees right after the call.
  Request freed(u"KEN", true, 16);
  freed.Show(1);
  freed.Overwrite();
  AnswerAll();
  freed.CheckAnswer();
  Check(rex::xam::XamShowKeyboardUI_entry(0, 0, {}, {}, {}, {}, 16, {}) == rex::kernel::X_ERROR_INVALID_PARAMETER, kNoBuffer);
}

void TestPrompt() {
  rex::xam::g_window = true;
  rex::xam::g_headless = false;
  Request request(u"RYU", true, 16);
  Check(request.Show(1) == X_ERROR_IO_PENDING && rex::xam::g_prompt.max_length == 16 && rex::xam::g_prompt.text_input, kPrompt);
  rex::u32 error = 0, length = 1;
  rex::xam::g_close({.canceled = true, .text = {}}, error, length);
  Check(error == rex::kernel::X_ERROR_CANCELLED && request.answer[0] == kGuardUnit, kPrompt);
  rex::xam::g_close({.text = "Jo\xC3\xA3o"}, error, length);
  Check(error == X_ERROR_SUCCESS && request.Answer().size() == 4 && __builtin_bswap16(request.Answer()[2]) == 0x00E3, kPrompt);
  Check(request.answer[16] == kGuardUnit, kBounds);
}

}  // namespace

int main() {
  ssf2t::test::Watchdog watchdog(std::chrono::seconds(60));
  TestHeadless();
  TestPrompt();
  return ssf2t::test::Finish("keyboard_text", {}, {{"text_read_late", {kText}}, {"no_text_ignored", {kNothing}}});
}
