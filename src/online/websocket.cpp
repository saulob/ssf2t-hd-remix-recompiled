#include "online/websocket.h"

#include <cstdlib>

namespace ssf2t::online {

bool parse_ws_url(const std::string& url, WsUrl& out, std::string* error) {
  auto fail = [error](const char* why) {
    if (error) *error = why;
    return false;
  };
  for (unsigned char c : url) {
    if (c <= 0x20 || c == 0x7f || c == '#') return fail("Enter a WebSocket address without spaces or fragments.");
  }
  std::string rest;
  if (url.rfind("ws://", 0) == 0) {
    out.tls = false, rest = url.substr(5);
  } else if (url.rfind("wss://", 0) == 0) {
    out.tls = true, rest = url.substr(6);
  } else {
    return fail("the online service address must start with ws:// or wss://");
  }
  const size_t slash = rest.find('/');
  std::string authority = rest.substr(0, slash);
  out.path = slash == std::string::npos ? "/" : rest.substr(slash);
  out.port = out.tls ? 443 : 80;
  const size_t colon = authority.rfind(':');
  if (colon != std::string::npos && authority.find(']') == std::string::npos) {
    char* end = nullptr;
    const long port = std::strtol(authority.c_str() + colon + 1, &end, 10);
    if (!end || *end || port <= 0 || port > 65535) return fail("the online service address has an invalid port");
    out.port = uint16_t(port);
    authority.resize(colon);
  }
  if (authority.empty()) return fail("the online service address has no host");
  for (const char c : authority)
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-'))
      return fail("the online service address has an invalid host");
  out.host = authority;
  return true;
}

std::string LobbyUrlFromInput(std::string input, std::string& error) {
  error.clear();
  const auto first = input.find_first_not_of(" \t\r\n");
  if (first == std::string::npos) return {};
  input = input.substr(first, input.find_last_not_of(" \t\r\n") - first + 1);
  if (input.starts_with("https://") || input.starts_with("http://")) input.replace(0, 4, "ws");
  WsUrl parsed;
  if (!parse_ws_url(input, parsed, &error)) return {};
  if (parsed.path == "/" && !input.ends_with('/')) input += '/';
  return input;
}

}  // namespace ssf2t::online
