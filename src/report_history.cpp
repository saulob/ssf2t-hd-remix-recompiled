#include "report_history.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <system_error>
#include <utility>

#include "bug_report.h"
#include "localization/ui_text.h"
#include "updater/json.h"

namespace ssf2t {
namespace fs = std::filesystem;
namespace json = trg::update::json;
namespace {

constexpr int kHistoryVersion = 1;
constexpr size_t kPreviewCharacters = 60;

constexpr std::string_view kStatuses[][2] = {
    {"new", "New"},
    {"investigating", "Investigating"},
    {kAwaitingPlayerTest, "Awaiting player test"},
    {"fixed", "Fixed"},
    {"cannot_reproduce", "Cannot reproduce"},
    {"duplicate", "Duplicate"},
    {"not_a_bug", "Not a bug"},
    {"closed", "Closed"},
};

std::string KnownFeedback(std::string_view feedback) {
  return feedback == kTestFixed || feedback == kTestNotFixed ? std::string(feedback) : std::string();
}

std::string KnownDumpState(std::string_view state) {
  return state == kDumpPending || state == kDumpSent || state == kDumpNotSent ? std::string(state) : std::string();
}

// v0.4.0 drops a report whose status it does not know, receipt included, when it saves; such a status is saved as one it
// knows, with the real one in current_status.
std::string_view SavedStatus(std::string_view status) { return status == kAwaitingPlayerTest ? "investigating" : status; }

TrackedReport* Find(std::vector<TrackedReport>& reports, std::string_view ticket) {
  const auto found = std::find_if(reports.begin(), reports.end(), [&](const TrackedReport& r) { return r.ticket == ticket; });
  return found == reports.end() ? nullptr : &*found;
}

std::string StringOf(const json::Value& entry, const char* key) {
  const json::Value* value = entry.Find(key);
  return value && value->IsString() ? value->AsString() : std::string();
}

int64_t IntOf(const json::Value& entry, const char* key) {
  const json::Value* value = entry.Find(key);
  return value && value->IsNumber() ? value->AsInt64().value_or(0) : 0;
}

bool BoolOf(const json::Value& entry, const char* key, bool missing = false) {
  const json::Value* value = entry.Find(key);
  return value && value->IsBool() ? value->AsBool() : missing;
}

void AppendField(std::string& out, const char* key, const std::string& value) {
  out += std::string("\"") + key + "\":" + online::JsonQuote(value) + ",";
}

std::string EntryJson(const TrackedReport& report) {
  std::string out = "{";
  AppendField(out, "ticket", report.ticket);
  AppendField(out, "receipt", report.receipt);
  out += "\"submitted_at\":" + std::to_string(report.submitted_at) + ",";
  AppendField(out, "description", report.description);
  AppendField(out, "log_file", report.log_file);
  AppendField(out, "launcher_version", report.launcher_version);
  AppendField(out, "guest", report.guest);
  AppendField(out, "platform", report.platform);
  AppendField(out, "operating_system", report.operating_system);
  AppendField(out, "status", std::string(SavedStatus(report.status)));
  if (SavedStatus(report.status) != report.status) AppendField(out, "current_status", report.status);
  out += "\"status_updated_at\":" + std::to_string(report.status_updated_at) + ",";
  AppendField(out, "fixed_version", report.fixed_version);
  AppendField(out, "player_message", report.player_message);
  out += std::string("\"unseen\":") + (report.unseen ? "true" : "false") + ",";
  out += std::string("\"message_unseen\":") + (report.message_unseen ? "true" : "false") + ",";
  AppendField(out, "test_feedback", report.test_feedback);
  out += "\"test_feedback_revision\":" + std::to_string(report.test_feedback_revision) + ",";
  if (!report.crash_dump.empty()) AppendField(out, "crash_dump", report.crash_dump);
  out += std::string("\"removed\":") + (report.removed ? "true" : "false") + "}";
  return out;
}

TrackedReport EntryOf(const json::Value& entry) {
  TrackedReport report;
  report.ticket = StringOf(entry, "ticket");
  report.receipt = StringOf(entry, "receipt");
  report.submitted_at = IntOf(entry, "submitted_at");
  report.description = StringOf(entry, "description");
  report.log_file = StringOf(entry, "log_file");
  report.launcher_version = StringOf(entry, "launcher_version");
  report.guest = StringOf(entry, "guest");
  report.platform = StringOf(entry, "platform");
  report.operating_system = StringOf(entry, "operating_system");
  report.status = StringOf(entry, "status");
  const std::string current = StringOf(entry, "current_status");
  if (ReportStatusText(current) && SavedStatus(current) == report.status) report.status = current;
  // Its receipt matters more than a status this version cannot name.
  if (!ReportStatusText(report.status)) report.status = "new";
  report.status_updated_at = IntOf(entry, "status_updated_at");
  report.fixed_version = StringOf(entry, "fixed_version");
  report.player_message = StringOf(entry, "player_message");
  report.unseen = BoolOf(entry, "unseen");
  report.message_unseen = !report.player_message.empty() && BoolOf(entry, "message_unseen", report.unseen);
  report.test_feedback = KnownFeedback(StringOf(entry, "test_feedback"));
  report.test_feedback_revision = report.test_feedback.empty() ? 0 : IntOf(entry, "test_feedback_revision");
  report.crash_dump = KnownDumpState(StringOf(entry, "crash_dump"));
  report.removed = BoolOf(entry, "removed");
  return report;
}

void NewestFirst(std::vector<TrackedReport>& reports) {
  std::stable_sort(reports.begin(), reports.end(),
                   [](const TrackedReport& a, const TrackedReport& b) { return a.submitted_at > b.submitted_at; });
  if (reports.size() > kMostTrackedReports) reports.resize(kMostTrackedReports);
}

void SetAside(const fs::path& file) {
  fs::path damaged = file;
  damaged += ".damaged";
  std::error_code ec;
  fs::rename(file, damaged, ec);
}

}  // namespace

PlayerTest PlayerTestOf(const TrackedReport& report) {
  if (report.status != kAwaitingPlayerTest) return PlayerTest::kNone;
  if (report.test_feedback_revision != report.status_updated_at) return PlayerTest::kAwaitingAnswer;
  if (report.test_feedback == kTestFixed) return PlayerTest::kConfirmedFixed;
  return report.test_feedback == kTestNotFixed ? PlayerTest::kStillHappening : PlayerTest::kAwaitingAnswer;
}

const char* ReportStatusText(std::string_view status) {
  const auto found = std::find_if(std::begin(kStatuses), std::end(kStatuses), [&](const auto& pair) { return pair[0] == status; });
  return found == std::end(kStatuses) ? nullptr : (*found)[1].data();
}

const char* ReportDumpText(const TrackedReport& report, bool uploading) {
  if (report.crash_dump.empty()) return nullptr;
  if (report.crash_dump == kDumpSent) return "Sent";
  if (report.crash_dump == kDumpNotSent) return "Not sent";
  return uploading ? "Uploading..." : "The upload did not finish";
}

std::string ReportStatusLine(const TrackedReport& report) {
  if (report.status == "fixed" && !report.fixed_version.empty()) return std::string(Tr("Fixed in version")) + " " + report.fixed_version;
  const char* text = ReportStatusText(report.status);
  return text ? Tr(text) : report.status;
}

std::string ReportPreview(std::string_view description) {
  std::string line(description.substr(0, BytesOfCharacters(description, kPreviewCharacters)));
  std::replace(line.begin(), line.end(), '\n', ' ');
  return line.size() < description.size() ? line + "..." : line;
}

std::string ReportHistory::Dump() const {
  std::string list;
  for (const TrackedReport& report : reports_) list += (list.empty() ? "" : ",") + EntryJson(report);
  return "{\"version\":" + std::to_string(kHistoryVersion) + ",\"reports\":[" + list + "]}";
}

void ReportHistory::Load() {
  reports_.clear();
  std::error_code ec;
  if (!fs::exists(file_, ec)) return;
  std::string text;
  {
    // Closed before parsing: Windows cannot rename a damaged file while this stream holds it.
    std::ifstream in(file_, std::ios::binary);
    text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  }
  const std::optional<json::Value> root = json::Parse(text);
  const json::Value* list = root && root->IsObject() ? root->Find("reports") : nullptr;
  if (!list || !list->IsArray()) {
    SetAside(file_);
    return;
  }
  for (const json::Value& entry : list->AsArray()) {
    if (!entry.IsObject()) continue;
    TrackedReport report = EntryOf(entry);
    if (IsTicket(report.ticket) && IsReceipt(report.receipt)) reports_.push_back(std::move(report));
  }
  NewestFirst(reports_);
}

bool ReportHistory::Save() const {
  std::error_code ec;
  fs::create_directories(file_.parent_path(), ec);
  fs::path temporary = file_;
  temporary += ".new";
  {
    std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
    out << Dump();
    out.flush();
    if (!out) {
      out.close();
      fs::remove(temporary, ec);
      return false;
    }
  }
  fs::permissions(temporary, fs::perms::owner_read | fs::perms::owner_write, ec);
  fs::rename(temporary, file_, ec);
  if (!ec) return true;
  std::error_code ignored;
  fs::remove(temporary, ignored);
  return false;
}

bool ReportHistory::HasUnseen() const {
  return std::any_of(reports_.begin(), reports_.end(), [](const TrackedReport& report) { return report.unseen; });
}

bool ReportHistory::HasUnseenMessage() const {
  return std::any_of(reports_.begin(), reports_.end(), [](const TrackedReport& report) { return report.message_unseen; });
}

std::string ReportHistory::NextUnseen() const {
  const TrackedReport* best = nullptr;
  for (const TrackedReport& report : reports_) {
    if (!report.unseen && !report.message_unseen) continue;
    const bool better = !best || (report.message_unseen && !best->message_unseen) ||
                        (report.message_unseen == best->message_unseen && report.status_updated_at > best->status_updated_at);
    if (better) best = &report;
  }
  return best ? best->ticket : std::string();
}

bool ReportHistory::Add(TrackedReport report) {
  Remove(report.ticket);
  reports_.push_back(std::move(report));
  NewestFirst(reports_);
  return Save();
}

bool ReportHistory::Apply(const std::vector<online::IncidentStatus>& statuses, const std::vector<std::string>& asked) {
  bool changed = false;
  for (const online::IncidentStatus& status : statuses) {
    TrackedReport* found = Find(reports_, status.ticket);
    if (!found) continue;
    if (std::exchange(found->removed, false)) changed = true;
    if (!ReportStatusText(status.status)) continue;
    // The service's own record of an answer, as after a reply that never arrived here; an absent one erases nothing.
    const std::string feedback = KnownFeedback(status.test_feedback);
    if (status.status == kAwaitingPlayerTest && !feedback.empty() &&
        (found->test_feedback != feedback || found->test_feedback_revision != status.updated_at)) {
      found->test_feedback = feedback;
      found->test_feedback_revision = status.updated_at;
      changed = true;
    }
    if (found->status == status.status && found->status_updated_at == status.updated_at &&
        found->fixed_version == status.fixed_version && found->player_message == status.player_message) {
      continue;
    }
    // The real status of a report v0.4.0 saved under the status it knows is no update.
    const bool restored = found->status_updated_at == status.updated_at && found->status == SavedStatus(status.status) &&
                          found->fixed_version == status.fixed_version && found->player_message == status.player_message;
    if (found->player_message != status.player_message) found->message_unseen = !status.player_message.empty();
    found->status = status.status;
    found->status_updated_at = status.updated_at;
    found->fixed_version = status.fixed_version;
    found->player_message = status.player_message;
    found->unseen = found->unseen || !restored;
    changed = true;
  }
  for (const std::string& ticket : asked) {
    const bool answered = std::any_of(statuses.begin(), statuses.end(),
                                      [&](const online::IncidentStatus& status) { return status.ticket == ticket; });
    TrackedReport* found = Find(reports_, ticket);
    if (answered || !found || found->removed) continue;
    found->removed = true;
    changed = true;
  }
  return changed;
}

bool ReportHistory::RecordTestFeedback(std::string_view ticket, int64_t revision, std::string_view result) {
  const std::string feedback = KnownFeedback(result);
  TrackedReport* found = Find(reports_, ticket);
  if (feedback.empty() || !found || found->status != kAwaitingPlayerTest || found->status_updated_at != revision) return false;
  found->test_feedback = feedback;
  found->test_feedback_revision = revision;
  return true;
}

bool ReportHistory::RecordCrashDump(std::string_view ticket, std::string_view state) {
  TrackedReport* found = Find(reports_, ticket);
  const std::string known = KnownDumpState(state);
  if (!found || known.empty() || found->crash_dump == known) return false;
  found->crash_dump = known;
  return true;
}

bool ReportHistory::MarkSeen(std::string_view ticket) {
  TrackedReport* found = Find(reports_, ticket);
  if (!found || (!found->unseen && !found->message_unseen)) return false;
  found->unseen = false;
  found->message_unseen = false;
  return true;
}

bool ReportHistory::Remove(std::string_view ticket) {
  return std::erase_if(reports_, [&](const TrackedReport& r) { return r.ticket == ticket; }) > 0;
}

}  // namespace ssf2t
