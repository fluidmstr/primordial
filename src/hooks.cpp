// TODO(primordial): the 0..70 index magic (6 == CreateMove, 12 == engine 0x13E6A0 chams
//   DrawModelExecute path) should live in named constants instead of comments. not today.
// NOTE(2026): hooks are installed only after the vm init thread returned 1. installing them
//   earlier is pointless - the raw detours read vm-filled globals and fault on zeroes.

#include "primordial/hooks.hpp"
#include "primordial/globals.hpp"
#include "primordial/image.hpp"

#include <windows.h>
#include <MinHook.h>
#include <cstdint>

extern "C" unsigned char* g_raw_base;

// HACKHACK: all_cpp.lib is linked whole, and its recompiled CreateMove hook (hook_client_305740,
//   rva 0x48EF70) calls back through these two symbols to reach the original. the live detour is
//   the raw image one, so this is a link fix, nothing else calls it.
//   original = minhook trampoline stored by install() on hook index 6.
extern "C" void* g_raw_cm_this = nullptr;
extern "C" unsigned int __cdecl raw_cm_call_orig(void* self, void* a1, void* a2, void* a3)
{
    typedef unsigned int (__thiscall* cm_orig_t)(void*, void*, void*, void*);
    void* fn = nullptr;
    for (std::size_t i = 0; i < primordial::kHookTableSize; ++i)
    {
        if (i == 6)
        {
            fn = primordial::hooks::g_entries[i].original;
            break;
        }
    }
    if (!fn)
        return 0;
    return reinterpret_cast<cm_orig_t>(fn)(self, a1, a2, a3);
}

namespace primordial::hooks
{
    Entry g_entries[kHookTableSize] = {};

    bool install()
    {
        // NOTE: MH_Initialize is already called by init_thread before vminit, so
        //   MH_ERROR_ALREADY_INITIALIZED here is the normal path.
        const MH_STATUS mhs = MH_Initialize();
        if (mhs != MH_OK && mhs != MH_ERROR_ALREADY_INITIALIZED)
            return false;

        if (!g_raw_base)
        {
            log_console("hooks: raw image not mapped, nothing to hook\n");
            return false;
        }

        unsigned created = 0;
        for (std::size_t i = 0; i < kHookTableSize; ++i)
        {
            const HookSlot& hook = kHookTable[i];
            HMODULE module = GetModuleHandleA(hook.module);
            if (!module)
                module = LoadLibraryA(hook.module);
            if (!module)
                continue;

            // hooked function lives in the game module, detour lives inside our mapped dump.
            // TODO(primordial): hook_table.inc has module_rva hardcoded for csgo legacy 22100934;
            //   any other build will happily patch random bytes in client.dll.
            void* target = reinterpret_cast<void*>(reinterpret_cast<std::uintptr_t>(module) + hook.module_rva);
            void* detour = static_cast<void*>(g_raw_base + hook.detour_rva);

            // minhook overwrites the first 5+ bytes of the game function with a jmp to detour and
            // gives us the trampoline for the original.
            void* original = nullptr;
            const MH_STATUS cs = MH_CreateHook(target, detour, &original);
            if (cs != MH_OK)
            {
                log_console("hooks: MH_CreateHook FAILED #%u %s+0x%X detour=%p status=%d\n",
                            static_cast<unsigned>(i), hook.module, hook.module_rva, detour, static_cast<int>(cs));
                continue;
            }
            ++created;

            // DO NOT SKIP THIS. the raw detour loads its "call original" pointer from this slot
            // (0xCBF7E0 ... 0xCEAEAC, see hook_table.inc col 4). index 13 has original_rva == 0
            // because that detour discards the original call entirely.
            if (hook.original_rva != 0)
                *reinterpret_cast<void**>(g_raw_base + hook.original_rva) = original;
            g_entries[i] = { target, detour, original, true };
        }

        // enable everything in one go; if this returns non OK the game will crash on the first
        // hooked tick and the log line right below is the only clue you get.
        const MH_STATUS es = MH_EnableHook(MH_ALL_HOOKS);
        log_console("hooks: created %u/%u, enable status=%d\n",
                    created, static_cast<unsigned>(kHookTableSize), static_cast<int>(es));
        return es == MH_OK;
    }

    void uninstall()
    {
        // NOTE: DllMain PROCESS_DETACH path. 32-bit loader lock, MH_DisableHook walks the hook
        //   list and restores original bytes. never actually exercised in game (process just dies).
        MH_DisableHook(MH_ALL_HOOKS);
        MH_Uninitialize();
        for (Entry& e : g_entries)
            e.installed = false;
    }
} // namespace primordial::hooks
