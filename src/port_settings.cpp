#include "port_settings.h"

namespace ssf2t {

PortSettings& Settings() {
  static PortSettings settings;
  return settings;
}

}  // namespace ssf2t
