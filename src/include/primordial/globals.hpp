#pragma once
// TODO(primordial): split logging out of this header once anything else needs shared state.
// NOTE(2026): the whole "globals" file is just log_console now - everything else that used to
//   live here (tickbase state, netvar offsets, feature globals) belongs to the raw image anyway.

#include <cstdint>
#include <cstddef>
#include <cstdarg>

namespace primordial
{
    // appends one line to <dll dir>\primordial.log. called from vminit thread, game hooks and
    //   the veh, so it must not allocate or take locks the game could be holding.
    void log_console(const char* fmt, ...);
} // namespace primordial
