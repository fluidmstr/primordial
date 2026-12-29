#pragma once
// NOTE(2026): the dump is a raw memory image (no PE header), mapped at 0x40000000, size 0x1219000,
//   entry rva 0x52F64E. everything below is metadata recovered from the loader and the dump:
//   xor-encrypted game pointers (225) and the 71-hook table.
// DO NOT TOUCH the .inc tables. the order of hook_table.inc is hook index order and hooks.cpp
//   uses the raw index (index 6 == client.dll CreateMove) in more than one place.

#include <cstdint>
#include <cstddef>
#include <iterator>

namespace primordial
{
    constexpr uintptr_t kImageBase      = 0x40000000u;
    constexpr std::size_t kImageSize    = 0x1219000u;
    constexpr uint32_t  kEntryPointRva  = 0x52F64Eu; // msvc DllMainCRTStartup, calls the vm init

    struct AddressSlot
    {
        uint32_t    slot_rva;    // encrypted uintptr at slot_rva, xor key at slot_rva+4
        const char* module;
        uint32_t    module_rva;
    };

    struct HookSlot
    {
        const char* module;
        uint32_t    module_rva;   // hooked game function
        uint32_t    detour_rva;   // detour inside the dump
        uint32_t    original_rva; // slot that receives the trampoline (0 = hook does not call original)
    };

    inline const AddressSlot kAddressTable[] = {
#include "generated/address_table.inc"
    };
    inline const HookSlot kHookTable[] = {
#include "generated/hook_table.inc"
    };

    inline constexpr std::size_t kAddressTableSize = std::size(kAddressTable);
    inline constexpr std::size_t kHookTableSize    = std::size(kHookTable);

    // FIXME: nobody reads g_resolved_addresses. the raw image resolves its own copies via
    //   loader/AddressTable.hpp; this table is only kept around for the init log line.
    inline std::uintptr_t g_resolved_addresses[kAddressTableSize] = {};

    std::uintptr_t resolve_slot(const AddressSlot& slot);
    bool resolve_address_table();
} // namespace primordial
