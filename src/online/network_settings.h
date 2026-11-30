#pragma once

#include <string>

namespace ssf2t::online {

inline constexpr char kDefaultServiceUrl[] = "wss://ssf2t-lobby.saulobenigno.workers.dev/";
inline constexpr char kLocalServiceUrl[] = "ws://127.0.0.1:8791/";

namespace net {
inline constexpr char kDefaultStunServers[] = "stun.cloudflare.com:3478,stun.l.google.com:19302";
}

struct NetworkSettings {
  std::string url = kDefaultServiceUrl;
  std::string stun = net::kDefaultStunServers;
  bool upnp = true;

  bool operator==(const NetworkSettings&) const = default;
};

}  // namespace ssf2t::online
