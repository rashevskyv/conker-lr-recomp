---
name: xbox-recomp
description: >
  Port an original Xbox game to Nintendo Switch (and Linux) by static recompilation with the
  xboxrecomp toolkit, the way antoxa2584x ported NFS Underground 1/2, NFS Carbon, FlatOut 2 and
  Burnout 3. Use when the user wants to lift an XBE to C, start a new Xbox->Switch port, pick a
  game for it, regenerate lifted code, port library hooks (D3D fence, vblank/PGRAPH, DSP ack,
  AC97 reset, memmove, _ftol2), grow seeds, or debug a boot/render/audio/input/Switch-hardware
  problem in such a port. Triggers: /xbox-recomp, /рекомп, "рекомпіляція", "статична
  рекомпіляція", "порт з Xbox", "портувати з Original Xbox", "xboxrecomp", "XBE".
---

# Xbox static recompilation (xboxrecomp → Switch)

The game's x86 code is lifted instruction by instruction to C. A runtime replaces the Xbox
kernel, executes the NV2A pushbuffer on Vulkan/GL, emulates the APU (audio) and OHCI USB
(pads). The same C builds for Linux (fast debug loop) and for Switch (libnx NRO). No emulator.

```mermaid
flowchart LR
  ISO[disc ISO] -->|tools.xiso unpack| D[game/ + default.xbe]
  D -->|regen.sh: xbe_parser, disasm+seeds, func_id, abi_analysis, recomp| G[gen/ ~100 MB C]
  M[src/recomp_manual.c<br/>hooks + overrides] --> B
  G --> B[CMake: lifted C + game layer + vendored xboxrecomp/]
  B --> L[Linux build<br/>debug loop]
  B --> S[switch/build.sh → NRO]
  L -->|run.log: ICALL fails, STUB, watchdog| SEED[config/seed_functions.json] --> G
```

## Sources (read these, do not guess)

| Repo (github.com/antoxa2584x) | Engine | Started from | Use it for |
|---|---|---|---|
| `nfsu2-sw` | EA (FEng) | xboxrecomp main + PR #128 | **Master notes**: `CLAUDE.md` (887 lines) holds every Horizon/runtime lesson; `PERF_NOTES.md`, `VULKAN_NOTES.md` |
| `nfsu1-sw` | EA, XDK 5558 | nfsu2-sw | Hor+ widescreen, HUD, older XDK |
| `nfsc-sw` | EA (MW engine), XDK 5849 | nfsu1-sw | **Donor for EA games**: same D3D/DSOUND/XPP as NFSU2, tiled-aperture fold |
| `burnout3-sw` (branch `switch`) | Criterion RenderWare | nfsc-sw + upstream sp00nznet/burnout3 | RW games, XMV, kernel-ordinal remap per XDK, `docs/boot.md` (23 blockers) |
| `flatout2-sw` | Bugbear + Lua + FMOD | burnout3-sw | **Newest toolkit (superset)**; donor for non-EA games |

Toolkit upstream: `sp00nznet/xboxrecomp`. Its `templates/new-game/` and `docs/GETTING_STARTED.md`
describe the **Windows/D3D11 path**. Do not use them for a Switch port: **the donor port is the
template.** Toolkit docs worth reading: `docs/INDEX.md` (by-symptom table),
`docs/pipeline/02-disassembly.md`, `04-lifting.md`, `05-runtime.md`, `06-debugging.md`,
`docs/technical/d3d8ltcg-device-context.md`, `kernel-replacement.md`, `candidate-games.md`.

Clone to a short path (Windows `MAX_PATH`): `git clone --depth 1 https://github.com/antoxa2584x/<repo>`.

## References in this skill

- [references/pipeline.md](references/pipeline.md): every command and flag, seeds, regen modes.
- [references/library-hooks.md](references/library-hooks.md): the per-game hook set, the address
  table of all five ports, how to find each hook, override code patterns.
- [references/bringup-playbook.md](references/bringup-playbook.md): symptom → cause → fix, from all
  five ports, plus the debug knobs.
- [references/switch.md](references/switch.md): Horizon rules, build, Eden, hardware tests.
- `scripts/match_hooks.py`: finds donor hook functions in a new XBE by masked body match
  (`--selftest` passes; not yet run on real XBEs, so check each result in a disassembler).

## Procedure

Work phase by phase. Do not start a phase before the previous gate passes. Record each finding
in the port's `CLAUDE.md` (symptom, cause, fix, how found, date), like the donor ports do.

### Phase 0. Pick the game and collect facts

1. Use `candidate-games.md` criteria: `.text` size (< 2 MB easiest), known engine, XDK version,
   standard D3D8 (not raw NV2A), offline play, XMV/custom audio, thread count.
2. Prefer an XDK the ports already cover (5849 = NFSU2/Carbon/FO2 libraries byte for byte;
   5558 = NFSU1). Same XDK means the library hooks port by body match.
3. Facts to write down (how to get them: `python3 -m tools.xbe_parser default.xbe --json
   default_analysis.json` in the toolkit): title ID, entry point, XDK build numbers, section
   list (names like `D3D`, `DSOUND`, `XPP`, `D3DX`, `XGRPH`, `XMV`), kernel imports.

**Gate:** you know the engine, the XDK, the section names, and which donor is closest.

### Phase 1. Make the repo from the donor

1. The base is always `flatout2-sw` (toolkit + game layer together): its `xboxrecomp/` is the
   newest (cpuid, fcmov, fpu fixes, `recomp_regs.h`) and its game layer matches that toolkit.
   For an EA game, read `nfsc-sw` too: hook comments, option-row and widescreen patterns.
   Do not mix files from two forks without a diff: fixes never flowed back between them.
2. New git repo. Keep from the base: `CMakeLists.txt`, `src/main.c`, `src/switch_nx.c`,
   `src/switch_saltynx.c`, `tools/regen.sh`, `tools/prof_report.py`, `switch/build.sh`,
   `.gitignore`. In `config/seed_functions.json` keep only the XPP/thread seeds, and only their
   notes: their addresses are FO2's and get replaced in Phase 2. Strip `src/recomp_manual.c` to
   the CRT/D3D/DSOUND hook section; delete game-specific overrides (movie priming, XMV
   converter, native leaves).
3. Rename the short game prefix (`fo2x` → `<x>`) in paths: `sdmc:/switch/<x>/`, `<x>_env.txt`,
   `<x>_log.txt`, `<x>_options.txt`, NRO name, `/root/<x>/`. **Keep the `NFSU2_*` CMake and
   env names**: every port keeps them; renaming costs time and buys nothing.
4. WSL working tree: `/root/<x>/{game,gen,build-linux,build-vk-linux,build-switch,run}`.
   Unpack the disc to `/root/<x>/game` (pipeline.md step 1).

**Gate:** donor layer copied, prefix renamed, disc unpacked, nothing from the old game left in
`main.c` except mechanism.

### Phase 2. Lift

1. Find the carried-over seeds in the new XBE first:
   `python3 scripts/match_hooks.py flatout2/default.xbe new/default.xbe <FO2 seed VAs>`
   (needs FO2's `default.xbe`, or use the donor with the same XDK). Put the new addresses into
   `config/seed_functions.json`.
2. Edit `tools/regen.sh`: `--game-name`, env var names, `--mmio-sections` (pipeline.md).
   Run it (full run).

**Gate:** `gen/` has `recomp_*.c`, `recomp_dispatch.c`, `recomp_funcs.h`, `recomp_types.h`;
the recomp step reports ~0 failed functions; `abi_functions.json` existed (never skip
`abi_analysis`: without it every function silently becomes cdecl/0 args).

### Phase 3. Port the library hooks

1. Run `scripts/match_hooks.py donor.xbe new.xbe <donor hook VAs>` with the donor column of
   the table in library-hooks.md. Check each hit by disassembly (`python3 -m tools.disasm` output
   or Ghidra) and by the hook's documented signature (`ret N`, which register holds `this`).
2. Put the new addresses into `recomp_manual.c` and `main.c` (`NFSU2_ENTRY_POINT`, the D3D
   device pointer). Set per-title defaults in `main.c` with `setenv(name, value, 0)`.
3. Regen: `LIFT_ONLY=1 tools/regen.sh` when only overrides changed; a full run when any seed
   changed.

**Gate:** every hook in the table is matched or explicitly marked "not present in this XBE".

### Phase 4. Linux boot loop (most of the work)

Build Linux first (`cmake --build /root/<x>/build-linux -j12`), Vulkan headless on lavapipe for
renderer work. Then loop: run → read the log → fix one cause → rebuild. Use
bringup-playbook.md. Milestones, each a gate:

1. Process runs past two kernel calls (not: "built and did nothing" = missing thread seed).
2. `SetDisplayMode` reached, first `[D3D] GPU semaphore` line.
3. First frame presented (`RECOMP_GL_DUMP=<prefix>,60` writes BMPs).
4. Movies play at real speed.
5. Title/menus, pad works (`RECOMP_PAD_SCRIPT` to drive menus).
6. In game: one race/level loads and plays a minute.
7. Audio: music + SFX + engine, both channels.
8. Save and load.

Every new seed or translator fix: full regen. Every `run.log`: `grep -c 'ICALL] Failed'`,
`grep STUB`, `grep UNIMPL`. Zero is the target.

### Phase 5. Switch

1. GL NRO in Eden (Eden cannot run NVK). Then the Vulkan NRO on hardware.
2. Only hardware shows: unaligned atomics, IPC with guest memory, code-memory aliasing,
   thread starvation on core 3, SD-log slowness. Read switch.md before the first hardware run.

**Gate:** boots on hardware with title takeover (hold R), menus and one race/level, log clean.

### Phase 6. Performance and polish (only after Phase 5)

Read `nfsu2-sw/PERF_NOTES.md` first. Order that paid off: vblank accuracy → GIL fixes →
frame lag → native hot leaves with `RECOMP_NATIVE_CHECK=1` → renderer caches → LTO.
Widescreen, option rows, Switch wording: per game, copy the donor pattern.

## Rules

- Never commit game data (disc, `default.xbe`, `switch_sd/`) or generated C (`gen/`).
  Ask before every commit and push.
- The Switch reads the **unpacked** disc at `sdmc:/switch/<x>/game/`, never the ISO.
- One Linux test at a time (runs share `run.log`, dumps, `pad.cmd`). The binary renames itself
  and ignores SIGTERM: kill by PID with `-9`. Never `pkill -f` a pattern your own shell matches.
- Never pass guest memory to a Horizon IPC buffer (use the bounce buffer in `kernel_file.c`).
- Renderer work goes into Vulkan (`nv2a_vk.c`) only; GL must keep building.
- Don't launch or kill Eden unless the user asks. Back up a hardware log before an Eden run
  (Eden's `sdmc\switch\<x>` is a junction into the repo's `switch_sd`).
- A seed is a measurement: review each one. A seed inside a function splits it.
- Fix the mechanism in the toolkit when it is generic (add a `tools/recomp/test_*.py`); put only
  addresses and per-title timing in `recomp_manual.c`.
- Prefer finding the failed probe over shimming a wait: a wait forced to return moves the stall.
- Never judge audio from a run with `RECOMP_APU_TRACE=1` (it injects gaps).
- Never link devkitPro's `switch-ffmpeg` (GPL). Build the LGPL VP6-only one
  (`nfsu2-sw/tools/build_ffmpeg_vp6.sh`) if the game has EA VP6 movies.
- `nfsmw-nx` (StevensND) is GPLv3: take ideas, not files.
