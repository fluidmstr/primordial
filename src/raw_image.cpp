// TODO(primordial): this file is 60% fake-slot table. keep it, it is load-bearing.
// NOTE(2026): the dump image is baked into the dll as rcdata 101 (image_data.bin). no external
//   file at runtime. we map it at 0x40000000, then walk the original loader's tables:
//   imports (470), inlined imports (6705), xor'd address table (225), inlined addresses (231).
//   miss one and the vm init / first hook tick dies in the middle of the image with a bad deref.

#include "primordial/raw_image.hpp"
#include "primordial/globals.hpp"

#include <windows.h>
#include <cstring>
#include <cstdint>
#include <string>
#include <unordered_map>
#include "ImportTable.hpp"
#include "InlinedImports.hpp"
#include "AddressTable.hpp"
#include "InlinedAddresses.hpp"
#include "Patches.hpp"
#include "Network.hpp"

extern "C" unsigned char* g_raw_base = nullptr;
extern "C" { extern unsigned int *unaff_FS_OFFSET; }
extern "C" unsigned int FUN_40578960(void);
extern "C" unsigned int FUN_401d5170(void*, int);
extern "C" int raw_thunk_slots_init(int* total_out);
extern "C" int raw_func0x_slots_init(int* total_out);

namespace
{
    void*  g_raw_mapping = nullptr;
    SIZE_T g_raw_mapping_size = 0;
}

namespace primordial
{
    namespace
    {
        struct FixupStats { unsigned imp; unsigned iimp; unsigned addr; unsigned iaddr; };

        // NOTE: fucking hilarious. before the vm has filled the game interfaces, the image still
        //   dereferences a bunch of global interface pointers (VClientEntityList, VEngineClient,
        //   material system, ...) just to check "is this thing up yet". on a real launch those are
        //   zero until vm init finishes and the first clean function that touches them faults.
        // HACKHACK: every one of these 155 slots gets a pointer to g_fake_obj[0] - a 512-dword
        //   object whose vtable is 512 copies of raw_noop_stub (xor eax,eax-ish no-op). so
        //   "if (iface) iface->vtbl[..]()" runs into nothing instead of crashing.
        // DO NOT TOUCH the table order. 155 entries, 152 -> g_fake_obj and 4 -> g_fake_arena.
        static void __cdecl raw_noop_stub() {}
        static void* g_fake_vtable[512];
        static unsigned int g_fake_obj[512];
        static unsigned char g_fake_arena[0x20000];

        struct FakeSlotMap { unsigned int va; void* ptr; };
        static const FakeSlotMap kFakeSlots[] = {
    { 0x4079E4B0u, &g_fake_obj[0] },   // VEngineClient
    { 0x4079E4B4u, &g_fake_obj[0] },
    { 0x4079E4CCu, &g_fake_obj[0] },
    { 0x4079E4E4u, &g_fake_obj[0] },
    { 0x4097CC3Cu, &g_fake_obj[0] },   // VClientEntityList
    { 0x4097CCF8u, &g_fake_obj[0] },
    { 0x4097CCFCu, &g_fake_obj[0] },
    { 0x4097CD0Cu, &g_fake_obj[0] },
    { 0x40982708u, &g_fake_obj[0] },
    { 0x40982710u, &g_fake_obj[0] },
    { 0x40982780u, &g_fake_obj[0] },
    { 0x40982788u, &g_fake_obj[0] },
    { 0x4098278Cu, &g_fake_obj[0] },
    { 0x409827F4u, &g_fake_obj[0] },
    { 0x4098488Cu, &g_fake_obj[0] },
    { 0x40984AD8u, &g_fake_obj[0] },
    { 0x40987B7Cu, &g_fake_obj[0] },
    { 0x40987B9Cu, &g_fake_obj[0] },
    { 0x40987BA4u, &g_fake_obj[0] },
    { 0x40987BA8u, &g_fake_obj[0] },
    { 0x40987BACu, &g_fake_obj[0] },
    { 0x40987BB4u, &g_fake_obj[0] },
    { 0x40987BB8u, &g_fake_obj[0] },
    { 0x40987BC0u, &g_fake_obj[0] },
    { 0x40C9F8BCu, &g_fake_obj[0] },
    { 0x40C9F8C4u, &g_fake_obj[0] },
    { 0x40C9F8C8u, &g_fake_obj[0] },
    { 0x40C9F8D0u, &g_fake_obj[0] },
    { 0x40C9F8D8u, &g_fake_obj[0] },
    { 0x40C9F8E0u, &g_fake_obj[0] },
    { 0x40C9F8E8u, &g_fake_obj[0] },
    { 0x40C9F9A0u, &g_fake_obj[0] },   // VClientPrediction
    { 0x40C9F9A4u, &g_fake_obj[0] },
    { 0x40C9F9B4u, &g_fake_obj[0] },
    { 0x40C9FB4Cu, &g_fake_obj[0] },
    { 0x40C9FB50u, &g_fake_obj[0] },
    { 0x40C9FB54u, &g_fake_obj[0] },   // chams FindMaterial path (vtbl+0x54: create/get material)
    { 0x40C9FB58u, &g_fake_obj[0] },
    { 0x40C9FB5Cu, &g_fake_obj[0] },   // iface touched every frame by the chams/glow draw path
    { 0x40C9FB60u, &g_fake_obj[0] },
    { 0x40C9FB7Cu, &g_fake_obj[0] },
    { 0x40C9FB98u, &g_fake_obj[0] },
    { 0x40C9FBA0u, &g_fake_obj[0] },
    { 0x40C9FBA4u, &g_fake_obj[0] },
    { 0x40C9FBD8u, &g_fake_obj[0] },
    { 0x40C9FBE0u, &g_fake_obj[0] },
    { 0x40C9FBE4u, &g_fake_obj[0] },
    { 0x40C9FBE8u, &g_fake_obj[0] },
    { 0x40C9FC1Cu, &g_fake_obj[0] },
    { 0x40C9FC24u, &g_fake_obj[0] },
    { 0x40C9FD74u, &g_fake_obj[0] },
    { 0x40C9FD7Cu, &g_fake_obj[0] },
    { 0x40C9FD84u, &g_fake_obj[0] },
    { 0x40C9FD8Cu, &g_fake_obj[0] },
    { 0x40C9FF44u, &g_fake_obj[0] },
    { 0x40CA01E0u, &g_fake_obj[0] },
    { 0x40CA0224u, &g_fake_obj[0] },
    { 0x40CA022Cu, &g_fake_obj[0] },
    { 0x40CA0328u, &g_fake_obj[0] },
    { 0x40CA0330u, &g_fake_obj[0] },
    { 0x40CA0904u, &g_fake_obj[0] },
    { 0x40CA090Cu, &g_fake_obj[0] },
    { 0x40CA0918u, &g_fake_obj[0] },
    { 0x40CA091Cu, &g_fake_obj[0] },
    { 0x40CA0994u, &g_fake_obj[0] },
    { 0x40CA099Cu, &g_fake_obj[0] },
    { 0x40CA09A4u, &g_fake_obj[0] },   // chams materials: a4 a8 ac b0 b4 b8 bc c0
    { 0x40CA09A8u, &g_fake_obj[0] },
    { 0x40CA09ACu, &g_fake_obj[0] },
    { 0x40CA09B0u, &g_fake_obj[0] },
    { 0x40CA09B4u, &g_fake_obj[0] },
    { 0x40CA09B8u, &g_fake_obj[0] },
    { 0x40CA09BCu, &g_fake_obj[0] },
    { 0x40CA09C0u, &g_fake_obj[0] },
    { 0x40CAFD14u, &g_fake_obj[0] },
    { 0x40CBEDA0u, &g_fake_obj[0] },
    { 0x40CBEDA8u, &g_fake_obj[0] },
    { 0x40CBEDB0u, &g_fake_obj[0] },
    { 0x40CBEDB8u, &g_fake_obj[0] },
    { 0x40CBEDC0u, &g_fake_obj[0] },
    { 0x40CBEDC8u, &g_fake_obj[0] },
    { 0x40CBEDCCu, &g_fake_obj[0] },
    { 0x40CBEDE8u, &g_fake_obj[0] },
    { 0x40CBF538u, &g_fake_obj[0] },
    { 0x40CBF540u, &g_fake_obj[0] },
    { 0x40CBF544u, &g_fake_obj[0] },
    { 0x40CBF548u, &g_fake_obj[0] },
    { 0x40CBF550u, &g_fake_obj[0] },
    { 0x40CBF558u, &g_fake_obj[0] },
    { 0x40CBF560u, &g_fake_obj[0] },
    { 0x40CBF568u, &g_fake_obj[0] },
    { 0x40CBF56Cu, &g_fake_obj[0] },
    { 0x40CBF570u, &g_fake_obj[0] },
    { 0x40CBF574u, &g_fake_obj[0] },
    { 0x40CBF578u, &g_fake_obj[0] },
    { 0x40CBF580u, &g_fake_obj[0] },
    { 0x40CBF588u, &g_fake_obj[0] },
    { 0x40CBF590u, &g_fake_obj[0] },
    { 0x40CBF598u, &g_fake_obj[0] },
    { 0x40CBF5A0u, &g_fake_obj[0] },
    { 0x40CBF5A4u, &g_fake_obj[0] },
    { 0x40CBF5A8u, &g_fake_obj[0] },
    { 0x40CBF5C8u, &g_fake_obj[0] },
    { 0x40CBF688u, &g_fake_obj[0] },
    { 0x40CBF7C0u, &g_fake_obj[0] },
    { 0x40CBF808u, &g_fake_obj[0] },
    { 0x40CBF810u, &g_fake_obj[0] },
    { 0x40CBF814u, &g_fake_obj[0] },
    { 0x40CBF818u, &g_fake_obj[0] },
    { 0x40CBF844u, &g_fake_obj[0] },
    { 0x40CBF84Cu, &g_fake_obj[0] },
    { 0x40CBF894u, &g_fake_obj[0] },
    { 0x40CBF89Cu, &g_fake_obj[0] },
    { 0x40CBF8A0u, &g_fake_obj[0] },
    { 0x40CBF8A4u, &g_fake_obj[0] },
    { 0x40CBFAF4u, &g_fake_obj[0] },
    { 0x40CC9E60u, &g_fake_obj[0] },
    { 0x40CCC9C0u, &g_fake_obj[0] },
    { 0x40CCC9C8u, &g_fake_obj[0] },
    { 0x40CCC9CCu, &g_fake_obj[0] },
    { 0x40CCC9D0u, &g_fake_obj[0] },
    { 0x40CCC9D4u, &g_fake_obj[0] },
    { 0x40CCC9D8u, &g_fake_obj[0] },
    { 0x40CCC9DCu, &g_fake_obj[0] },
    { 0x40CCC9E0u, &g_fake_obj[0] },
    { 0x40CCC9E4u, &g_fake_obj[0] },
    { 0x40CCC9E8u, &g_fake_obj[0] },
    { 0x40CCC9ECu, &g_fake_obj[0] },
    { 0x40CCC9F0u, &g_fake_obj[0] },
    { 0x40CCC9F4u, &g_fake_obj[0] },
    { 0x40CCC9F8u, &g_fake_obj[0] },
    { 0x40CCC9FCu, &g_fake_obj[0] },
    { 0x40CCCA00u, &g_fake_obj[0] },
    { 0x40CCCA04u, &g_fake_obj[0] },
    { 0x40CCCA08u, &g_fake_obj[0] },
    { 0x40CCCA0Cu, &g_fake_obj[0] },
    { 0x40CCCA10u, &g_fake_obj[0] },
    { 0x40CCE2F0u, &g_fake_obj[0] },
    { 0x40CCE304u, &g_fake_obj[0] },
    { 0x40CCE308u, &g_fake_obj[0] },
    { 0x40CCE33Cu, &g_fake_obj[0] },
    { 0x40CE7C74u, &g_fake_obj[0] },
    { 0x40CE7C88u, &g_fake_obj[0] },
    { 0x40CEAD00u, &g_fake_obj[0] },
    { 0x40CEAD10u, &g_fake_obj[0] },
    { 0x40CEAD74u, &g_fake_obj[0] },
    { 0x40CEAD7Cu, &g_fake_obj[0] },
    { 0x40CEAD80u, &g_fake_obj[0] },
    { 0x40CEAD84u, &g_fake_obj[0] },
    { 0x40CEAE00u, &g_fake_obj[0] },
    { 0x40CEAE08u, &g_fake_obj[0] },
    { 0x4079E510u, &g_fake_arena[0] }, // 4 slots get the arena buffer, not the vtable object
    { 0x407A53E8u, &g_fake_arena[0] },
    { 0x407A5F40u, &g_fake_arena[0] },
    { 0x409823C8u, &g_fake_arena[0] },
        };

        void init_fake_objects(unsigned char* base, SIZE_T size)
        {
            // vtable = 512 x raw_noop_stub, object = 512 x pointer to that vtable, so any
            // iface->vtbl[n]() in the clean code lands on a ret and returns garbage eax instead
            // of faulting. see cleanup below for what this breaks once vm init is done.
            for (int i = 0; i < 512; ++i)
                g_fake_vtable[i] = reinterpret_cast<void*>(&raw_noop_stub);
            g_fake_obj[0] = static_cast<unsigned int>(reinterpret_cast<std::uintptr_t>(&g_fake_vtable[0]));
            for (int i = 1; i < 512; ++i)
                g_fake_obj[i] = g_fake_obj[0];
            int n = 0;
            for (const FakeSlotMap& e : kFakeSlots)
            {
                unsigned int rva = e.va - 0x40000000u;
                if (rva + 4 <= size)
                {
                    unsigned int ptr = static_cast<unsigned int>(reinterpret_cast<std::uintptr_t>(e.ptr));
                    std::memcpy(base + rva, &ptr, 4);
                    ++n;
                }
            }
            log_console("raw_fake: initialized %d global slots (fake vtable noop=%p)\n", n, reinterpret_cast<void*>(&raw_noop_stub));
        }

        // FIXME: fake slots are only a pre-vminit crutch. after vm init, any slot that STILL points
        //   at our fake objects must go back to 0. lazy-init code (chams materials, FUN_401F9990
        //   etc) does "if (DAT == 0) { create; }" - a non-null fake makes it skip creation and the
        //   chams code then calls a noop vtable and crashes on the garbage eax at 0x401F927A
        //   (arm chams selection / respawn-as-bot, same bug). slots vm init filled are untouched.
        void raw_fake_cleanup_impl(unsigned char* base, SIZE_T size)
        {
            if (!base)
                return;
            const unsigned int fake_obj = static_cast<unsigned int>(reinterpret_cast<std::uintptr_t>(&g_fake_obj[0]));
            const unsigned int fake_arena = static_cast<unsigned int>(reinterpret_cast<std::uintptr_t>(&g_fake_arena[0]));
            int cleared = 0;
            for (const FakeSlotMap& e : kFakeSlots)
            {
                const unsigned int rva = e.va - 0x40000000u;
                if (rva + 4 > size)
                    continue;
                unsigned int cur = 0;
                std::memcpy(&cur, base + rva, 4);
                if (cur == fake_obj || cur == fake_arena)
                {
                    const unsigned int zero = 0;
                    std::memcpy(base + rva, &zero, 4);
                    ++cleared;
                }
            }
            log_console("raw_fake: cleared %d stale fake slots after vminit\n", cleared);
        }

        // FIXME: cache holds HMODULEs forever and never FreeLibrary's; every module in the tables
        //   (vstdlib, tier0, materialsystem, panorama, localize, studiorender, ...) is already
        //   loaded by csgo anyway, so LoadLibrary is just a safety net for weird launch states.
        HMODULE get_module_cached(std::unordered_map<std::string, HMODULE>& cache, const std::string& name)
        {
            auto it = cache.find(name);
            if (it != cache.end())
                return it->second;
            HMODULE m = GetModuleHandleA(name.c_str());
            if (!m)
                m = LoadLibraryA(name.c_str());
            cache[name] = m;
            return m;
        }

        // NOTE(2026): four loader tables, in the same order the reference loader applied them:
        //   g_imports 470, g_inlinedImports 6705, g_addresses 225, g_inlinedAddresses 231.
        //   every entry carries the raw rva inside the mapped image, no image-base subtraction
        //   games here - g_raw_base is always 0x40000000 so rva == va - 0x40000000.
        void apply_loader_fixups(unsigned char* base, FixupStats& st)
        {
            std::unordered_map<std::string, HMODULE> cache;

            // import_table::Fix - 470 IAT slots, tolerant: missing module/proc just skips.
            for (const import_table::ImportInfo& info : import_table::g_imports)
            {
                HMODULE m = get_module_cached(cache, info.moduleName);
                if (!m) continue;
                FARPROC proc = GetProcAddress(m, info.procName.c_str());
                if (!proc) continue;
                *reinterpret_cast<FARPROC*>(base + info.rva) = proc;
                ++st.imp;
            }

            // inlined_imports::Fix - 6705 call sites the original linker inlined straight into the
            //   code (winapi imports turned into direct E8 or dword calls). isRelative writes the
            //   rel32 at rva+1 relative to the end of the 5-byte call instruction (rva+5).
            // DO NOT change rva+5 to rva+4, every relative call target shifts by one byte and the
            //   first CRT call turns into a jump into the middle of an instruction.
            for (const inlined_imports::InlinedImportInfo& info : inlined_imports::g_inlinedImports)
            {
                HMODULE m = get_module_cached(cache, info.moduleName);
                if (!m) continue;
                FARPROC proc = GetProcAddress(m, info.procName.c_str());
                if (!proc) continue;
                if (info.isRelative)
                    *reinterpret_cast<std::uint32_t*>(base + info.rva + 1) =
                        static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(proc) -
                                                    (reinterpret_cast<std::uintptr_t>(base) + info.rva + 5));
                else
                    *reinterpret_cast<FARPROC*>(base + info.rva) = proc;
                ++st.iimp;
            }

            // address_table::Fix - 225 xor-encrypted pointers. the loader stored (ptr ^ key) at rva
            //   and the key itself right after at rva+4. read the key BEFORE overwriting the slot
            //   or you xor the plaintext with itself and get 0x40000000-something garbage.
            for (const address_table::AddressInfo& info : address_table::g_addresses)
            {
                HMODULE m = get_module_cached(cache, info.moduleName);
                if (!m) continue;
                std::uintptr_t key = *reinterpret_cast<std::uintptr_t*>(base + info.rva + sizeof(std::uintptr_t));
                *reinterpret_cast<std::uintptr_t*>(base + info.rva) =
                    (reinterpret_cast<std::uintptr_t>(m) + info.moduleRva) ^ key;
                ++st.addr;
            }

            // inlined_addresses::Fix - 231 of the same trick, but the key lives in its own slot
            //   (encryptionKeyRva) somewhere else in .data.
            for (const inlined_addresses::InlinedAddressInfo& info : inlined_addresses::g_inlinedAddresses)
            {
                HMODULE m = get_module_cached(cache, info.moduleName);
                if (!m) continue;
                std::uintptr_t key = *reinterpret_cast<std::uintptr_t*>(base + info.encryptionKeyRva);
                *reinterpret_cast<std::uintptr_t*>(base + info.rva) =
                    (reinterpret_cast<std::uintptr_t>(m) + info.moduleRva) ^ key;
                ++st.iaddr;
            }
        }
    }

    bool raw_image_init()
    {
        if (g_raw_base)
            return true;

        // NOTE: rcdata 101 in our own dll. no files, no dump next to the exe, just vibes.
        HMODULE self_mod = nullptr;
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                           GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCSTR>(&raw_image_init), &self_mod);
        const void* blob = nullptr;
        SIZE_T map_size = 0;
        HRSRC res = FindResourceA(self_mod, MAKEINTRESOURCEA(101), RT_RCDATA);
        if (res)
        {
            const DWORD rsz = SizeofResource(self_mod, res);
            HGLOBAL hg = LoadResource(self_mod, res);
            blob = hg ? LockResource(hg) : nullptr;
            if (blob)
                map_size = rsz;
        }
        if (!blob || map_size < 0x4000u)
        {
            log_console("raw_image: embedded image resource missing\n");
            return false;
        }

        // NOTE(2026): the image wants 0x40000000. vmprotect's VM section is hardwired to that
        //   base: the entry stub derives VIP from baked seeds (+0x30000000 etc) and every handler
        //   base is an absolute lea - relocating clean code/data (105465 sites, tested) works but
        //   the first VM handler deref dies anyway. so: 0x40000000 busy == abort, no fallback.
        // HACKHACK: injectors pre-reserve this range with VirtualAllocEx(RWX) BEFORE ResumeThread;
        //   late injection into a running game heap eats this range and we give up cleanly.
        void* mem = nullptr;
        MEMORY_BASIC_INFORMATION pre = {};
        if (VirtualQuery(reinterpret_cast<void*>(0x40000000u), &pre, sizeof(pre)) &&
            pre.State == MEM_COMMIT &&
            reinterpret_cast<std::uintptr_t>(pre.BaseAddress) == 0x40000000u &&
            pre.RegionSize >= map_size &&
            (pre.Protect == PAGE_EXECUTE_READWRITE || pre.Protect == PAGE_READWRITE))
        {
            mem = reinterpret_cast<void*>(0x40000000u);
            log_console("raw_image: using pre-reserved mapping at 0x40000000\n");
        }
        if (!mem)
            mem = VirtualAlloc(reinterpret_cast<void*>(0x40000000u), map_size,
                               MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        if (mem)
        {
            log_console("raw_image: mapped at preferred base 0x40000000\n");
        }
        else
        {
            log_console("raw_image: 0x40000000 is busy (game heap owns it) - vmprotect VM is bound to that base, aborting\n");
            return false;
        }
        std::memcpy(mem, blob, map_size);
        const SIZE_T loaded = map_size;

        g_raw_mapping = mem;
        g_raw_mapping_size = map_size;
        g_raw_base = static_cast<unsigned char*>(mem);
        image::g_base = mem;   // loader tables use image::g_base for _ReturnAddress checks
        image::g_size = map_size;
        {
            // NOTE: the original CRT'd use FS:[0] for SEH; the recompiled corpus functions read
            //   `unaff_FS_OFFSET` as a plain global (Ghidra artifact), point it at a dummy dword
            //   so the fake SEH frame store goes somewhere harmless instead of [0].
            static unsigned int fs_dummy = 0;
            unaff_FS_OFFSET = &fs_dummy;
        }
        log_console("raw_image: mapped embedded image size=0x%X loaded=0x%X base=%p\n",
                    static_cast<unsigned>(map_size),
                    static_cast<unsigned>(loaded), g_raw_base);
        {
            // thunk resolvers: 130 inlined-import thunks + 279 func_0x thunks. all_stubs.c has
            //   naked trampolines that jmp dword ptr [slot] - leave every slot 0 and the first
            //   clean function that calls an import jumps to address 0.
            int thunk_total = 0;
            int thunk_ok = raw_thunk_slots_init(&thunk_total);
            log_console("raw_thunks: resolved %d/%d inlined-import thunks\n", thunk_ok, thunk_total);
            int f_total = 0;
            int f_ok = raw_func0x_slots_init(&f_total);
            log_console("raw_func0x: resolved %d/%d func_0x thunks\n", f_ok, f_total);
        }
        init_fake_objects(g_raw_base, map_size);
        {
            FixupStats st = {};
            apply_loader_fixups(g_raw_base, st);
            log_console("raw_fixups: imports=%u/%u inlined_imports=%u/%u addresses=%u/%u inlined_addresses=%u/%u\n",
                        st.imp, static_cast<unsigned>(import_table::g_imports.size()),
                        st.iimp, static_cast<unsigned>(inlined_imports::g_inlinedImports.size()),
                        st.addr, static_cast<unsigned>(address_table::g_addresses.size()),
                        st.iaddr, static_cast<unsigned>(inlined_addresses::g_inlinedAddresses.size()));
        }
        // DO NOT REMOVE the selftests. they prove two things before vm init even starts:
        //   FUN_40578960 (recompiled corpus) reads raw[0xca0268] through g_raw_base -> 0, and
        //   FUN_401d5170 resets the 0x2A4-byte aimbot record -> f10 = -1.0f (0xBF800000), i14 = -1.
        //   if raw_selftest2 prints 0xAAAAAAAA something is wrong with the corpus objects.
        unsigned int gv = 0;
        if (map_size > 0xca0268u + 4u)
            std::memcpy(&gv, g_raw_base + 0xca0268u, sizeof(gv));
        unsigned int fr = FUN_40578960();
        log_console("raw_selftest: raw[0xca0268]=0x%08X FUN_40578960()=%u\n", gv, fr);
        {
            alignas(16) unsigned char rec[0x2A4 + 16];
            std::memset(rec, 0xAA, sizeof(rec));
            FUN_401d5170(rec, 1);
            unsigned int f10 = 0, i14 = 0;
            std::memcpy(&f10, rec + 0x10, 4);
            std::memcpy(&i14, rec + 0x14, 4);
            log_console("raw_selftest2: FUN_401d5170 rec.f10=0x%08X rec.i14=0x%08X\n", f10, i14);
        }
        return true;
    }

    void raw_image_shutdown()
    {
        // only hit from DllMain PROCESS_DETACH. VirtualFree on a 0x1219000 block while the game
        // still holds pointers into it will probably not end well, but at that point we are dying.
        if (g_raw_mapping)
        {
            VirtualFree(g_raw_mapping, 0, MEM_RELEASE);
            g_raw_mapping = nullptr;
            g_raw_mapping_size = 0;
            g_raw_base = nullptr;
        }
    }

    void raw_fake_cleanup()
    {
        raw_fake_cleanup_impl(g_raw_base, g_raw_mapping_size);
    }

    // HACKHACK: all_cpp.lib's 1e73d0 / 1e7480 (recompiled dump code) call this before reading a
    //   pointer - same check the original loader had, kept as a real function because the corpus
    //   objects reference the symbol directly.
    extern "C" unsigned int raw_ptr_writable(void* p)
    {
        if (!p) return 0;
        MEMORY_BASIC_INFORMATION mbi = {};
        if (VirtualQuery(p, &mbi, sizeof(mbi)) == 0) return 0;
        if (mbi.State != MEM_COMMIT) return 0;
        DWORD prot = mbi.Protect & 0xFF;
        switch (prot)
        {
        case PAGE_READWRITE: case PAGE_WRITECOPY:
        case PAGE_EXECUTE_READWRITE: case PAGE_EXECUTE_WRITECOPY:
            return 1;
        default:
            return 0;
        }
    }

    // NOTE(2026): 5 engine.dll patches straight out of the original loader (Patches.hpp):
    //   0xDD185 FF 00 00 00, 0xDD3A3 00, 0xDD1A5 + 0xDD1A9 (mov dword [ebp-0x4c],0), 0x2288EB 6x NOP.
    // DO NOT TOUCH 0xDD3A3: it zeroes the "cmp dword [edi+0x108], 6" immediate in the CreateMove
    //   path. without it tickbase/double tap is dead. (we once thought this patch stopped
    //   CreateMove after 6 ticks - that was a bad test setup with the other patches missing.)
    bool raw_apply_patches()
    {
        HMODULE engine = GetModuleHandleA("engine.dll");
        if (!engine)
            return false;
        unsigned applied = 0;
        for (const patches::PatchInfo& p : patches::g_patches)
        {
            if (_stricmp(p.moduleName.c_str(), "engine.dll") != 0)
                continue;
            void* addr = reinterpret_cast<void*>(reinterpret_cast<std::uintptr_t>(engine) + p.rva);
            DWORD oldProtect = 0;
            if (!VirtualProtect(addr, p.patchBytes.size(), PAGE_EXECUTE_READWRITE, &oldProtect))
                return false;
            // WrittenPatchInfo copies the original bytes before we memcpy over them; Restore()
            //   is never called (game dies with the dll anyway).
            patches::g_writtenPatches.emplace_back(addr, p.patchBytes.size());
            std::memcpy(addr, p.patchBytes.data(), p.patchBytes.size());
            VirtualProtect(addr, p.patchBytes.size(), oldProtect, &oldProtect);
            ++applied;
        }
        log_console("patches: applied %u engine.dll patches\n", applied);
        return applied != 0;
    }

    // NOTE: Network.hpp replays canned auth packets on the image's wolfssl_read/write/connect
    //   wrappers (rvas 0xCE1A0 / 0xCE140 / 0xD0D30) and makes ws2_32 connect return 0 from image
    //   code, so vm init gets its {"scripts":[],"ids":[...]} without a real backend.
    // DO NOT call this before MH_Initialize(). minhook returns MH_ERROR_NOT_INITIALIZED, Fix()
    //   fails, the image then goes down the real network path and vm init dies on 0x4007AC0B.
    bool raw_apply_network_fix()
    {
        return network::Fix();
    }
} // namespace primordial
