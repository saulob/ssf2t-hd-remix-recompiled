#include "game_license.h"

#include <string>

#include <rex/logging/log_category.h>

#include "setting_access.h"

namespace ssf2t {
namespace {

// Where the configured value came from, which the verified files replace.
const char* LicenseSource() {
  const rex::SettingBase* setting = FindSetting(kLicenseSetting);
  if (!setting) return "no setting";
  switch (setting->GetLayer()) {
    case rex::SettingLayer::kDefault: return "default";
    case rex::SettingLayer::kTitle: return "shipped settings";
    case rex::SettingLayer::kFile: return "player settings";
    case rex::SettingLayer::kEnvironment: return "environment";
    case rex::SettingLayer::kCommandLine: return "command line";
    case rex::SettingLayer::kRuntime: return "this run";
    case rex::SettingLayer::kLock: return "locked";
  }
  return "unknown";
}

}  // namespace

bool ApplyGameLicense(GameFiles state, std::optional<uint32_t> record, bool unreadable_record) {
  const uint32_t license = LicenseFor(state, record);
  const std::string wanted = std::to_string(license);
  const std::string configured = SettingText(kLicenseSetting);
  const char* source = LicenseSource();
  const bool applied = SetSettingText(kLicenseSetting, wanted, rex::SettingLayer::kRuntime) &&
                       SettingText(kLicenseSetting) == wanted;
  if (!applied) {
    REXLOG_ERROR("Game license: could not be applied, wanted={} effective={}", wanted, SettingText(kLicenseSetting));
    return false;
  }
  const char* reason = state == GameFiles::kUnlicensed ? "package without a full game license"
                       : state != GameFiles::kReady ? "game files not verified"
                       : unreadable_record        ? "install with an unreadable license record"
                       : !record                  ? "install without a license record"
                                                  : "package license on record";
  REXLOG_INFO("Game license: {}, {} (effective={}, configured={} by {})", license == kFullLicense ? "full" : "none",
              reason, wanted, configured, source);
  return true;
}

}  // namespace ssf2t
