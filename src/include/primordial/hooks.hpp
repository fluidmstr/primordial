#pragma once
// NOTE(2026): 71 hooks from the dump hook table. every detour is code inside the mapped image
//   (detour_rva); minhook only gives us the trampoline back to the original game function.

#include <cstdint>

namespace primordial::hooks
{
    bool install();     // client.dll / engine.dll / materialsystem.dll / ... all 71, then enable all
    void uninstall();

    // runtime copy of the hook table state (target / detour / trampoline).
    // NOTE: index 6 is CreateMove, raw_cm_call_orig() below reads g_entries[6].original.
    struct Entry
    {
        void* target;
        void* detour;
        void* original;
        bool  installed;
    };

    extern Entry g_entries[];
}
