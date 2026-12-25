#include "legacy_report_history/legacy_report_history.h"

#include "bug_report.h"
#include "localization/ui_text.h"
#include "updater/json.h"

namespace ssf2t_0_4_0 {
using ::ssf2t::BytesOfCharacters;
using ::ssf2t::IsReceipt;
using ::ssf2t::IsTicket;
using ::ssf2t::Tr;
}  // namespace ssf2t_0_4_0

#define ssf2t ssf2t_0_4_0
#include "legacy_report_history/report_history.cpp"
#undef ssf2t
