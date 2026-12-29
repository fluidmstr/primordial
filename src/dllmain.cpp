// TODO(loader): the raw entry call at 0x52F64E is still a blind "call ok, return 1 means vm init
//   done". nobody has ever verified what the 1 actually means, it just correlates with hooks not
//   crashing. leave it alone until someone is bored enough to trace the return chain.
// NOTE(2026): init order is load-bearing and every single step was a crash at some point:
//   map image -> fixups -> patches -> network fix -> vminit thread (fixobj hook + patscan hook +
//   shaderapidx9 pad + raw entry) -> fake slot cleanup + chams material init -> install 71 hooks.
//   swapping network fix and patches, or calling vminit without minhook up, kills the game before
//   the menu ever draws.

#include "primordial/image.hpp"
#include "primordial/hooks.hpp"
#include "primordial/globals.hpp"
#include "primordial/raw_image.hpp"

#include <windows.h>
#include <cstdio>
#include <MinHook.h>
#include <intrin.h>

extern "C" unsigned char* g_raw_base;
extern "C" void* g_fixobj_orig = nullptr;
extern "C" void* g_orig_patscan = nullptr;

namespace
{
    volatile LONG g_veh_busy = 0;
    volatile LONG g_vminit_done = 0;

    // HACKHACK: veh-safe log sink. OutputDebugStringA raises DBG_PRINTEXCEPTION_C which re-enters
    //   our own veh and the recursion ends in a stack overflow before the message is printed.
    //   so: no OutputDebugString, no game console, just append to primordial.log by hand.
    void vminit_raw_log(const char* text)
    {
        if (!text || !*text)
            return;
        char path[MAX_PATH] = {};
        HMODULE self = nullptr;
        if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                reinterpret_cast<LPCSTR>(&vminit_raw_log), &self) || !self)
            return;
        if (!GetModuleFileNameA(self, path, MAX_PATH))
            return;
        char* slash = path;
        for (char* p = path; *p; ++p)
        {
            if (*p == '\\' || *p == '/')
                slash = p + 1;
        }
        lstrcpyA(slash, "primordial.log");
        FILE* file = nullptr;
        if (fopen_s(&file, path, "a") == 0 && file)
        {
            fputs(text, file);
            fflush(file);
            fclose(file);
        }
    }

    // -----------------------------------------------------------------------
    // vm scan fallback
    // NOTE(2026): during init the VM scans module .text for signatures (shaderapidx9, and the
    //   gameoverlayrenderer slot when Steam overlay is loaded) and assumes a hit exists - it
    //   derefs match+2. build 22100934 / new Steam overlays no longer contain those 11 bytes, so
    //   the scan returns 0 and vm init dies on `add eax,[edx+ecx*2]` at 0x40F2A1DA with edx=2
    //   (reading [2] = "deref of the pattern operand").
    // HACKHACK: if a scan misses we plant the pattern into the module's .text 0xCC padding and
    //   re-run the matcher. wildcard runs >= 4 bytes (mask bit set) get a pointer to our own
    //   writable scratch dword, because the VM later writes 0 to the pattern's operand address.
    //   ra window 0x21CF72 is the first scan in FUN_4021CF40; there is a second one at 0x21CF95,
    //   it runs after the first one hit so it never misses in practice.
    // -----------------------------------------------------------------------
    typedef void(__fastcall* patscan_fn_t)(void*, unsigned, unsigned*, unsigned char*, unsigned);
    static unsigned char g_pat_fake_operand[64] = { 0x44, 0x33, 0x22, 0x11 };

    static unsigned patscan_plant(patscan_fn_t fn, void* pattern, unsigned edx_unused, unsigned* out,
                                  unsigned char* buf, unsigned len)
    {
        // pattern struct: 11 bytes pattern at +0, mask dword at +0xc (bit i = byte i is wildcard)
        const unsigned char* pb = reinterpret_cast<const unsigned char*>(pattern);
        const unsigned mask = *reinterpret_cast<const unsigned*>(pb + 0xc);
        unsigned char fake[11];
        memcpy(fake, pb, 11);
        const unsigned op = static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(&g_pat_fake_operand[0]));
        for (int i = 0; i < 11;)
        {
            if ((mask >> i) & 1u)
            {
                int j = i;
                while (j < 11 && ((mask >> j) & 1u))
                    ++j;
                if (j - i >= 4)
                    memcpy(&fake[i], &op, 4);
                i = j;
            }
            else
                ++i;
        }
        // search from the end: .text ends with int3 padding before the next section, that cave is
        //   dead. scanning from the start finds 0xCC gaps in the middle of live code sometimes.
        unsigned char* cave = nullptr;
        if (len > 16)
        {
            for (unsigned i = len - 11; i > 0; --i)
            {
                bool ok = true;
                for (unsigned k = 0; k < 11; ++k)
                {
                    if (buf[i + k] != 0xCC)
                    {
                        ok = false;
                        break;
                    }
                }
                if (ok)
                {
                    cave = buf + i;
                    break;
                }
            }
        }
        if (!cave)
            return 0;
        DWORD oldp = 0;
        if (!VirtualProtect(cave, 11, PAGE_EXECUTE_READWRITE, &oldp))
            return 0;
        memcpy(cave, fake, 11);
        DWORD tmp = 0;
        VirtualProtect(cave, 11, oldp, &tmp);
        *out = 0;
        fn(pattern, edx_unused, out, buf, len);
        return out ? *out : 0;
    }

    void __fastcall patscan_mon(void* pattern, unsigned edx_unused, unsigned* out, unsigned char* buf, unsigned len)
    {
        patscan_fn_t fn = reinterpret_cast<patscan_fn_t>(g_orig_patscan);
        fn(pattern, edx_unused, out, buf, len);
        const unsigned res = out ? *out : 0xFFFFFFFFu;
        if (res == 0 && out && pattern && buf && len >= 0x20 && g_raw_base)
        {
            // FIXME: this return-address check is the only thing stopping us from planting the
            //   pattern for every unrelated scan miss in the game (font atlas, netcode, ...).
            const unsigned ra = static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(_ReturnAddress()));
            const unsigned lo = static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(g_raw_base)) + 0x21CF40u;
            if (ra >= lo + 0x30u && ra < lo + 0x40u)
            {
                const unsigned char* pb = reinterpret_cast<const unsigned char*>(pattern);
                const unsigned mask = *reinterpret_cast<const unsigned*>(pb + 0xc);
                const unsigned planted = patscan_plant(fn, pattern, edx_unused, out, buf, len);
                char mb[300];
                _snprintf_s(mb, sizeof(mb), _TRUNCATE,
                            "vminit: patscan MISS pat=%02X%02X%02X%02X.%02X%02X%02X%02X.%02X%02X%02X mask=%08X buf=%08X len=%X ra=%08X -> planted=%08X\n",
                            pb[0], pb[1], pb[2], pb[3], pb[4], pb[5], pb[6], pb[7], pb[8], pb[9], pb[10],
                            mask, static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(buf)), len, ra, planted);
                vminit_raw_log(mb);
            }
        }
    }

    // -----------------------------------------------------------------------
    // vm-init module table: 16 entries at raw+0x79E22C, stride 0x28: { name hash, module base, ... }.
    //   slot 01 = shaderapidx9.dll, slot 02 = gameoverlayrenderer.dll, slot 05 = client.dll ...
    // HACKHACK: the table builder resolves modules by hash and if the same hash shows up twice
    //   (no overlay -> slot 02 computes shaderapidx9's hash again) the duplicate comes out with
    //   base 0. the VM then uses that entry for pattern scans and derefs into null. fixobj is a
    //   helper the VM calls on resolver hits (rva 0x7AE10): when an entry has base 0 we copy the
    //   base from its filled twin. fixmodtab_thread does the same for entries the VM never asks
    //   about.
    // -----------------------------------------------------------------------
    extern "C" void fixobj_helper(void* obj)
    {
        if (!obj || !g_raw_base)
            return;
        unsigned int* o = reinterpret_cast<unsigned int*>(obj);
        if (o[1] != 0)
            return;
        const unsigned int h = o[0];
        unsigned int found = 0;
        for (int k = 0; k < 16; ++k)
        {
            unsigned char* e = g_raw_base + 0x79E22C + static_cast<unsigned>(k) * 0x28u;
            const unsigned int eh = *reinterpret_cast<unsigned int*>(e);
            const unsigned int eb = *reinterpret_cast<unsigned int*>(e + 4);
            if (eh == h && eb != 0)
            {
                o[1] = eb;
                found = eb;
                break;
            }
        }
        char lb[160];
        _snprintf_s(lb, sizeof(lb), _TRUNCATE,
                    "vminit: fixobj obj=%08X hash=%08X base0 -> %08X\n",
                    static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(obj)), h, found);
        vminit_raw_log(lb);
    }

    // NOTE: 0x7AE10 is __fastcall(ecx = entry ptr). pushfd+pushad puts ecx at [esp+0x28].
    // DO NOT TOUCH the stack offset: pushfd is 4 bytes, pushad pushes eax,ecx,edx,ebx,esp,ebp,esi,edi
    //   so ecx lands at +8+20 = 0x28. get it wrong and the helper reads a random register.
    __declspec(naked) void fixobj_detour()
    {
        __asm
        {
            pushfd
            pushad
            mov eax, [esp + 0x28]
            push eax
            call fixobj_helper
            add esp, 4
            popad
            popfd
            jmp dword ptr [g_fixobj_orig]
        }
    }

    DWORD WINAPI fixmodtab_thread(LPVOID)
    {
        // 30000 * Sleep(1) = ~30s or until g_vminit_done. Sleep(0) would spin a core for nothing
        //   and the vm init is slow enough already.
        for (int iter = 0; iter < 30000 && !g_vminit_done; ++iter)
        {
            if (g_raw_base)
            {
                for (int k = 0; k < 16; ++k)
                {
                    unsigned int* e = reinterpret_cast<unsigned int*>(g_raw_base + 0x79E22C + static_cast<unsigned>(k) * 0x28u);
                    if (e[1] == 0 && e[0] != 0)
                    {
                        for (int j = 0; j < 16; ++j)
                        {
                            if (j == k)
                                continue;
                            unsigned int* f = reinterpret_cast<unsigned int*>(g_raw_base + 0x79E22C + static_cast<unsigned>(j) * 0x28u);
                            if (f[0] == e[0] && f[1] != 0)
                            {
                                e[1] = f[1];
                                char lb[160];
                                _snprintf_s(lb, sizeof(lb), _TRUNCATE,
                                            "vminit: watchdog fixed modtab[%02d] hash=%08X base -> %08X (from [%02d])\n",
                                            k, e[0], f[1], j);
                                vminit_raw_log(lb);
                                break;
                            }
                        }
                    }
                }
            }
            Sleep(1);
        }
        return 0;
    }

    // -----------------------------------------------------------------------
    // crash logger. never handles anything (always EXCEPTION_CONTINUE_SEARCH), it only writes
    //   what died where: code, fault address, module+offset, registers and stack dwords that
    //   point into loaded modules (stkref) - that is enough to tell a game crash from a cheat one.
    // NOTE(2026): without the 0x40010006 / 0x4001000A filter and the busy flag, the first
    //   OutputDebugString in the process turns this into an infinite recursion.
    // -----------------------------------------------------------------------
    LONG CALLBACK vminit_veh(PEXCEPTION_POINTERS ep)
    {
        if (!ep || !ep->ExceptionRecord || !ep->ContextRecord)
            return EXCEPTION_CONTINUE_SEARCH;
        const DWORD exc_code = ep->ExceptionRecord->ExceptionCode;
        // DBG_PRINTEXCEPTION_C / _WIDE = OutputDebugString notifications, never touch those
        if (exc_code == 0x40010006u || exc_code == 0x4001000Au)
            return EXCEPTION_CONTINUE_SEARCH;
        if (InterlockedCompareExchange(&g_veh_busy, 1, 0) != 0)
            return EXCEPTION_CONTINUE_SEARCH;

        EXCEPTION_RECORD* er = ep->ExceptionRecord;
        CONTEXT* c = ep->ContextRecord;
        {
            // FIXME: rate limit keyed on (eip, code), 2 logs then silence. without it a crash loop
            //   inside a hooked tick fills the disk with the same line in milliseconds.
            static DWORD seen_eip[8] = {};
            static DWORD seen_code[8] = {};
            static DWORD seen_cnt[8] = {};
            int slot = -1;
            for (int i = 0; i < 8; ++i)
            {
                if (seen_cnt[i] != 0 && seen_eip[i] == c->Eip && seen_code[i] == exc_code)
                {
                    slot = i;
                    break;
                }
                if (slot < 0 && seen_cnt[i] == 0)
                    slot = i;
            }
            if (slot >= 0)
            {
                if (seen_cnt[slot] == 0)
                {
                    seen_eip[slot] = c->Eip;
                    seen_code[slot] = exc_code;
                    seen_cnt[slot] = 1;
                }
                else if (seen_cnt[slot] >= 2)
                {
                    InterlockedExchange(&g_veh_busy, 0);
                    return EXCEPTION_CONTINUE_SEARCH;
                }
                else
                    seen_cnt[slot] += 1;
            }
        }

        char line[512];
        _snprintf_s(line, sizeof(line), _TRUNCATE,
                    "vminit: EXC code=%08X addr=%p info0=%08X info1=%p tid=%u\n",
                    static_cast<unsigned>(er->ExceptionCode), er->ExceptionAddress,
                    static_cast<unsigned>(er->NumberParameters >= 1 ? er->ExceptionInformation[0] : 0),
                    er->NumberParameters >= 2 ? reinterpret_cast<void*>(er->ExceptionInformation[1]) : nullptr,
                    static_cast<unsigned>(GetCurrentThreadId()));
        vminit_raw_log(line);

        HMODULE hm = nullptr;
        char mp[MAX_PATH] = {};
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCSTR>(er->ExceptionAddress), &hm) && hm)
        {
            GetModuleFileNameA(hm, mp, MAX_PATH);
            char* sl = strrchr(mp, '\\');
            _snprintf_s(line, sizeof(line), _TRUNCATE, "vminit: excaddr %s+0x%X\n", sl ? sl + 1 : mp,
                        static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(er->ExceptionAddress)) -
                            static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(hm)));
            vminit_raw_log(line);
        }
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCSTR>(c->Eip), &hm) && hm)
        {
            GetModuleFileNameA(hm, mp, MAX_PATH);
            char* sl = strrchr(mp, '\\');
            _snprintf_s(line, sizeof(line), _TRUNCATE, "vminit: eipmod %s+0x%X\n", sl ? sl + 1 : mp,
                        static_cast<unsigned>(c->Eip - static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(hm))));
            vminit_raw_log(line);
        }
        _snprintf_s(line, sizeof(line), _TRUNCATE,
                    "vminit: eip=%08X esp=%08X ebp=%08X eax=%08X ebx=%08X ecx=%08X edx=%08X esi=%08X edi=%08X\n",
                    static_cast<unsigned>(c->Eip), static_cast<unsigned>(c->Esp), static_cast<unsigned>(c->Ebp),
                    static_cast<unsigned>(c->Eax), static_cast<unsigned>(c->Ebx), static_cast<unsigned>(c->Ecx),
                    static_cast<unsigned>(c->Edx), static_cast<unsigned>(c->Esi), static_cast<unsigned>(c->Edi));
        vminit_raw_log(line);
        __try
        {
            // NOTE: 96 dwords of stack, anything that points into a loaded module gets logged as
            //   module+offset. csgo stacks are high addresses (0xA6E29xxx), do not confuse with
            //   module range checks elsewhere. faults while reading stack are swallowed.
            const DWORD* sp0 = reinterpret_cast<const DWORD*>(c->Esp);
            for (int i = 0; i < 96; ++i)
            {
                const DWORD v = sp0[i];
                if (v < 0x10000u)
                    continue;
                HMODULE sm = nullptr;
                if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                       GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                       reinterpret_cast<LPCSTR>(v), &sm) && sm)
                {
                    GetModuleFileNameA(sm, mp, MAX_PATH);
                    char* sl = strrchr(mp, '\\');
                    _snprintf_s(line, sizeof(line), _TRUNCATE, "vminit: stkref[%d] %08X = %s+0x%X\n",
                                i, static_cast<unsigned>(v), sl ? sl + 1 : mp,
                                static_cast<unsigned>(v - static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(sm))));
                    vminit_raw_log(line);
                }
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {}
        InterlockedExchange(&g_veh_busy, 0);
        return EXCEPTION_CONTINUE_SEARCH;
    }

    DWORD WINAPI vminit_thread(LPVOID)
    {
        AddVectoredExceptionHandler(1, &vminit_veh);
        typedef int(__cdecl* raw_entry_fn)(void*, unsigned, void*);
        raw_entry_fn fn = reinterpret_cast<raw_entry_fn>(g_raw_base + primordial::kEntryPointRva);

        // NOTE: fixobj hook must be up BEFORE the raw entry - the VM calls the resolver during
        //   init and that is exactly when the duplicate-hash entries with base 0 blow up.
        if (g_raw_base)
        {
            LPVOID target = reinterpret_cast<LPVOID>(g_raw_base + 0x7AE10);
            if (MH_CreateHook(target, reinterpret_cast<LPVOID>(&fixobj_detour), &g_fixobj_orig) == MH_OK &&
                MH_EnableHook(target) == MH_OK)
                primordial::log_console("vminit: fixobj hook installed at %p\n", target);
            else
                primordial::log_console("vminit: fixobj hook FAILED at %p\n", target);
        }

        // HACKHACK: shaderapidx9 hack. build 22100934 does not contain the pattern the vm scan
        //   wants (80 3D ?? ?? ?? ?? ?? 8B D8 74 3C = `cmp dword [global], 0; mov ebx,eax; je +0x3c`)
        //   so we write it into 11 bytes of .text padding at +0x2CFA2 and point the cmp operand at
        //   a scratch dword in shaderapidx9 .data (+0xB4F00). the VM later writes 0 there, the
        //   scan hits our planted bytes and init continues instead of crashing on [2].
        // DO NOT move the scratch: 0xB4F00 is inside the module's .data slack, RW, not referenced
        //   by any shaderapidx9 code path we could find.
        if (HMODULE sm = GetModuleHandleA("shaderapidx9.dll"))
        {
            unsigned char* scratch = reinterpret_cast<unsigned char*>(sm) + 0xB4F00;
            DWORD sop = 0;
            if (VirtualProtect(scratch, 8, PAGE_EXECUTE_READWRITE, &sop))
            {
                *reinterpret_cast<unsigned*>(scratch) = 0x11223344u;
                VirtualProtect(scratch, 8, sop, &sop);
            }
            const unsigned sva = static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(scratch));
            unsigned char pat[11] = { 0x80, 0x3D, 0, 0, 0, 0, 0, 0x8B, 0xD8, 0x74, 0x3C };
            memcpy(&pat[2], &sva, 4);
            unsigned char* dst = reinterpret_cast<unsigned char*>(sm) + 0x2CFA2;
            DWORD op = 0;
            if (VirtualProtect(dst, 16, PAGE_EXECUTE_READWRITE, &op))
            {
                memcpy(dst, pat, sizeof(pat));
                DWORD op2 = 0;
                VirtualProtect(dst, 16, op, &op2);
                primordial::log_console("vminit: patched shaderapidx9 .text pad at %p with scan pattern (operand=%08X)\n", dst, sva);
            }
        }
        else
            primordial::log_console("vminit: shaderapidx9.dll not loaded\n");

        // generic fallback for the gameoverlayrenderer slot (Steam overlay loaded -> modtab[02]
        // resolves to it and the same shaderapidx9 pattern scan now targets the overlay module).
        if (g_raw_base)
        {
            LPVOID pt = reinterpret_cast<LPVOID>(g_raw_base + 0x154410);
            if (MH_CreateHook(pt, reinterpret_cast<LPVOID>(&patscan_mon), &g_orig_patscan) == MH_OK &&
                MH_EnableHook(pt) == MH_OK)
                primordial::log_console("vminit: patscan fallback hook installed at %p\n", pt);
            else
                primordial::log_console("vminit: patscan fallback hook FAILED at %p\n", pt);
        }

        primordial::log_console("vminit: calling raw entry %p (base=%p tid=%u)\n", reinterpret_cast<void*>(fn),
                                reinterpret_cast<void*>(g_raw_base), static_cast<unsigned>(GetCurrentThreadId()));
        g_vminit_done = 0;
        HANDLE wd = CreateThread(nullptr, 0, &fixmodtab_thread, nullptr, 0, nullptr);
        const int r = fn(g_raw_base, 1, 0);
        g_vminit_done = 1;
        if (r != 0)
        {
            primordial::raw_fake_cleanup();
            // HACKHACK: chams material lazy-init (rva 0x1F9990) ran DURING vminit while our fake
            //   slots were still non-null, so every "if (DAT == 0) create" branch was skipped.
            //   raw_fake_cleanup zeroed the slots, now call the initializer again by hand.
            //   creates a4 a8 ac b0 b4 b8 bc c0: custom materials + FindMaterial of
            //   cologne_prediction_glass (glass), crystal_clear (bubble), models/gibs/glass,
            //   and the cloak material. if b4/b8 come out 0 glass/bubble chams are dead again.
            __try
            {
                typedef int(__cdecl* chams_init_fn)(void);
                reinterpret_cast<chams_init_fn>(g_raw_base + 0x1F9990u)();
                const unsigned* m = reinterpret_cast<const unsigned*>(g_raw_base + 0xCA09A4u);
                primordial::log_console("chams materials: a4=%08X a8=%08X ac=%08X b0=%08X b4=%08X b8=%08X bc=%08X c0=%08X\n",
                                        m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7]);
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                primordial::log_console("chams material init faulted (caught)\n");
            }
        }
        if (wd)
        {
            WaitForSingleObject(wd, 200);
            CloseHandle(wd);
        }
        // NOTE(2026): ExitThread(0), never return. after vm init the caller's return frame is dirty
        //   and returning jumped straight into NX stack. this thread dies here on purpose.
        primordial::log_console("vminit: raw entry returned %d\n", r);
        ExitThread(0);
        return 0;
    }

    DWORD WINAPI init_thread(LPVOID)
    {
        if (!primordial::raw_image_init())
            return 0;
        primordial::resolve_address_table();

        // DO NOT move MH_Initialize below the loader fixes. Network::Fix uses MH_CreateHook on
        //   ws2_32 connect + the image's wolfssl wrappers; with minhook uninitialized Fix() fails,
        //   the VM goes down the real network path and init dies at 0x4007AC0B (FUN_4007abf0
        //   reading e_lfanew from modtab[7] base 0 - "engine.dll" entry never got filled).
        MH_Initialize();

        const bool patches_ok = primordial::raw_apply_patches();
        const bool network_ok = primordial::raw_apply_network_fix();
        primordial::log_console("raw_loader_fix: patches=%s network_fix=%s\n",
                                patches_ok ? "ok" : "fail", network_ok ? "ok" : "fail");

        primordial::log_console("vminit: starting VM init before game hooks\n");
        HANDLE vt = CreateThread(nullptr, 0, &vminit_thread, nullptr, 0, nullptr);
        if (vt)
        {
            // 120s cap. in practice vminit takes ~4-8s (font atlas build is the slow part), if it
            //   has not returned by 120s the game is already dead and this is just the timeout.
            WaitForSingleObject(vt, 120000);
            CloseHandle(vt);
        }
        primordial::log_console("vminit: init thread finished, installing game hooks\n");

        primordial::hooks::install();

        primordial::log_console("primordial: init complete (hooks=%u, addresses=%u)\n",
                                static_cast<unsigned>(primordial::kHookTableSize),
                                static_cast<unsigned>(primordial::kAddressTableSize));
        return 0;
    }
} // namespace

extern "C" BOOL WINAPI DllMain(HMODULE hModule, DWORD reason, LPVOID reserved)
{
    (void)hModule;
    (void)reserved;
    switch (reason)
    {
    case DLL_PROCESS_ATTACH:
    {
        // NOTE: everything interesting happens on our own thread, DllMain just returns TRUE.
        //   loading the dll inside the game's loader lock is already sketchy enough.
        DisableThreadLibraryCalls(hModule);
        if (HANDLE thread = CreateThread(nullptr, 0, &init_thread, nullptr, 0, nullptr))
            CloseHandle(thread);
        return TRUE;
    }
    case DLL_PROCESS_DETACH:
        primordial::hooks::uninstall();
        primordial::raw_image_shutdown();
        return TRUE;
    default:
        return TRUE;
    }
}
