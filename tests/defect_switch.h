#pragma once

// Force-included in the sources of an executable that holds several defects, one of which a run turns on.

#include <string_view>

namespace ssf2t::test {
inline std::string_view g_defect;
}

#define DEFECT(name) (ssf2t::test::g_defect == #name)
