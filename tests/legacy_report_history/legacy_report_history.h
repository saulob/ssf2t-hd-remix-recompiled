// My reports as the public v0.4.0 launcher keeps them: report_history.{h,cpp} beside this file are copies from that tag,
// compiled into a namespace of their own. Never edit them.
#pragma once

#include "online/protocol.h"

namespace ssf2t_0_4_0 {
namespace online = ::ssf2t::online;
}

#define ssf2t ssf2t_0_4_0
#include "legacy_report_history/report_history.h"
#undef ssf2t
