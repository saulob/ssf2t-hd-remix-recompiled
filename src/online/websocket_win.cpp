// WebSocket client on WinHTTP: system proxy settings and certificate store, TLS by Windows.
#include "online/websocket.h"

#include <atomic>
#include <mutex>
#include <utility>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winhttp.h>

namespace ssf2t::online {
namespace {

std::wstring Wide(const std::string& s) {
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), int(s.size()), nullptr, 0);
  std::wstring w(size_t(n > 0 ? n : 0), L'\0');
  if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), int(s.size()), w.data(), n);
  return w;
}

std::string Describe(const char* step, DWORD error) {
  switch (error) {
  case ERROR_WINHTTP_TIMEOUT: return std::string(step) + ": timed out";
  case ERROR_WINHTTP_NAME_NOT_RESOLVED: return "the online service's host name does not resolve";
  case ERROR_WINHTTP_CANNOT_CONNECT: return "the online service refused the connection or is not running";
  case ERROR_WINHTTP_SECURE_FAILURE: return "the online service's TLS certificate was not accepted";
  case ERROR_WINHTTP_CONNECTION_ERROR: return "the connection to the online service was reset";
  default: return std::string(step) + " failed (error " + std::to_string(error) + ")";
  }
}

// The Close frame and the end of the handle. A service that no longer reads could keep the frame, and the thread that closes,
// until the send limit; closing the handle ends that wait too.
class Goodbye {
public:
  explicit Goodbye(HINTERNET socket) : socket_(socket) {}

  void Say() {
    if (const PTP_TIMER timer = CreateThreadpoolTimer(&Goodbye::Expire, this, nullptr)) {
      ULARGE_INTEGER wait;
      wait.QuadPart = ULONGLONG(-kLimitMs * 10000);
      FILETIME due{wait.LowPart, wait.HighPart};
      SetThreadpoolTimer(timer, &due, 0, 0);
      // Unlike Shutdown, this keeps the handle open until the service answers, so the frame is on the wire before it closes.
      WinHttpWebSocketClose(socket_, WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS, nullptr, 0);
      SetThreadpoolTimer(timer, nullptr, 0, 0);
      WaitForThreadpoolTimerCallbacks(timer, TRUE);
      CloseThreadpoolTimer(timer);
    }
    End();
  }
  void End() {
    if (!ended_.exchange(true)) WinHttpCloseHandle(socket_);
  }

private:
  static constexpr LONGLONG kLimitMs = 1000;
  static void CALLBACK Expire(PTP_CALLBACK_INSTANCE, void* goodbye, PTP_TIMER) { static_cast<Goodbye*>(goodbye)->End(); }

  HINTERNET socket_;
  std::atomic<bool> ended_{false};
};

class WinHttpSocket final : public WebSocket {
public:
  WinHttpSocket(HINTERNET session, HINTERNET connection, HINTERNET socket)
    : session_(session), connection_(connection), socket_(socket) {}

  ~WinHttpSocket() override {
    close();
    WinHttpCloseHandle(connection_);
    WinHttpCloseHandle(session_);
  }

  bool send_text(const std::string& text) override {
    return Send(WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE, text.data(), text.size());
  }

  bool send_binary(const uint8_t* data, size_t size) override {
    return Send(WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE, data, size);
  }

  bool receive(std::string& text, bool& binary) override {
    text.clear();
    binary = false;
    std::vector<char> buffer(16 * 1024);
    for (;;) {
      DWORD read = 0;
      WINHTTP_WEB_SOCKET_BUFFER_TYPE type{};
      HINTERNET socket;
      {
        std::lock_guard<std::mutex> lock(mutex_);
        if (closed_ || !socket_) return false;
        socket = socket_;
      }
      if (WinHttpWebSocketReceive(socket, buffer.data(), DWORD(buffer.size()), &read, &type) != NO_ERROR) return false;
      if (type == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE) return false;
      binary = type == WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE || type == WINHTTP_WEB_SOCKET_BINARY_FRAGMENT_BUFFER_TYPE;
      text.append(buffer.data(), read);
      if (text.size() > 4 * 1024 * 1024) return false;
      if (type == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE || type == WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE) {
        return true;
      }
    }
  }

  void close() override {
    const HINTERNET socket = TakeHandle();
    if (!socket) return;
    Goodbye goodbye(socket);
    {
      // WinHTTP takes no Close frame while a send is in progress.
      const std::unique_lock<std::mutex> sending(send_mutex_, std::try_to_lock);
      if (sending.owns_lock()) goodbye.Say();
    }
    // Closing the handle also ends a send or a receive blocked on another thread.
    goodbye.End();
  }

private:
  bool Send(WINHTTP_WEB_SOCKET_BUFFER_TYPE type, const void* data, size_t size) {
    const std::lock_guard<std::mutex> sending(send_mutex_);
    std::unique_lock<std::mutex> lock(mutex_);
    if (!socket_ || closed_) return false;
    const HINTERNET socket = socket_;
    lock.unlock();
    if (WinHttpWebSocketSend(socket, type, const_cast<void*>(data), DWORD(size)) == NO_ERROR) return true;
    EndBrokenStream();
    return false;
  }

  // The service may hold half a message, which no other can follow; the reader ends too, and the link reconnects.
  void EndBrokenStream() {
    if (const HINTERNET socket = TakeHandle()) WinHttpCloseHandle(socket);
  }

  // Whoever takes the handle closes it; nothing starts on it any more.
  HINTERNET TakeHandle() {
    const std::lock_guard<std::mutex> lock(mutex_);
    closed_ = true;
    return std::exchange(socket_, nullptr);
  }

  std::mutex mutex_;       // the handle; never held during a transfer
  std::mutex send_mutex_;  // one message at a time
  HINTERNET session_;
  HINTERNET connection_;
  HINTERNET socket_;
  bool closed_ = false;
};

}  // namespace

std::unique_ptr<WebSocket> WebSocket::connect(const std::string& url, int timeout_ms, std::string* error) {
  WsUrl parts;
  if (!parse_ws_url(url, parts, error)) return nullptr;
  HINTERNET session = WinHttpOpen(L"SSF2TPC", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                  WINHTTP_NO_PROXY_BYPASS, 0);
  if (!session) {
    session = WinHttpOpen(L"SSF2TPC", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                              WINHTTP_NO_PROXY_BYPASS, 0);
  }
  if (!session) {
    if (error) *error = Describe("WinHTTP", GetLastError());
    return nullptr;
  }
  // Receives wait for the online service's keepalive answers (every 20 s); the link's own watchdog ends a silent socket.
  constexpr DWORD kReceiveLimitMs = 75000;
  WinHttpSetTimeouts(session, timeout_ms, timeout_ms, timeout_ms, int(kReceiveLimitMs));
  HINTERNET connection = WinHttpConnect(session, Wide(parts.host).c_str(), parts.port, 0);
  HINTERNET request = connection ? WinHttpOpenRequest(connection, L"GET", Wide(parts.path).c_str(), nullptr,
                            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                            parts.tls ? WINHTTP_FLAG_SECURE : 0)
                                   : nullptr;
  if (request) {
    DWORD answer_limit = DWORD(timeout_ms);
    WinHttpSetOption(request, WINHTTP_OPTION_RECEIVE_RESPONSE_TIMEOUT, &answer_limit, sizeof(answer_limit));
    // A service that stays silent is bounded by the receive limit, not by the response one.
    WinHttpSetOption(request, WINHTTP_OPTION_RECEIVE_TIMEOUT, &answer_limit, sizeof(answer_limit));
  }
  DWORD status = 0, size = sizeof(status);
  const bool upgraded = request && WinHttpSetOption(request, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, nullptr, 0) &&
                          WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                          WinHttpReceiveResponse(request, nullptr) &&
                          WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                              WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX);
  const DWORD failure = upgraded ? 0 : GetLastError();
  if (upgraded) {
    DWORD receive_limit = kReceiveLimitMs;
    WinHttpSetOption(request, WINHTTP_OPTION_RECEIVE_TIMEOUT, &receive_limit, sizeof(receive_limit));
  }
  HINTERNET socket = upgraded && status == 101 ? WinHttpWebSocketCompleteUpgrade(request, 0) : nullptr;
  if (request) WinHttpCloseHandle(request);
  if (!socket) {
    if (error) {
      if (!upgraded) *error = Describe("connecting to the online service", failure);
      else if (status == 429) *error = "the online service has too many connections from this address";
      else *error = "the online service answered HTTP " + std::to_string(status) + " instead of a WebSocket";
    }
    if (connection) WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);
    return nullptr;
  }
  return std::make_unique<WinHttpSocket>(session, connection, socket);
}

bool http_get(const std::string& ws_url, const std::string& path, int timeout_ms, HttpResult& out, std::string* error) {
  WsUrl parts;
  if (!parse_ws_url(ws_url, parts, error)) return false;
  HINTERNET session = WinHttpOpen(L"SSF2TPC", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                  WINHTTP_NO_PROXY_BYPASS, 0);
  if (!session) {
    if (error) *error = Describe("WinHTTP", GetLastError());
    return false;
  }
  WinHttpSetTimeouts(session, timeout_ms, timeout_ms, timeout_ms, timeout_ms);
  HINTERNET connection = WinHttpConnect(session, Wide(parts.host).c_str(), parts.port, 0);
  HINTERNET request = connection ? WinHttpOpenRequest(connection, L"GET", Wide(path).c_str(), nullptr,
                            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                            parts.tls ? WINHTTP_FLAG_SECURE : 0)
                                   : nullptr;
  DWORD status = 0, size = sizeof(status);
  bool ok = request && WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
              WinHttpReceiveResponse(request, nullptr) &&
              WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                  WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX);
  const DWORD failure = ok ? 0 : GetLastError();
  if (ok) {
    out.status = int(status);
    out.body.clear();
    char buffer[2048];
    DWORD read = 0;
    while (out.body.size() < 16 * 1024 && WinHttpReadData(request, buffer, sizeof(buffer), &read) && read) {
      out.body.append(buffer, read);
    }
  }
  if (request) WinHttpCloseHandle(request);
  if (connection) WinHttpCloseHandle(connection);
  WinHttpCloseHandle(session);
  if (!ok && error) *error = Describe("contacting the online service", failure);
  return ok;
}

}  // namespace ssf2t::online
