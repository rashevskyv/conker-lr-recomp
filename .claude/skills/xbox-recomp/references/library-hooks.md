# Library hooks: what every port overrides, and where

The XDK libraries (D3D8LTCG, DSOUND, XPP, XAPI) and the MSVC CRT are linked into every XBE. Same
XDK build → same bytes, only relocated addresses differ. So the hooks are the same mechanism in
every game; only the addresses change. Find them by body match from the closest donor.

## Address table (from the five ports' `src/recomp_manual.c` and `src/main.c`)

| Hook | NFSU2 | NFSU1 | Carbon | FlatOut 2 | Burnout 3 |
|---|---|---|---|---|---|
| XDK | 5849 | 5558 | 5849 | 5849 | 5849 |
| Entry point | see main.c | 0x164356 | 0x2EA1E0 | 0x13216D | 0x1D2807 |
| CRT memmove/memcpy | 0x2A7EE0, 0x2A9450 | 0x1B3640 | 0x32C800, 0x32ED70 | 0x218550, 0x21BFD0 (+ title SSE memcpy 0x1C8380) | 0x2442A0 |
| `_ftol2` | 0x2A68EC | 0x1B2344 (not overridden) | 0x32C47C | 0x218FD4 | 0x244DF0 |
| D3D `BlockOnTime` (fence wait) | 0x2E8F20 | 0x1D0340 | 0x35A0C0 | 0x240240 | 0x351770 |
| D3D device pointer global | 0x2F7798 | 0x1DE9E8 | 0x368118 | 0x24C9D8 | 0x35FB48 |
| vblank handler | 0x2F1D80 | 0x1D9BB0 | 0x362050 | 0x242AF0 | 0x356DA0 |
| PGRAPH handler | 0x2F22F0 | 0x1DA120 | 0x3625C0 | 0x243060 | 0x357000 |
| flip queue | 0x2F2080 | 0x1D9EB0 | 0x362350 | 0x242DF0 | |
| DSOUND DSP command post (ack) | 0x32EB65 | 0x1E4CA1 | 0x39406B | 0x252E89 | 0x2F7EC2 |
| DSOUND AC'97 channel reset (NABM table) | 0x33518D | 0x1EA5B2 (0x1EB200) | 0x399A64 (0x39A6B0) | 0x2596A8 (0x26C8F8) | 0x2FE736 |
| DSOUND lock enter/leave | 0x32BFF0 | 0x1E28B0 / 0x1E28D2 | 0x391BB0 / 0x391BD2 | 0x24EF10 / 0x24EF32 | |
| DSOUND EP watchdog reset | – | – | 0x3947ED (skip return 0x394AD1) | 0x25360B (skip return 0x2538EF) | |
| `XGetVideoFlags` (widescreen) | 0x21AEA8 | 0x1BBEF0 | 0x2E9C77 | – | |

Empty cell = not recorded in the notes. Before relying on a cell, open the donor's
`recomp_manual.c` and read the hook's comment: it states the calling convention and why.

## How to find a hook in a new XBE

1. **Body match** (first choice):
   ```bash
   python3 scripts/match_hooks.py donor/default.xbe new/default.xbe 0x240240 0x242AF0 0x243060 ...
   ```
   It masks 4-byte immediates/displacements and searches executable sections. Use the donor with
   the same XDK build. A unique hit at 24 instructions is strong; a hit found only at 8-12 is a
   guess. FO2's author used the same idea (`match.py`, immediates masked; NFSU1: "first 24
   instructions, normalised").
2. **Check each hit** in the new XBE's disassembly: same `ret N`, same register for `this`
   (`ecx` for thiscall), same constants (0xFEC0010B for AC'97, 0xFD000000 + 0x400108 for PGRAPH,
   `+0x30`/`+0x2C` device offsets for the fence).
3. **No match** (different XDK): find it by behaviour:
   - Fence wait: the function D3D `Present`/`Swap`/`KickOff` calls that spins comparing
     `*(device+0x30)` with a fence. Watchdog stack (`RECOMP_WATCHDOG_SECS`) sits in it.
   - vblank/PGRAPH handlers: called from D3D's DPC and its busy-waits; they read PCRTC/PGRAPH
     interrupt registers at 0xFD600100 / 0xFD400100 (vblank writes PCRTC_INTR, spins on
     PMC_INTR bit 24).
   - DSP ack: DSOUND stores a command word at `scratch + 0x810` and spins until it reads 0;
     the watchdog stack is in `DSOUND` after `MmGetPhysicalAddress`.
   - AC'97 reset: writes 2 to `[nabm + 0xFEC0010B]` then spins on a hoisted register copy.
   - memmove: the CRT body with negative-index jump vectors
     (`grep "RECOMP_ITAIL(MEM32(.* \* 4 + 0x" gen/*.c`).
   - Ghidra Function ID names CRT/XDK helpers (`tools/ghidra_naming/run_ghidra.sh`).

## Why each hook exists (mechanism, same in every game)

| Hook | Without it | Fix pattern |
|---|---|---|
| memmove/memcpy | tail and backward copies use negative-index jump tables the lifter cannot follow → copies silently lose their tail | replace with host `memmove`; cdecl, `eax = dst`, `esp += 4` |
| title SSE memcpy (FO2) | computed jump into a `movsb` run | same replacement |
| `_ftol2` | correct but hottest leaf (4.4% of a race) | native, exact incl. `ecx`, x87 top; `RECOMP_NATIVE_CHECK=1` |
| `BlockOnTime` | nobody releases the GPU semaphore → spin, or a fake "caught up" lets D3D overwrite ring space | `nv2a_pb_set_semaphore_target(*(dev+0x30))` once, then run `sub_X_gen` |
| vblank + PGRAPH handlers | DPC thread and D3D busy-wait interleave; flip target missed → `PersistDisplay` hangs; retires counted twice → FLIP_STALL 250 ms each frame (Carbon 3.7 fps) | run at DISPATCH (`d3d_isr_enter`: suspend GIL, `KfRaiseIrql(2)`, resume); read retire index `blk+0x1BC` only after the raise; PGRAPH under `nv2a_pb_trap_lock`; report `nv2a_pb_flip_retired` |
| PGRAPH flip interval | title caps at 30 fps via presentation interval 2 | rewrite to 1 in the PGRAPH wrapper; `NFSU2_FPS_CAP=30` keeps the title's |
| DSP ack | no DSP → spin on the command word | `xbox_ApuDspAckWord(scratch + 0x810)`, scratch = `***(this+8+0x10)`, then `_gen` |
| AC'97 reset | MSVC hoisted the poll load → infinite spin; Windows answered with a write trap, POSIX/Switch cannot | hand rewrite of the body with the reset completing at once (FO2 `sub_002596A8`) |
| EP watchdog (DSOUND 5849, flags 0x400B only) | stubbed EP reads 0 instead of 0xCCCCCC → APU reset ~60×/s, intro freezes | skip only the call with the watchdog's return address |
| `XGetVideoFlags` + `AvSendTVEncoderOption(6)` | 4:3 only | widescreen bit 0x00010000 in both (NFSU2); else 16:9 stretch |

## Override code conventions (`src/recomp_manual.c`)

```c
#define RECOMP_GENERATED_CODE
#include "recomp_funcs.h"          /* guest registers are thread-local: never declare your own g_eax */

extern void sub_00240240_gen(void); /* keeps the lifted body under this name */
void sub_00240240(void)             /* replaces every caller's target, incl. the dispatch table */
{
    /* ... act, then: */
    sub_00240240_gen();             /* wrapper: the lifted body pops its own return address */
}

static void crt_memmove(void)       /* full replacement: you pop the return address */
{
    uint32_t dst = MEM32(esp + 4), src = MEM32(esp + 8), n = MEM32(esp + 12);
    if (n) memmove((void *)XBOX_PTR(dst), (const void *)XBOX_PTR(src), n);
    eax = dst;
    esp += 4;                       /* + N for stdcall `ret N` */
}
```

- Replacement: pop the return address yourself (`esp += 4`, plus the `ret N` bytes). Keep
  `g_ebp`/`g_seh_ebp` as the original leaves them.
- Calling lifted code from an override: `PUSH32(esp, <guest return VA>); RECOMP_ABI_CALL(va, sub_X);`.
- Skip one call site only: compare `MEM32(esp)` (the guest return address) with that site.
- An address that is not a function start (inside padding): answer it in
  `recomp_lookup_manual(va)`.
- Native rewrites of hot leaves: same arithmetic order, no FMA (`-ffp-contract=off` on ARM),
  `RECOMP_NATIVE=0` runs the lifted body, `RECOMP_NATIVE_CHECK=1` runs both and logs
  `[native] ... mismatch`. Ship only with 0 mismatches over millions of calls.
- Keep `recomp_icall_fail_log`, `recomp_icall_not_code_log`, `recomp_unimpl` from the donor.
- After editing: `LIFT_ONLY=1 tools/regen.sh`, then rebuild.

## Seeds that carry over (same XDK)

FO2's `config/seed_functions.json` notes the cross-game equivalents. Find their addresses in the
new XBE with `match_hooks.py` and add them on day one:

- `PsCreateSystemThreadEx` StartContext1 (FO2 0x1320F9 = Burnout 3 0x1D2793 = Carbon 0x2EA16C).
- XPP indirect-call targets and the XID class driver `AddDevice` (Burnout 3 0x364C40, reached via
  the table at 0x362AF4; FO2 0x2D8187). Without them the pad enumerates but never attaches.
- XPP code after zero padding (Carbon 0x39B15C; without it USB never started).

## Per-title defaults in `src/main.c`

Set with `setenv(name, value, 0)` so `<x>_env.txt` still wins:
`RECOMP_VBLANK=1`, `RECOMP_AC97_READY=plain`, `RECOMP_USB=1`, `RECOMP_PB_EXEC=1`, Switch
`RECOMP_QUIET=1`. Seen per game: `RECOMP_CULL=0` (B3, FO2), `RECOMP_INLINE_FFP=1` and
`RECOMP_PRESENT_CROP_Y=16` (B3), `RECOMP_APU_DOWNMIX=10:0.25:0.25` (FO2, FMOD reverb bin).
APU: `mcpx_apu_init_standalone`, then `xbox_MmioRegister(0xFE800000, 0xFE880000, ...)`.
