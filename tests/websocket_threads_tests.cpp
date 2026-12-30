// One WebSocket stream used by several threads, against a service this test plays over loopback: a reader that waits,
// sends, closes, a send that is stuck, a service that is lost or silent. On Linux the same walk also runs as wss://, on a
// stand-in for libssl that carries plain bytes and can hold one call open, which shows what the other threads do meanwhile.
// Run: ssf2t_websocket_threads_tests [--defect=<name>]

#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "loopback_peer.h"

#include "defect_proof.h"
#include "native_checks.h"
#include "online/websocket.h"
#include "online/websocket_frame.h"

#ifndef _WIN32
#include <cerrno>
#include <fstream>

#include <dlfcn.h>
#include <sys/syscall.h>
#endif

using namespace ssf2t::online;
using ssf2t::test::Expect;
using ssf2t::test::kStepLimitMs;
using ssf2t::test::LoopbackListener;
using ssf2t::test::LoopbackPeer;

namespace {

using Clock = std::chrono::steady_clock;

// Well below the 15 s after which a stuck send of the client gives up by itself.
constexpr int kPromptMs = 5000;
constexpr int kConnectMs = 15000;

volatile std::sig_atomic_t g_pipe_signals = 0;

class Event {
 public:
  void Set() {
    const std::lock_guard<std::mutex> lock(mutex_);
    set_ = true;
    wake_.notify_all();
  }
  void Clear() {
    const std::lock_guard<std::mutex> lock(mutex_);
    set_ = false;
  }
  bool Wait(int limit_ms = kStepLimitMs) {
    std::unique_lock<std::mutex> lock(mutex_);
    return wake_.wait_for(lock, std::chrono::milliseconds(limit_ms), [this] { return set_; });
  }

 private:
  std::mutex mutex_;
  std::condition_variable wake_;
  bool set_ = false;
};

// ---- The service ---------------------------------------------------------------------------------------------------

bool Upgrade(LoopbackPeer& peer) {
  std::string request;
  if (!peer.TakeThrough("\r\n\r\n", request)) return false;
  std::string lower = request;
  for (char& c : lower) c = char(std::tolower(static_cast<unsigned char>(c)));
  const std::string name = "sec-websocket-key: ";
  const size_t at = lower.find(name);
  if (at == std::string::npos) return false;
  const size_t start = at + name.size();
  const std::string key = request.substr(start, request.find('\r', start) - start);
  return peer.Send("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " +
                   ws::AcceptFor(key) + "\r\n\r\n");
}

bool SayText(LoopbackPeer& peer, const std::string& text) {
  return peer.Send(std::string{char(0x81), char(text.size())} + text);  // up to 125 bytes
}

// The next short frame of the client that is not a ping or a pong; its opcode, or -1.
int HearFrame(LoopbackPeer& peer, std::string& payload) {
  for (;;) {
    std::string head, mask;
    if (!peer.Take(2, head)) return -1;
    const int opcode = head[0] & 0x0f;
    const size_t size = size_t(head[1] & 0x7f);
    if (!(head[1] & 0x80) || size > 125 || !peer.Take(4, mask) || !peer.Take(size, payload)) return -1;
    for (size_t i = 0; i < size; ++i) payload[i] = char(payload[i] ^ mask[i & 3]);
    if (opcode != 9 && opcode != 10) return opcode;
  }
}

// The service reads while the client leaves, as a real one does: the reset that may end the connection would discard what it
// had not read. A failure names the frame: a close is 8, and -1 is a stream that ended without one.
void ExpectGoodbye(LoopbackPeer& peer, const char* what, const char* scheme, const std::function<void()>& leave) {
  int opcode = -1;
  bool ended = false;
  std::thread service([&] {
    std::string payload;
    opcode = HearFrame(peer, payload);
    ended = opcode == 8 && peer.Ended();
  });
  leave();
  service.join();
  Expect(ended, what, std::string(scheme) + ": frame " + std::to_string(opcode) + (ended ? "" : ", not ended"));
}

bool HearText(LoopbackPeer& peer, const std::string& text) {
  std::string payload;
  return HearFrame(peer, payload) == 1 && payload == text;
}

bool HearClose(LoopbackPeer& peer) {
  std::string payload;
  return HearFrame(peer, payload) == 8;
}

std::string UrlOf(const char* scheme, const LoopbackListener& listener) {
  return std::string(scheme) + "://127.0.0.1:" + std::to_string(listener.at().port) + "/";
}

struct Session {
  LoopbackPeer service;
  std::unique_ptr<WebSocket> client;
};

bool Open(LoopbackListener& listener, Session& session, const char* scheme) {
  bool upgraded = false;
  std::thread service([&] {
    session.service = listener.Accept();
    upgraded = session.service.connected() && Upgrade(session.service);
  });
  std::string error;
  session.client = WebSocket::connect(UrlOf(scheme, listener), kConnectMs, &error);
  service.join();
  Expect(upgraded && session.client, "the service is reached", std::string(scheme) + " " + error);
  return upgraded && session.client;
}

// The thread that receives, as the lobby link has one. Ends the stream before it goes away.
class Reader {
 public:
  explicit Reader(WebSocket& socket) : socket_(socket), thread_([this] { Run(); }) {}
  ~Reader() {
    socket_.close();
    thread_.join();
  }
  Reader(const Reader&) = delete;
  Reader& operator=(const Reader&) = delete;

  bool Hears(const std::string& text, int limit_ms = kStepLimitMs) {
    std::unique_lock<std::mutex> lock(mutex_);
    wake_.wait_for(lock, std::chrono::milliseconds(limit_ms), [this] { return ended_ || !heard_.empty(); });
    if (heard_.empty()) return false;
    const std::string first = std::move(heard_.front());
    heard_.pop_front();
    return first == text;
  }
  bool Ends() {
    std::unique_lock<std::mutex> lock(mutex_);
    return wake_.wait_for(lock, std::chrono::milliseconds(kStepLimitMs), [this] { return ended_; });
  }

 private:
  void Run() {
    std::string text;
    bool binary = false;
    while (socket_.receive(text, binary)) {
      const std::lock_guard<std::mutex> lock(mutex_);
      heard_.push_back(text);
      wake_.notify_all();
    }
    const std::lock_guard<std::mutex> lock(mutex_);
    ended_ = true;
    wake_.notify_all();
  }

  WebSocket& socket_;
  std::mutex mutex_;
  std::condition_variable wake_;
  std::deque<std::string> heard_;
  bool ended_ = false;
  std::thread thread_;
};

// ---- A stand-in for libssl -----------------------------------------------------------------------------------------

#ifndef _WIN32

enum class Call { kNone, kRead, kWrite };

std::atomic<Call> g_hold{Call::kNone};  // the next call of this kind stays inside until g_release
Event g_held, g_release;
std::atomic<int> g_inside{0};
std::atomic<int> g_overlaps{0};
std::atomic<int> g_entered{0};
std::atomic<int> g_empty_reads{0};
std::atomic<int> g_live_objects{0};
std::atomic<int> g_last_fd{-1};
std::atomic<bool> g_fail_write{false};
thread_local int t_error = 0;

constexpr int kErrorSsl = 1, kErrorWantRead = 2, kErrorWantWrite = 3, kErrorSyscall = 5, kErrorZeroReturn = 6;

struct FakeStream {
  int fd = -1;
};

template <typename Work>
int Inside(Call call, Work work) {
  if (g_inside.fetch_add(1) != 0) ++g_overlaps;
  ++g_entered;
  Call wanted = call;
  if (g_hold.compare_exchange_strong(wanted, Call::kNone)) {
    g_held.Set();
    g_release.Wait();
  }
  const int result = work();
  g_inside.fetch_sub(1);
  return result;
}

const void* FakeMethod() { return &g_live_objects; }
void* FakeNewContext(const void*) {
  ++g_live_objects;
  return new int(0);
}
void FakeFreeContext(void* context) {
  --g_live_objects;
  delete static_cast<int*>(context);
}
long FakeControl(void*, int, long, void*) { return 1; }
int FakeVerifyPaths(void*) { return 1; }
void FakeSetVerify(void*, int, int (*)(int, void*)) {}
void* FakeNew(void*) {
  ++g_live_objects;
  return new FakeStream;
}
void FakeFree(void* stream) {
  --g_live_objects;
  delete static_cast<FakeStream*>(stream);
}
int FakeSetFd(void* stream, int fd) {
  static_cast<FakeStream*>(stream)->fd = fd;
  g_last_fd = fd;
  return 1;
}
int FakeSetHost(void*, const char*) { return 1; }
int FakeConnect(void*) { return 1; }

int FakeRead(void* stream, void* out, int size) {
  return Inside(Call::kRead, [&] {
    const ssize_t n = ::recv(static_cast<FakeStream*>(stream)->fd, out, size_t(size), 0);
    const bool empty = n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK);
    t_error = n > 0 ? 0 : n == 0 ? kErrorZeroReturn : empty ? kErrorWantRead : kErrorSyscall;
    if (empty) ++g_empty_reads;
    return int(n);
  });
}

// Without MSG_NOSIGNAL, as the real library writes.
int FakeWrite(void* stream, const void* data, int size) {
  return Inside(Call::kWrite, [&] {
    if (g_fail_write.exchange(false)) {
      t_error = kErrorSsl;
      return -1;
    }
    const ssize_t n = ::send(static_cast<FakeStream*>(stream)->fd, data, size_t(size), 0);
    t_error = n > 0 ? 0 : errno == EAGAIN || errno == EWOULDBLOCK ? kErrorWantWrite : kErrorSyscall;
    return int(n);
  });
}

int FakeGetError(const void*, int) {
  if (g_inside != 0) ++g_overlaps;
  return t_error;
}

int g_library = 0;  // its address is the handle of the stand-in

struct FakeFunction {
  std::string_view name;
  void* function;
};

void* FindFake(std::string_view name) {
  static const FakeFunction functions[] = {
      {"TLS_client_method", reinterpret_cast<void*>(&FakeMethod)},
      {"SSL_CTX_new", reinterpret_cast<void*>(&FakeNewContext)},
      {"SSL_CTX_free", reinterpret_cast<void*>(&FakeFreeContext)},
      {"SSL_CTX_ctrl", reinterpret_cast<void*>(&FakeControl)},
      {"SSL_CTX_set_default_verify_paths", reinterpret_cast<void*>(&FakeVerifyPaths)},
      {"SSL_CTX_set_verify", reinterpret_cast<void*>(&FakeSetVerify)},
      {"SSL_new", reinterpret_cast<void*>(&FakeNew)},
      {"SSL_free", reinterpret_cast<void*>(&FakeFree)},
      {"SSL_ctrl", reinterpret_cast<void*>(&FakeControl)},
      {"SSL_set_fd", reinterpret_cast<void*>(&FakeSetFd)},
      {"SSL_set1_host", reinterpret_cast<void*>(&FakeSetHost)},
      {"SSL_connect", reinterpret_cast<void*>(&FakeConnect)},
      {"SSL_read", reinterpret_cast<void*>(&FakeRead)},
      {"SSL_write", reinterpret_cast<void*>(&FakeWrite)},
      {"SSL_get_error", reinterpret_cast<void*>(&FakeGetError)},
  };
  for (const FakeFunction& entry : functions) {
    if (entry.name == name) return entry.function;
  }
  return nullptr;
}

// ---- Two calls at once ---------------------------------------------------------------------------------------------

bool Sleeps(long thread) {
  std::ifstream in("/proc/self/task/" + std::to_string(thread) + "/stat");
  std::string line;
  std::getline(in, line);
  const size_t name_end = line.rfind(')');
  return name_end != std::string::npos && line.size() > name_end + 2 && line[name_end + 2] == 'S';
}

void Hold(Call call) {
  g_held.Clear();
  g_release.Clear();
  g_overlaps = 0;
  g_hold = call;
}

// Runs `second` while a call is held inside the library, and lets that call go once the second thread either entered the
// library too or sleeps outside it, which only the stream's lock makes it do. False when neither happened.
bool MeetsHeldCall(const std::function<void()>& second) {
  const int entered = g_entered;
  std::atomic<long> id{0};
  std::atomic<bool> done{false};
  std::thread other([&] {
    id = syscall(SYS_gettid);
    second();
    done = true;
  });
  const auto limit = Clock::now() + std::chrono::milliseconds(kStepLimitMs);
  bool settled = false;
  for (int asleep = 0; !settled && Clock::now() < limit; std::this_thread::yield()) {
    asleep = id != 0 && Sleeps(id) ? asleep + 1 : 0;
    settled = done || g_entered != entered || asleep >= 50;
  }
  g_release.Set();
  other.join();
  return settled;
}

void TestOneCallAtATime(LoopbackListener& listener) {
  std::printf("wss: a call into the library is held open while another thread needs the stream\n");
  {
    Session session;
    if (!Open(listener, session, "wss")) return;
    Hold(Call::kRead);
    Reader reader(*session.client);
    Expect(g_held.Wait(), "the reader is inside the library", "send during a read");
    bool sent = false;
    const bool met = MeetsHeldCall([&] { sent = session.client->send_text("ping"); });
    Expect(met && g_overlaps == 0, "a send waits for the read in progress", "send during a read");
    Expect(sent && HearText(session.service, "ping"), "the send goes out after the read", "send during a read");
  }
  {
    Session session;
    if (!Open(listener, session, "wss")) return;
    Hold(Call::kRead);
    Reader reader(*session.client);
    Expect(g_held.Wait(), "the reader is inside the library", "close during a read");
    const bool met = MeetsHeldCall([&] { session.client->close(); });
    Expect(met && g_overlaps == 0, "a close waits for the read in progress", "close during a read");
    Expect(HearClose(session.service) && reader.Ends(), "the close goes out after the read", "close during a read");
  }
  {
    Session session;
    if (!Open(listener, session, "wss")) return;
    SayText(session.service, "answer");
    Hold(Call::kWrite);
    bool sent = false;
    std::thread sender([&] { sent = session.client->send_text("ping"); });
    Expect(g_held.Wait(), "the sender is inside the library", "read during a send");
    std::string text;
    bool received = false;
    const bool met = MeetsHeldCall([&] {
      bool binary = false;
      received = session.client->receive(text, binary);
    });
    sender.join();
    Expect(met && g_overlaps == 0, "a read waits for the send in progress", "read during a send");
    Expect(sent && received && text == "answer" && HearText(session.service, "ping"), "both messages arrive after it",
           "read during a send");
  }
  {
    Session session;
    if (!Open(listener, session, "wss")) return;
    Hold(Call::kWrite);
    bool sent = true;
    std::thread sender([&] { sent = session.client->send_text("ping"); });
    Expect(g_held.Wait(), "the sender is inside the library", "close during a send");
    session.client->close();
    const bool outside = g_inside == 1 && g_overlaps == 0;
    g_release.Set();
    sender.join();
    Expect(outside && !sent, "a close leaves the send in progress alone and ends it", "close during a send");
  }
}

void TestHalfMessage(LoopbackListener& listener) {
  std::printf("wss: a message the library could not finish\n");
  Session session;
  if (!Open(listener, session, "wss")) return;
  g_fail_write = true;
  Expect(!session.client->send_text("ping"), "a message that was cut off is reported", "half message");
  char byte;
  const bool ended = ::recv(g_last_fd, &byte, 1, MSG_PEEK | MSG_DONTWAIT) == 0;
  Expect(ended, "nothing follows a message that was cut off", "half message");
}

#endif

// Returns once the reader found nothing to read, where the test can see that.
void LetReaderWait([[maybe_unused]] const char* scheme, [[maybe_unused]] int empty_reads) {
#ifndef _WIN32
  if (std::string_view(scheme) != "wss") return;
  const auto limit = Clock::now() + std::chrono::milliseconds(kStepLimitMs);
  while (g_empty_reads == empty_reads && Clock::now() < limit) std::this_thread::yield();
  Expect(g_empty_reads != empty_reads, "the reader waits outside the library", scheme);
#endif
}

int EmptyReads() {
#ifdef _WIN32
  return 0;
#else
  return g_empty_reads;
#endif
}

void TestConversation(LoopbackListener& listener, const char* scheme) {
  std::printf("%s: sends and a close beside a reader that waits, then a new connection\n", scheme);
  for (int connection = 0; connection < 2; ++connection) {
    Session session;
    if (!Open(listener, session, scheme)) return;
    const int empty_reads = EmptyReads();
    Reader reader(*session.client);
    LetReaderWait(scheme, empty_reads);
    bool heard = true, answered = true;
    for (int i = 0; i < 20 && heard && answered; ++i) {
      const std::string ping = "ping " + std::to_string(i), pong = "pong " + std::to_string(i);
      heard = session.client->send_text(ping) && HearText(session.service, ping);
      answered = SayText(session.service, pong) && reader.Hears(pong);
    }
    Expect(heard, "a send goes out while the reader waits", scheme);
    Expect(answered, "the reader hears the answers", scheme);
    ExpectGoodbye(session.service, "the service hears the player leave", scheme, [&] { session.client->close(); });
    Expect(reader.Ends(), "a close ends the wait of the reader", scheme);
    Expect(!session.client->send_text("late"), "nothing is sent after the close", scheme);
  }
}

void TestDestruction(LoopbackListener& listener, const char* scheme) {
  std::printf("%s: a stream destroyed without a close\n", scheme);
  Session session;
  if (!Open(listener, session, scheme)) return;
  ExpectGoodbye(session.service, "a destroyed stream leaves the service", scheme, [&] { session.client.reset(); });
}

void TestLostService(LoopbackListener& listener, const char* scheme) {
  std::printf("%s: the service goes away without a word\n", scheme);
  Session session;
  if (!Open(listener, session, scheme)) return;
  Reader reader(*session.client);
  g_pipe_signals = 0;
  // Only a reset that follows the end of the stream makes the next write raise SIGPIPE.
  session.service.EndOutput();
  Expect(reader.Ends(), "the reader notices that the service is gone", scheme);
  session.service.Reset();
  bool sent = true;
  for (int i = 0; i < 100 && sent; ++i) sent = session.client->send_text("ping");
  Expect(!sent, "a send to a service that is gone fails", scheme);
  Expect(g_pipe_signals == 0, "a lost service raises no signal", scheme);
}

void TestNoAnswer(const char* scheme) {
  std::printf("%s: a service that accepts and stays silent, and one that is not there\n", scheme);
  LoopbackListener silent;
  std::string error;
  const auto start = Clock::now();
  Expect(!WebSocket::connect(UrlOf(scheme, silent), 500, &error) && !error.empty(), "a silent service is given up", scheme);
  const auto waited = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start);
  Expect(waited < std::chrono::seconds(30), "the wait for a silent service has the caller's limit",
         std::string(scheme) + ": " + std::to_string(waited.count()) + " ms");
  LoopbackListener closed(false);
  error.clear();
  Expect(!WebSocket::connect(UrlOf(scheme, closed), 5000, &error) && !error.empty(), "a refused connection is reported", scheme);
}

void TestStuckSend(LoopbackListener& listener, const char* scheme) {
  std::printf("%s: a service that no longer reads\n", scheme);
  Session session;
  if (!Open(listener, session, scheme)) return;
  Reader reader(*session.client);
  const std::vector<uint8_t> message(64 * 1024 * 1024);  // more than the buffers of both ends hold
  std::atomic<bool> sent{true};
  std::thread sender([&] { sent = session.client->send_binary(message.data(), message.size()); });
  Expect(session.service.Receive(), "the message has begun", scheme);
  SayText(session.service, "one");
  SayText(session.service, "two");
  const bool heard = reader.Hears("one", kPromptMs) && reader.Hears("two", kPromptMs);
  Expect(heard, "the reader goes on beside a send that is stuck", scheme);
  Event closed;
  std::thread closer([&] {
    session.client->close();
    closed.Set();
  });
  const bool prompt = closed.Wait(kPromptMs);
  if (!prompt) session.service.Reset();
  closer.join();
  sender.join();
  Expect(prompt, "a close does not wait for a send that is stuck", scheme);
  Expect(!sent, "a send that was cut off is reported", scheme);
}

void WalkScheme(const char* scheme) {
  LoopbackListener listener;
  TestConversation(listener, scheme);
  TestDestruction(listener, scheme);
  TestLostService(listener, scheme);
  TestNoAnswer(scheme);
  TestStuckSend(listener, scheme);
}

void Walk() {
  WalkScheme("ws");
#ifndef _WIN32
  WalkScheme("wss");
  LoopbackListener listener;
  TestOneCallAtATime(listener);
  TestHalfMessage(listener);
  Expect(g_live_objects == 0, "every stream and context is freed once", "wss");
#endif
}

#if defined(SSF2T_HAS_DEFECTS)
const ssf2t::test::DefectProof kDefects[] = {
#ifdef _WIN32
    {"stuck_send_holds_stream",
     {"the reader goes on beside a send that is stuck", "a close does not wait for a send that is stuck"}},
#else
    {"tls_calls_overlap",
     {"a send waits for the read in progress", "a close waits for the read in progress",
      "a read waits for the send in progress"}},
    {"pipe_signal", {"a lost service raises no signal"}},
    {"half_message_kept", {"nothing follows a message that was cut off"}},
#endif
};
#endif

}  // namespace

#ifndef _WIN32
// The client loads libssl at run time, so these two hand it the stand-in.
extern "C" void* dlopen(const char* name, int mode) noexcept {
  using Open = void* (*)(const char*, int);
  static const Open real = reinterpret_cast<Open>(dlvsym(RTLD_NEXT, "dlopen", "GLIBC_2.2.5"));
  if (name && std::string_view(name).starts_with("libssl")) return &g_library;
  return real(name, mode);
}

extern "C" void* dlsym(void* library, const char* name) noexcept {
  using Lookup = void* (*)(void*, const char*);
  static const Lookup real = reinterpret_cast<Lookup>(dlvsym(RTLD_NEXT, "dlsym", "GLIBC_2.2.5"));
  return library == &g_library ? FindFake(name) : real(library, name);
}
#endif

int main(int argc, char** argv) {
  ssf2t::test::NoCrashDialogs();
  ssf2t::test::FailIfStuck(std::chrono::seconds(300));
#ifndef _WIN32
  std::signal(SIGPIPE, [](int) { g_pipe_signals = g_pipe_signals + 1; });
#endif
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
