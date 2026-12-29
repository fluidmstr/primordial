// NOTE(2026): these 225 slots are the ones the reference loader patched in place with xor'd
//   pointers. we never write them into the image from here (loader/AddressTable.hpp does), this
//   only exists so the init log can say "addresses=225" and someone can inspect the values.
// TODO(primordial): delete this file if the log line ever stops being useful.

#include "primordial/image.hpp"

#include <windows.h>

namespace primordial
{
    std::uintptr_t resolve_slot(const AddressSlot& slot)
    {
        HMODULE module = GetModuleHandleA(slot.module);
        if (!module)
            module = LoadLibraryA(slot.module);
        if (!module)
            return 0;
        return reinterpret_cast<std::uintptr_t>(module) + slot.module_rva;
    }

    bool resolve_address_table()
    {
        for (std::size_t i = 0; i < kAddressTableSize; ++i)
            g_resolved_addresses[i] = resolve_slot(kAddressTable[i]);
        return true;
    }
} // namespace primordial
