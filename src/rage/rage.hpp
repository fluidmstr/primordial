#pragma once
// TODO(recomp): rage/*.cpp are hand-cleaned recompilation notes, NOT part of the dll build.
//   the live code is the dump image (src/image_data.bin) + src/raw/all_cpp.lib; these files exist
//   so a human can read what the rage subsystem actually does without Ghidra.
// NOTE(2026): every struct below is read straight out of the mapped dump at g_raw_base + rva.
//   DO NOT reorder fields. layouts were checked against the decompiled access offsets
//   (dump va - 0x40000000 = rva, base is always 0x40000000).

#include <cstdint>
#include <cstddef>

extern "C" unsigned char* g_raw_base;

namespace rage
{
    template <typename T>
    inline T* raw(uint32_t rva) { return reinterpret_cast<T*>(g_raw_base + rva); }
    template <typename T>
    inline T& raw_ref(uint32_t rva) { return *reinterpret_cast<T*>(g_raw_base + rva); }

    // -----------------------------------------------------------------------
    // tickbase state: dump va 0x40CA0780 (rva 0xCA0780)
    // HACKHACK: the whole tickbase hack is a state machine on this struct. the vm and the clean
    //   code both touch it raw by offset, the "g_tickbase" name is ours.
    // -----------------------------------------------------------------------
    struct TickbaseState
    {
        int   charge;              // 0x000  controllable tickbase credit
        int   pad_004;
        int   charge_snapshot;     // 0x008  charge at the start of the tick; must stay >= charge
        int   pad_00c;
        int   keep_tickbase;       // 0x010  shift() arg3: 1 = don't subtract from netvar tickbase
        int   reserve_014;         // 0x014  charge chosen by shift() this tick (>0 = shift active)
        int   reserve_018;         // 0x018  raw_globals->field_1c snapshot from shift()
        int   pad_01c[3];
        int   charge_cap;          // 0x028  (0x40CA07A8) upper clamp for the gate limit
        int   pad_02c;
        uint8_t pad_030[2];
        uint8_t flag_32;           // 0x032  "shift armed" flag, blocks can_charge
        uint8_t flag_33;           // 0x033  sticky copy of flag_32 after first shift
        uint8_t active;            // 0x034  tickbase_run got past the charge check
        uint8_t charging;          // 0x035  charge currently being held in (else branch of run)
        uint8_t pad_036;
        uint8_t blocked;           // 0x037  weapon is not knife -> shift cancelled
        int   history[0x40];       // 0x038  per-command charge history, -1 = empty
        int   history_size;        // 0x138
        int   charge_ticks;        // 0x13C  charge spent in the last shift (-1 = unset)
        int   shift_slot;          // 0x140
        int   shift_used;          // 0x144
        int   pad_148[2];
        int   shift_limit;         // 0x150
        int   shift_correction;    // 0x154  ticks to add back on the next shift (blocked shift)
        int   pad_158;
        int   restore_slot;        // 0x15C
        int   restore_value;       // 0x160
        uint8_t pad_164[0x1C];
        int   clear_flag;          // 0x180
        void* api_charge;          // 0x184  resolver object 0x31CB527 (latency api)
        int   api_flags;           // 0x188  bit0/bit1 = api_charge/api_shift resolved
        void* api_shift;           // 0x18C
    };
    static_assert(offsetof(TickbaseState, charge_snapshot) == 0x008, "tickbase layout");
    static_assert(offsetof(TickbaseState, reserve_018)     == 0x018, "tickbase layout");
    static_assert(offsetof(TickbaseState, flag_32)         == 0x032, "tickbase layout");
    static_assert(offsetof(TickbaseState, history)         == 0x038, "tickbase layout");
    static_assert(offsetof(TickbaseState, charge_ticks)    == 0x13C, "tickbase layout");
    static_assert(offsetof(TickbaseState, shift_limit)     == 0x150, "tickbase layout");
    static_assert(offsetof(TickbaseState, restore_slot)    == 0x15C, "tickbase layout");
    static_assert(offsetof(TickbaseState, clear_flag)      == 0x180, "tickbase layout");
    static_assert(offsetof(TickbaseState, api_flags)       == 0x188, "tickbase layout");
    static_assert(sizeof(TickbaseState)                    == 0x190, "tickbase layout");

    // gate byte machine: dump va 0x40CA01E8 (rva 0xCA01E8)
    struct TickbaseGate
    {
        uint8_t b1e8;              // 0x00 (0x40CA01E8)
        uint8_t allowed;           // 0x01 (0x40CA01E9) read by tickbase_run via 0x1D2A20
        uint8_t b1ea;              // 0x02 (0x40CA01EA)
        uint8_t pad_03;
        int     limit;             // 0x04 (0x40CA01EC) allowed tickbase offset
        uint8_t pad_08[0xE];
        uint8_t b1fe;              // 0x16 (0x40CA01FE) early-round / warmup gate
    };
    static_assert(offsetof(TickbaseGate, limit) == 0x04, "gate layout");
    static_assert(offsetof(TickbaseGate, b1fe)  == 0x16, "gate layout");

    // dump va 0x4079E4AC (rva 0x79E4AC): engine tick/interval block shared by tickbase code
    struct RawGlobals
    {
        uint8_t pad_00[0x10];
        float   curtime;           // 0x10  tickbase * interval (written by the corrector)
        uint8_t pad_14[8];
        int     field_1c;          // 0x1C  current sim tick count (compared vs sim budget)
        float   interval;          // 0x20  tick interval seconds (0.015625 on 64 tick)
    };
    static_assert(offsetof(RawGlobals, curtime)  == 0x10, "raw globals layout");
    static_assert(offsetof(RawGlobals, field_1c) == 0x1C, "raw globals layout");
    static_assert(offsetof(RawGlobals, interval) == 0x20, "raw globals layout");

    // per-command prediction record returned by 0x4048A280(idx): +0x0c tickbase, +0x10 fraction
    struct PredictionRecord
    {
        uint8_t pad_00[0x0C];
        int     tickbase;          // 0x0C
        float   fraction;          // 0x10 1.0f = corrected
    };

    // ---- inline accessors for the globals scattered around the tickbase code ----
    inline TickbaseState& tb()        { return raw_ref<TickbaseState>(0xCA0780); }
    inline TickbaseGate&  gate()      { return raw_ref<TickbaseGate>(0xCA01E8); }
    inline RawGlobals&    rawg()      { return raw_ref<RawGlobals>(0x79E4AC); }

    inline uint8_t* server_block()    { return raw_ref<uint8_t*>(0x984890); }   // DAT_40984890
    inline int  server_tick()         { return *reinterpret_cast<int*>(server_block() + 0x4D30); }
    inline int  server_ticks_16c()    { return *reinterpret_cast<int*>(server_block() + 0x16C); }

    // 0x4079E4BC + 4: index of the newest command in the prediction history
    inline int& cmd_history_head()    { return raw_ref<int>(0x79E4BC + 4); }
    // 0x4079E4BC + 0x30: button/flag bitfield the tickbase cleanup clears (bit0 + bit 0x800)
    inline uint32_t& cmd_flags()      { return raw_ref<uint32_t>(0x79E4BC + 0x30); }

    // netvar offsets resolved by the loader (0xCCA134 = m_nTickBase, 0xCCBB20 = item def index)
    inline int netvar_tickbase_off()  { return raw_ref<int>(0xCCA134); }
    inline int netvar_weapon_id_off() { return raw_ref<int>(0xCCBB20); }

    // ---- tickbase helpers (tickbase.cpp) ----
    bool has_weapon_alive();        // 0x1EA250
    bool has_reserved_charge();     // 0x1EA2A0
    int  history_average();         // 0x1EA080
    int  charge_cap_value();        // 0x1EA130 (reads tb().charge_cap)
    int  charge_snapshot_value();   // 0x1EA240
    bool charge_flag();             // 0x1EBFF0
    bool gate_allowed();            // 0x1D2A20 (reads gate().allowed)
    int  sim_budget();              // 0x1D2A40

    // ---- aimbot records (aimbot.cpp) ----
    struct AimRecord
    {
        uint32_t q00[2];           // 0x000 qword
        uint32_t d08;              // 0x008
        uint8_t  b0c;              // 0x00C
        uint8_t  b0d;              // 0x00D
        float    damage;           // 0x010 default -1.0f, compared with the min dmg threshold
        int32_t  hitbox;           // 0x014 default -1
        uint32_t data[0x80];       // 0x018..0x217
        uint32_t d218;             // 0x218 state (0/1/3 accepted by boost_accuracy)
        uint8_t  b21c;             // 0x21C
        float    score_a;          // 0x220
        float    score_b;          // 0x224
        uint8_t  use_score_b;      // 0x228
        uint32_t d22c;             // 0x22C..0x250
        uint32_t d230;
        float    d234;             // 0x234 (score baseline, stored as float bits)
        float    d238;             // 0x238 (score falloff value)
        uint32_t d23c;
        uint32_t d240;
        uint32_t d244;
        uint32_t d248;
        uint32_t d24c;
        uint32_t d250;
        int32_t  i254;             // 0x254
        uint8_t  b258;             // 0x258
        uint8_t  b259;             // 0x259
        uint8_t  pad_25a[2];
        uint32_t d25c;             // 0x25C
        uint8_t  b260;             // 0x260
        uint8_t  b261;             // 0x261
        uint8_t  pad_262[2];
        uint32_t d264;             // 0x264
        int32_t  i268;             // 0x268
        uint32_t d26c;             // 0x26C
        uint8_t  b270;             // 0x270
        uint8_t  pad_271[3];
        uint32_t d274;             // 0x274
        int32_t  i278;             // 0x278
        uint32_t d27c;             // 0x27C
        uint32_t d280;             // 0x280
        uint32_t d284;             // 0x284
        uint32_t d288;             // 0x288
        uint32_t d28c;             // 0x28C
        uint8_t  b290;             // 0x290
        uint8_t  pad_291[3];
        uint32_t d294;             // 0x294
        uint32_t d298;             // 0x298
        uint32_t d29c;             // 0x29C
        uint32_t d2a0;             // 0x2A0
    };
    static_assert(sizeof(AimRecord) == 0x2A4, "aimbot record size");
    static_assert(offsetof(AimRecord, damage) == 0x10, "aimbot record layout");
    static_assert(offsetof(AimRecord, i254) == 0x254, "aimbot record layout");
    static_assert(offsetof(AimRecord, i268) == 0x268, "aimbot record layout");
    static_assert(offsetof(AimRecord, b290) == 0x290, "aimbot record layout");

    void reset_records(AimRecord* records, int count);           // 0x1D5170
    void copy_record(AimRecord* dst, const AimRecord* src);      // 0x1D66A0
    bool record_better(const AimRecord* a, const AimRecord* b);  // 0x1D6F90

    // 0x1DBA70: returns 0/1; writes the "boosted" byte at out + 0x2A4 and the chosen record to out
    uint8_t boost_accuracy(uint8_t* out, AimRecord* target);

    // 0x1D6300 / 0x1D7990 (aimbot_score.cpp)
    struct FmtArg { uint32_t value; uint32_t pad; uint32_t type; }; // {value, pad, type: 2=f32 10=i32 8=u8}
    void pack_fmt_args(FmtArg* out, const AimRecord* target, const AimRecord* cand);
    unsigned int score_candidate(AimRecord* rec);

    // 0x1D7E00 (hitscan.cpp) - structural recomp, see the file header
    unsigned int hitscan_evaluate(int ctx, int* list);

    // ---- antiaim (antiaim.cpp) ----
    void run_jitter();              // jitter branch of 0x1C3DC0
} // namespace rage
