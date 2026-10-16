# Conker: Live & Reloaded (Xbox) static recompilation — notes for Claude

Goal: lift the original Xbox **Conker: Live & Reloaded** (Rare, 2005) to C with the
vendored `xboxrecomp/` toolkit and run it natively on Linux first, then Nintendo
Switch (libnx NRO). Same method as antoxa2584x's NFSU1/NFSU2/Carbon/FlatOut 2/
Burnout 3 ports.

**Read first: the project skill `.claude/skills/xbox-recomp/SKILL.md`** and its
`references/`. Follow its phases and gates. Write every finding into this file
(section "Findings": symptom, cause, address, fix, how found, date).

## State (2026-10-16)

- Base: a copy of `antoxa2584x/flatout2-sw` @ 375edee (newest toolkit and game
  layer). FO2's own notes: `docs/donor/flatout2-CLAUDE.md`, `docs/donor/flatout2-README.md`.
- **Phase 1 done** (game layer adapted, no XBE needed):
  - prefix `fo2x` → `clx`: `sdmc:/switch/clx/`, `clx_env.txt`, `clx_log.txt`,
    `clx_options.txt`, `clx.nro`/`clx.nacp`, CMake project `clx_recomp`, work dirs
    `/root/clx/{game,gen,build-switch}`; env `FO2_*` → `CLX_*` (`CLX_XBE`,
    `CLX_GEN_DIR` in `tools/regen.sh`, `CLX_DOCK_BOOST`). `NFSU2_*` names kept.
  - `src/recomp_manual.c`: only the generic CRT/D3D/DSOUND hooks (memmove, `_ftol2`,
    BlockOnTime, vblank/PGRAPH, DSP ack, EP watchdog, AC'97 reset). Each still has FO2
    addresses, so each is in `#if 0` with `TODO: find in Conker XBE with
    scripts/match_hooks.py` and the FO2 VA. Remove the `#if 0` when its address is found.
  - `config/seed_functions.json`: FO2's 9 XPP/thread seeds kept as notes only
    (`"fo2_start"`, no `"start"`): tools.disasm ignores them until matched.
  - `src/main.c`: `NFSU2_ENTRY_POINT` is FO2's (TODO, only printed). FO2's
    `RECOMP_APU_DOWNMIX` (FMOD) default removed. CMake: FO2's `RECOMP_FOLD_TILED=0`
    removed (Switch default folds); re-check for Conker before turning it off.
  - `tools/regen.sh`: `--mmio-sections DSOUND,XPP,D3D,D3DX,XGRPH,XMV` is still FO2's
    list: set it from Conker's section names in Phase 0.
- **Next: Phase 0** (needs `default.xbe`): xbe_parser facts here, then hooks/seeds by
  `match_hooks.py` against FO2/Carbon/Burnout 3 XBEs, then Phase 2 (full regen).
- The game's `default.xbe` is provided by the user. Ask where to download it if it is
  not in `game/`. Never commit it, the disc or anything from it (`.gitignore` covers
  `game/`, `*.xbe`, `*.iso`, `gen/`, `switch_sd/`).

## References (clone `--depth 1` outside the repo, read only)

| Repo | What it gives this port |
|---|---|
| `antoxa2584x/nfsu2-sw` `CLAUDE.md` | every runtime and Horizon lesson (887 lines) |
| `antoxa2584x/nfsc-sw`, `burnout3-sw` (branch `switch`), `nfsu1-sw` | hook addresses and override patterns of other XDK builds |
| `sciaschi/CBFD-Recompiled` | N64 Conker's Bad Fur Day as a PC port (N64Recomp + RT64): game logic, names, behaviour to compare against. L&R remade the single player from it, so names and state machines may match; the code is MIPS, not x86 |
| `mkst/conker` | the N64 decompilation CBFD-Recompiled starts from (symbol names) |
| `nastys/conker-live-and-reloaded-decensor` | L&R disc formats: CAFF text scripts (`caff_tool.py`), XWB voice banks; an optional data overlay for `game/` (283 MB: clone only when needed) |

## Cloud session limits

- No GPU: render with lavapipe (`VK_ICD_FILENAMES=.../lvp_icd.json RECOMP_VK_HEADLESS=1`)
  or `SDL_VIDEODRIVER=offscreen`; no sound device (`SDL_AUDIODRIVER=dummy` or `disk`).
- No devkitPro: Switch builds run later on the user's PC (WSL has `/opt/devkitpro`).
- Install what the build needs: `bash xboxrecomp/tools/linux/install_deps.sh`,
  `pip install capstone`.
- Working dirs inside the repo, all git-ignored: `game/` (unpacked disc or XBE), `gen/`
  (lifted C), `build/`. Use `--split 250`: bigger chunks run out of memory.

## Rules

- Never commit game data or generated C. Commit code, notes and seeds in small commits
  with clear messages; push to this repo's branch.
- Keep the `NFSU2_*` CMake and env names (every port keeps them). Rename only the short
  prefix `fo2x` → `clx` in paths and file names.
- One Linux test at a time; kill the binary by PID with `-9` (it ignores SIGTERM).
- Fix generic mechanisms in `xboxrecomp/` with a `tools/recomp/test_*.py`; keep only
  addresses and per-title behaviour in `src/recomp_manual.c`.
- Review every seed: a seed inside a function splits it.

## Findings

- **2026-10-16 · CMake configure without `gen/` stops by design.** Symptom: `No
  generated code in .../src/recomp/gen`. Cause: `CMakeLists.txt` requires
  `$NFSU2_GEN_DIR/recomp_funcs.h`. Check without a regen: a stub gen dir with
  `recomp_funcs.h` = `#include "recomp_types.h"` plus a copy of
  `xboxrecomp/templates/runtime/recomp_types.h`; then configure and
  `ninja <all .a targets> CMakeFiles/clx_recomp.dir/src/*.c.o` builds every runtime
  library and the game layer (GL and Vulkan) with 0 errors; only the link needs gen/.
- **2026-10-16 · Vulkan configure needs packages `install_deps.sh` does not install.**
  Symptom: `find_package(glslang)` fails in `xboxrecomp/src/nv2a_vk/CMakeLists.txt`.
  Fix (Ubuntu 24.04): `apt-get install glslang-dev glslang-tools libvulkan-dev
  mesa-vulkan-drivers spirv-tools` (the last two give lavapipe too).
- **2026-10-16 · Toolkit tests: run as modules with pytest, not as scripts.**
  `python3 tools/recomp/test_X.py` fails for 57 of 85 files (relative imports, no
  pytest). From `xboxrecomp/`: `pip install pytest numpy Pillow`, then
  `python3 -m pytest tools/recomp tools/disasm -q` → 544 passed, 13 failed. The 13
  fail the same on the donor commit 0876ba8 (checked: 542 passed, 13 failed): tests
  that compile lifter output standalone miss `RECOMP_RR_DECL` /
  `recomp_leaf_ld_*` (register-locals translator newer than the tests:
  test_incdec_result, test_lifter_rep_compare_flags ×3, test_result_sign_width,
  test_sar_width), expected-text drift (test_flag_sse_compare,
  test_function_coalescence ×3, test_icall_guarded, test_icall_guarded_runtime), and
  test_runtime_helpers_defined reading the Windows template main.c. Not blocking;
  with `RECOMP_LEAF_LOCALS=0 RECOMP_REG_LOCALS=0 RECOMP_X87_LOCALS=0` 9 still fail.
  `scripts/match_hooks.py --selftest` → `selftest ok`.
- **2026-10-16 · `tools.seed_from_log` crashed on a seed entry without `"start"`**
  (KeyError merging into our note-only seed file). Fix: `seeded_starts()` skips such
  entries as `tools.disasm` does; test `tools/recomp/test_seed_note_entries.py`.
