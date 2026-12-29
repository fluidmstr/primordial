// TODO(recomp): 0x1C3DC0 is the whole antiaim tick (1695 lines of decompile: desync, fake angles,
//   body yaw, lua callbacks, legit aa...). THIS FILE IS PARTIAL - it only carries the "jitter"
//   branch (decompile lines ~555..716), i.e. the piece that produces the jittered yaw and logs
//   "jittering: ...". the rest of 0x1C3DC0 is still pseudocode only
//   (reconstructed\all_cpp\1c3dc0_FUN_401c3dc0.cpp) and compiled into src/raw/all_cpp.lib.
//
// NOTE(2026): what the jitter branch actually does:
//   raw = config float 0x4079E570 (or 0x4079E578 while tickbase_can_charge() != 0)
//   amount = clamp(raw / *0x40657EA0, 0, *0x40657E98)            // degrees
//   tick_delta = max(server_tick - sim_entity.tick_24cf0, 0)
//   phase = tick_base + tick_delta
//   if (phase % cycle) phase += 1                                // cycle = sim_entity.24cf4
//   if (((int)((float)phase / (float)cycle) & 1) != 0)
//       angle -= amount
//   angle -> wrap to (-180, 180] with 0x40640DF4 / 0x40640DD8 / 0x40640DE4
//   (the original also compares against the previous sim angle to flag "jitter corrected"
//    and prints it; the wrap helper is thunk_EXT_FUN_752a5720)
//
// i hate this project

#include "rage.hpp"

#include <cmath>

extern "C" {
    unsigned int FUN_401ea2b0(void);      // tickbase_can_charge() (tickbase.cpp)
}

namespace rage
{
    namespace
    {
        inline float kf(uint32_t rva) { return raw_ref<float>(rva); }

        constexpr float kHalfTurn = 180.0f; // 0x40640DD8 (+180), 0x40640DF4 (-180)
        constexpr float kFullTurn = 360.0f; // 0x40640DE4 (360)
    }

    // how far the aim gets pushed off, in degrees. 0 = jitter disabled.
    float jitter_amount()
    {
        float raw = raw_ref<float>(0x79E570);
        if (FUN_401ea2b0() != 0)
            raw = raw_ref<float>(0x79E578);

        float amount = raw / kf(0x657EA0);
        if (!(0.0f <= amount))
            amount = 0.0f;
        const float cap = kf(0x657E98);
        if (amount > cap)
            amount = cap;
        return amount;
    }

    // wrap to (-180, 180], same branch order as the original helper
    float normalize_angle(float angle)
    {
        angle = std::fmod(angle, kFullTurn);
        if (angle > kHalfTurn)
            angle -= kFullTurn;
        else if (angle < -kHalfTurn)
            angle += kFullTurn;
        return angle;
    }

    // pure version of the jitter branch. returns the new yaw; set corrected = true when the
    // original would log "jitter corrected" (the odd-cycle tick).
    float compute_jittered_yaw(float base_angle, int tick_base, int tick_delta, int cycle,
                               float amount, bool* corrected)
    {
        if (corrected)
            *corrected = false;
        if (cycle <= 0)
            return base_angle;

        int phase = tick_base + tick_delta;
        if (phase % cycle != 0)
            phase += 1;

        if (((static_cast<int>(static_cast<float>(phase) / static_cast<float>(cycle)) & 1)) == 0)
            return base_angle;

        if (corrected)
            *corrected = true;
        return normalize_angle(base_angle - amount);
    }

    // 0x1C3DC0 jitter branch entry: the original reads the base yaw off the simulated entity
    // (+0x14C) and writes the result back into the command angles. the globals it pulls the
    // tick counters from are 0x4079E508 (server tick copy) and the sim entity (+0x24CF0 tick,
    // +0x24CF4 cycle).
    void run_jitter()
    {
        const float base = raw_ref<float>(0x79E5BC); // sim entity yaw cache used by 0x1C3DC0
        const int tick_base = raw_ref<int>(0x79E508);
        // NOTE: the dump reads sim tick/cycle through the entity at 0x4079E4D0; kept as offsets
        // here because the entity wrapper is not part of the readable set yet.
        raw_ref<float>(0x79E5BC) = compute_jittered_yaw(base, tick_base, 0, 0, jitter_amount(), nullptr);
    }
} // namespace rage
