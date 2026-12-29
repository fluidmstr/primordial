// TODO(recomp): the four tickbase functions the CreateMove hook (0x48EF70) calls, plus the
//   helpers they share. hand-cleaned from the decompiled corpus; logic order preserved.
// NOTE(2026): do not "fix" the odd bits below without re-reading the dump:
//   - tickbase_run() keeps going after clearing tb().active, it only gates on it later;
//   - the shift_limit = 0 inside the blocked-weapon branch is dead (the original writes the old
//     value back into the global right after the if, see the comment there);
//   - gate_update() is called every tick BEFORE run(); run() returns immediately when allowed.
//
// rvas:
//   0x1EA800  tickbase_run          per-tick correction. logs "[1]" (charging) / "[2]" (shift)
//   0x1EA2B0  tickbase_can_charge   charge-button gate
//   0x1EBE30  tickbase_shift        spend a shift (cmd index, charge override, keep-tickbase flag)
//   0x1D33F0  tickbase_gate_update  updates gate.allowed (DAT_40CA01E9)
//   0x1EB590  tickbase_recover      next to them; undoes a tickbase correction after a lag spike
//   0x1EA250  has_weapon_alive      lp alive && weapon != 0
//   0x1EA080  history_average       average of non -1 entries of tb().history[]
//   0x1D2A40  sim_budget            8 / virtual latency value / 16
//
// i hate this project

#include "rage.hpp"

#include <cmath>
#include <cstring>

extern "C" {
    unsigned int FUN_4017ea80(void);              // local player entity (0x17EA80)
    unsigned int FUN_4047f4b0(unsigned int);      // entity alive check          (0x47F4B0)
    unsigned int FUN_4047dcb0(void);              // active weapon accessor     (0x47DCB0)
    unsigned int FUN_4047dea0(void);              // per-entity prediction flag (0x47DEA0)
    unsigned int FUN_404647f0(int hash);          // interface resolver         (0x4647F0)
    unsigned int FUN_4048a280(int index);         // prediction history record  (0x48A280)
    int          FUN_4014e6e0(const char* fmt, ...); // dump log                (0x14E6E0)
}

namespace rage
{
    namespace
    {
        // 0x407A4F90: object with a "can tickbase correct" callback at +0x24. the run code calls
        // it twice in a row and only uses the second result (the first call updates internal
        // state, same as the original).
        inline unsigned char slot24_call()
        {
            unsigned char* obj = raw_ref<unsigned char*>(0x7A4F90);
            typedef unsigned char(__cdecl* fn_t)();
            fn_t fn = *reinterpret_cast<fn_t*>(obj + 0x24);
            return fn();
        }

        // 0x404647F0(0x31CB527): latency api object. vtbl[12] returns float (microseconds,
        // 1000.0f divisor below). 0x404647F0(0x2437FE) is the other object used by sim_budget.
        inline void* resolve_api(int hash)
        {
            void* obj = reinterpret_cast<void*>(static_cast<uintptr_t>(FUN_404647f0(hash)));
            return obj;
        }
        inline float api_call_0c(void* obj)
        {
            if (!obj)
                return 0.0f;
            void** vtbl = *reinterpret_cast<void***>(obj);
            typedef float(__thiscall* fn_t)(void*);
            fn_t fn = reinterpret_cast<fn_t>(vtbl[12]); // vtable byte offset 0x30
            return fn(obj);
        }
        inline int api_call_0d(void* obj)
        {
            if (!obj)
                return 0;
            void** vtbl = *reinterpret_cast<void***>(obj);
            typedef int(__thiscall* fn_t)(void*);
            fn_t fn = reinterpret_cast<fn_t>(vtbl[13]); // vtable byte offset 0x34
            return fn(obj);
        }

        inline float clamp01(float v)
        {
            // same branch order as the original (0x4070F1E8 == 1.0f)
            if (0.0f <= v)
                return v <= 1.0f ? v : 1.0f;
            return 0.0f;
        }

        inline void set_player_tickbase(int value)
        {
            unsigned int lp = FUN_4017ea80();
            if (!lp)
                return;
            *reinterpret_cast<int*>(lp + netvar_tickbase_off()) = value;
        }
        inline int get_player_tickbase()
        {
            unsigned int lp = FUN_4017ea80();
            return lp ? *reinterpret_cast<int*>(lp + netvar_tickbase_off()) : 0;
        }

        // write the corrected tickbase into the prediction history: head gets the new value,
        // the previous `count - 1` commands get tickbase - i. fraction is always 1.0f.
        void write_history(int corrected, int count)
        {
            if (PredictionRecord* rec = reinterpret_cast<PredictionRecord*>(
                    static_cast<uintptr_t>(FUN_4048a280(cmd_history_head()))))
            {
                rec->tickbase = get_player_tickbase();
                rec->fraction = 1.0f;
                (void)corrected;
            }
            rawg().curtime = static_cast<float>(get_player_tickbase()) * rawg().interval;
            for (int i = 1; i < count; ++i)
            {
                if (PredictionRecord* rec = reinterpret_cast<PredictionRecord*>(
                        static_cast<uintptr_t>(FUN_4048a280(cmd_history_head() - i))))
                {
                    rec->tickbase = get_player_tickbase() - i;
                    rec->fraction = 1.0f;
                }
            }
        }
    } // namespace

    // -----------------------------------------------------------------------
    // small helpers
    // -----------------------------------------------------------------------

    // 0x1EA250
    bool has_weapon_alive()
    {
        if (!FUN_4017ea80())
            return false;
        (void)FUN_4017ea80();
        if (!FUN_4047f4b0(raw_ref<unsigned int>(0x7A5294)))
            return false;
        (void)FUN_4017ea80();
        return FUN_4047dcb0() != 0;
    }

    // 0x1EA2A0
    bool has_reserved_charge()
    {
        return tb().reserve_014 > 0;
    }

    // 0x1EA080: average of the non -1 entries of history[]. returns -1 when empty.
    // NOTE: the original feeds sum/count through a CRT float->int helper (thunk_EXT_FUN_7528fe40).
    int history_average()
    {
        int count = 0;
        int sum = 0;
        for (int i = 0; i < 0x40; ++i)
        {
            const int v = tb().history[i];
            if (v != -1)
            {
                ++count;
                sum += v;
            }
        }
        if (count == 0)
            return -1;
        return static_cast<int>(static_cast<float>(sum) / static_cast<float>(count));
    }

    // 0x1EA130
    int charge_cap_value() { return tb().charge_cap; }
    // 0x1EA240
    int charge_snapshot_value() { return tb().charge_snapshot; }
    // 0x1EBFF0
    bool charge_flag() { return tb().flag_32 != 0 && tb().charge_snapshot > 0; }
    // 0x1D2A20
    bool gate_allowed() { return gate().allowed != 0; }

    // 0x1D2A40: "how many ticks can we still simulate this tick".
    //   8 when the local-player flag is set (lobby/bot?), else the virtual command-rate value if
    //   positive, else 16. one resolver cache (0xCA0230 bit0 / 0xCA022C object 0x2437FE).
    int sim_budget()
    {
        unsigned char* netobj = raw_ref<unsigned char*>(0x987C9C);
        if (netobj && netobj[raw_ref<int>(0xCCA7EC)] != 0)
            return 8;
        if ((raw_ref<int>(0xCA0230) & 1) == 0)
        {
            raw_ref<int>(0xCA0230) |= 1;
            raw_ref<void*>(0xCA022C) = reinterpret_cast<void*>(static_cast<uintptr_t>(FUN_404647f0(0x2437FE)));
        }
        const int v = api_call_0d(raw_ref<void*>(0xCA022C));
        if (v > 0)
            return v;
        return 0x10;
    }

    // -----------------------------------------------------------------------
    // 0x1D33F0 - gate_update(active, charge, flag)
    // updates gate.allowed; tickbase_run() bails out immediately when it is set (0x1D2A20).
    // -----------------------------------------------------------------------
    void tickbase_gate_update(unsigned char active, int charge, char flag)
    {
        TickbaseGate& g = gate();

        if (!has_reserved_charge())
        {
            // no shift pending: plain "can we correct" check
            if (raw_ref<unsigned char>(0x79E4EC) == 0) // g_tickbase_enabled
            {
                g.allowed = server_tick() < sim_budget() ? 1 : 0;
                return;
            }
            if (g.b1e8)
            {
                g.allowed = 0;
                g.b1e8 = 0;
            }
            if (charge >= 0)
                g.limit = charge;
            if (!g.b1ea && !flag)
            {
                // clamp limit into [0, tb().charge_cap]
                int lim = g.limit >= 0 ? g.limit : 0;
                const int cap = charge_cap_value();
                if (lim > cap)
                    lim = cap;
                g.limit = lim;
            }
            if (!g.b1fe)
            {
                if (g.limit < 1)
                {
                    g.allowed = 0;
                }
                else
                {
                    g.allowed = active;
                    if (g.limit <= server_tick())
                        g.allowed = 0;
                }
            }
            else
            {
                // early round / warmup: only allow in the first 61 ticks of the map
                g.allowed = 0;
                if (server_tick() < 0x3D)
                    g.allowed = active;
            }
        }
        else
        {
            g.allowed = raw_ref<unsigned char>(0x79E4EC) == 0 ? 1 : 0;
            g.b1e8 = 0;
            if (sim_budget() + 1 <= server_tick())
            {
                // NOTE: original prints "{} {}\n" through the dump's fmt logger
                // (FUN_40083730). values are charge_flag() and charge_snapshot_value().
                FUN_4014e6e0("%i %i\n", charge_flag() ? 1 : 0, charge_snapshot_value());
            }
        }
    }

    // -----------------------------------------------------------------------
    // 0x1EA2B0 - can_charge(): gate for the charge key
    // -----------------------------------------------------------------------
    bool tickbase_can_charge()
    {
        TickbaseState& s = tb();
        const bool slot = slot24_call() != 0;

        if ((!slot || (rawg().field_1c - s.reserve_018 > 0xF && s.charge_ticks != -1)) &&
            raw_ref<unsigned char>(0x79E4EC) != 0 &&
            s.charge > 0 && s.charge <= s.charge_snapshot)
        {
            if (has_weapon_alive() && !s.flag_32)
                return true;
        }
        return false;
    }

    // -----------------------------------------------------------------------
    // 0x1EBE30 - tickbase_shift(shifted_command, charge_override, keep_tickbase)
    //   charge_override is a float where a real value overrides tb().charge
    //   (the original tests it against NaN - if it is NaN it uses tb().charge).
    // -----------------------------------------------------------------------
    void tickbase_shift(int shifted_command, float charge_override, char keep_tickbase)
    {
        TickbaseState& s = tb();

        if (s.flag_32)
            s.flag_33 = 1;

        const int budget = sim_budget();
        const float want = (charge_override == charge_override) ? charge_override
                                                                : static_cast<float>(s.charge);

        int cap;
        if (s.charge_ticks == -1)
        {
            cap = s.charge_snapshot;
        }
        else
        {
            const int avg = history_average();
            cap = (avg <= s.charge_ticks) ? avg : s.charge_ticks;
        }

        int chosen = static_cast<int>(want);
        if (chosen > cap) chosen = cap;
        if (chosen < 0)   chosen = 0;
        if (chosen > budget) chosen = budget;

        s.reserve_014 = chosen;
        if (chosen == 0)
            return;

        s.reserve_018 = rawg().field_1c;
        s.keep_tickbase = keep_tickbase;

        if (!keep_tickbase)
        {
            set_player_tickbase(get_player_tickbase() - chosen);
            rawg().curtime = static_cast<float>(get_player_tickbase()) * rawg().interval;
            raw_ref<unsigned char>(0x79E4D8) = 1; // "tickbase changed" flag (DAT_4079E4D8)
        }

        // NOTE: 0x4079E4D0 is a pointer to the current prediction context; +0xDC is some
        // fraction that has to stay below epsilon (0x40646DE0). if it doesn't, flag a change.
        unsigned char* ctx = raw_ref<unsigned char*>(0x79E4D0);
        if (ctx)
        {
            const float eps = raw_ref<float>(0x646DE0);
            const float frac = *reinterpret_cast<float*>(ctx + 0xDC);
            if (frac <= eps && eps != frac)
                raw_ref<unsigned char>(0x79E4D8) = 1;
        }

        if (PredictionRecord* rec = reinterpret_cast<PredictionRecord*>(
                static_cast<uintptr_t>(FUN_4048a280(shifted_command))))
        {
            rec->tickbase = get_player_tickbase();
            rec->fraction = 1.0f;
        }
    }

    // -----------------------------------------------------------------------
    // 0x1EA800 - tickbase_run(): the per-tick corrector
    // -----------------------------------------------------------------------
    void tickbase_run()
    {
        TickbaseState& s = tb();

        if (gate_allowed()) // gate.allowed set by gate_update -> nothing to do
            return;

        if (s.charge < 1)
        {
            s.shift_used = 0;
            s.active = 0;
            return;
        }

        s.active = 1;
        if (!has_weapon_alive())
            s.active = 0; // NOTE: no return here, the original keeps running with active = 0

        if (s.charge_snapshot < s.charge)
        {
            s.clear_flag = 0;
            s.active = 0;
            return;
        }

        // ---- block 0x401EABxx: blocked-weapon detection while a shift is armed ----------------
        // (decompiler kept the old shift_limit in a register and writes it back right after;
        //  the "s.shift_limit = 0" below is effectively dead in the original - kept for parity)
        if (s.charge_ticks > 0 && raw_ref<unsigned char>(0x79E4E1) == 0)
        {
            const int b1 = sim_budget();
            if (b1 <= rawg().field_1c - s.shift_limit &&
                b1 < rawg().field_1c - s.reserve_018)
            {
                (void)FUN_4017ea80();
                if (FUN_4047dea0() == 0 && raw_ref<unsigned char>(0x7A5B14) != 0 &&
                    rawg().field_1c > 0x10)
                {
                    if (s.reserve_014 < 1)
                    {
                        s.shift_limit = 0;
                        if (has_weapon_alive())
                        {
                            // weapon id != 0x40 (knife) -> shift must not happen with a gun out?
                            const unsigned int weapon = FUN_4047dcb0();
                            if (weapon &&
                                *reinterpret_cast<short*>(weapon + netvar_weapon_id_off()) != 0x40)
                            {
                                s.blocked = 1;
                            }
                        }
                    }
                }
            }
        }

        // first call warms the slot24 object, second one is the actual verdict
        (void)slot24_call();
        const unsigned char live = slot24_call();
        const bool can_apply = live != 0 && s.active != 0 && s.blocked == 0;

        if (s.charging == 0)
        {
            // ---------- [2] shift-out path: charging finished, push tickbase up ----------
            if (can_apply)
            {
                int charge = s.shift_used;
                if (charge == 0)  charge = s.charge;
                if (charge == -1) charge = s.charge;

                const int old_tickbase = get_player_tickbase();
                int limit = sim_budget();
                const int srv_plus1 = server_tick() + 1;
                if (limit < srv_plus1)
                    limit = srv_plus1;

                const int shifted = charge + limit;
                const int applied = limit;

                if ((s.api_flags & 2) == 0)
                {
                    s.api_flags |= 2;
                    s.api_shift = resolve_api(0x31CB527);
                }

                // latency -> ticks: clamp(latency/1000, 0, 1) / interval, rounded, + tick counter
                const float ratio = clamp01(api_call_0c(s.api_shift) / 1000.0f);
                const int new_tb = static_cast<int>(ratio / rawg().interval + 0.5f) + raw_ref<int>(0x79E508);

                set_player_tickbase(new_tb);
                int tb_now = get_player_tickbase();
                tb_now -= shifted;
                tb_now += 1;
                tb_now += (applied - 1 < 0) ? 0 : (applied - 1);
                set_player_tickbase(tb_now);

                FUN_4014e6e0("[2] correct tickbase from %i to %i | sim %i server tick %i %i\n",
                             old_tickbase, get_player_tickbase(), shifted,
                             raw_ref<int>(0x79E508), server_ticks_16c());

                write_history(shifted, applied);
            }
        }
        else if (!can_apply)
        {
            // ---------- [1] charge-in path: take the server tick back out of tickbase ----------
            const int charge = s.charge_ticks;
            const int old_tickbase = get_player_tickbase();
            int limit = sim_budget();
            const int srv_plus1 = server_tick() + 1;
            if (limit < srv_plus1)
                limit = srv_plus1;

            if ((s.api_flags & 1) == 0)
            {
                s.api_flags |= 1;
                s.api_charge = resolve_api(0x31CB527);
            }

            const float ratio = clamp01(api_call_0c(s.api_charge) / 1000.0f);

            set_player_tickbase(get_player_tickbase() - server_tick());

            const int new_tb = raw_ref<int>(0x79E508) + 1 +
                               static_cast<int>(ratio / rawg().interval + 0.5f) - limit;
            set_player_tickbase(new_tb);
            int tb_now = get_player_tickbase();
            tb_now += (limit - 1 < 0) ? 0 : (limit - 1);
            set_player_tickbase(tb_now);

            FUN_4014e6e0("[1] correct tickbase from %i to %i | charge %i sim %i server tick %i %i\n",
                         old_tickbase, get_player_tickbase(), charge, limit,
                         raw_ref<int>(0x79E508), server_ticks_16c());

            write_history(new_tb, limit);

            // reset the state machine for the next shift
            s.history[0] = charge;
            if (charge == -1)
                s.history[0] = s.charge;
            if (s.restore_slot != s.restore_value)
                s.restore_value = s.restore_slot;
            if (s.blocked)
            {
                int c = charge;
                if (c == -1)
                    c = s.charge;
                s.shift_correction = server_tick() - c;
            }
            s.history_size = 0;
            s.shift_slot = -1;
            s.charge_ticks = s.history[0];
            s.shift_used = s.history[0];
            // DO NOT TOUCH the order: charge_ticks/shift_used are read BEFORE history is wiped
            for (int i = 0; i < 0x40; ++i)
                s.history[i] = -1;
        }
    }

    // -----------------------------------------------------------------------
    // 0x1EB590 - tickbase_recover(): called after a lag spike (not from the four above)
    //   - charge_snapshot = max(charge_snapshot - 1, 0)
    //   - if shift_correction != 0: add it back to netvar tickbase, write the prediction history,
    //     clear the correction
    //   - while a shift is pending, clear buttons bit0 + bit 0x800 on the current command
    // -----------------------------------------------------------------------
    void tickbase_recover()
    {
        TickbaseState& s = tb();
        const int correction = s.shift_correction;
        const int snap = s.charge_snapshot - 1;
        s.charge_snapshot = snap > 0 ? snap : 0;

        if (s.shift_correction != 0)
        {
            set_player_tickbase(get_player_tickbase() + correction);
            if (PredictionRecord* rec = reinterpret_cast<PredictionRecord*>(
                    static_cast<uintptr_t>(FUN_4048a280(cmd_history_head()))))
            {
                rec->tickbase = get_player_tickbase();
                rec->fraction = 1.0f;
            }
            rawg().curtime = static_cast<float>(get_player_tickbase()) * rawg().interval;
            s.shift_correction = 0;
        }

        if (s.reserve_014 > 0 && s.flag_32 != 0 && s.charge_snapshot > 0)
        {
            cmd_flags() &= ~1u;
            cmd_flags() &= ~0x800u;
        }
    }
} // namespace rage
