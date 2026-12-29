// The gameplay sockets of two test instances on one PC (tools/online-instances): the usual ports, a spare one when both
// are held, the port that is reported to the lobby, and the ports free again after a close. Loopback only.
//
// Run: ssf2t_instance_port_tests
//      ssf2t_instance_port_defect_tests --defect=<name>

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <thread>

// Before any header that includes windows.h, which would bring the old winsock.
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include "defect_proof.h"
#include "local_session.h"
#include "native_checks.h"
#include "netplay/online_game_socket.h"
#include "netplay/udp_transport.h"

using namespace ssf2t::test;
using ssf2t::local_session::Session;
using ssf2t::local_session::TakeSparePort;
using ssf2t::netplay::OnlineGameSocket;
using ssf2t::netplay::UdpTransport;

namespace {

constexpr char kTwo[] = "two instances take the two usual ports";
constexpr char kSpare[] = "an instance that finds both usual ports held takes another one";
constexpr char kTold[] = "the port an instance reports is the one that receives";
constexpr char kNormal[] = "normal play keeps to its two ports";
constexpr char kHeld[] = "no other socket can share a held port";
constexpr char kFreed[] = "a closed instance frees its port for the one that replaces it";

constexpr uint32_t kLoopback = 0x7F000001;

void Need(bool ok, const char* what) {
  if (!ok) std::exit(SetupFailed(what));
}

// The line of online_runtime.cpp.
bool Start(OnlineGameSocket& socket, const Session* self, uint16_t host, uint16_t join) {
  return socket.Open({host, join}, true) || TakeSparePort(socket, self, true);
}

void CloseRaw(auto handle) {
#if defined(_WIN32)
  closesocket(handle);
#else
  close(handle);
#endif
}

sockaddr_in Loopback(uint16_t port) {
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_port = htons(port);
  address.sin_addr.s_addr = htonl(kLoopback);
  return address;
}

// Two ports nobody uses, held until both are known. Plain sockets: a defect in the code under test must not reach them.
std::array<uint16_t, 2> FreePorts() {
#if defined(_WIN32)
  WSADATA data;
  Need(WSAStartup(MAKEWORD(2, 2), &data) == 0, "Winsock");
#endif
  std::array<uint16_t, 2> ports{};
  decltype(socket(0, 0, 0)) handles[2];
  for (int i = 0; i < 2; ++i) {
    handles[i] = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    sockaddr_in address = Loopback(0);
#if defined(_WIN32)
    int length = sizeof address;
#else
    socklen_t length = sizeof address;
#endif
    Need(bind(handles[i], reinterpret_cast<const sockaddr*>(&address), sizeof address) == 0 &&
             getsockname(handles[i], reinterpret_cast<sockaddr*>(&address), &length) == 0,
         "loopback sockets");
    ports[i] = ntohs(address.sin_port);
  }
  for (const auto handle : handles) CloseRaw(handle);
#if defined(_WIN32)
  WSACleanup();
#endif
  return ports;
}

bool Receives(OnlineGameSocket& socket, uint16_t port) {
  UdpTransport sender;
  const uint8_t text[] = {'h', 'i'};
  if (!sender.Open(0, true) || !sender.Send({kLoopback, port}, text, sizeof text)) return false;
  uint8_t buffer[16];
  ssf2t::netplay::Endpoint from;
  for (int attempt = 0; attempt < 200; ++attempt) {
    if (socket.Receive(buffer, sizeof buffer, from) == sizeof text) return from.port == sender.bound_port();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return false;
}

// Another program that asks to share the port. UdpTransport has started Winsock by now.
bool CanShare(uint16_t port) {
  const auto handle = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  const int reuse = 1;
  setsockopt(handle, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof reuse);
  const sockaddr_in address = Loopback(port);
  const bool bound = bind(handle, reinterpret_cast<const sockaddr*>(&address), sizeof address) == 0;
  CloseRaw(handle);
  return bound;
}

void Ports() {
  const auto [host, join] = FreePorts();
  const Session self;
  OnlineGameSocket first, second, third, normal;
  Expect(Start(first, &self, host, join) && Start(second, &self, host, join) && first.bound_port() == host &&
             second.bound_port() == join,
         kTwo, "one after the other");

  const bool opened = Start(third, &self, host, join);
  Expect(opened, kSpare, "both held");
  if (opened) {
    const uint16_t spare = third.bound_port();
    Expect(spare != 0 && spare != host && spare != join && Receives(third, spare), kTold, "the spare one");
  }
  Expect(Receives(second, second.bound_port()), kTold, "a usual one");
  Expect(!Start(normal, nullptr, host, join) && !normal.is_open() && normal.bound_port() == 0, kNormal, "both held");
}

#if defined(_WIN32)
// Only a port open on every interface can be taken one address at a time. A test opens none (the firewall would ask),
// so the option that refuses it is read from the socket.
bool TakenExclusively(const UdpTransport& game) {
  BOOL value = FALSE;
  int size = sizeof value;
  return getsockopt(static_cast<SOCKET>(game.native_handle()), SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
                    reinterpret_cast<char*>(&value), &size) == 0 &&
         value;
}
#endif

void Held() {
  const uint16_t port = FreePorts()[0];
  UdpTransport game;
  Need(game.Open(port, true), "a loopback socket");
  Expect(!CanShare(port), kHeld, "asked to be reused");
#if defined(_WIN32)
  Expect(TakenExclusively(game), kHeld, "taken exclusively");
#endif
}

// The holder keeps Winsock started, so only closing the socket frees the port.
void Freed() {
  const uint16_t port = FreePorts()[0];
  UdpTransport holder, game, next;
  Need(holder.Open(0, true) && game.Open(port, true), "loopback sockets");
  game.Close();
  Expect(next.Open(port, true), kFreed, "the same port");
}

void Everything() {
  Ports();
  Held();
  Freed();
}

const DefectProof kDefects[] = {
    {"spare_port_off", {kSpare}},  {"normal_takes_spare", {kNormal}}, {"wrong_port_told", {kTold}},
    {"port_kept", {kFreed}},
#if defined(_WIN32)
    // Elsewhere a port is shared only when both sockets ask for it.
    {"port_shared", {kHeld}},
#endif
};

}  // namespace

int main(int argc, char** argv) {
  NoCrashDialogs();
  FailIfStuck(std::chrono::seconds(60));
  const std::string_view asked = argc > 1 ? argv[1] : "";
  if (asked.empty()) {
    Everything();
    std::printf("the ports of two instances: %d checks, %d failures\n", g_checks, g_failures);
    return g_checks > 0 && g_failures == 0 ? 0 : 1;
  }
#if defined(SSF2T_HAS_DEFECTS)
  for (const DefectProof& known : kDefects) {
    if (asked != "--defect=" + std::string(known.name)) continue;
    return ProveDefect(known, [] {
      g_defective = !ssf2t::test::g_defect.empty();
      Everything();
    }, g_failed);
  }
#endif
  return SetupFailed("no such defect in this build");
}
