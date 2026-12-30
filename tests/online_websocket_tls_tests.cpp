// wss:// through the system's OpenSSL, loaded at run time, against a TLS front for the local lobby that tools/test.sh
// starts with a throw-away certificate. The system certificate configuration (SSL_CERT_FILE) decides what is trusted.
// The threads on one stream are covered by tests/websocket_threads_tests.cpp.
// Exits 77 (not run) unless SSF2T_TLS_TEST_URL and SSF2T_TLS_TEST_CA name that front and its certificate.
// Run: ssf2t_online_websocket_tls_tests [--defect=<name>]

#include <arpa/inet.h>
#include <dirent.h>
#include <sys/socket.h>

#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>

#include "defect_proof.h"
#include "online/websocket.h"

using namespace ssf2t::online;

namespace {

int g_failures = 0;
int g_checks = 0;
std::set<std::string> g_failed;

#define CHECK(cond)                                                 \
  do {                                                              \
    ++g_checks;                                                     \
    if (!(cond)) {                                                  \
      ++g_failures;                                                 \
      g_failed.insert(#cond);                                       \
      std::printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
    }                                                               \
  } while (0)

std::string ReadFile(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  std::ostringstream text;
  text << in.rdbuf();
  return text.str();
}

bool Has(const std::string& text, const char* needle) {
  return text.find(needle) != std::string::npos;
}

void TrustOnly(const std::string& file) {
  setenv("SSL_CERT_FILE", file.c_str(), 1);
  setenv("SSL_CERT_DIR", "/nonexistent-ssf2t-certificates", 1);
}

std::string WithHost(const std::string& url, const std::string& host) {
  WsUrl parts;
  parse_ws_url(url, parts, nullptr);
  return "wss://" + host + ":" + std::to_string(parts.port) + parts.path;
}

void TestLoaderSource() {
  std::printf("the OpenSSL loader names both supported libraries and is not linked\n");
  const std::string source = ReadFile(std::string(SSF2T_SRC_DIR) + "/online/websocket_posix.cpp");
  CHECK(Has(source, "\"libssl.so.3\""));
  CHECK(Has(source, "\"libssl.so.1.1\""));
  CHECK(Has(source, "dlopen(name, RTLD_NOW | RTLD_LOCAL)"));
  CHECK(Has(source, "SSL_CTX_set_default_verify_paths"));
  CHECK(Has(source, "SSL_VERIFY_PEER"));
  CHECK(Has(source, "SSL_set1_host"));
  CHECK(!Has(source, "#include <openssl/"));
}

void TestTrustedCertificate(const std::string& url, const std::string& ca) {
  std::printf("a certificate the system configuration trusts is accepted\n");
  TrustOnly(ca);
  std::string error;
  HttpResult health;
  CHECK(http_get(url, "/health", 5000, health, &error));
  CHECK(health.status == 200);
  CHECK(Has(health.body, "\"status\":\"ok\""));
  auto socket = WebSocket::connect(url, 5000, &error);
  CHECK(socket != nullptr);
  if (socket) {
    socket->close();
  }
  const std::string maps = ReadFile("/proc/self/maps");
  CHECK(Has(maps, "libssl.so.3") || Has(maps, "libssl.so.1.1"));
  CHECK(!Has(maps, "libcrypto.so") || Has(maps, "libssl.so"));
}

void TestRefusals(const std::string& url, const std::string& ca) {
  std::printf("a certificate the system does not trust is refused\n");
  TrustOnly("/dev/null");
  std::string error;
  CHECK(WebSocket::connect(url, 5000, &error) == nullptr);
  CHECK(Has(error, "certificate"));
  HttpResult health;
  CHECK(!http_get(url, "/health", 5000, health, &error));

  std::printf("a certificate for another host name is refused\n");
  TrustOnly(ca);
  error.clear();
  CHECK(WebSocket::connect(WithHost(url, "127.0.0.1"), 5000, &error) == nullptr);
  CHECK(Has(error, "certificate"));
}

void TestConversation(const std::string& url, const std::string& ca) {
  std::printf("a stream that is written by one thread and read by another carries every message\n");
  TrustOnly(ca);
  auto socket = WebSocket::connect(url, 5000, nullptr);
  CHECK(socket != nullptr);
  if (!socket) return;
  constexpr int kPings = 40;
  std::mutex mutex;
  std::condition_variable wake;
  int pongs = 0;
  bool ended = false;
  std::thread reader([&] {
    std::string text;
    bool binary = false;
    while (socket->receive(text, binary)) {
      const std::lock_guard<std::mutex> lock(mutex);
      pongs += text == "pong";
      wake.notify_all();
    }
    const std::lock_guard<std::mutex> lock(mutex);
    ended = true;
    wake.notify_all();
  });
  int sent = 0;
  for (int i = 0; i < kPings; ++i) sent += socket->send_text("ping");
  bool answered = false;
  {
    std::unique_lock<std::mutex> lock(mutex);
    wake.wait_for(lock, std::chrono::seconds(20), [&] { return ended || pongs == kPings; });
    answered = pongs == kPings;
  }
  socket->close();
  reader.join();
  CHECK(sent == kPings);
  CHECK(answered);
}

volatile std::sig_atomic_t g_pipe_signals = 0;

// The program's own end of the connection to `port`, or -1.
int SocketTo(int port) {
  DIR* folder = opendir("/proc/self/fd");
  if (!folder) return -1;
  int found = -1;
  while (const dirent* entry = readdir(folder)) {
    const int fd = std::atoi(entry->d_name);
    sockaddr_storage peer{};
    socklen_t length = sizeof(peer);
    if (entry->d_name[0] == '.' || getpeername(fd, reinterpret_cast<sockaddr*>(&peer), &length) != 0) continue;
    const auto* v4 = reinterpret_cast<const sockaddr_in*>(&peer);
    const auto* v6 = reinterpret_cast<const sockaddr_in6*>(&peer);
    if ((peer.ss_family == AF_INET && ntohs(v4->sin_port) == port) || (peer.ss_family == AF_INET6 && ntohs(v6->sin6_port) == port)) found = fd;
  }
  closedir(folder);
  return found;
}

void TestAPeerThatIsGone(const std::string& url, const std::string& ca) {
  std::printf("a message to a service that is gone fails without a signal that ends the program\n");
  TrustOnly(ca);
  auto socket = WebSocket::connect(url, 5000, nullptr);
  WsUrl parts;
  parse_ws_url(url, parts, nullptr);
  const int fd = socket ? SocketTo(parts.port) : -1;
  CHECK(fd >= 0);
  if (fd < 0) return;
  g_pipe_signals = 0;
  const auto before = std::signal(SIGPIPE, [](int) { g_pipe_signals = g_pipe_signals + 1; });
  shutdown(fd, SHUT_WR);
  CHECK(!socket->send_text("ping"));
  CHECK(g_pipe_signals == 0);
  socket.reset();
  std::signal(SIGPIPE, before);
}

const ssf2t::test::DefectProof kDefects[] = {
    {"pipe_signal", {"g_pipe_signals == 0"}},
};

}  // namespace

int main(int argc, char** argv) {
  const char* url = std::getenv("SSF2T_TLS_TEST_URL");
  const char* ca = std::getenv("SSF2T_TLS_TEST_CA");
  if (!url || !ca) {
    std::printf("NOT RUN: SSF2T_TLS_TEST_URL and SSF2T_TLS_TEST_CA are not set (tools/test.sh starts the TLS front)\n");
    return 77;
  }
  const auto walk = [&] {
    TestConversation(url, ca);
    TestAPeerThatIsGone(url, ca);
  };
  const std::string_view argument = argc > 1 ? argv[1] : "";
  if (argument.starts_with("--defect=")) {
#if defined(SSF2T_HAS_DEFECTS)
    for (const ssf2t::test::DefectProof& proof : kDefects) {
      if (proof.name == argument.substr(9)) return ssf2t::test::ProveDefect(proof, walk, g_failed);
    }
#endif
    std::printf("this build does not hold that defect\n");
    return 2;
  }
  walk();
  TestLoaderSource();
  TestTrustedCertificate(url, ca);
  TestRefusals(url, ca);
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
