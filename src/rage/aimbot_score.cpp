// TODO(recomp): second half of the aimbot/hitscan candidate layer. the big target loop
//   (0x1D7E00) and the penetration builder (0x1DD010) are still pseudocode only.
//
// rvas:
//   0x1D6300  pack_fmt_args       - packs the 22 numbers for the "accuracy boosted: ..." fmt log
//                                   into {dword value, pad, type} triples (type 2=float 10=int 8=byte)
//   0x1D7990  score_candidate     - the "use_score_b" estimator: builds the candidate shot, calls
//                                   0x1D92B0 / 0x184C00, derives score_b + i268 and the
//                                   low-damage/threshold penalties. returns 0 (void-ish).
//
// NOTE(2026): DAT_40CA0268 is not game state - it is a monotonic debug checkpoint id bumped with
//   atomics (Ghidra emitted LOCK()/UNLOCK() stubs around compare-exchange). kept as checkpoint().
// i hate this project

#include "rage.hpp"

#include <cmath>
#include <cstring>

extern "C" {
    unsigned int FUN_4019d4c0(void* a, void* b);          // 0x19D4C0
    unsigned int FUN_401d92b0(void* a, void* rec);        // 0x1D92B0 damage estimate
    unsigned int FUN_4017ea80(void);                      // 0x17EA80 local player
    unsigned int FUN_40482bf0(void);                      // 0x482BF0 local view
    unsigned int FUN_4047f0d0(void* out, unsigned int v); // 0x47F0D0 utility
    int          FUN_40184c00(unsigned int a, void* rec, float est, float c, unsigned int d,
                              unsigned int e, unsigned int f, int g, int h, int i); // 0x184C00
    unsigned int FUN_401db680(float val, unsigned char flag, void* rec); // 0x1DB680 hitgroup bonus
    unsigned int thunk_EXT_FUN_6c914ed0(void);            // import thunk (allocator/stack?)
    unsigned int FUN_401ea2b0(void);                      // tickbase_can_charge()
}

namespace rage
{
    namespace
    {
        inline float kf(uint32_t rva) { return raw_ref<float>(rva); }
        inline float f3f(const AimRecord* r, uint32_t off)
        {
            return *reinterpret_cast<const float*>(reinterpret_cast<const uint8_t*>(r) + off);
        }
        inline uint32_t fbits(float f) { uint32_t u; std::memcpy(&u, &f, 4); return u; }

        // bump the global debug checkpoint id (only ever goes up)
        inline void checkpoint(int id)
        {
            if (raw_ref<int>(0xCA0268) < id)
                raw_ref<int>(0xCA0268) = id;
        }

        // clamp into [0, hi]
        inline float clamp_lo_hi(float v, float hi)
        {
            if (v < 0.0f) return 0.0f;
            if (v > hi) return hi;
            return v;
        }

        // 0x407A4F90 +0x24: "tickbase slot" predicate shared with tickbase.cpp
        inline unsigned char slot24_call()
        {
            unsigned char* obj = raw_ref<unsigned char*>(0x7A4F90);
            typedef unsigned char(__cdecl* fn_t)();
            fn_t fn = *reinterpret_cast<fn_t*>(obj + 0x24);
            return fn();
        }
    } // namespace

    // -----------------------------------------------------------------------
    // 0x1D6300: build the 22 fmt-arg entries for the "accuracy boosted" log line.
    //   out layout: 22 * 3 dwords = { value, pad, type }.
    //   types: 2 = float, 10 = int, 8 = byte.
    //   order (matches the fmt string):
    //     score[3 -> 3]          6 floats  (0x268, 0x264, 0x26C)   target, candidate
    //     dmg[1 -> 1]            2 ints    (0x10)
    //     hc[2|2 -> 2|2]         4 floats  (0x220, 0x224)
    //     safe[3 -> 3]           6 ints    (0x254, 0x22C, 0x230)
    //     safe body lean[2 -> 2] 4 bytes   (0x261, 0x260)
    // -----------------------------------------------------------------------
    // (FmtArg lives in rage.hpp: 22 triples for the format string above)
    static_assert(sizeof(FmtArg) == 12, "fmt arg triple");

    void pack_fmt_args(FmtArg* out, const AimRecord* target, const AimRecord* cand)
    {
        // NOTE: the dump leaves arg_type[1] unwritten (uninitialized local). zero it here.
        auto put = [out](int k, uint32_t v, uint32_t type) {
            out[k].value = v;
            out[k].pad = 0;
            out[k].type = type;
        };
        auto fbits_v = [](float f) -> uint32_t { uint32_t u; std::memcpy(&u, &f, 4); return u; };

        put(0, fbits_v(f3f(target, 0x268)), 2);
        put(1, fbits_v(f3f(target, 0x264)), 2);
        put(2, fbits_v(f3f(target, 0x26C)), 2);
        put(3, fbits_v(f3f(cand, 0x268)), 2);
        put(4, fbits_v(f3f(cand, 0x264)), 2);
        put(5, fbits_v(f3f(cand, 0x26C)), 2);
        put(6, fbits_v(target->damage), 10); // raw float bits, fmt reads the slot as dword
        put(7, fbits_v(cand->damage), 10);
        put(8, fbits_v(target->score_a), 2);
        put(9, fbits_v(target->score_b), 2);
        put(10, fbits_v(cand->score_a), 2);
        put(11, fbits_v(cand->score_b), 2);
        put(12, target->i254, 10);
        put(13, target->d22c, 10);
        put(14, target->d230, 10);
        put(15, cand->i254, 10);
        put(16, cand->d22c, 10);
        put(17, cand->d230, 10);
        put(18, target->b261, 8);
        put(19, target->d264, 8);
        put(20, cand->b261, 8);
        put(21, cand->d264, 8);
    }

    // -----------------------------------------------------------------------
    // 0x1D7990: score_candidate(rec). fills rec->score_b / d234 / d238 / i268 and sets
    //   use_score_b = 1, b0d = 1. returns 0 always (the record is the output).
    // FIXME: 0x184C00 takes 10 args from the aimbot estimator; the call below keeps the same
    //   argument order but some are local view objects built by 0x17EA80/0x482BF0/0x47F0D0.
    // -----------------------------------------------------------------------
    unsigned int score_candidate(AimRecord* rec)
    {
        if (!rec)
            return 0;

        rec->b0d = 0;
        rec->score_b = 0.0f;
        rec->d234 = 0;
        rec->d238 = 0;
        if (rec->b0c == 0)
            return 0;

        checkpoint(7);
        void* ctx27c = reinterpret_cast<void*>(static_cast<uintptr_t>(rec->d27c));
        const unsigned int resolver = thunk_EXT_FUN_6c914ed0();
        FUN_4019d4c0(reinterpret_cast<uint8_t*>(ctx27c) + 0x4D0, reinterpret_cast<void*>(resolver));
        const float estimate = (float)FUN_401d92b0(ctx27c, rec);

        const unsigned int lp = FUN_4017ea80();
        const unsigned int i278 = rec->i278;      // arg to 0x184C00 (field tag)
        const unsigned int field_27c = rec->d27c; // arg to 0x184C00 (entity/ctx)
        const unsigned int ctx = *reinterpret_cast<unsigned int*>(static_cast<uint8_t*>(ctx27c) + 0x24);
        FUN_4017ea80();
        const unsigned int view = FUN_40482bf0();
        char local_1c[12] = {};
        const unsigned int v = FUN_4047f0d0(local_1c, view);

        // 0x184C00 builds the candidate shot result. outputs: rec+0x248 (ints),
        // rec+0x14 (hitbox), rec+0x18 (hitgroup array up to 0x218).
        const int res = FUN_40184c00(v, rec, estimate, static_cast<float>(field_27c), ctx, i278, lp,
                                     reinterpret_cast<int>(rec) + 0x248,
                                     reinterpret_cast<int>(rec) + 0x14,
                                     reinterpret_cast<int>(rec) + 0x18);
        if (res > 0)
        {
            checkpoint(8);
            rec->use_score_b = 1;
            rec->score_b = static_cast<float>(res);
            const float a = static_cast<float>(*reinterpret_cast<int*>(reinterpret_cast<uint8_t*>(rec) + 0x248));
            rec->d234 = a;
            const float b = rec->i254 < 3
                                ? static_cast<float>(*reinterpret_cast<int*>(reinterpret_cast<uint8_t*>(rec) + 0x24C))
                                : a;
            rec->d238 = b;

            // "exact" path: only when the result equals the special constant and the rec is marked
            if (rec->d234 != kf(0x70F1BC) || rec->b258 == 0)
            {
                checkpoint(9);
                int bonus = 0;
                // hitgroup slots 0x18..0x218 (0x80 dwords): +2 for every hitgroup that passes
                // 0x1DB680 (armor/penetration check against rec->b21c)
                const int* hg = reinterpret_cast<const int*>(reinterpret_cast<uint8_t*>(rec) + 0x18);
                for (int i = 0; hg + i < reinterpret_cast<const int*>(reinterpret_cast<uint8_t*>(rec) + 0x218); ++i)
                {
                    if (*reinterpret_cast<const float*>(&hg[i]) != kf(0x646D48) &&
                        FUN_401db680(*reinterpret_cast<const float*>(&hg[i]), rec->b21c, rec) != 0)
                    {
                        bonus += 2;
                    }
                }

                // score deltas: candidate score vs old score, with the d234/d238 falloff curve
                const float score_term =
                    rec->score_b * kf(0x646CFC) + static_cast<float>(rec->i268) +
                    rec->d234 * kf(0x640D5C) +
                    (rec->d238 - rec->d234) * kf(0x646CEC) -
                    rec->score_a * kf(0x646CFC) -
                    static_cast<float>(rec->d22c) * kf(0x640D5C) -
                    (static_cast<float>(rec->d230) - static_cast<float>(rec->d22c)) * kf(0x646CEC);
                int i268 = static_cast<int>(score_term);
                rec->i268 = i268;
                rec->i268 = i268 + bonus;

                // min damage threshold, halved while tickbase charge is available and the
                // prediction fraction is below epsilon
                float min_dmg = raw_ref<float>(0xCA026C);
                if (slot24_call() != 0 && FUN_401ea2b0() != 0)
                {
                    unsigned char* ctx_d0 = raw_ref<unsigned char*>(0x79E4D0);
                    if (ctx_d0 && *reinterpret_cast<float*>(ctx_d0 + 0xDC) <= kf(0x646DE0))
                        min_dmg = static_cast<float>(static_cast<int>(min_dmg * kf(0x640D64)));
                }

                // penalty when actual damage is far above the required minimum
                const float denom = min_dmg;
                const float over = (min_dmg + kf(0x646DEC)) / denom;      // damage/threshold ratio
                const float dmg_ratio = static_cast<float>(rec->damage) / denom;
                const float over_clamped = clamp_lo_hi(over, kf(0x646D18));
                const float factor = (dmg_ratio <= over_clamped) ? dmg_ratio : over_clamped;
                int iVar12 = static_cast<int>(static_cast<float>(rec->i268) - factor * kf(0x70F2F8));
                rec->i268 = iVar12;

                if (rec->hitbox < 0)
                    rec->hitbox = static_cast<int>(rec->damage);
                if (static_cast<int>(min_dmg) <= rec->hitbox && rec->i254 == 3)
                    rec->i268 = iVar12 + 100;

                checkpoint(10);
                rec->b0d = 1;

                // second factor: uses hitbox instead of damage
                const float hit_ratio = static_cast<float>(rec->hitbox) / denom;
                const float f2 = (hit_ratio <= over_clamped) ? hit_ratio : over_clamped;
                rec->i268 = static_cast<int>(f2 * kf(0x70F2F8) + static_cast<float>(rec->i268));
                return 0;
            }
        }

        // estimator failed -> mark the record dead
        rec->b0c = 0;
        rec->i268 = 0;
        return 0;
    }
} // namespace rage
