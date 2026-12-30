#pragma once

// The far end of a loopback connection, played step by step by a test. Every wait has a limit, so a step that never
// comes fails the test instead of holding it.

#include <cstdint>
#include <string>
#include <utility>

#include "online/net_addr.h"

#ifndef _WIN32
#include <poll.h>
#endif

namespace ssf2t::test {

inline constexpr int kStepLimitMs = 20000;

inline bool WaitReadable(online::net::SocketHandle handle, int limit_ms = kStepLimitMs) {
#ifdef _WIN32
  fd_set set;
  FD_ZERO(&set);
  FD_SET(handle, &set);
  const timeval limit{limit_ms / 1000, (limit_ms % 1000) * 1000};
  return select(0, &set, nullptr, nullptr, &limit) == 1;
#else
  pollfd pfd{handle, POLLIN, 0};
  return poll(&pfd, 1, limit_ms) == 1;
#endif
}

class LoopbackPeer {
 public:
  LoopbackPeer() = default;
  explicit LoopbackPeer(online::net::SocketHandle handle) : handle_(handle) {}
  LoopbackPeer(LoopbackPeer&& other) noexcept { *this = std::move(other); }
  LoopbackPeer& operator=(LoopbackPeer&& other) noexcept {
    if (this != &other) {
      Close();
      handle_ = std::exchange(other.handle_, online::net::kNoSocket);
      unread_ = std::move(other.unread_);
      other.unread_.clear();
    }
    return *this;
  }
  ~LoopbackPeer() { Close(); }

  bool connected() const { return handle_ != online::net::kNoSocket; }

  bool Send(const std::string& data) {
#ifdef _WIN32
    constexpr int kFlags = 0;
#else
    constexpr int kFlags = MSG_NOSIGNAL;
#endif
    size_t sent = 0;
    while (sent < data.size()) {
      const int n = int(::send(handle_, data.data() + sent, int(data.size() - sent), kFlags));
      if (n <= 0) return false;
      sent += size_t(n);
    }
    return true;
  }

  // Whatever has arrived, kept for Take; false at the end of the stream.
  bool Receive() {
    char chunk[4096];
    if (!connected() || !WaitReadable(handle_)) return false;
    const int n = int(::recv(handle_, chunk, sizeof(chunk), 0));
    if (n <= 0) return false;
    unread_.append(chunk, size_t(n));
    return true;
  }

  bool Take(size_t size, std::string& out) {
    while (unread_.size() < size) {
      if (!Receive()) return false;
    }
    out = unread_.substr(0, size);
    unread_.erase(0, size);
    return true;
  }

  // Everything up to and including `mark`.
  bool TakeThrough(const std::string& mark, std::string& out) {
    size_t at;
    while ((at = unread_.find(mark)) == std::string::npos) {
      if (!Receive()) return false;
    }
    return Take(at + mark.size(), out);
  }

  // Reads what is left; true once the other end closed.
  bool Ended() {
    char chunk[4096];
    while (connected() && WaitReadable(handle_)) {
      if (::recv(handle_, chunk, sizeof(chunk), 0) <= 0) return true;
    }
    return false;
  }

  void EndOutput() {
#ifdef _WIN32
    ::shutdown(handle_, SD_SEND);
#else
    ::shutdown(handle_, SHUT_WR);
#endif
  }

  // Drops the connection with a reset instead of an orderly end.
  void Reset() {
    linger now{};
    now.l_onoff = 1;
    ::setsockopt(handle_, SOL_SOCKET, SO_LINGER, reinterpret_cast<const char*>(&now), sizeof(now));
    Close();
  }

  void Close() { online::net::CloseSocket(std::exchange(handle_, online::net::kNoSocket)); }

 private:
  online::net::SocketHandle handle_ = online::net::kNoSocket;
  std::string unread_;
};

// A port of 127.0.0.1. One that does not listen refuses every connection and no other program can take it.
class LoopbackListener {
 public:
  explicit LoopbackListener(bool listens = true) {
    online::net::SocketsReady();
    handle_ = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    const sockaddr_in any = online::net::ToSockaddr({online::net::ParseIp("127.0.0.1"), 0});
    ::bind(handle_, reinterpret_cast<const sockaddr*>(&any), sizeof(any));
    if (listens) ::listen(handle_, 8);
    sockaddr_in bound{};
#ifdef _WIN32
    int length = sizeof(bound);
#else
    socklen_t length = sizeof(bound);
#endif
    ::getsockname(handle_, reinterpret_cast<sockaddr*>(&bound), &length);
    at_ = online::net::FromSockaddr(bound);
  }
  ~LoopbackListener() { online::net::CloseSocket(handle_); }
  LoopbackListener(const LoopbackListener&) = delete;
  LoopbackListener& operator=(const LoopbackListener&) = delete;

  online::net::Endpoint at() const { return at_; }

  LoopbackPeer Accept() {
    return WaitReadable(handle_) ? LoopbackPeer(::accept(handle_, nullptr, nullptr)) : LoopbackPeer();
  }

 private:
  online::net::SocketHandle handle_ = online::net::kNoSocket;
  online::net::Endpoint at_;
};

}  // namespace ssf2t::test
