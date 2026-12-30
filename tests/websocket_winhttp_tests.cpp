// What the Windows WebSocket asks of WinHTTP, and when: this WinHTTP is a stand-in that holds any call open for as long as a
// test wants and reports every use the real one forbids. No network, no window.
// Run: ssf2t_websocket_winhttp_tests [--defect=<name>]

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winhttp.h>

#include "defect_proof.h"
#include "native_checks.h"

namespace {

enum class Kind { kSession, kConnection, kRequest, kSocket };
enum class Call { kSend, kReceive, kShutdown };

constexpr auto kStepLimit = std::chrono::seconds(20);
constexpr auto kPrompt = std::chrono::seconds(5);

struct Message {
  WINHTTP_WEB_SOCKET_BUFFER_TYPE type;
  std::string text;
};

// The stand-in. A handle is never given twice, so a call on one that was closed is always seen.
struct FakeWinHttp {
  std::mutex mutex;
  std::condition_variable changed;
  uintptr_t next_handle = 0x1000;
  std::map<uintptr_t, Kind> open;
  std::map<uintptr_t, uintptr_t> owner;  // the handle each one belongs to, also once that is closed
  std::set<Call> before, inside;  // calls that stop before WinHTTP looks at their handle, or once they are in progress
  std::set<Call> waiting, running;
  std::vector<Message> sent;
  std::deque<Message> incoming;
  std::string broken;  // the step of a connection that fails
  bool send_fails = false, automatic_proxy = true;
  DWORD status = 101;
  int goodbyes = 0, sends = 0;
  int overlaps = 0, closed_twice = 0, orphans = 0;  // what WinHTTP forbids

  bool Holds(uintptr_t handle, uintptr_t under) const {
    for (auto at = owner.find(under); at != owner.end() && at->second; at = owner.find(at->second)) {
      if (at->second == handle) return true;
    }
    return false;
  }
  bool Open(HINTERNET handle, Kind kind) const {
    const auto found = open.find(reinterpret_cast<uintptr_t>(handle));
    return found != open.end() && found->second == kind;
  }
  HINTERNET Give(Kind kind, const char* step, HINTERNET from = nullptr) {
    const std::lock_guard<std::mutex> lock(mutex);
    if (broken == step) {
      SetLastError(ERROR_WINHTTP_CANNOT_CONNECT);
      return nullptr;
    }
    next_handle += 16;
    open[next_handle] = kind;
    const uintptr_t parent = reinterpret_cast<uintptr_t>(from);
    // A request is closed once its socket exists, which then belongs to the request's connection.
    owner[next_handle] = kind == Kind::kSocket ? owner[parent] : parent;
    return reinterpret_cast<HINTERNET>(next_handle);
  }
  BOOL Works(const char* step) {
    const std::lock_guard<std::mutex> lock(mutex);
    if (broken != step) return TRUE;
    SetLastError(ERROR_WINHTTP_CANNOT_CONNECT);
    return FALSE;
  }

  // One call on the socket. `done` tells when it may end by itself; closing the handle ends it at any time.
  DWORD Use(HINTERNET handle, Call call, const std::function<bool()>& done, const std::function<DWORD()>& result) {
    std::unique_lock<std::mutex> lock(mutex);
    waiting.insert(call);
    changed.notify_all();
    changed.wait(lock, [&] { return !before.count(call); });
    waiting.erase(call);
    if (!Open(handle, Kind::kSocket)) return ERROR_INVALID_HANDLE;
    const bool overlaps_send = call == Call::kShutdown && running.count(Call::kSend);
    if (running.count(call) || overlaps_send) {
      ++overlaps;
      changed.notify_all();
      return ERROR_INVALID_OPERATION;
    }
    running.insert(call);
    goodbyes += call == Call::kShutdown;
    changed.notify_all();
    changed.wait(lock, [&] { return !Open(handle, Kind::kSocket) || (!inside.count(call) && done()); });
    running.erase(call);
    changed.notify_all();
    return Open(handle, Kind::kSocket) ? result() : ERROR_WINHTTP_OPERATION_CANCELLED;
  }
};
std::unique_ptr<FakeWinHttp> g_http;

bool Until(const std::function<bool(const FakeWinHttp&)>& done, std::chrono::seconds limit = kStepLimit) {
  std::unique_lock<std::mutex> lock(g_http->mutex);
  return g_http->changed.wait_for(lock, limit, [&] { return done(*g_http); });
}
void Change(const std::function<void(FakeWinHttp&)>& change) {
  const std::lock_guard<std::mutex> lock(g_http->mutex);
  change(*g_http);
  g_http->changed.notify_all();
}
void Hold(Call call) { Change([call](FakeWinHttp& http) { http.inside.insert(call); }); }
void HoldBefore(Call call) { Change([call](FakeWinHttp& http) { http.before.insert(call); }); }
void Release(Call call) { Change([call](FakeWinHttp& http) { http.inside.erase(call), http.before.erase(call); }); }
bool Runs(Call call) {
  return Until([call](const FakeWinHttp& http) { return http.running.count(call) != 0; });
}

HINTERNET FakeOpen(LPCWSTR, DWORD access, LPCWSTR, LPCWSTR, DWORD) {
  if (access == WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY && !g_http->automatic_proxy) return nullptr;
  return g_http->Give(Kind::kSession, "open");
}
HINTERNET FakeConnect(HINTERNET session, LPCWSTR, INTERNET_PORT, DWORD) {
  return g_http->Give(Kind::kConnection, "connect", session);
}
HINTERNET FakeOpenRequest(HINTERNET connection, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR*, DWORD) {
  return g_http->Give(Kind::kRequest, "request", connection);
}
BOOL FakeSetTimeouts(HINTERNET, int, int, int, int) { return TRUE; }
BOOL FakeSetOption(HINTERNET, DWORD option, LPVOID, DWORD) {
  return option == WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET ? g_http->Works("upgrade") : TRUE;
}
BOOL FakeSendRequest(HINTERNET, LPCWSTR, DWORD, LPVOID, DWORD, DWORD, DWORD_PTR) { return g_http->Works("send"); }
BOOL FakeReceiveResponse(HINTERNET, LPVOID) { return g_http->Works("answer"); }
BOOL FakeQueryHeaders(HINTERNET, DWORD, LPCWSTR, LPVOID out, LPDWORD, LPDWORD) {
  *static_cast<DWORD*>(out) = g_http->status;
  return g_http->Works("headers");
}
HINTERNET FakeCompleteUpgrade(HINTERNET request, DWORD_PTR) { return g_http->Give(Kind::kSocket, "socket", request); }
BOOL FakeReadData(HINTERNET, LPVOID, DWORD, LPDWORD read) {
  *read = 0;
  return TRUE;
}

BOOL FakeCloseHandle(HINTERNET handle) {
  Change([handle](FakeWinHttp& http) {
    const auto found = http.open.find(reinterpret_cast<uintptr_t>(handle));
    if (found == http.open.end()) {
      ++http.closed_twice;
      return;
    }
    const Kind kind = found->second;
    http.open.erase(found);
    const uintptr_t closed = reinterpret_cast<uintptr_t>(handle);
    const auto child = [&](const auto& entry) { return http.Holds(closed, entry.first); };
    http.orphans += kind < Kind::kRequest && std::any_of(http.open.begin(), http.open.end(), child);
  });
  return TRUE;
}

DWORD FakeSend(HINTERNET handle, WINHTTP_WEB_SOCKET_BUFFER_TYPE type, PVOID data, DWORD size) {
  return g_http->Use(handle, Call::kSend, [] { return true; }, [&]() -> DWORD {
    ++g_http->sends;
    if (g_http->send_fails) return ERROR_WINHTTP_TIMEOUT;
    g_http->sent.push_back({type, std::string(static_cast<const char*>(data), size)});
    return NO_ERROR;
  });
}
DWORD FakeReceive(HINTERNET handle, PVOID out, DWORD size, DWORD* read, WINHTTP_WEB_SOCKET_BUFFER_TYPE* type) {
  return g_http->Use(handle, Call::kReceive, [] { return !g_http->incoming.empty(); }, [&]() -> DWORD {
    const Message message = std::move(g_http->incoming.front());
    g_http->incoming.pop_front();
    *read = DWORD(std::min<size_t>(size, message.text.size()));
    std::memcpy(out, message.text.data(), *read);
    *type = message.type;
    return NO_ERROR;
  });
}
DWORD FakeShutdown(HINTERNET handle, USHORT, PVOID, DWORD) {
  return g_http->Use(handle, Call::kShutdown, [] { return true; }, []() -> DWORD { return NO_ERROR; });
}

}  // namespace

#define WinHttpOpen FakeOpen
#define WinHttpConnect FakeConnect
#define WinHttpOpenRequest FakeOpenRequest
#define WinHttpSetTimeouts FakeSetTimeouts
#define WinHttpSetOption FakeSetOption
#define WinHttpSendRequest FakeSendRequest
#define WinHttpReceiveResponse FakeReceiveResponse
#define WinHttpQueryHeaders FakeQueryHeaders
#define WinHttpReadData FakeReadData
#define WinHttpWebSocketCompleteUpgrade FakeCompleteUpgrade
#define WinHttpWebSocketSend FakeSend
#define WinHttpWebSocketReceive FakeReceive
#define WinHttpWebSocketClose FakeShutdown  // the goodbye
#define WinHttpCloseHandle FakeCloseHandle
#include "online/websocket_win.cpp"

namespace {

using ssf2t::online::WebSocket;
using ssf2t::test::Expect;

constexpr char kUrl[] = "wss://example.test/";
constexpr char kConnected[] = "a connection opens";
constexpr char kFreed[] = "every handle closes once, the stream before what it belongs to";
constexpr char kForbidden[] = "nothing is asked that WinHTTP forbids";
constexpr char kReadsOn[] = "a message is read beside a send in progress";
constexpr char kSendsOn[] = "a message is sent beside a read in progress";
constexpr char kOneSend[] = "a second send waits for the one in progress";
constexpr char kCloseEndsAll[] = "a close ends the send and the read in progress";
constexpr char kCloseIsPrompt[] = "a close does not wait for a service that reads nothing";
constexpr char kLeaves[] = "a close says goodbye once, however many threads close";
constexpr char kBroken[] = "a send that failed ends the stream, and nothing is sent after it";
constexpr char kLate[] = "a call that meets a closed stream does nothing";
constexpr char kNewStream[] = "a new connection owes nothing to a stuck one";
constexpr char kMessages[] = "messages keep their kind and their parts";
constexpr char kFailures[] = "a connection that fails says why and keeps nothing";

std::unique_ptr<WebSocket> Connect() {
  std::string error;
  std::unique_ptr<WebSocket> socket = WebSocket::connect(kUrl, 1000, &error);
  Expect(socket != nullptr, kConnected, error);
  return socket;
}

// A fresh WinHTTP, and what must hold once everything of it is gone.
void In(const char* where, const std::function<void()>& test) {
  std::printf("%s\n", where);
  g_http = std::make_unique<FakeWinHttp>();
  test();
  const std::lock_guard<std::mutex> lock(g_http->mutex);
  Expect(g_http->open.empty() && g_http->closed_twice == 0 && g_http->orphans == 0, kFreed,
         std::string(where) + ": " + std::to_string(g_http->open.size()) + " left, " + std::to_string(g_http->closed_twice) +
             " closed twice, " + std::to_string(g_http->orphans) + " too early");
  Expect(g_http->overlaps == 0, kForbidden, where);
}

struct Receiver {
  explicit Receiver(WebSocket& socket) : thread([this, &socket] {
    std::string text;
    bool binary = false;
    while (socket.receive(text, binary)) Change([&](FakeWinHttp&) { heard.push_back(text); });
    Change([&](FakeWinHttp&) { ended = true; });
  }) {}
  ~Receiver() { thread.join(); }
  bool Hears(const std::string& text) {
    return Until([&](const FakeWinHttp&) { return !heard.empty() && heard.back() == text; });
  }
  bool Ends() {
    return Until([this](const FakeWinHttp&) { return ended; }, kPrompt);
  }

  std::vector<std::string> heard;
  bool ended = false;
  std::thread thread;
};

// Work of another thread, whose end can be waited for.
struct Task {
  explicit Task(const std::function<void()>& work) : thread([this, work] {
    work();
    Change([this](FakeWinHttp&) { done = true; });
  }) {}
  ~Task() { thread.join(); }
  bool Ends() {
    return Until([this](const FakeWinHttp&) { return done; }, kPrompt);
  }
  // True once it neither ended nor used the processor for a while: only a lock keeps it.
  bool Sleeps() {
    ULONG64 last = 0;
    int still = 0;
    const auto limit = std::chrono::steady_clock::now() + kStepLimit;
    while (still < 50 && std::chrono::steady_clock::now() < limit) {
      ULONG64 cycles = 0;
      QueryThreadCycleTime(thread.native_handle(), &cycles);
      still = cycles != 0 && cycles == last ? still + 1 : 0;
      last = cycles;
      if (Until([this](const FakeWinHttp& http) { return done || http.overlaps != 0; }, std::chrono::seconds(0))) return false;
      Sleep(1);
    }
    return still >= 50;
  }

  bool done = false;
  std::thread thread;
};

void TestBesideEachOther() {
  In("a read and a send at the same time", [] {
    const auto socket = Connect();
    if (!socket) return;
    Receiver reader(*socket);
    Expect(Runs(Call::kReceive) && socket->send_text("ping"), kSendsOn, "a send during a read");
    Hold(Call::kSend);
    bool sent = false;
    {
      Task sender([&] { sent = socket->send_text("long"); });
      Expect(Runs(Call::kSend), kSendsOn, "the send begins");
      Change([](FakeWinHttp& http) { http.incoming.push_back({WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE, "answer"}); });
      Expect(reader.Hears("answer"), kReadsOn, "a read during a send");
      Release(Call::kSend);
    }
    Expect(sent, kSendsOn, "the send ends");
    socket->close();
  });
}

void TestTwoSends() {
  In("two sends at the same time", [] {
    const auto socket = Connect();
    if (!socket) return;
    Hold(Call::kSend);
    bool one = false, two = false;
    {
      Task first([&] { one = socket->send_text("first"); });
      Expect(Runs(Call::kSend), kOneSend, "the first send begins");
      Task second([&] { two = socket->send_binary(reinterpret_cast<const uint8_t*>("second"), 6); });
      Expect(second.Sleeps(), kOneSend, "the second send waits");
      Release(Call::kSend);
    }
    const bool in_order = g_http->sent.size() == 2 && g_http->sent[0].text == "first" && g_http->sent[1].text == "second";
    Expect(one && two && in_order, kOneSend, "both arrive in order");
  });
}

void TestCloseDuring() {
  In("a close during a send and a read", [] {
    const auto socket = Connect();
    if (!socket) return;
    Hold(Call::kSend);
    Receiver reader(*socket);
    bool sent = true;
    Task sender([&] { sent = socket->send_text("stuck"); });
    Expect(Runs(Call::kSend) && Runs(Call::kReceive), kCloseEndsAll, "both are in progress");
    Task closer([&] { socket->close(); });
    const bool prompt = closer.Ends();
    Expect(prompt, kCloseIsPrompt, "during a send");
    if (!prompt) Release(Call::kSend);
    Expect(sender.Ends() && reader.Ends() && !sent, kCloseEndsAll, "both ended");
    Expect(g_http->goodbyes == 0, kForbidden, "a goodbye during a send");
  });
}

void TestStuckGoodbye() {
  In("a goodbye nobody reads", [] {
    const auto socket = Connect();
    if (!socket) return;
    Hold(Call::kShutdown);
    Receiver reader(*socket);
    Expect(Runs(Call::kReceive), kCloseIsPrompt, "the read is in progress");
    Task closer([&] { socket->close(); });
    const bool prompt = closer.Ends();
    Expect(prompt, kCloseIsPrompt, "during the goodbye");
    if (!prompt) Release(Call::kShutdown);
    Expect(reader.Ends(), kCloseEndsAll, "the read ended");
  });
}

void TestManyCloses() {
  In("three threads close", [] {
    const auto socket = Connect();
    if (!socket) return;
    Hold(Call::kShutdown);
    {
      Task first([&] { socket->close(); });
      Expect(Until([](const FakeWinHttp& http) { return http.goodbyes != 0; }), kLeaves, "the goodbye begins");
      Task second([&] { socket->close(); });
      Task third([&] { socket->close(); });
      Expect(second.Ends() && third.Ends(), kCloseIsPrompt, "beside another close");
      Release(Call::kShutdown);
    }
    Expect(g_http->goodbyes == 1, kLeaves, std::to_string(g_http->goodbyes));
  });
  In("a stream destroyed without a close", [] {
    Connect().reset();
    Expect(g_http->goodbyes == 1, kLeaves, "destroyed");
  });
}

void TestFailedSend() {
  In("a send that times out half-way", [] {
    const auto socket = Connect();
    if (!socket) return;
    Receiver reader(*socket);
    Expect(Runs(Call::kReceive), kBroken, "the read is in progress");
    Change([](FakeWinHttp& http) { http.send_fails = true; });
    Expect(!socket->send_text("half"), kBroken, "it is reported");
    Change([](FakeWinHttp& http) { http.send_fails = false; });
    const bool ended = reader.Ends();
    const bool refused = !socket->send_text("next") && g_http->sent.empty() && g_http->sends == 1;
    Expect(ended && refused, kBroken, "what comes after it");
    socket->close();
    Expect(g_http->goodbyes == 0, kBroken, "no goodbye on a broken stream");
  });
}

// The close wins the moment between the look at the handle and the call that uses it.
void TestLateCalls() {
  for (const Call call : {Call::kSend, Call::kReceive}) {
    In(call == Call::kSend ? "a send that comes too late" : "a read that comes too late", [call] {
      const auto socket = Connect();
      if (!socket) return;
      HoldBefore(call);
      bool answer = true;
      Task late([&] {
        std::string text;
        bool binary = false;
        answer = call == Call::kSend ? socket->send_text("late") : socket->receive(text, binary);
      });
      Expect(Until([call](const FakeWinHttp& http) { return http.waiting.count(call) != 0; }), kLate, "it has the handle");
      Task closer([&] { socket->close(); });
      Expect(closer.Ends(), kCloseIsPrompt, "before a call that comes too late");
      Release(call);
      Expect(late.Ends() && !answer && g_http->sent.empty(), kLate, "after the close");
      Expect(!socket->send_text("later") && g_http->sends == 0, kLate, "after everything");
    });
  }
}

void TestReconnection() {
  In("a new connection beside a stuck one", [] {
    const auto old = Connect();
    if (!old) return;
    Hold(Call::kSend);
    bool sent = true;
    Task sender([&] { sent = old->send_text("stuck"); });
    Expect(Runs(Call::kSend), kNewStream, "the old one is stuck");
    Task closer([&] { old->close(); });
    Expect(closer.Ends() && sender.Ends() && !sent, kNewStream, "the old one ends");
    Release(Call::kSend);
    const auto fresh = Connect();
    Expect(fresh && fresh->send_text("hello") && g_http->sent.size() == 1, kNewStream, "the new one sends");
  });
}

void TestMessages() {
  In("text, binary and messages in parts", [] {
    const auto socket = Connect();
    if (!socket) return;
    const uint8_t frame[] = {'S', 'R', 0, 255};
    Expect(socket->send_text("{}") && socket->send_binary(frame, sizeof frame) && g_http->sent.size() == 2 &&
               g_http->sent[0].type == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE &&
               g_http->sent[1].type == WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE &&
               g_http->sent[1].text == std::string("SR\0\xFF", 4),
           kMessages, "sent");
    Change([](FakeWinHttp& http) {
      http.incoming = {{WINHTTP_WEB_SOCKET_BINARY_FRAGMENT_BUFFER_TYPE, "SR"}, {WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE, "12"},
                       {WINHTTP_WEB_SOCKET_UTF8_FRAGMENT_BUFFER_TYPE, "po"},   {WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE, "ng"},
                       {WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE, ""}};
    });
    std::string text;
    bool binary = false;
    Expect(socket->receive(text, binary) && binary && text == "SR12", kMessages, "a relay frame in two parts");
    Expect(socket->receive(text, binary) && !binary && text == "pong", kMessages, "a text in two parts");
    Expect(!socket->receive(text, binary), kMessages, "the service leaves");
  });
}

void TestFailures() {
  for (const char* step : {"open", "connect", "request", "upgrade", "send", "answer", "headers", "socket"}) {
    In((std::string("no connection: ") + step).c_str(), [step] {
      g_http->broken = step;
      std::string error;
      Expect(!WebSocket::connect(kUrl, 1000, &error) && !error.empty(), kFailures, step);
    });
  }
  In("a service with too many connections", [] {
    g_http->status = 429;
    std::string error;
    Expect(!WebSocket::connect(kUrl, 1000, &error) && error.find("too many") != std::string::npos, kFailures, error);
  });
  In("a Windows without automatic proxies", [] {
    g_http->automatic_proxy = false;
    const auto socket = Connect();
  });
  In("one request without a stream", [] {
    ssf2t::online::HttpResult result;
    std::string error;
    g_http->status = 200;
    Expect(ssf2t::online::http_get(kUrl, "/health", 1000, result, &error) && result.status == 200, kFailures, "it answers");
    g_http->broken = "answer";
    Expect(!ssf2t::online::http_get(kUrl, "/health", 1000, result, &error) && !error.empty(), kFailures, "it does not");
  });
}

void Walk() {
  TestBesideEachOther();
  TestTwoSends();
  TestCloseDuring();
  TestStuckGoodbye();
  TestManyCloses();
  TestFailedSend();
  TestLateCalls();
  TestReconnection();
  TestMessages();
  TestFailures();
}

#if defined(SSF2T_HAS_DEFECTS)
const ssf2t::test::DefectProof kDefects[] = {
    {"failed_send_goes_on", {kBroken}},
    {"stuck_goodbye_holds_close", {kCloseIsPrompt}},
    {"goodbye_during_send", {kForbidden}},
    {"sends_overlap", {kOneSend, kForbidden}},
    {"session_left_open", {kFreed}},
};
#endif

}  // namespace

int main(int argc, char** argv) {
  ssf2t::test::NoCrashDialogs();
  ssf2t::test::FailIfStuck(std::chrono::seconds(240));
  const std::string_view argument = argc > 1 ? argv[1] : "";
  if (argument.starts_with("--defect=")) {
#if defined(SSF2T_HAS_DEFECTS)
    for (const ssf2t::test::DefectProof& proof : kDefects) {
      if (proof.name == argument.substr(9)) return ssf2t::test::ProveDefect(proof, Walk, ssf2t::test::g_failed);
    }
#endif
    std::printf("this build does not hold that defect\n");
    return 2;
  }
  Walk();
  std::printf("%d checks, %d failures\n", ssf2t::test::g_checks, ssf2t::test::g_failures);
  return ssf2t::test::g_failures ? 1 : 0;
}
