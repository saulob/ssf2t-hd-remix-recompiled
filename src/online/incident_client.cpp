#include "online/incident_client.h"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <thread>

namespace ssf2t::online {
namespace {

using Clock = std::chrono::steady_clock;
constexpr auto kPollInterval = std::chrono::milliseconds(5);
constexpr int kDumpAttempts = 3;
constexpr auto kDumpRetryPause = std::chrono::milliseconds(250);
// The slowest upload worth waiting for, in bytes per millisecond.
constexpr uint64_t kSlowestUpload = 16;

void Say(const IncidentServiceConfig& config, const std::string& line) {
  if (config.log) config.log(line);
}

BugReportReceipt NotSent(BugReportOutcome outcome) {
  BugReportReceipt receipt;
  receipt.outcome = outcome;
  return receipt;
}

enum class DumpStep { kDone, kRetry, kStop };

DumpStep AfterRefusal(const std::string& code) {
  return code == "not_found" || code == "bad_request" || code == "too_large" || code == "limit" ? DumpStep::kStop : DumpStep::kRetry;
}

DumpStep SendDumpOnce(const IncidentServiceConfig& config, const IncidentClaim& claim, const CrashDump& dump,
                      const std::atomic<bool>& stop) {
  if (RecheckCrashDump(dump) != DumpProblem::kNone) return DumpStep::kStop;
  IncidentSession session(config.open_channel, config.url);
  if (!session.Open(config.connect_timeout_ms, nullptr)) return DumpStep::kRetry;
  std::string code;
  const auto begun = session.Call([&](int seq) { return EncodeIncidentDump(seq, claim); }, config.call_timeout_ms, &code);
  if (!begun) return AfterRefusal(code);
  if (begun->dump_bytes != int64_t(dump.bytes) || begun->dump_stored < 0 || begun->dump_stored > begun->dump_bytes) return DumpStep::kStop;
  if (begun->dump_complete) return DumpStep::kDone;
  std::ifstream in(dump.file, std::ios::binary);
  in.seekg(std::streamoff(begun->dump_stored));
  const uint64_t left = dump.bytes - uint64_t(begun->dump_stored);
  std::string part;
  for (uint64_t sent = 0; sent < left; sent += part.size()) {
    if (stop) return DumpStep::kStop;
    part.resize(size_t(std::min<uint64_t>(kDumpChunkBytes, left - sent)));
    if (!in.read(part.data(), std::streamsize(part.size()))) return DumpStep::kStop;
    if (!session.SendBinary(IncidentDumpFrame(part), config.call_timeout_ms)) return DumpStep::kRetry;
  }
  if (RecheckCrashDump(dump) != DumpProblem::kNone) return DumpStep::kStop;
  const int timeout_ms = config.call_timeout_ms + int(left / kSlowestUpload);
  if (session.Call([&](int seq) { return EncodeIncidentDumpEnd(seq, claim); }, timeout_ms, &code, nullptr, &stop)) return DumpStep::kDone;
  return stop ? DumpStep::kStop : AfterRefusal(code);
}

}  // namespace

IncidentSession::IncidentSession(ChannelFactory open, std::string url) : open_(std::move(open)), url_(std::move(url)) {}

IncidentSession::~IncidentSession() { Close(); }

bool IncidentSession::Open(int timeout_ms, std::string* why) {
  channel_ = open_(url_);
  if (!channel_) {
    if (why) *why = "unreachable";
    return false;
  }
  const auto deadline = Clock::now() + std::chrono::milliseconds(timeout_ms);
  ChannelEvent event;
  while (Clock::now() < deadline) {
    while (channel_->Poll(event)) {
      if (event.kind == ChannelEvent::Kind::kOpen) return true;
      if (event.kind == ChannelEvent::Kind::kClosed) {
        if (why) *why = event.text.empty() ? "unreachable" : event.text;
        return false;
      }
    }
    std::this_thread::sleep_for(kPollInterval);
  }
  if (why) *why = "timeout";
  return false;
}

std::optional<ServerMessage> IncidentSession::Call(const std::function<std::string(int)>& encode, int timeout_ms, std::string* code,
                                                   std::optional<std::string>* detail, const std::atomic<bool>* stop) {
  if (!channel_) {
    if (code) *code = "link_lost";
    return std::nullopt;
  }
  const int seq = next_seq_++;
  channel_->Send(encode(seq));
  const auto deadline = Clock::now() + std::chrono::milliseconds(timeout_ms);
  ChannelEvent event;
  while (Clock::now() < deadline && !(stop && *stop)) {
    while (channel_->Poll(event)) {
      if (event.kind == ChannelEvent::Kind::kClosed) {
        if (code) *code = "link_lost";
        return std::nullopt;
      }
      if (event.kind != ChannelEvent::Kind::kText) continue;
      std::optional<ServerMessage> message = DecodeServerMessage(event.text);
      if (!message || message->kind != ServerMessage::Kind::kResponse || message->seq != seq) continue;
      if (message->code != "ok") {
        if (code) *code = message->code;
        if (detail) *detail = message->detail;
        return std::nullopt;
      }
      return message;
    }
    std::this_thread::sleep_for(kPollInterval);
  }
  if (code) *code = "timeout";
  return std::nullopt;
}

bool IncidentSession::SendBinary(std::vector<uint8_t> bytes, int timeout_ms) {
  const auto deadline = Clock::now() + std::chrono::milliseconds(timeout_ms);
  ChannelEvent event;
  while (channel_ && Clock::now() < deadline) {
    if (channel_->SendBinary(std::move(bytes))) return true;
    while (channel_->Poll(event)) {
      if (event.kind == ChannelEvent::Kind::kClosed) return false;
    }
    std::this_thread::sleep_for(kPollInterval);
  }
  return false;
}

void IncidentSession::Close() {
  if (!channel_) return;
  channel_->Close();
  channel_.reset();
}

BugReportReceipt FileBugReport(const IncidentServiceConfig& config, const Identity& identity, const BugReportPackage& package) {
  if (!identity.ok()) {
    Say(config, "Bug report: no online identity (" + identity.error + ")");
    return NotSent(BugReportOutcome::kServiceError);
  }
  IncidentSession session(config.open_channel, config.url);
  std::string why;
  if (!session.Open(config.connect_timeout_ms, &why)) {
    Say(config, "Bug report: no connection (" + why + ")");
    return NotSent(BugReportOutcome::kUnreachable);
  }
  HelloFields hello;
  hello.guest = config.guest;
  hello.build = config.build;
  hello.player = identity.player_id;
  hello.token = identity.token;
  hello.name = CleanOnlineName(config.name);
  hello.version = config.version;
  hello.platform = config.platform;
  hello.presence = false;
  std::string code;
  const std::optional<ServerMessage> greeted =
      session.Call([&](int seq) { return EncodeHello(seq, hello); }, config.connect_timeout_ms, &code);
  if (!greeted) {
    Say(config, "Bug report: sign-in refused (" + code + ")");
    return NotSent(BugReportOutcomeOf(code));
  }
  if (!greeted->capabilities || !greeted->capabilities->bug_reports) {
    Say(config, "Bug report: the service takes no reports");
    return NotSent(BugReportOutcome::kNotSupported);
  }
  DumpDelivery delivery = package.dump_left_out ? DumpDelivery::kLeftOut : DumpDelivery::kNone;
  std::optional<IncidentDump> announced;
  if (package.crash_dump) {
    const CrashDump& dump = *package.crash_dump;
    if (!greeted->capabilities->crash_dumps) {
      delivery = DumpDelivery::kNotTaken;
    } else if (RecheckCrashDump(dump) != DumpProblem::kNone) {
      delivery = DumpDelivery::kUnusable;
    } else {
      delivery = DumpDelivery::kPending;
      announced = IncidentDump{CrashDumpName(dump.log), dump.bytes};
    }
  }
  const IncidentFields fields = BugReportRequestFields(package);
  const std::optional<ServerMessage> answer =
      session.Call([&](int seq) { return EncodeIncidentFile(seq, fields, announced); }, config.call_timeout_ms, &code);
  session.Close();
  if (!answer) {
    Say(config, "Bug report: not accepted (" + code + ")");
    return NotSent(BugReportOutcomeOf(code));
  }
  if (!IsTicket(answer->incident_ticket)) return NotSent(BugReportOutcome::kServiceError);
  Say(config, "Bug report: sent as " + answer->incident_ticket);
  BugReportReceipt receipt;
  receipt.outcome = BugReportOutcome::kSent;
  receipt.ticket = answer->incident_ticket;
  receipt.credential = IsReceipt(answer->incident_receipt) ? answer->incident_receipt : std::string();
  receipt.submitted_at = answer->incident_submitted_at;
  receipt.dump = delivery;
  if (announced && (answer->dump_answer != "expected" || receipt.credential.empty())) receipt.dump = DumpDelivery::kNotTaken;
  return receipt;
}

DumpDelivery UploadCrashDump(const IncidentServiceConfig& config, const IncidentClaim& claim, const CrashDump& dump,
                             const std::atomic<bool>& stop) {
  DumpStep step = DumpStep::kRetry;
  for (int attempt = 0; attempt < kDumpAttempts && step == DumpStep::kRetry && !stop; ++attempt) {
    std::this_thread::sleep_for(kDumpRetryPause * attempt);
    step = SendDumpOnce(config, claim, dump, stop);
  }
  const bool sent = step == DumpStep::kDone;
  Say(config, "Bug report: crash dump of " + claim.ticket + (sent ? " uploaded" : " not uploaded"));
  return sent ? DumpDelivery::kSent : DumpDelivery::kFailed;
}

StatusCheck FetchReportStatuses(const IncidentServiceConfig& config, const std::vector<TrackedReport>& reports) {
  StatusCheck check;
  std::vector<IncidentClaim> claims;
  for (size_t i = 0; i < std::min(reports.size(), kMostTrackedReports); ++i) claims.push_back({reports[i].ticket, reports[i].receipt});
  if (claims.empty()) return check;
  IncidentSession session(config.open_channel, config.url);
  if (!session.Open(config.connect_timeout_ms, nullptr)) return check;
  std::string code;
  const std::optional<ServerMessage> answer =
      session.Call([&](int seq) { return EncodeIncidentStatus(seq, claims); }, config.call_timeout_ms, &code);
  session.Close();
  if (!answer) {
    check.reached = code != "timeout" && code != "link_lost";
    check.supported = code != "bad_request";
    return check;
  }
  check.reached = true;
  if (answer->incident_statuses) {
    check.statuses = *answer->incident_statuses;
    for (const IncidentClaim& claim : claims) check.asked.push_back(claim.ticket);
  }
  return check;
}

SentReportRead FetchSentReport(const IncidentServiceConfig& config, const TrackedReport& report) {
  SentReportRead read;
  IncidentSession session(config.open_channel, config.url);
  if (!session.Open(config.connect_timeout_ms, nullptr)) return read;
  std::string code;
  const std::optional<ServerMessage> answer = session.Call(
      [&](int seq) { return EncodeIncidentRead(seq, {report.ticket, report.receipt}); }, config.call_timeout_ms, &code);
  session.Close();
  if (!answer) {
    read.reached = code == "not_found";
    return read;
  }
  read.reached = true;
  if (answer->incident_report) read.package = SentReportOf(*answer->incident_report);
  return read;
}

FeedbackOutcome SendTestFeedback(const IncidentServiceConfig& config, const TrackedReport& report, const std::string& result) {
  IncidentSession session(config.open_channel, config.url);
  std::string code = "unreachable";
  std::optional<std::string> detail;
  std::optional<ServerMessage> answer;
  if (session.Open(config.connect_timeout_ms, nullptr)) {
    const IncidentFeedback feedback{{report.ticket, report.receipt}, report.status_updated_at, result, config.version, config.guest};
    answer = session.Call([&](int seq) { return EncodeIncidentFeedback(seq, feedback); }, config.call_timeout_ms, &code, &detail);
    session.Close();
  }
  if (answer) code = answer->code;
  Say(config, "Bug report: answer to the test request of " + report.ticket + " (" + code + ")");
  return FeedbackOutcomeOf(code, detail.has_value(), answer && answer->test_feedback == result);
}

}  // namespace ssf2t::online
