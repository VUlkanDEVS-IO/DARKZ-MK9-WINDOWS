#pragma once

#include "cpu/import_dispatcher.hpp"

namespace darkz::cpu {

// Register the first host-side libc/string functions required by the audited
// MK9 imports. Unknown Vita imports remain explicit dispatcher failures.
bool RegisterCoreLibcImports(ImportDispatcher& dispatcher);

} // namespace darkz::cpu
