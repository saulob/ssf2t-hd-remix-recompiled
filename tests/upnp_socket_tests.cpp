// The UPnP client against a router this test plays over loopback: hang-ups at every point, refusals, answers cut off,
// silence and a whole port mapping. Nothing is sent to the network and no router is searched for.
// Run: ssf2t_upnp_socket_tests [--defect=<name>]

#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "loopback_peer.h"

#include "defect_proof.h"
#include "native_checks.h"

namespace {

using ssf2t::test::LoopbackListener;
using ssf2t::test::LoopbackPeer;

// What the router does during one connection. The client's own calls drive it, so every step has a fixed place.
struct Script {
  bool no_socket = false;
  size_t first_part = 0;    // bytes the client's first send takes; 0 = all
  int hang_up_before = -1;  // the send of the client before which the router hangs up
  std::function<void(LoopbackPeer&, const std::string&)> answer;  // to the whole request
};

Script g_script;
LoopbackListener* g_router = nullptr;
LoopbackPeer g_peer;
std::string g_request;
int g_sends = 0;
volatile std::sig_atomic_t g_pipe_signals = 0;

// Returns once the client's end knows that the connection is gone.
void HangUp(ssf2t::online::net::SocketHandle client) {
  g_peer = g_router->Accept();
#ifdef _WIN32
  g_peer.Reset();
  const auto limit = std::chrono::steady_clock::now() + std::chrono::milliseconds(ssf2t::test::kStepLimitMs);
  char byte;
  while (std::chrono::steady_clock::now() < limit) {
    if (::recv(client, &byte, 1, MSG_PEEK) <= 0 && WSAGetLastError() != WSAEWOULDBLOCK) return;
    ssf2t::test::WaitReadable(client, 100);
  }
#else
  // Only a reset that follows the end of the stream makes the next send raise SIGPIPE.
  g_peer.EndOutput();
  ssf2t::test::WaitReadable(client);
  g_peer.Reset();
  pollfd gone{client, 0, 0};
  poll(&gone, 1, ssf2t::test::kStepLimitMs);
#endif
}

bool Whole(const std::string& request) {
  const size_t head = request.find("\r\n\r\n");
  if (head == std::string::npos) return false;
  const std::string_view name = "Content-Length: ";
  const size_t length = request.find(name);
  const size_t body = length < head ? size_t(std::atoi(request.c_str() + length + name.size())) : 0;
  return request.size() >= head + 4 + body;
}

ssf2t::online::net::SocketHandle SteppedSocket(int family, int type, int protocol) {
  g_sends = 0;
  g_request.clear();
  g_peer.Close();
  g_peer = LoopbackPeer();
  return g_script.no_socket ? ssf2t::online::net::kNoSocket : ::socket(family, type, protocol);
}

int SteppedSend(ssf2t::online::net::SocketHandle client, const char* data, int size, int flags) {
  if (g_script.hang_up_before == g_sends) HangUp(client);
  if (g_sends++ == 0 && g_script.first_part) size = std::min(size, int(g_script.first_part));
  const int sent = int(::send(client, data, size, flags));
  if (sent > 0) g_request.append(data, size_t(sent));
  if (sent > 0 && g_script.answer && Whole(g_request)) {
    g_peer = g_router->Accept();
    std::string heard;
    g_peer.Take(g_request.size(), heard);
    g_script.answer(g_peer, heard);
  }
  return sent;
}

}  // namespace

// The client itself, with the two calls the script steps in for.
#define socket SteppedSocket
#define send SteppedSend
#include "online/upnp.cpp"
#undef send
#undef socket

namespace {

using namespace ssf2t::online::net::upnp;
using ssf2t::test::Expect;

constexpr char kService[] = "urn:schemas-upnp-org:service:WANIPConnection:1";

std::string Reply(const char* status, const std::string& body) {
  return "HTTP/1.1 " + std::string(status) + "\r\nContent-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
}

std::string Description() {
  return "<root><device><serviceList><service><serviceType>urn:schemas-upnp-org:service:Layer3Forwarding:1</serviceType>"
         "<controlURL>/other</controlURL></service><service><serviceType>" + std::string(kService) +
         "</serviceType><controlURL>/ctl/IPConn</controlURL></service></serviceList></device></root>";
}

std::function<void(LoopbackPeer&, const std::string&)> Say(std::string text) {
  return [text](LoopbackPeer& peer, const std::string&) {
    peer.Send(text);
    peer.Close();
  };
}

Gateway At(const LoopbackListener& router) {
  Gateway gateway;
  gateway.http = router.at();
  gateway.control = "/ctl/IPConn";
  gateway.service = kService;
  gateway.lan_ip = router.at().ip;
  return gateway;
}

// 0 = accepted, -1 = no answer.
int Ask(LoopbackListener& router, Script script) {
  g_router = &router;
  g_script = std::move(script);
  g_pipe_signals = 0;
  std::string response;
  return Soap(At(router), "DeletePortMapping", "<NewExternalPort>7001</NewExternalPort>", response);
}

void TestNormalExchange() {
  std::printf("a router that works: description, a taken port, a permanent lease, the address, the removal\n");
  LoopbackListener router;
  std::vector<std::string> heard;
  g_router = &router;
  g_script = {};
  g_script.answer = [&heard](LoopbackPeer& peer, const std::string& request) {
    heard.push_back(request);
    std::string reply = Reply("200 OK", "<s:Envelope/>");
    if (request.starts_with("GET /desc.xml ")) {
      reply = Reply("200 OK", Description());
    } else if (request.find("#AddPortMapping") != std::string::npos) {
      if (request.find("<NewLeaseDuration>0<") == std::string::npos) {
        reply = Reply("500 Internal Server Error", "<errorCode>725</errorCode>");
      } else if (request.find("<NewExternalPort>7001<") != std::string::npos) {
        reply = Reply("500 Internal Server Error", "<errorCode>718</errorCode>");
      }
    } else if (request.find("#GetExternalIPAddress") != std::string::npos) {
      reply = Reply("200 OK", "<NewExternalIPAddress>203.0.113.9</NewExternalIPAddress>");
    }
    peer.Send(reply);
    peer.Close();
  };
  Gateway gateway;
  const bool described = Describe({router.at(), "/desc.xml"}, gateway);
  Expect(described && gateway.control == "/ctl/IPConn" && gateway.service == kService && gateway.http == router.at(),
         "the description names the mapping service", "normal");
  gateway.lan_ip = router.at().ip;
  uint32_t lease = 60;
  std::string detail;
  Expect(AddMapping(gateway, 7001, lease, detail) == 7002 && lease == 0, "the next free port is mapped", "normal");
  Expect(ExternalAddress(gateway) == ssf2t::online::net::ParseIp("203.0.113.9"), "the router tells its address", "normal");
  heard.clear();
  RemoveMapping(gateway, 7002);
  Expect(heard.size() == 1 && heard[0].find("<NewExternalPort>7002<") != std::string::npos, "the mapping is removed", "normal");
}

void TestHangUps() {
  std::printf("a router that hangs up before, during and after the request\n");
  LoopbackListener router;
  Script script;
  script.hang_up_before = 0;
  Expect(Ask(router, script) == -1, "a router that hangs up before the request is no answer", "hang-up");
  Expect(g_pipe_signals == 0, "a hang-up before the request raises no signal", "hang-up");
  script.first_part = 20;
  script.hang_up_before = 1;
  Expect(Ask(router, script) == -1, "a router that hangs up in the middle of the request is no answer", "hang-up");
  Expect(g_sends == 2 && g_pipe_signals == 0, "a hang-up in the middle of the request raises no signal", "hang-up");
  script = {};
  script.answer = [](LoopbackPeer& peer, const std::string&) {
    peer.Send("HTTP/1.");
    peer.Reset();
  };
  Expect(Ask(router, script) == -1, "a router that hangs up in the middle of its answer is no answer", "hang-up");
  script.answer = Say("");
  Expect(Ask(router, script) == -1, "a router that ends without a word is no answer", "hang-up");
  script = {};
  script.first_part = 20;
  script.answer = Say(Reply("200 OK", ""));
  Expect(Ask(router, script) == 0, "the next request after the failures succeeds", "hang-up");
}

void TestUnreachable() {
  std::printf("no connection, no socket, no answer\n");
  LoopbackListener closed(false);
  Expect(Ask(closed, {}) == -1, "a refused connection is no answer", "unreachable");
  LoopbackListener router;
  Script script;
  script.no_socket = true;
  Expect(Ask(router, script) == -1, "a socket the system does not give is no answer", "unreachable");
  script = {};
  script.answer = [](LoopbackPeer&, const std::string&) {};
  Expect(Ask(router, script) == -1, "a router that stays silent is no answer", "unreachable");
  script.answer = Say(Reply("200 OK", ""));
  Expect(Ask(router, script) == 0, "the next request after the silence succeeds", "unreachable");
}

void TestTruncatedAnswers() {
  std::printf("answers that are cut off\n");
  LoopbackListener router;
  Script script;
  script.answer = Say("HTTP/1.1 200 OK\r\nContent-Le");
  Expect(Ask(router, script) == -1, "an answer cut off in its head is no answer", "truncated");
  const std::string whole = Reply("200 OK", Description());
  const std::string cut = "WANIPConnection:1</serviceType>";
  g_script.answer = Say(whole.substr(0, whole.find(cut) + cut.size()));
  Gateway gateway;
  Expect(!Describe({router.at(), "/desc.xml"}, gateway), "a description that is cut off names no service", "truncated");
}

void Walk() {
  TestNormalExchange();
  TestHangUps();
  TestUnreachable();
  TestTruncatedAnswers();
}

#if defined(SSF2T_HAS_DEFECTS)
const ssf2t::test::DefectProof kDefects[] = {
#ifndef _WIN32
    {"router_hangup_signal", {"a hang-up before the request raises no signal", "a hang-up in the middle of the request raises no signal"}},
#endif
    {"truncated_head", {"an answer cut off in its head is no answer"}},
    {"truncated_description", {"a description that is cut off names no service"}},
};
#endif

}  // namespace

int main(int argc, char** argv) {
  ssf2t::test::NoCrashDialogs();
  ssf2t::test::FailIfStuck(std::chrono::seconds(240));
#ifndef _WIN32
  std::signal(SIGPIPE, [](int) { g_pipe_signals = g_pipe_signals + 1; });
#endif
  if (!ssf2t::online::net::SocketsReady()) return ssf2t::test::SetupFailed("no sockets");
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
