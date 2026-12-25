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
  std::string error;
};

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
        result.error = "--launcher-renderer does not take \"" + value + "\". Use " +
                       (windows ? "auto, software or direct3d11." : "auto or software.");
      }
    }
  }
  return result;
}

}  // namespace ssf2t
