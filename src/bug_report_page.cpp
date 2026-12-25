#include "bug_report_page.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <thread>
#include <utility>

#include <imgui.h>

#include "localization/active_language.h"
#include "localization/ui_text.h"
#include "online/identity.h"
#include "page_margin.h"
#include "platform.h"
#include "trg/platform.h"

namespace ssf2t {
namespace {

constexpr float kDescriptionHeight = 112.0f;
constexpr float kPreviewHeight = 300.0f;
constexpr float kSentReportHeight = 300.0f;
constexpr float kCardPadding = 12.0f;
constexpr float kCardRounding = 12.0f;
constexpr float kDetailGap = 8.0f;
constexpr float kActionShare = 0.4f;
constexpr float kFactLabelShare = 0.28f, kFactLabelMin = 130.0f, kFactLabelMax = 220.0f;
constexpr float kRefreshPadding = 16.0f;
constexpr float kHeaderRoom = 140.0f;
constexpr float kScrollRatio = 0.1f;
constexpr float kMessagePadding = 12.0f, kMessageBar = 4.0f, kMessageRounding = 8.0f, kMessageGap = 6.0f;
constexpr float kMessageTint = 0.12f, kMessageBorderQuiet = 0.45f, kBadgePadding = 8.0f;
constexpr float kMarkerDot = 3.5f, kMarkerGap = 6.0f;
constexpr float kAlertTint = 0.16f, kAlertFlashTint = 0.5f, kAlertFlashSeconds = 0.9f;
constexpr char kDot[] = " \xC2\xB7 ";

constexpr char kPrivacyHeadline[] = "No personal user data is intentionally included.";
constexpr char kPrivacyNote[] =
    "Before anything is sent, the launcher takes addresses, user and computer names, private folders, passwords, "
    "online secrets and other players' details out of the selected log. Automatic filtering cannot promise to catch "
    "everything, so open the preview if you want to check what goes out.";
constexpr char kDumpPurpose[] =
    "A crash dump records what each thread of the game was doing when it crashed, which helps the developer find the "
    "cause. It is sent only if you turn this on, and only with this report.";
constexpr char kDumpPrivacy[] =
    "It is a technical file that the privacy filter cannot check. It leaves out the game's full memory, your files and "
    "folder names in module paths, but it could still hold small pieces of private data. Only the developer can download it.";

int KeepDescriptionShort(ImGuiInputTextCallbackData* data) {
  const size_t keep = BytesOfCharacters(std::string_view(data->Buf, size_t(data->BufTextLen)), kMostDescriptionCharacters);
  if (keep < size_t(data->BufTextLen)) data->DeleteChars(int(keep), data->BufTextLen - int(keep));
  return 0;
}

std::string DateText(int64_t milliseconds) {
  return LogDateText(std::time_t(milliseconds / 1000), localization::PortugueseBrazilSelected());
}

std::string LogDetails(const GameLog& log) {
  return LogDateText(log.written, localization::PortugueseBrazilSelected()) + kDot + LogSizeText(log.bytes);
}

void WarningText(trg::Ui& ui, const char* text) {
  ImGui::PushStyleColor(ImGuiCol_Text, ui.theme().warn_dot);
  ImGui::TextWrapped("%s", Tr(text));
  ImGui::PopStyleColor();
}

void AccentText(trg::Ui& ui, const char* text) {
  ImGui::PushStyleColor(ImGuiCol_Text, ui.theme().accent);
  ImGui::TextUnformatted(Tr(text));
  ImGui::PopStyleColor();
}

// The session's role, and beside it the crash its own log recorded.
void LogStatusLine(trg::Ui& ui, const GameLog& log) {
  const char* role = LogRoleText(log.role);
  if (!role && !log.crashed) return;
  ImGui::PushFont(nullptr, trg::layout::kTextHelp);
  if (role) AccentText(ui, role);
  if (log.crashed) {
    if (role) ImGui::SameLine(0.0f, ImGui::GetStyle().ItemSpacing.x * 2.0f);
    ImGui::PushStyleColor(ImGuiCol_Text, ui.theme().warn_dot);
    ImGui::TextUnformatted(Tr("Crash detected"));
    ImGui::PopStyleColor();
  }
  ImGui::PopFont();
}

std::string GuestLabel(const std::string& guest) {
  return guest == online::kGuestTu023 ? "Title Update 0.0.2.3" : guest == online::kGuestBase013 ? "Original 0.0.1.3" : guest;
}

void HelpLine(const ImVec4& color, const std::string& text, bool wrap = false) {
  ImGui::PushFont(nullptr, trg::layout::kTextHelp);
  ImGui::PushStyleColor(ImGuiCol_Text, color);
  if (wrap) ImGui::PushTextWrapPos(0.0f);
  ImGui::TextUnformatted(text.c_str());
  if (wrap) ImGui::PopTextWrapPos();
  ImGui::PopStyleColor();
  ImGui::PopFont();
}

// "New reply" has its own marker under this line.
std::string StatusText(const TrackedReport& report) {
  const char* note = report.removed ? "No longer available"
                     : report.unseen && !report.message_unseen ? "Updated"
                                                               : nullptr;
  return ReportStatusLine(report) + (note ? kDot + std::string(Tr(note)) : std::string());
}

ImU32 Tint(const ImVec4& color, float alpha) {
  return ImGui::GetColorU32(ImVec4(color.x, color.y, color.z, color.w * alpha));
}

ImVec4 AlertedColor(const ImVec4& color, const ImVec4& alert, double seconds) {
  const float flash = std::max(0.0f, 1.0f - float(seconds) / kAlertFlashSeconds);
  const float t = kAlertTint + (kAlertFlashTint - kAlertTint) * flash;
  return ImVec4(color.x + (alert.x - color.x) * t, color.y + (alert.y - color.y) * t, color.z + (alert.z - color.z) * t,
                color.w);
}

float Snapped(const trg::Ui& ui, float value) { return std::floor(value * ui.pixel_ratio()) / ui.pixel_ratio(); }

// Drawn on the layer behind the report's content, which is only measured once it has been laid out.
void DrawCardFrame(trg::Ui& ui, const ImVec2& min, const ImVec2& max) {
  const trg::Theme& theme = ui.theme();
  const float line = trg::layout::PanelBorderWidth(ui.scale() * ui.pixel_ratio()) / ui.pixel_ratio();
  const float rounding = kCardRounding * ui.scale();
  const ImVec2 outer(Snapped(ui, min.x), Snapped(ui, min.y)), outer_end(Snapped(ui, max.x), Snapped(ui, max.y));
  const ImVec2 inner(outer.x + line, outer.y + line), inner_end(outer_end.x - line, outer_end.y - line);
  ImDrawList* draw = ImGui::GetWindowDrawList();
  draw->AddRectFilled(outer, outer_end, Tint(theme.border_panel, 1.0f), rounding);
  draw->AddRectFilled(inner, inner_end, Tint(theme.panel, 1.0f), rounding - line);
  draw->AddRectFilled(inner, inner_end, Tint(theme.frame, 0.35f), rounding - line);
}

void KeepInView(float top, float scale) {
  const ImGuiWindow* window = CurrentWindow();
  if (top < window->InnerRect.Min.y || top > window->InnerRect.Max.y - kHeaderRoom * scale) ImGui::SetScrollHereY(kScrollRatio);
}

// The report's name, a line of what it says, its status and date; the button that closes it sits beside them.
void DrawCardSummary(trg::Ui& ui, const TrackedReport& report, std::string& toggled) {
  const float scale = ui.scale();
  const ImGuiStyle& style = ImGui::GetStyle();
  const float room = ImGui::GetContentRegionAvail().x;
  const float action = std::min(trg::layout::ControlColumnWidth(room, scale), room * kActionShare);
  if (!ImGui::BeginTable("##summary", 2, ImGuiTableFlags_SizingStretchProp)) return;
  ImGui::TableSetupColumn("summary", ImGuiTableColumnFlags_WidthStretch, 1.0f);
  ImGui::TableSetupColumn("action", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_NoResize, action);
  ImGui::TableNextRow();
  ImGui::TableSetColumnIndex(0);
  const float top = ImGui::GetCursorPosY();
  ImGui::PushFont(ui.fonts().semibold, trg::layout::kTextLabel);
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(style.ItemSpacing.x, trg::layout::kLabelGap * scale));
  ImGui::TextUnformatted(report.ticket.c_str());
  ImGui::PopStyleVar();
  ImGui::PopFont();
  HelpLine(ui.theme().dim, ReportPreview(report.description), true);
  HelpLine(ui.theme().accent, StatusText(report), true);
  HelpLine(ui.theme().dim, DateText(report.submitted_at), true);
  const float height = ImGui::GetCursorPosY() - style.ItemSpacing.y - top;
  ImGui::TableSetColumnIndex(1);
  const float spare = height - ImGui::GetFrameHeight();
  if (spare > 0.0f) ImGui::SetCursorPosY(ImGui::GetCursorPosY() + spare * 0.5f);
  if (ImGui::Button(Tr("Hide details"), ImVec2(-FLT_MIN, 0))) toggled = report.ticket;
  ImGui::EndTable();
}

void Fact(trg::Ui& ui, const char* label, const std::string& value, bool emphasized = false) {
  ImGui::TableNextRow();
  ImGui::TableSetColumnIndex(0);
  ImGui::PushFont(ui.fonts().semibold, trg::layout::kTextBody);
  ImGui::TextUnformatted(Tr(label));
  ImGui::PopFont();
  ImGui::TableSetColumnIndex(1);
  ImGui::PushStyleColor(ImGuiCol_Text, emphasized ? ui.theme().text : ui.theme().dim);
  ImGui::PushTextWrapPos(0.0f);
  ImGui::TextUnformatted(value.c_str());
  ImGui::PopTextWrapPos();
  ImGui::PopStyleColor();
}

void DrawFacts(trg::Ui& ui, const TrackedReport& report, bool uploading) {
  const float scale = ui.scale();
  const float labels =
      std::clamp(ImGui::GetContentRegionAvail().x * kFactLabelShare, kFactLabelMin * scale, kFactLabelMax * scale);
  if (!ImGui::BeginTable("##facts", 2, ImGuiTableFlags_SizingStretchProp)) return;
  ImGui::TableSetupColumn("label", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_NoResize, labels);
  ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch, 1.0f);
  const char* status = ReportStatusText(report.status);
  Fact(ui, "Report ID", report.ticket);
  Fact(ui, "Submitted", DateText(report.submitted_at));
  Fact(ui, "Description", report.description);
  Fact(ui, "Selected log", report.log_file);
  if (const char* dump = ReportDumpText(report, uploading)) Fact(ui, "Crash dump", Tr(dump));
  Fact(ui, "Game image", GuestLabel(report.guest));
  Fact(ui, "Port version", report.launcher_version);
  Fact(ui, "Status", status ? Tr(status) : report.status);
  Fact(ui, "Status updated", DateText(report.status_updated_at));
  if (report.status == "fixed" && !report.fixed_version.empty()) {
    Fact(ui, "Fixed in version", report.fixed_version, true);
  }
  ImGui::EndTable();
}

void NewReplyMarker(trg::Ui& ui) {
  const float radius = kMarkerDot * ui.scale();
  ImGui::PushFont(ui.fonts().semibold, trg::layout::kTextHelp);
  const ImVec2 at = ImGui::GetCursorScreenPos();
  ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(at.x + radius, at.y + ImGui::GetTextLineHeight() * 0.5f), radius,
                                              ImGui::GetColorU32(ui.theme().accent));
  ImGui::SetCursorPosX(ImGui::GetCursorPosX() + radius * 2.0f + kMarkerGap * ui.scale());
  ImGui::PushStyleColor(ImGuiCol_Text, ui.theme().accent);
  ImGui::TextUnformatted(Tr("New reply"));
  ImGui::PopStyleColor();
  ImGui::PopFont();
}

// The developer's reply in a panel of its own: accent bar and border, the label, and "New reply" until the card closes.
void DrawDeveloperMessage(trg::Ui& ui, const std::string& message, bool fresh) {
  const trg::Theme& theme = ui.theme();
  const float scale = ui.scale();
  const float pad = kMessagePadding * scale, bar = kMessageBar * scale, rounding = kMessageRounding * scale;
  const float width = ImGui::GetContentRegionAvail().x;
  const float text_width = std::max(width - pad * 2.0f - bar, 1.0f);
  const ImVec2 origin = ImGui::GetCursorScreenPos();
  const float left = origin.x + bar + pad;
  ImDrawList* draw = ImGui::GetWindowDrawList();

  ImGui::PushFont(ui.fonts().semibold, trg::layout::kTextHelp);
  const char* badge_text = Tr("New reply");
  const ImVec2 badge_size = ImGui::CalcTextSize(badge_text);
  ImGui::PopFont();
  const ImVec2 badge(badge_size.x + kBadgePadding * 2.0f * scale, badge_size.y + kBadgePadding * 0.5f * scale);

  ImGui::PushFont(ui.fonts().semibold, trg::layout::kTextLabel);
  const char* title = Tr("Message from developer");
  const float title_height = std::max(ImGui::GetTextLineHeight(), fresh ? badge.y : 0.0f);
  ImGui::PopFont();

  ImGui::PushFont(nullptr, trg::layout::kTextBody);
  ImFont* body_font = ImGui::GetFont();
  const float body_size = ImGui::GetFontSize();
  const float text_height = ImGui::CalcTextSize(message.c_str(), nullptr, false, text_width).y;
  ImGui::PopFont();

  const float title_top = origin.y + pad;
  const float text_top = title_top + title_height + kMessageGap * scale;
  const ImVec2 end(origin.x + width, text_top + text_height + pad);
  const float line = trg::layout::PanelBorderWidth(scale * ui.pixel_ratio()) / ui.pixel_ratio();
  const ImVec2 outer(Snapped(ui, origin.x), Snapped(ui, origin.y)), outer_end(Snapped(ui, end.x), Snapped(ui, end.y));

  draw->AddRectFilled(outer, outer_end, Tint(theme.accent, kMessageTint), rounding);
  draw->AddRect(outer, outer_end, Tint(theme.accent, fresh ? 1.0f : kMessageBorderQuiet), rounding, 0, line);
  draw->AddRectFilled(outer, ImVec2(outer.x + bar, outer_end.y), ImGui::GetColorU32(theme.accent), rounding,
                      ImDrawFlags_RoundCornersLeft);

  ImGui::PushFont(ui.fonts().semibold, trg::layout::kTextLabel);
  draw->AddText(ImGui::GetFont(), ImGui::GetFontSize(),
                ImVec2(left, title_top + (title_height - ImGui::GetTextLineHeight()) * 0.5f),
                ImGui::GetColorU32(theme.accent), title);
  ImGui::PopFont();
  if (fresh) {
    const ImVec2 badge_min(origin.x + width - pad - badge.x, title_top + (title_height - badge.y) * 0.5f);
    draw->AddRectFilled(badge_min, ImVec2(badge_min.x + badge.x, badge_min.y + badge.y), ImGui::GetColorU32(theme.accent),
                        badge.y * 0.5f);
    ImGui::PushFont(ui.fonts().semibold, trg::layout::kTextHelp);
    draw->AddText(ImGui::GetFont(), ImGui::GetFontSize(),
                  ImVec2(badge_min.x + kBadgePadding * scale, badge_min.y + (badge.y - badge_size.y) * 0.5f),
                  ImGui::GetColorU32(theme.on_accent), badge_text);
    ImGui::PopFont();
  }
  draw->AddText(body_font, body_size, ImVec2(left, text_top), ImGui::GetColorU32(theme.text), message.c_str(), nullptr,
                text_width);
  ImGui::Dummy(ImVec2(width, end.y - origin.y));
}

void QuestionLabel(trg::Ui& ui, const char* text) {
  ImGui::PushFont(ui.fonts().semibold, trg::layout::kTextLabel);
  ImGui::PushTextWrapPos(0.0f);
  ImGui::TextUnformatted(Tr(text));
  ImGui::PopTextWrapPos();
  ImGui::PopFont();
}

float ButtonWidth(const char* label) { return ImGui::CalcTextSize(Tr(label)).x + ImGui::GetStyle().FramePadding.x * 2.0f; }

// Edited-in-place text that cannot change: ImGui never writes to a read-only buffer.
void ReadOnlyBox(const char* id, std::string& text, float height) {
  ImGui::InputTextMultiline(id, text.data(), text.size() + 1, ImVec2(-FLT_MIN, height),
                            ImGuiInputTextFlags_ReadOnly | ImGuiInputTextFlags_WordWrap);
}

float SemiboldWidth(trg::Ui& ui, const char* text) {
  ImGui::PushFont(ui.fonts().semibold, trg::layout::kTextLabel);
  const float width = ImGui::CalcTextSize(Tr(text)).x;
  ImGui::PopFont();
  return width;
}

void FactLabel(trg::Ui& ui, const char* text) {
  ImGui::PushFont(ui.fonts().semibold, trg::layout::kTextLabel);
  ImGui::TextUnformatted(Tr(text));
  ImGui::PopFont();
}

void FactValue(trg::Ui& ui, const std::string& text) {
  ImGui::PushStyleColor(ImGuiCol_Text, ui.theme().dim);
  ImGui::PushTextWrapPos(0.0f);
  ImGui::TextUnformatted(text.c_str());
  ImGui::PopTextWrapPos();
  ImGui::PopStyleColor();
}

void DrawFactLine(trg::Ui& ui, float left, float right, float y) {
  const float top = Snapped(ui, y);
  const float thickness = trg::layout::PassiveLineThickness(ui.scale() * ui.pixel_ratio()) / ui.pixel_ratio();
  ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(left, top), ImVec2(right, top + thickness),
                                            ImGui::GetColorU32(ui.theme().border_row));
}

// The launcher's two-pair grid (Ui::InfoGrid) with the button in its empty second-row cell, flush right like the page's
// other buttons. True when it was pressed.
bool DrawLogFacts(trg::Ui& ui, const GameLog& log) {
  const float scale = ui.scale();
  const float padding = trg::layout::kInfoGridPadding * scale;
  const std::string written = LogDateText(log.written, localization::PortugueseBrazilSelected());
  const std::string size = LogSizeText(log.bytes);
  const float left = ImGui::GetCursorScreenPos().x;
  const float room = ImGui::GetContentRegionAvail().x;
  ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(0, padding));
  if (!ImGui::BeginTable("##selected_log", 4, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_NoClip)) {
    ImGui::PopStyleVar();
    return false;
  }
  const float weights[4] = {std::max(SemiboldWidth(ui, "Selected log"), SemiboldWidth(ui, "Size")),
                            std::max(ImGui::CalcTextSize(log.name.c_str()).x, ImGui::CalcTextSize(size.c_str()).x),
                            SemiboldWidth(ui, "Last written"), ImGui::CalcTextSize(written.c_str()).x};
  for (const float weight : weights) ImGui::TableSetupColumn(nullptr, ImGuiTableColumnFlags_WidthStretch, std::max(weight, 1.0f));
  ImGui::TableNextColumn();
  FactLabel(ui, "Selected log");
  ImGui::TableNextColumn();
  FactValue(ui, log.name);
  ImGui::TableNextColumn();
  FactLabel(ui, "Last written");
  ImGui::TableNextColumn();
  FactValue(ui, written);

  ImGui::TableNextColumn();
  const float second_row = ImGui::GetCursorScreenPos().y - padding;
  ImGui::AlignTextToFramePadding();
  FactLabel(ui, "Size");
  ImGui::TableNextColumn();
  ImGui::AlignTextToFramePadding();
  FactValue(ui, size);
  ImGui::TableNextColumn();
  const ImVec2 cell = ImGui::GetCursorScreenPos();
  const float width = std::min(trg::layout::ControlColumnWidth(room, scale), left + room - cell.x);
  ImGui::SetCursorScreenPos(ImVec2(left + room - width, cell.y));
  const bool pressed = ImGui::Button(Tr("View selected log"), ImVec2(width, 0));
  ImGui::EndTable();
  ImGui::PopStyleVar();
  DrawFactLine(ui, left, left + room, second_row);
  DrawFactLine(ui, left, left + room, ImGui::GetItemRectMax().y);
  return pressed;
}

}  // namespace

// ---- My reports ----

void MyReports::Poll() {
  tracker_.Poll();
  if (!reading_ || !reading_->done) return;
  if (reading_->ticket == sent_ticket_) {
    sent_failed_ = !reading_->result.reached;
    sent_gone_ = reading_->result.reached && !reading_->result.package;
    sent_text_ = reading_->result.package ? BugReportPreviewText(*reading_->result.package) : std::string();
  }
  reading_.reset();
}

void MyReports::ForgetSentReport() {
  sent_ticket_.clear();
  sent_text_.clear();
  sent_gone_ = false;
  sent_failed_ = false;
}

void MyReports::Toggle(const std::string& ticket) {
  tracker_.Toggle(ticket);
  bring_detail_into_view_ = !tracker_.opened().empty();
  ForgetSentReport();
}

void MyReports::ShowUpdate() {
  const std::string before = tracker_.opened();
  if (!tracker_.ShowUpdate()) return;
  bring_detail_into_view_ = true;
  if (tracker_.opened() != before) ForgetSentReport();
}

void MyReports::ReadSentReport(const TrackedReport& report, const BugReportContext& context) {
  ForgetSentReport();
  sent_ticket_ = report.ticket;
  reading_ = std::make_shared<Read>();
  reading_->ticket = report.ticket;
  std::thread([read = reading_, service = context.service, report] {
    read->result = online::FetchSentReport(service, report);
    read->done = true;
  }).detach();
}

void MyReports::Draw(trg::Ui& ui, const BugReportContext& context) {
  Poll();
  tracker_.RefreshIfWanted(context.service);
  DrawHeader(ui, context);
  if (tracker_.history().reports().empty()) {
    ui.Paragraph("No reports sent from this PC");
    return;
  }
  DrawReports(ui, context);
}

// The title with Refresh on its line when the room allows, then the notes under it.
void MyReports::DrawHeader(trg::Ui& ui, const BugReportContext& context) {
  ui.EndRows();
  const float scale = ui.scale();
  const bool any = !tracker_.history().reports().empty();
  ImGui::Dummy(ImVec2(0, trg::layout::kSectionGap * scale));
  ImGui::AlignTextToFramePadding();
  ImGui::PushFont(ui.fonts().semibold, trg::layout::kTextSection);
  const char* title = Tr("My reports");
  const float title_width = ImGui::CalcTextSize(title).x;
  ImGui::TextUnformatted(title);
  ImGui::PopFont();
  if (any) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const float width = std::max(ImGui::CalcTextSize(Tr("Refresh")).x, ImGui::CalcTextSize(Tr("Checking...")).x) +
                        style.FramePadding.x * 2 + kRefreshPadding * scale;
    const float room = ImGui::GetContentRegionAvail().x;
    if (room >= title_width + style.ItemSpacing.x + width) ImGui::SameLine(ImGui::GetCursorPosX() + room - width);
    const bool checking = tracker_.Checking();
    ImGui::BeginDisabled(checking);
    if (ImGui::Button(Tr(checking ? "Checking..." : "Refresh"), ImVec2(width, 0))) tracker_.Refresh(context.service, true);
    ImGui::EndDisabled();
  }
  ui.Help("Only reports sent from this PC are listed here.");
  if (tracker_.CheckFailed()) HelpLine(ui.theme().warn_dot, Tr("Could not check for updates. The last known status is shown."));
  if (tracker_.ServiceTakesNoReports()) HelpLine(ui.theme().warn_dot, Tr("The online service cannot update report statuses yet."));
}

void MyReports::DrawReports(trg::Ui& ui, const BugReportContext& context) {
  const std::vector<TrackedReport>& reports = tracker_.history().reports();
  std::string toggled, removed;
  for (size_t i = 0; i < reports.size(); ++i) {
    if (reports[i].ticket == tracker_.opened()) {
      DrawDetails(ui, reports[i], i, context, toggled, removed);
    } else {
      DrawRow(ui, reports[i], i, toggled);
    }
  }
  if (!toggled.empty()) Toggle(toggled);
  if (removed.empty()) return;
  if (removed == tracker_.opened()) ForgetSentReport();
  tracker_.Remove(removed);
}

void MyReports::DrawRow(trg::Ui& ui, const TrackedReport& report, size_t index, std::string& toggled) {
  ui.RowLeft(report.ticket.c_str(), ReportPreview(report.description).c_str());
  HelpLine(report.removed ? ui.theme().dim : ui.theme().accent, StatusText(report));
  if (report.message_unseen) NewReplyMarker(ui);
  HelpLine(ui.theme().dim, DateText(report.submitted_at));
  ui.RowControl();
  ImGui::PushID(int(index));
  if (ImGui::Button(Tr("View details"), ImVec2(-FLT_MIN, 0))) toggled = report.ticket;
  ImGui::PopID();
}

// The open report, as a card of its own.
void MyReports::DrawDetails(trg::Ui& ui, const TrackedReport& report, size_t index, const BugReportContext& context,
                            std::string& toggled, std::string& removed) {
  ui.EndRows();
  tracker_.Viewed(report.ticket);
  const float scale = ui.scale();
  const float pad = kCardPadding * scale;
  ImDrawList* draw = ImGui::GetWindowDrawList();
  ImDrawListSplitter layers;
  layers.Split(draw, 2);
  layers.SetCurrentChannel(draw, 1);
  const ImVec2 origin = ImGui::GetCursorScreenPos();
  const float width = ImGui::GetContentRegionAvail().x;
  if (std::exchange(bring_detail_into_view_, false)) KeepInView(origin.y, scale);

  ImGuiWindow* window = CurrentWindow();
  const float work_right = window->WorkRect.Max.x, content_right = window->ContentRegionRect.Max.x;
  ImGui::PushID(int(index));
  ImGui::Dummy(ImVec2(0, pad));
  ImGui::Indent(pad);
  window->WorkRect.Max.x -= pad;
  window->ContentRegionRect.Max.x -= pad;

  DrawCardSummary(ui, report, toggled);
  ImGui::Dummy(ImVec2(0, kDetailGap * scale));
  if (report.removed) {
    HelpLine(ui.theme().warn_dot, Tr("This report was removed from the online service. The last known status is shown."), true);
    ImGui::Dummy(ImVec2(0, kDetailGap * scale));
  }
  if (!report.player_message.empty()) {
    DrawDeveloperMessage(ui, report.player_message, tracker_.FreshReply(report.ticket));
    ImGui::Dummy(ImVec2(0, kDetailGap * scale));
  }
  if (!report.removed) DrawPlayerTest(ui, report, context);
  DrawFacts(ui, report, tracker_.UploadingDump(report.ticket));
  ImGui::Dummy(ImVec2(0, kDetailGap * scale));
  DrawActions(ui, report, context, removed);
  if (sent_ticket_ == report.ticket) DrawSentReport(ui);
  ImGui::Dummy(ImVec2(0, pad));
  const float bottom = ImGui::GetItemRectMax().y;

  window->WorkRect.Max.x = work_right;
  window->ContentRegionRect.Max.x = content_right;
  ImGui::Unindent(pad);
  layers.SetCurrentChannel(draw, 0);
  DrawCardFrame(ui, origin, ImVec2(origin.x + width, bottom));
  layers.Merge(draw);
  ImGui::PopID();
}

void MyReports::DrawPlayerTest(trg::Ui& ui, const TrackedReport& report, const BugReportContext& context) {
  const PlayerTest state = PlayerTestOf(report);
  if (state == PlayerTest::kNone) return;
  if (state == PlayerTest::kConfirmedFixed) {
    HelpLine(ui.theme().accent, Tr("You confirmed that this issue is fixed"), true);
  } else if (state == PlayerTest::kStillHappening) {
    QuestionLabel(ui, "You reported that the issue is still happening");
    HelpLine(ui.theme().dim,
             Tr("Send a new report with the log of a session where it happened, so the developer gets fresh details."), true);
    if (ImGui::Button(Tr("Send a new report"))) new_report_requested_ = true;
  } else {
    const float no = ButtonWidth("No, still happening");
    QuestionLabel(ui, "Did this fix the issue?");
    ImGui::BeginDisabled(tracker_.Answering());
    if (ImGui::Button(Tr("Yes, fixed"))) tracker_.Answer(report, kTestFixed, context.service);
    ImGui::SameLine();
    if (ImGui::GetContentRegionAvail().x < no) ImGui::NewLine();
    if (ImGui::Button(Tr("No, still happening"))) tracker_.Answer(report, kTestNotFixed, context.service);
    ImGui::EndDisabled();
    if (tracker_.Answering(report.ticket)) HelpLine(ui.theme().dim, Tr("Sending your answer..."));
  }
  if (const char* note = tracker_.AnswerNote(report.ticket)) HelpLine(ui.theme().warn_dot, Tr(note), true);
  ImGui::Dummy(ImVec2(0, kDetailGap * ui.scale()));
}

void MyReports::DrawActions(trg::Ui& ui, const TrackedReport& report, const BugReportContext& context,
                            std::string& removed) {
  const bool shown = sent_ticket_ == report.ticket;
  ImGui::BeginDisabled(reading_ != nullptr);
  const char* label = reading_ ? "Loading..." : shown ? "Hide report" : "What was sent";
  const bool toggle_sent = ImGui::Button(Tr(label));
  ImGui::EndDisabled();
  ImGui::SameLine();
  if (ConfirmRemoval(ui)) removed = report.ticket;
  HelpLine(ui.theme().dim, Tr("Removes it from this list only. The report stays with the developer."));
  if (!toggle_sent) return;
  if (shown) {
    ForgetSentReport();
  } else {
    ReadSentReport(report, context);
  }
}

void MyReports::DrawSentReport(trg::Ui& ui) {
  if (sent_failed_) HelpLine(ui.theme().warn_dot, Tr("Could not load the report. Try again in a moment."));
  if (sent_gone_) HelpLine(ui.theme().warn_dot, Tr("This report is no longer available online."));
  if (!sent_text_.empty()) ReadOnlyBox("##sent", sent_text_, kSentReportHeight * ui.scale());
}

bool MyReports::ConfirmRemoval(trg::Ui& ui) {
  const float scale = ui.scale();
  if (ImGui::Button(Tr("Remove from this PC"))) ImGui::OpenPopup("##remove");
  bool confirmed = false;
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(24 * scale, 20 * scale));
  const bool open = ImGui::BeginPopupModal("##remove", nullptr,
                                           ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar |
                                               ImGuiWindowFlags_NoSavedSettings);
  ImGui::PopStyleVar();
  if (!open) return false;
  ImGui::PushFont(ui.fonts().semibold, 0.0f);
  ImGui::TextUnformatted(Tr("Remove this report from this PC?"));
  ImGui::PopFont();
  ImGui::Dummy(ImVec2(320 * scale, 6 * scale));
  if (ui.AccentButton("Remove", ImVec2(150 * scale, 0))) {
    confirmed = true;
    ImGui::CloseCurrentPopup();
  }
  ImGui::SameLine();
  if (ImGui::Button(Tr("Cancel"), ImVec2(150 * scale, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
  return confirmed;
}

// ---- The page ----

BugReportPage::BugReportPage(Places places)
    : places_(std::move(places)),
      logs_(places_.logs_dir, places_.running_log),
      my_reports_(places_.user_dir / kReportHistoryFile) {}

void BugReportPage::Poll() {
  CollectDelivery();
  my_reports_.Poll();
}

void BugReportPage::Draw(trg::Ui& ui, const BugReportContext& context) {
  CollectLogs();
  Poll();
  if (ImGui::GetFrameCount() != std::exchange(last_drawn_frame_, ImGui::GetFrameCount()) + 1) {
    if (!included_crash_.empty()) LeaveDumpOut();
    my_reports_.tracker().RefreshIfStale(context.service);
  }
  if (!logs_.ready()) {
    logs_.Scan(true);
    ui.StatusCard(trg::Status::kBusy, "Loading Bug Report...", "Looking for the game logs.");
    return;
  }
  const bool sending = delivery_ != nullptr || my_reports_.tracker().UploadingDump();
  if (CheckDraft(description_, !logs_.logs().empty()) != problem_) problem_ = DraftProblem::kNone;
  KeepClearOfScrollbar(std::floor(trg::layout::kContentPadding * ui.scale()));
  AccentText(ui, kPrivacyHeadline);
  ui.Paragraph(kPrivacyNote);
  if (ServiceTakesNoReports(context)) {
    WarningText(ui, "The online service you use cannot take reports yet, so this version cannot send one.");
  }
  if (my_reports_.tracker().HasUpdates()) {
    const bool reply = my_reports_.tracker().HasNewReply();
    if (ui.ButtonRow(reply ? "A report has a new reply" : "A report has an update",
                     reply ? "The developer replied to one of your reports." : "Its status changed since you last looked.",
                     "Show")) {
      my_reports_.ShowUpdate();
    }
  }
  form_top_ = ImGui::GetCursorPosY();
  if (std::exchange(bring_form_into_view_, false)) ImGui::SetScrollY(form_top_);
  ui.Heading("1. Report the problem");
  DrawDescription(ui, sending);
  ui.Heading("2. Choose one game log");
  DrawLogs(ui, sending);
  DrawCrashDump(ui, context, sending);
  ui.Heading("3. Preview what will be sent");
  DrawPreview(ui, context, sending);
  ui.Heading("4. Send");
  DrawSend(ui, context, sending);
  ui.EndRows();
  my_reports_.Draw(ui, context);
  ui.EndRows();
  // A new report about the same problem starts from the form with the logs as they are now; the text typed so far stays.
  if (my_reports_.TakeNewReportRequest()) {
    bring_form_into_view_ = true;
    logs_.Scan(true);
  }
}

bool BugReportPage::ServiceTakesNoReports(const BugReportContext& context) const {
  return service_takes_no_reports_ || context.service_takes_reports == false || my_reports_.tracker().ServiceTakesNoReports();
}

// A preview of another log no longer says what goes out; a read failure stays on the page.
void BugReportPage::CollectLogs() {
  const bool changed = logs_.Collect();
  if (!included_crash_.empty() && (logs_.logs().empty() || !IncludesDump())) LeaveDumpOut();
  if (!changed) return;
  previewed_.reset();
  preview_text_.clear();
}

void BugReportPage::CollectDelivery() {
  if (!delivery_ || !delivery_->done) return;
  result_ = delivery_->receipt;
  if (result_->outcome == BugReportOutcome::kNotSupported) service_takes_no_reports_ = true;
  if (result_->outcome == BugReportOutcome::kSent) {
    ReportTracker& tracker = my_reports_.tracker();
    sent_report_remembered_ = tracker.Remember(*delivery_->package, *result_);
    if (result_->dump == DumpDelivery::kPending) tracker.UploadDump(*result_, *delivery_->package->crash_dump, delivery_->service);
    included_crash_.clear();
  }
  delivery_.reset();
  bring_result_into_view_ = true;
  if (result_->outcome == BugReportOutcome::kSent) {
    description_[0] = '\0';
    ForgetPreview();
  }
}

void BugReportPage::ForgetPreview() {
  previewed_.reset();
  preview_text_.clear();
  build_failure_ = BuildFailure::kNone;
}

void BugReportPage::LeaveDumpOut() {
  included_crash_.clear();
  ForgetPreview();
}

bool BugReportPage::AcceptDraft() {
  problem_ = CheckDraft(description_, !logs_.logs().empty());
  problem_time_ = ImGui::GetTime();
  bring_problem_into_view_ = problem_ != DraftProblem::kNone;
  return problem_ == DraftProblem::kNone;
}

std::shared_ptr<const BugReportPackage> BugReportPage::Build(const BugReportContext& context) {
  build_failure_ = BuildFailure::kNone;
  const PrivateFacts private_facts = GatherPrivateFacts(places_.install_folders, places_.user_dir, context.online_name,
                                                        context.local_player_names);
  BuildResult built = BuildBugReport(description_, logs_.chosen(), context.facts, private_facts, IncludesDump());
  if (!built.package) {
    build_failure_ = built.failure;
    bring_problem_into_view_ = true;
    if (built.failure == BuildFailure::kLogUnreadable) logs_.Scan(true);
    return nullptr;
  }
  return std::make_shared<const BugReportPackage>(std::move(*built.package));
}

void BugReportPage::TogglePreview(const BugReportContext& context) {
  if (previewed_) {
    ForgetPreview();
    return;
  }
  if (!AcceptDraft()) return;
  previewed_ = Build(context);
  if (previewed_) preview_text_ = BugReportPreviewText(*previewed_);
}

void BugReportPage::Send(const BugReportContext& context) {
  if (!AcceptDraft()) return;
  std::shared_ptr<const BugReportPackage> package = previewed_ ? previewed_ : Build(context);
  if (!package) return;
  result_.reset();
  delivery_ = std::make_shared<Delivery>();
  delivery_->package = package;
  delivery_->service = context.service;
  bring_result_into_view_ = true;
  std::thread([delivery = delivery_, package = std::move(package), service = context.service, user_dir = places_.user_dir] {
    const online::Identity identity = online::LoadOrCreateIdentity(user_dir);
    delivery->receipt = online::FileBugReport(service, identity, *package);
    delivery->done = true;
  }).detach();
}

void BugReportPage::DrawDescription(trg::Ui& ui, bool sending) {
  ui.EndRows();
  const bool too_short = problem_ == DraftProblem::kDescriptionTooShort || build_failure_ == BuildFailure::kDescriptionTooShort;
  if (too_short && std::exchange(bring_problem_into_view_, false)) ImGui::SetKeyboardFocusHere();
  const ImVec4 frame = ImGui::GetStyleColorVec4(ImGuiCol_FrameBg);
  ImGui::BeginDisabled(sending);
  ImGui::PushStyleColor(ImGuiCol_FrameBg,
                        too_short ? AlertedColor(frame, ui.theme().warn_dot, ImGui::GetTime() - problem_time_) : frame);
  const ImGuiInputTextFlags flags = ImGuiInputTextFlags_WordWrap | ImGuiInputTextFlags_CallbackEdit;
  if (ImGui::InputTextMultiline("##description", description_, sizeof(description_),
                                ImVec2(-FLT_MIN, kDescriptionHeight * ui.scale()), flags, KeepDescriptionShort)) {
    ForgetPreview();
  }
  ImGui::PopStyleColor();
  ImGui::EndDisabled();
  const size_t used = CountCharacters(description_);
  const std::string counter = std::to_string(used) + " / " + std::to_string(kMostDescriptionCharacters);
  ImGui::PushFont(nullptr, trg::layout::kTextHelp);
  ImGui::TextColored(used >= kMostDescriptionCharacters ? ui.theme().warn_dot : ui.theme().dim, "%s", counter.c_str());
  if (too_short) {
    ImGui::SameLine();
    ImGui::TextColored(ui.theme().warn_dot, "%s", Tr("Please describe the problem, minimum 10 characters"));
  }
  ImGui::PopFont();
  ui.Help("What were you doing, what went wrong, and does it happen every time?");
}

void BugReportPage::DrawLogs(trg::Ui& ui, bool sending) {
  const std::vector<GameLog>& logs = logs_.logs();
  if (logs.empty()) {
    ui.Paragraph(
        "No game log is available yet, so a report cannot be sent. Start the game once and try again. With Detailed "
        "logging off on the About page, only sessions that crashed keep a log.");
    if (problem_ == DraftProblem::kNoLog) {
      if (std::exchange(bring_problem_into_view_, false)) ImGui::SetScrollHereY();
      WarningText(ui, "There is no game log to send.");
    }
    return;
  }
  ui.Help("The newest logs of the game, most recent first. Only the one you choose is sent.");
  for (size_t i = 0; i < logs.size(); ++i) {
    const std::string details = LogDetails(logs[i]);
    ui.RowLeft(logs[i].name.c_str(), details.c_str());
    LogStatusLine(ui, logs[i]);
    ui.RowControl();
    ImGui::PushID(int(i));
    ImGui::BeginDisabled(sending);
    ImGui::AlignTextToFramePadding();
    if (ImGui::RadioButton(Tr("Send this log"), logs_.selected() == i) && logs_.selected() != i) {
      logs_.Choose(i);
      LeaveDumpOut();
    }
    ImGui::EndDisabled();
    ImGui::PopID();
  }
  ui.EndRows();
  if (build_failure_ == BuildFailure::kLogUnreadable) {
    if (std::exchange(bring_problem_into_view_, false)) ImGui::SetScrollHereY();
    WarningText(ui, "That log could not be read. Choose another one and try again.");
  }
  const GameLog& log = logs_.chosen();
  if (DrawLogFacts(ui, log)) trg::OpenUrl(Utf8(log.path));
}

bool BugReportPage::IncludesDump() const {
  const CrashDump& dump = logs_.chosen().dump;
  return dump.usable() && !included_crash_.empty() && dump.crash == included_crash_;
}

void BugReportPage::DrawCrashDump(trg::Ui& ui, const BugReportContext& context, bool sending) {
  if (logs_.logs().empty()) return;
  const GameLog& log = logs_.chosen();
  if (!log.crashed && log.dump.problem == DumpProblem::kNoCrash) return;
  ui.Spacer(4);
  if (!log.dump.usable()) {
    ui.Help(DumpProblemText(log.dump.problem));
    return;
  }
  const bool taken = context.service_takes_dumps != false;
  bool include = taken && IncludesDump();
  ImGui::BeginDisabled(sending || !taken);
  if (ImGui::Checkbox(Tr("Include the crash dump"), &include)) {
    included_crash_ = include ? log.dump.crash : std::string();
    ForgetPreview();
  }
  ImGui::EndDisabled();
  HelpLine(ui.theme().dim, log.dump.name + kDot + LogSizeText(log.dump.bytes), true);
  if (!taken) {
    WarningText(ui, "The online service cannot take crash dumps yet, so only the log is sent.");
    return;
  }
  ui.Help(kDumpPurpose);
  ui.Help(kDumpPrivacy);
}

void BugReportPage::DrawPreview(trg::Ui& ui, const BugReportContext& context, bool sending) {
  ImGui::BeginDisabled(sending);
  const bool clicked = ui.ButtonRow("Preview", "Shows exactly what will be sent, after the privacy filter.",
                                    PreviewButtonText(previewed_ != nullptr));
  ImGui::EndDisabled();
  if (clicked) TogglePreview(context);
  ui.EndRows();
  if (previewed_) ReadOnlyBox("##preview", preview_text_, kPreviewHeight * ui.scale());
}

void BugReportPage::DrawSend(trg::Ui& ui, const BugReportContext& context, bool sending) {
  ImGui::BeginDisabled(sending || ServiceTakesNoReports(context));
  const bool clicked = ui.ButtonRow("Send report", "Sends the selected log after the privacy filter is applied.",
                                    delivery_ ? "Sending..." : "Send report", true);
  ImGui::EndDisabled();
  if (clicked) Send(context);
  ui.EndRows();
  DrawResult(ui, context);
  if (std::exchange(bring_result_into_view_, false)) ImGui::SetScrollHereY(1.0f);
}

void BugReportPage::DrawDumpResult(trg::Ui& ui, const BugReportContext& context) {
  ReportTracker& tracker = my_reports_.tracker();
  const DumpDelivery uploaded = tracker.DumpUploadOf(result_->ticket);
  const DumpDelivery delivery = uploaded == DumpDelivery::kNone ? result_->dump : uploaded;
  switch (delivery) {
    case DumpDelivery::kNone:
      return;
    case DumpDelivery::kLeftOut:
    case DumpDelivery::kSent:
      ui.Help(DumpDeliveryText(delivery));
      return;
    case DumpDelivery::kPending:
      HelpLine(ui.theme().accent, Tr(DumpDeliveryText(delivery)), true);
      return;
    default:
      WarningText(ui, DumpDeliveryText(delivery));
  }
  if (delivery == DumpDelivery::kFailed && ImGui::Button(Tr("Retry crash dump upload"))) tracker.RetryDump(context.service);
}

void BugReportPage::DrawResult(trg::Ui& ui, const BugReportContext& context) {
  if (delivery_) {
    ui.Spacer(4);
    ui.StatusCard(trg::Status::kBusy, "Sending your report...", "This takes a few seconds.");
    return;
  }
  if (!result_) return;
  ui.Spacer(4);
  switch (result_->outcome) {
    case BugReportOutcome::kSent: {
      const std::string id = std::string(Tr("Report ID:")) + " " + result_->ticket;
      ui.StatusCard(trg::Status::kReady, "Report sent successfully", id.c_str());
      ui.Spacer(4);
      if (ImGui::Button(Tr("Copy report ID"))) {
        ImGui::SetClipboardText(result_->ticket.c_str());
        ui.SetStatus("Report ID copied.");
      }
      DrawDumpResult(ui, context);
      if (!sent_report_remembered_) ui.Help("The report was sent, but it could not be added to My reports on this PC.");
      break;
    }
    case BugReportOutcome::kRecentLimit:
    case BugReportOutcome::kDailyLimit:
      ui.StatusCard(trg::Status::kAttention, BugReportLimitTitle(result_->outcome), "Please try again later");
      break;
    case BugReportOutcome::kUnreachable:
      ui.StatusCard(trg::Status::kAttention, "Cannot reach the online service",
                    "Check your connection and press Send report again; your text is kept.");
      break;
    case BugReportOutcome::kRefused:
      ui.StatusCard(trg::Status::kAttention, "The report was not accepted",
                    "Change the description or choose another log, then send it again.");
      break;
    case BugReportOutcome::kNotSupported:
      ui.StatusCard(trg::Status::kAttention, "The online service cannot take reports yet",
                    "Direct reports need a newer online service. Your text is kept; try again after the service is updated.");
      break;
    case BugReportOutcome::kServiceError:
      ui.StatusCard(trg::Status::kAttention, "The online service could not take the report",
                    "This is not your fault. Try again in a few minutes; your text is kept.");
      break;
  }
}

}  // namespace ssf2t
