// TODO(recomp): aimbot/hitscan record layer. hand-cleaned from the dump. the monster target loop
//   (0x1D7E00, 1100 lines) and the penetration scan (0x1DD010) are still only in
//   reconstructed\all_cpp; this file covers the record primitives they share.
//
// rvas:
//   0x1D5170  reset_records(records, count)  - zero a 0x2A4 record, damage = -1.0f, hitbox = -1
//   0x1D66A0  copy_record(dst, src)          - msvc struct assignment (full 0x2A4)
//   0x1D6F90  record_better(a, b)            - candidate ordering used by hitscan + boost_accuracy
//   0x1DBA70  boost_accuracy(out, target)    - "accuracy boost": 4 candidate positions along the
//                                              target velocity, keep the best one if it beats target
//   0x1D7990  score_candidate(cand)          - extern, not recompiled here
//   0x1D6300  commit_fields(target, cand)    - extern, 22 field pointers in the dump (see note)
//
// i hate this project

#include "rage.hpp"

#include <cmath>
#include <cstring>

extern "C" {
    unsigned int FUN_401d7990(void* candidate);                   // 0x1D7990
    unsigned int FUN_401d6300(void);                              // 0x1D6300 (22 field ptr args)
    void         FUN_40097d20(void* out, const wchar_t* fmt, ...); // 0x97D20 fmt log
    void         FUN_40194480(void);                              // 0x194480 clear fmt buffer
    void         FUN_4013dce0(void);                              // 0x13DCE0 assert-fail helper
    void         FUN_401dd010(void);                              // 0x1DD010 build hitgroup records
    void         FUN_40477d10(void);                              // 0x477D10 ray/world context
}

namespace rage
{
    namespace
    {
        // dump float constants (rva = va - 0x40000000)
        inline float kf(uint32_t rva) { return raw_ref<float>(rva); }
        inline float f3(const void* base, uint32_t off) // float read at byte offset
        {
            return *reinterpret_cast<const float*>(static_cast<const uint8_t*>(base) + off);
        }
    }

    // -----------------------------------------------------------------------
    // 0x1D5170: resets every field the candidate code reads. the 0x200-byte data[] payload is
    // NOT touched (0x1DD010 overwrites it when a candidate is built).
    // NOTE: 0x258, 0x25C, 0x260, 0x261 and 0x294..0x2A0 are also left alone by the original.
    //   don't "fix" this into a memset, callers depend on the untouched fields surviving.
    // -----------------------------------------------------------------------
    void reset_records(AimRecord* records, int count)
    {
        if (!records || count <= 0)
            return;
        for (int i = 0; i < count; ++i)
        {
            AimRecord& r = records[i];
            r.q00[0] = 0;
            r.q00[1] = 0;
            r.d08 = 0;
            r.b0c = 0;
            r.b0d = 0;
            r.damage = -1.0f;   // 0xBF800000
            r.hitbox = -1;      // 0xFFFFFFFF
            r.b21c = 0;
            r.score_a = 0.0f;
            r.score_b = 0.0f;
            r.use_score_b = 0;
            r.d22c = 0; r.d230 = 0; r.d234 = 0; r.d238 = 0; r.d23c = 0; r.d240 = 0;
            r.d244 = 0; r.d248 = 0; r.d24c = 0; r.d250 = 0; r.i254 = 0;
            r.b259 = 0;
            r.d264 = 0;
            r.i268 = 0;
            r.d26c = 0;
            r.b270 = 0;
            r.d274 = 0;
            r.i278 = 0;
            r.d27c = 0;
            r.d280 = 0;
            r.b290 = 0;
        }
    }

    // -----------------------------------------------------------------------
    // 0x1D66A0: plain memberwise copy, msvc turns it into ~40 mov instructions.
    // -----------------------------------------------------------------------
    void copy_record(AimRecord* dst, const AimRecord* src)
    {
        if (!dst || !src || dst == src)
            return;
        *dst = *src;
    }

    // -----------------------------------------------------------------------
    // 0x1D6F90: true when candidate a outranks candidate b.
    //   thresholds: kf(0x640DA4) = 5.0f score dead zone, kf(0x640DA8) = 6.0f damage gap,
    //   raw[0xCA026C] = configured min damage threshold.
    // -----------------------------------------------------------------------
    bool record_better(const AimRecord* a, const AimRecord* b)
    {
        const float threshold = raw_ref<float>(0xCA026C);

        // a meets the min damage bar and b does not -> a wins outright
        if (threshold <= a->damage && b->damage <= threshold && threshold != b->damage)
            return true;

        float sa, sb;
        if (!a->use_score_b || !b->use_score_b)
        {
            sa = a->score_a;
            sb = b->score_a;
        }
        else
        {
            sa = a->score_b;
            sb = b->score_b;
        }

        // decompile: (uint)(sb - sa) & 0x7FFFFFFF, i.e. fabs without the lib call
        const bool close_score = (sa < sb) || (std::fabs(sb - sa) <= kf(0x640DA4));

        // damage meaningfully higher than b's, when b actually cleared the threshold too
        if (b->damage <= a->damage && kf(0x640DA8) < std::fabs(b->damage - a->damage))
            return true;

        if (close_score)
        {
            if (a->i254 != b->i254)
                return a->i254 < b->i254;
            if (a->b261 != b->b261 && a->i278 != 0 && b->i278 != 0)
                return a->b261 != 0;
        }
        return a->i268 < b->i268;
    }

    // -----------------------------------------------------------------------
    // 0x1DBA70: "accuracy boost".
    //   1. only for records in state {0,1,3} with i278 != 1 and b290 set
    //   2. 4 candidate records at origin + velocity * {1, 2, kf(0x640D90), kf(0x640DA0)}
    //      where velocity = (target[0x284..0x28C] - origin) / kf(0x640DA4)
    //   3. score each candidate (0x1D7990) and walk them with the same ordering as
    //      record_better(); keep the best one that is not the target itself
    //   4. if the winner is "valid" (b0c && b0d) and !record_better(target, winner):
    //      commit its fields into target (0x1D6300), log "accuracy boosted: ...",
    //      copy_record(target, winner), out[0x2A4] = 1
    // FIXME: 0x1D6300 takes 22 pointers to individual fields of both records. readable version
    //   treats it as commit_fields(target, winner); the dump call lists them in this order:
    //     0x268/0x264/0x26C, 0x10, 0x220/0x224, 0x254, 0x22C/0x230, 0x261, 0x260
    //   (target fields first, then candidate fields).
    // -----------------------------------------------------------------------
    uint8_t boost_accuracy(uint8_t* out, AimRecord* target)
    {
        out[0x2A4] = 0;
        if (!target)
            return 0;

        const uint32_t state = target->d218;
        if (!(state == 0 || state == 1 || state == 3))
            return 0;
        if (target->i278 == 1 || target->b290 == 0)
            return 0;

        AimRecord cand[4];
        reset_records(cand, 4);

        // seed all 4 slots from the target; origin/position floats live at 0x0/0x4/0x8
        auto put_f32 = [](AimRecord& r, uint32_t off, float v) {
            std::memcpy(reinterpret_cast<uint8_t*>(&r) + off, &v, 4);
        };
        const float ox = f3(target, 0x000);
        const float oy = f3(target, 0x004);
        const float oz = f3(target, 0x008);
        for (int i = 0; i < 4; ++i)
        {
            cand[i].d218 = state;
            cand[i].d274 = target->d274;
            cand[i].d27c = target->d27c;
            cand[i].d29c = target->d29c;
            cand[i].b290 = target->b290;
            put_f32(cand[i], 0x000, ox);
            put_f32(cand[i], 0x004, oy);
            put_f32(cand[i], 0x008, oz);
        }

        // velocity = (target.position_at_0x284 - origin) / kVelDiv
        const float vel_div = kf(0x640DA4);
        const float vx = (f3(target, 0x284) - ox) / vel_div;
        const float vy = (f3(target, 0x288) - oy) / vel_div;
        const float vz = (f3(target, 0x28C) - oz) / vel_div;

        const float mul[4] = { 1.0f, 2.0f, kf(0x640D90), kf(0x640DA0) };
        for (int i = 0; i < 4; ++i)
        {
            put_f32(cand[i], 0x000, ox + vx * mul[i]);
            put_f32(cand[i], 0x004, oy + vy * mul[i]);
            put_f32(cand[i], 0x008, oz + vz * mul[i]);
        }

        // build hitgroup/penetration payloads for the candidate points
        FUN_40477d10();
        FUN_401dd010();

        // pick the best candidate (the inline compare in the original is record_better() again)
        AimRecord* best = target;
        for (int i = 0; i < 4; ++i)
        {
            if (cand[i].b21c == 0)
                continue;
            (void)FUN_401d7990(&cand[i]);
            if (record_better(&cand[i], best))
                best = &cand[i];
        }

        if (best == target)
            return 0;
        if (!(best->b0c != 0 && best->b0d != 0))
            return 0;
        if (record_better(target, best))
            return 0;

        // winner beats the target -> commit it into the target record
        // (dump: FUN_401d6300(target+0x268, target+0x264, ..., best+0x260))
        FUN_401d6300();
        FUN_40097d20(nullptr,
                     L"accuracy boosted: score[{}|{}|{} -> {}|{}|{}], dmg[{} -> {}], "
                     L"hc[{}|{} -> {}|{}], safe[{}|{}|{} -> {}|{}|{}], safe body lean[{}|{} -> {}|{}]");
        FUN_40194480();
        copy_record(target, best);
        out[0x2A4] = 1;
        return 1;
    }
} // namespace rage
