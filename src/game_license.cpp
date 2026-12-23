#include "game_license.h"

#include <string>

#include <rex/logging/log_category.h>

#include "setting_access.h"

namespace ssf2t {

bool ApplyGameLicense(GameFiles state, std::optional<uint32_t> record) {
  const uint32_t license = LicenseFor(state, record);
  const std::string wanted = std::to_string(license);
  const std::string configured = SettingText(kLicenseSetting);
  const bool applied = SetSettingText(kLicenseSetting, wanted, rex::SettingLayer::kRuntime) &&
                       SettingText(kLicenseSetting) == wanted;
  if (!applied) {
    REXLOG_ERROR("Game license: could not be applied, wanted={} effective={}", wanted, SettingText(kLicenseSetting));
    return false;
  }
  const char* reason = state != GameFiles::kReady ? "game files not verified"
                       : !record                  ? "install without a license record"
                                                  : "package license on record";
  REXLOG_INFO("Game license: {}, {} (configured={})", license == kFullLicense ? "full" : "none", reason, configured);
  return true;
}

}  // namespace ssf2t
