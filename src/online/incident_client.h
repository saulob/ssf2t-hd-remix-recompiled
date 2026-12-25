// The launcher's calls for problem reports: each one opens its own short connection to the online service, so a report
// never touches the Online page's connection, its presence or its friends, and works with Online play off. All of them
// block: run them off the UI thread.
#pragma once

#include <atomic>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "bug_report.h"
#include "online/identity.h"
#include "online/lobby_link.h"
#include "online/protocol.h"
#include "report_history.h"

namespace ssf2t::online {

struct IncidentServiceConfig {
  std::string url;
  std::string guest;     // base013 or tu023
  int build = 0;
  std::string version;   // the port version
  std::string platform;  // Windows or Linux
  std::string name = kDefaultOnlineName;
  ChannelFactory open_channel = OpenLobbyLink;
  int connect_timeout_ms = 8000;
  int call_timeout_ms = 20000;
  std::function<void(const std::string&)> log;  // never receives a receipt, a token or any report text
};

// One connection, one request at a time.
class IncidentSession {
 public:
  IncidentSession(ChannelFactory open, std::string url);
  ~IncidentSession();
  IncidentSession(const IncidentSession&) = delete;
  IncidentSession& operator=(const IncidentSession&) = delete;

  // False with the reason ("unreachable", "timeout" or what the link said) when the connection did not open.
  bool Open(int timeout_ms, std::string* why);
  // The response to the request `encode` made, or nothing with the service's error code, "timeout" or "link_lost".
  // `detail` receives what a refusal names, when it names anything; `stop` ends the wait early.
  std::optional<ServerMessage> Call(const std::function<std::string(int)>& encode, int timeout_ms, std::string* code,
                                    std::optional<std::string>* detail = nullptr, const std::atomic<bool>* stop = nullptr);
  // Waits while the connection's queue is full. False once the connection closed or `timeout_ms` passed.
  bool SendBinary(std::vector<uint8_t> bytes, int timeout_ms);
  void Close();

 private:
  ChannelFactory open_;
  std::string url_;
  std::unique_ptr<LobbyChannel> channel_;
  int next_seq_ = 1;
};

// Signs in without showing the player online, sends the report and closes. The receipt is empty from a service without
// receipts. A crash dump is only announced here: kPending means the service expects its bytes from UploadCrashDump.
BugReportReceipt FileBugReport(const IncidentServiceConfig& config, const Identity& identity, const BugReportPackage& package);

// Sends the dump a filed report announced, going on from what the service already holds. The report is safe whatever this
// comes to. kSent or kFailed; `stop` ends it early.
DumpDelivery UploadCrashDump(const IncidentServiceConfig& config, const IncidentClaim& claim, const CrashDump& dump,
                             const std::atomic<bool>& stop);

struct StatusCheck {
  bool reached = false;     // the service answered
  bool supported = true;    // false: it does not know the operation
  std::vector<IncidentStatus> statuses;
  // The reports the statuses answer for. Empty unless the service listed what it holds, so a refusal is never taken for
  // reports that are gone.
  std::vector<std::string> asked;
};
// Needs no account and no Online play: the receipts are the only proof sent. At most kMostTrackedReports are asked about.
StatusCheck FetchReportStatuses(const IncidentServiceConfig& config, const std::vector<TrackedReport>& reports);

struct SentReportRead {
  bool reached = false;
  std::optional<BugReportPackage> package;  // empty when the service no longer has the report
};
SentReportRead FetchSentReport(const IncidentServiceConfig& config, const TrackedReport& report);

// The player's answer to `report`'s open test request. Only the receipt, the answer and the two versions leave the PC.
FeedbackOutcome SendTestFeedback(const IncidentServiceConfig& config, const TrackedReport& report, const std::string& result);

}  // namespace ssf2t::online
