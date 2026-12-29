#pragma once
// NOTE(2026): the dump image is compiled into the dll (rcdata 101, image_data.bin) and mapped at
//   0x40000000. no external dump file at runtime, so the dll is ~29 MB and that is fine.
// HACKHACK: the vmprotect VM section is hardwired to base 0x40000000 - the only reason we can
//   not just inject this thing whenever we want. see raw_image_init().

#include <cstddef>

extern "C" unsigned char* g_raw_base;

namespace primordial
{
    bool raw_image_init();      // maps rcdata 101 at 0x40000000 and applies loader fixups
    void raw_image_shutdown();
    bool raw_apply_patches();   // 5 engine.dll byte patches from loader/Patches.hpp
    bool raw_apply_network_fix(); // hooks ws2_32 connect + wolfssl_read/write/connect
    void raw_fake_cleanup();    // zero any fake global left behind after vminit
} // namespace primordial
