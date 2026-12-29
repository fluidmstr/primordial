# rage (readable recomp, not built into the dll)

hand-cleaned sources for the rage subsystem, recovered from the decompiled clean-region corpus
(the same code that sits compiled in `../raw/all_cpp.lib`). they are **reading material only** -
`build.bat` does not compile this folder, the live cheat runs the raw image detours.

style: same as the rest of `src/`, offsets/rvas inline, `DO NOT TOUCH` where the original order
matters.

## files

| file | dump rvas | what |
|---|---|---|
| `rage.hpp` | `0xCA0780` tickbase state, `0xCA01E8` gate, `0x79E4AC` raw globals, `0x2A4` aimbot record | shared layouts + `static_assert`ed offsets |
| `tickbase.cpp` | `0x1EA800` run, `0x1EA2B0` can_charge, `0x1EBE30` shift, `0x1D33F0` gate_update, `0x1EB590` recover + helpers `0x1EA250` `0x1EA080` `0x1D2A40` `0x1EA2A0` … | the double-tap / tickbase state machine |
| `aimbot.cpp` | `0x1D5170` reset_records, `0x1D66A0` copy_record, `0x1D6F90` record_better, `0x1DBA70` boost_accuracy | hitscan candidate record primitives ("accuracy boost") |
| `aimbot_score.cpp` | `0x1D6300` pack_fmt_args, `0x1D7990` score_candidate | 22-entry fmt arg packer for "accuracy boosted" log; `use_score_b` estimator (0x1D92B0 / 0x184C00, hitgroup bonus via 0x1DB680, min-damage penalty curve) |
| `hitscan.cpp` | `0x1D7E00` hitscan_evaluate | **structural** recomp of the 1106-line target loop: lazy init -> target collect (0x402263D0/0x40231C80) -> 50-record pool (0x1D5170/0x1DC180/0x1D4FD0) -> gates (0xCA0254 block, mode 0xCA0308) -> score loop (0x1D7990) -> commit (cmd flags 0x80000, 0x1DBA70, 0x1E7930). container/string noise folded |
| `antiaim.cpp` | jitter branch of `0x1C3DC0` (lines ~555..716) | jitter amount + odd-tick flip + (-180,180] wrap |

## still pseudocode only (compiled in all_cpp.lib, not cleaned yet)

- `0x48EF70` CreateMove hook (1139 lines) - the orchestrator: calls tickbase (`0x1EA800`),
  antiaim (`0x1C3DC0`), tickbase gate updates (`0x1D33F0`), charge/shift (`0x1EBE30`), etc.
- `0x1C3DC0` full body (1695 lines) - desync, fake angles, body yaw, lua aa callbacks.
- `0x1D7E00` is a structural recomp only (`hitscan.cpp`) - the exact per-record arithmetic inside
  0x1DC180/0x1D4FD0 is still pseudocode.
- `0x1DD010` penetration/candidate builder.

decompiled pseudocode for those lives in `reconstructed\all_cpp\` locally (not in this repo).

## known decompile traps

- `tickbase_run` keeps executing after it clears `active`; only `can_apply` reads it later.
- `shift_limit = 0` in the blocked-weapon branch is overwritten right after in the dump; it is
  dead code there, kept for parity in `tickbase.cpp`.
- `charge_ticks`/`shift_used` are set from `history[0]` BEFORE the `history[]` wipe loop; order
  matters.
- `boost_accuracy` candidate seeding is float-pointer math in the decompile (`pfVar5[0x84]` etc.)
  -> the readable version uses byte offsets 0x0/0x4/0x8 for the origin and 0x284..0x28C for the
  velocity source.
