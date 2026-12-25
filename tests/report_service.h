// A scripted report service for the My reports suites: it answers in memory, on whatever thread calls. Nothing is sent.
#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "online/incident_client.h"
#include "report_history.h"
#include "updater/json.h"

namespace report_test {

namespace json = trg::update::json;
using namespace ssf2t;

inline const std::string kReceipt(64, 'b');

class Service : public std::enable_shared_from_this<Service> {
 public:
  // The members after the code, "!" and a code for a refusal, or "?" for an answer that never arrives.
  using Reply = std::function<std::string(const json::Value& frame)>;
  // Takes a binary message; false ends its connection.
  using Bytes = std::function<bool(const std::vector<uint8_t>& frame)>;

  std::atomic<bool> down{false};    // no connection opens
  std::atomic<bool> held{false};    // connections open once this is false
  std::atomic<bool> silent{false};  // requests are taken and never answered
  std::atomic<int> opened{0};

  void On(const std::string& op, Reply reply) {
    const std::lock_guard lock(mutex_);
    replies_[op] = std::move(reply);
  }
  void OnBytes(Bytes take) {
    const std::lock_guard lock(mutex_);
    bytes_ = std::move(take);
  }
  // The answer to incident.status: one entry per report, as JSON objects.
  void Statuses(const std::string& entries) {
    On("incident.status", [entries](const json::Value&) { return ",\"reports\":[" + entries + "]"; });
  }
  std::vector<std::string> Sent(const std::string& op) const {
    const std::lock_guard lock(mutex_);
    std::vector<std::string> found;
    for (const std::string& frame : sent_) {
      if (frame.find("\"op\":\"" + op + "\"") != std::string::npos) found.push_back(frame);
    }
    return found;
  }

  online::IncidentServiceConfig Config(int timeout_ms = 5000) {
    online::IncidentServiceConfig config;
    config.url = "ws://127.0.0.1:1/";
    config.guest = "tu023";
    config.build = 4;
    config.version = "0.4.1";
    config.platform = "Windows";
    config.connect_timeout_ms = timeout_ms;
    config.call_timeout_ms = timeout_ms;
    config.open_channel = [service = shared_from_this()](const std::string&) -> std::unique_ptr<online::LobbyChannel> {
      return std::make_unique<Channel>(service);
    };
    return config;
  }

 private:
  class Channel final : public online::LobbyChannel {
   public:
    explicit Channel(std::shared_ptr<Service> service) : service_(std::move(service)) {}

    bool Poll(online::ChannelEvent& out) override {
      if (!greeted_) {
        if (service_->held) return false;
        greeted_ = true;
        ++service_->opened;
        out.kind = service_->down ? online::ChannelEvent::Kind::kClosed : online::ChannelEvent::Kind::kOpen;
        out.text = service_->down ? "unreachable" : "";
        return true;
      }
      if (lost_) {
        out.kind = online::ChannelEvent::Kind::kClosed;
        out.text = "lost";
        return true;
      }
      if (reply_.empty()) return false;
      out.kind = online::ChannelEvent::Kind::kText;
      out.text = std::exchange(reply_, {});
      return true;
    }
    void Send(const std::string& text) override {
      if (!lost_) reply_ = service_->Answer(text);
    }
    bool SendBinary(std::vector<uint8_t>&& bytes) override {
      if (!lost_) lost_ = !service_->Take(bytes);
      return !lost_;
    }
    void Close() override {}

   private:
    std::shared_ptr<Service> service_;
    std::string reply_;
    bool greeted_ = false;
    bool lost_ = false;
  };

  bool Take(const std::vector<uint8_t>& bytes) {
    const std::lock_guard lock(mutex_);
    return bytes_ && bytes_(bytes);
  }

  std::string Answer(const std::string& text) {
    const std::lock_guard lock(mutex_);
    sent_.push_back(text);
    const std::optional<json::Value> frame = json::Parse(text);
    if (silent || !frame || !frame->IsObject()) return {};
    const auto found = replies_.find(frame->Find("op")->AsString());
    const std::string answer = found == replies_.end() ? "!bad_request" : found->second(*frame);
    if (answer == "?") return {};
    const bool refused = answer.starts_with("!");
    return "{\"re\":" + std::to_string(frame->Find("seq")->AsInt64().value_or(0)) + ",\"code\":\"" +
           (refused ? answer.substr(1) : "ok") + "\"" + (refused ? "" : answer) + "}";
  }

  mutable std::mutex mutex_;
  std::map<std::string, Reply> replies_;
  Bytes bytes_;
  std::vector<std::string> sent_;
};

inline TrackedReport Report(const std::string& ticket, int64_t submitted_at) {
  TrackedReport report;
  report.ticket = ticket;
  report.receipt = kReceipt;
  report.submitted_at = submitted_at;
  report.status_updated_at = submitted_at;
  report.description = "It froze at the title screen";
  report.log_file = "ssf2t_hd_remix_010.log";
  report.launcher_version = "0.4.0";
  report.guest = "tu023";
  report.platform = "Windows";
  report.operating_system = "Windows 11";
  return report;
}

inline online::IncidentStatus Status(const std::string& ticket, const std::string& status, int64_t at, const std::string& message = {},
                                     const std::string& feedback = {}) {
  online::IncidentStatus out;
  out.ticket = ticket;
  out.status = status;
  out.updated_at = at;
  out.player_message = message;
  out.test_feedback = feedback;
  return out;
}

inline std::string StatusJson(const online::IncidentStatus& status) {
  return "{\"ticket\":\"" + status.ticket + "\",\"status\":\"" + status.status + "\",\"status_updated_at\":" +
         std::to_string(status.updated_at) + ",\"player_message\":\"" + status.player_message + "\"" +
         (status.test_feedback.empty() ? "" : ",\"test_feedback\":\"" + status.test_feedback + "\"") + "}";
}

inline const TrackedReport* Find(const ReportHistory& history, const std::string& ticket) {
  for (const TrackedReport& report : history.reports()) {
    if (report.ticket == ticket) return &report;
  }
  return nullptr;
}

}  // namespace report_test
