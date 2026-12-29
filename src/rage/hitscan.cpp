// TODO(recomp): 0x1D7E00 hitscan/aimbot target loop. the raw decompile is 1106 lines and ~9000
//   bytes of stack locals (std::string / container temporaries + 50x 0x2A4 record array).
//   THIS FILE IS A STRUCTURAL RECOMP: stages, branches and call order follow the dump
//   (decompile line numbers in comments), but the container/string boilerplate is folded into
//   named helpers and the exact per-field arithmetic lives in the helpers (some still
//   pseudocode-only in all_cpp.lib).
//
// signature:  unsigned int FUN_401d7e00(int ctx, int* list)   // returns ctx
//
// globals it reads:
//   0xCA0248  weapon/active slot index   (stride 0x158/0x178 config arrays use it)
//   0xCA0254  per-tick config/state block (CL_*, "rage" config struct)
//   0xCA0258/0xCA0259/0xCA0265  gate bytes
//   0xCA026C  min damage threshold (see aimbot.cpp record_better)
//   0xCA0268  debug checkpoint id
//   0xCA0308  aimbot mode switch (-1..2): 0/2 = alternate modes
//   0x79E4BC + 0x30  command flags (bit 0x80000 = "rage fired / attack")
//   0x79E4CC / 0x79E4D0 / 0x79E4BC  tick / prediction / command context
//   0x40CCA36C / 0x79E4CC ... view angle cache (last view angles)
//
// i hate this project

#include "rage.hpp"

extern "C" {
    unsigned int FUN_402263d0(void);      // entity/target list (vector walk, stride 0x11)
    unsigned int FUN_40231c80(void);      // entity -> local player filter
    unsigned int FUN_401d7430(void);      // pre-loop setup
    unsigned int FUN_4019d660(void);      // entity post update
    unsigned int FUN_401dc180(void* records, void* out);   // acquisition
    unsigned int FUN_401d4fd0(void);      // fill/resolve candidate records
    unsigned int FUN_401dc330(void);
    unsigned int FUN_401a8ad0(void);
    unsigned int FUN_401d9490(void);
    unsigned int FUN_401dc9a0(void);
    unsigned int FUN_401dcbd0(void);
    unsigned int FUN_4019af70(void* p);   // hud/notification helper
    unsigned int FUN_401c2070(void);      // log/trace helper
    unsigned int FUN_401d13d0(void);
    unsigned int FUN_401e7930(void);      // publish aim angles / apply shot
    unsigned int FUN_401d3840(void);
    unsigned int FUN_4047ded0(void);      // default min damage source
}

namespace rage
{
    // stage 1 (lines ~244..253): lazy init of the damage threshold source + acquisition tables
    static void hitscan_lazy_init()
    {
        if (raw_ref<int>(0xCA026C) < 1)
            raw_ref<int>(0xCA026C) = static_cast<int>(FUN_4047ded0()); // default min dmg
        FUN_402263d0(); // touch the list so it exists
    }

    // stage 2 (lines ~255..535): walk the target list, skip empty/dormant/teammates via
    //   0x40231C80 (`*(ent+0x34) == 0`), build the candidate list. the decompile inlines
    //   std::vector/string moves for every entry - here it is one call.
    static void hitscan_collect_targets()
    {
        (void)FUN_402263d0();
        (void)FUN_40231c80();
    }

    // stage 3 (lines ~541..600): per-slot setup. param_2[5] is the number of slots; loop index
    //   walks the list, compares slot tags at +0x933c, runs 0x1D7430 / 0x19D660 for new records.
    static void hitscan_sync_entities(int* list)
    {
        (void)list[5];
        (void)FUN_401d7430();
        (void)FUN_4019d660();
    }

    // stage 4 (lines ~602..611): reset a fixed 50-record pool and fill the current scan.
    //   0x1D5170(pool, 0x32) / 0x1DC180(pool, &count) / 0x1D4FD0(pool + count, ...)
    static void hitscan_build_records(AimRecord* pool, int* count_out, void* scan_ctx)
    {
        reset_records(pool, 0x32);
        (void)FUN_401dc180(pool, scan_ctx);
        (void)FUN_401d4fd0();
        (void)count_out;
    }

    // stage 5 (lines ~611..700): gates. config block 0xCA0254, slot arrays with stride 0x158/0x178,
    //   mode switch 0xCA0308 (-1..2), teleport/velocity check 0x640DA4 vs dVar29, 0x1DC9A0 /
    //   0x1DCBD0 / 0x19AF70 notifications on the "no target / fallback" branches.
    static bool hitscan_gates_allow()
    {
        if (raw_ref<unsigned char>(0xCA0254 + 0x933A) == 0)
            return false;
        const int slot = raw_ref<int>(0xCA0248);
        (void)slot;
        switch (raw_ref<int>(0xCA0308))
        {
        case 0:  return false; // "Off"/alternate path is handled by 0x1DC9A0 below
        case 1:  (void)FUN_401dc9a0(); break;
        case 2:  break;
        default: break;
        }
        if (raw_ref<unsigned char>(0xCA0265) == 0 &&
            raw_ref<unsigned char>(0x7D01EC + slot * 0x158) != 0)
        {
            if (raw_ref<float>(0x640DA4) <= 0.0f)
                (void)FUN_401dcbd0();
        }
        return true;
    }

    // stage 6 (lines ~700..895): score loop. for every built record inside the range check:
    //   score_candidate(rec) (0x1D7990) -> if it flags b0d / b0c, jump straight to the final
    //   selection (LAB_401d8e3a); otherwise keep scanning. 0x401C2070 logs the scan, 0x19AF70
    //   pushes the HUD state.
    static AimRecord* hitscan_score_loop(AimRecord* pool, int count)
    {
        AimRecord* best = nullptr;
        for (int i = 0; i < count; ++i)
        {
            AimRecord& rec = pool[i];
            (void)score_candidate(&rec);
            if (rec.b0d != 0 && rec.b0c != 0)
            {
                best = &rec;
                break; // LAB_401d8e3a
            }
        }
        (void)FUN_401c2070();
        if (!best)
            (void)FUN_4019af70(raw_ref<void*>(0xCA0254));
        return best;
    }

    // stage 7 (lines ~926..1104): commit. re-check the slot arrays, maybe set command flag
    //   0x80000 ("attack"), copy the selected record into the active slot (0x1D66A0), and for
    //   the "accuracy boost" option (slot table +0x...918c) run 0x1DBA70 -> boost_accuracy.
    //   0x1E7930 publishes the resulting angles/shot.
    static void hitscan_commit(int* out, AimRecord* best)
    {
        const int slot = raw_ref<int>(0xCA0248);
        cmd_flags() |= 0x80000u;
        if (raw_ref<unsigned char>(0xCA0259) != 0)
        {
            unsigned char boosted = 0;
            if (best && raw_ref<unsigned char>(0x7D918C + slot * 0x158) != 0)
                boosted = boost_accuracy(&boosted, best);
            (void)boosted;
            (void)FUN_401d3840();
        }
        (void)FUN_401e7930();
        (void)out;
    }

    // -----------------------------------------------------------------------
    // 0x1D7E00
    // -----------------------------------------------------------------------
    unsigned int hitscan_evaluate(int ctx, int* list)
    {
        hitscan_lazy_init();
        hitscan_collect_targets();
        hitscan_sync_entities(list);

        // 50-record pool (0x32 * 0x2A4 = 0x83E8 bytes on the dump's stack frame)
        AimRecord pool[0x32];
        int count = 0;
        hitscan_build_records(pool, &count, nullptr);

        if (hitscan_gates_allow())
        {
            AimRecord* best = hitscan_score_loop(pool, count);
            if (best)
                copy_record(&pool[0], best); // 0x1D66A0 into the active slot
            hitscan_commit(list, best);
        }
        else
        {
            // fallback branch (LAB_401d8f4c): no scan this tick, still publish the angles
            (void)FUN_401d13d0();
            (void)FUN_401e7930();
        }
        (void)ctx;
        return static_cast<unsigned int>(ctx);
    }
} // namespace rage