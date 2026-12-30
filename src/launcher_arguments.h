#pragma once

#include <optional>
#include <string>
#include <string_view>

#include "launcher_renderer.h"

namespace ssf2t {

inline constexpr char kLauncherArgument[] = "launcher";
inline constexpr char kLauncherRendererArgument[] = "launcher-renderer";

struct LauncherArguments {
  std::string renderer = std::string(kRendererAuto);
  bool force = false;
  std::string error;                  // in English, for the log
  const char* error_text = nullptr;   // the same with {} for `error_value`, to be translated
  std::string error_value;
};

inline constexpr char kRendererRefusedOnWindows[] =
    "--launcher-renderer does not take \"{}\". Use auto, software or direct3d11.";
inline constexpr char kRendererRefusedOnLinux[] = "--launcher-renderer does not take \"{}\". Use auto or software.";

inline std::string WithValue(std::string text, std::string_view value) {
  const size_t field = text.find("{}");
  return field == std::string::npos ? text : text.replace(field, 2, value);
}

// `options` are the command line's name and value pairs. The later of --launcher and --ssf2t_skip_launcher stands: a
// restart appends its own to the arguments the player gave.
template <typename Options>
LauncherArguments ReadLauncherArguments(const Options& options, bool windows) {
  LauncherArguments result;
  for (const auto& option : options) {
    const std::string_view name = option.name;
    if (name == kLauncherArgument) {
      result.force = true;
    } else if (name == "ssf2t_skip_launcher" || name == "ssf2t.skip_launcher") {
      result.force = result.force && option.value.value_or("true") != "true";
    } else if (name == kLauncherRendererArgument) {
      const std::string value(option.value.value_or(""));
      if (const auto renderer = ParseLauncherRenderer(value, windows)) {
        result.renderer = std::string(*renderer == kRendererAuto ? kRendererAutoAgain : *renderer);
      } else {
        result.error_text = windows ? kRendererRefusedOnWindows : kRendererRefusedOnLinux;
        result.error_value = value;
        result.error = WithValue(result.error_text, value);
      }
    }
  }
  return result;
}

}  // namespace ssf2t
