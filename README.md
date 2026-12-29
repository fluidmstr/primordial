# primordial cs:go

open sauce recomp in c++ for csgo legacy build 22100934 (32-bit, msvc).
the dump is a raw memory image (base `0x40000000`, size `0x1219000`, entry `0x52F64E`); we map it at
its original base and run it, vmprotect section included. clean regions are recompiled into
`src\raw\all_cpp.lib`.

## build

    build.bat

msvc build tools 2022 (x86) + windows sdk `rc.exe`. outputs:
`build\primordial.dll` (~29 MB, the image is baked in) and `build\primordial_injector.exe`.

## usage

1. put `primordial_injector.exe` and `primordial.dll` in the same folder.
2. run `primordial_injector.exe` FIRST - it waits for `csgo.exe`, reserves `0x40000000..0x41219000`,
   waits for engine/client/shaderapidx9 + 6s, then LoadLibraryW's the dll.
3. start csgo.exe (normal launch). when it prints `csgo.exe alive, done` - go play.

**DO NOT RENAME `primordial.dll`.** the injector looks for that exact filename next to itself
(or in cwd). renamed dll -> `primordial.dll not found`. if you really have to rename it, pass the full
path as argument: `primordial_injector.exe D:\whatever\name.dll` (it still must be our dll).

if you start the game first: `0x40000000 is busy in csgo.exe - too late, start the injector BEFORE the game`.
vmprotect's VM is hardwired to that base, there is no fallback base - the dll aborts cleanly if it is taken.

menu toggle key: `window toggle key` from the config (default `Ins`).

## layout

    src\dllmain.cpp           entry, vminit thread, fixobj + patscan hooks, veh crash logger
    src\raw_image.cpp         embedded image map, loader tables, fake slots, patches, network fix
    src\hooks.cpp             the 71 hooks (raw detours + minhook trampolines)
    src\image.cpp             address table values + hook table (include\primordial\generated\*.inc)
    src\globals.cpp           primordial.log writer
    src\raw_*_slots.cpp       thunk slots (130 inlined-import + 279 func_0x)
    src\raw\all_stubs.c       naked trampolines + c stubs for the corpus objects
    src\raw\all_cpp.lib       recompiled corpus objects (linked whole)
    src\rage\                 readable recomp of rage (tickbase/aimbot/antiaim) - NOT built, reading
                              material only (live code is the image + all_cpp.lib)
    src\injector\main.cpp     terminal injector (reserve base, LoadLibraryW)
    src\loader\               original loader tables: ImportTable, InlinedImports, AddressTable,
                              InlinedAddresses, Patches, Network, Image, mh\MinHook.h
    src\vendor\minhook\       minhook
    src\image_data.bin        the dump image (rcdata 101, baked into the dll)

## notes

- module rvas are for csgo legacy 22100934, any other build will hook random bytes.
- vm section (`0xCF2000..0x1118600`) is not devirtualized. not needed to run, but that is where
  "work without vmprotect" would start.
- `0x7AE10` fixobj hook fixes duplicate module hashes (base 0 in the 16-entry module table);
  shaderapidx9 `.text` pad + `0x154410` patscan hook plant the scan pattern the vm wants on builds
  that don't ship it (covers the Steam overlay slot).
- fake pre-vminit slots (155) are zeroed after vminit and the chams material init (`0x1F9990`) is
  re-run by hand - otherwise glass/bubble chams stay dead / crash at `0x401F927A`.
- `raw_apply_network_fix()` must run after `MH_Initialize()` (hooks ws2_32 + image wolfssl wrappers).

---
authors:
legacykil3r
prod. deepseek mafia

prod. by deepseek 4.1 flash 1214 / ai slop warning / 278 hours unpaid / no food / retardocode prod / $$$ deepseek mafia $$$

this probably will never be updated, do not open issues, i dont give a fuck
