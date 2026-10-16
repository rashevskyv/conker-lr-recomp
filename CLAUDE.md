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
  - `src/main.c`: `NFSU2_ENTRY_POINT` = 0x0042F0E9 (only printed). FO2's
    `RECOMP_APU_DOWNMIX` (FMOD) default removed. CMake: FO2's `RECOMP_FOLD_TILED=0`
    removed (Switch default folds); re-check for Conker before turning it off.
  - `tools/regen.sh`: `--mmio-sections DSOUND,XPP,D3D,D3DX,XGRPH,XMV` is still FO2's
    list: set it from Conker's section names in Phase 0.
- **Phase 0 done**: facts in "XBE facts" below. Next: Phase 2 (full regen), hooks by
  behaviour (no donor XBE for `match_hooks.py`).
- The game's `default.xbe` is provided by the user. Ask where to download it if it is
  not in `game/`. Never commit it, the disc or anything from it (`.gitignore` covers
  `game/`, `*.xbe`, `*.iso`, `gen/`, `switch_sd/`).

## XBE facts (Phase 0, 2026-10-16)

`game/default.xbe`, sha1 `2232a1b3874d67b4bb4cf53a940420d2dab59535` (from branch
`gamedata`: `git show origin/gamedata:default.xbe > game/default.xbe`; never merge it).
`python3 -m tools.xbe_parser ../game/default.xbe` from `xboxrecomp/`:

- Title "Conker: Live and Reloaded", ID 0x4D530051, retail, NTSC (North America),
  DVD_X2, version 2. Built 2005-04-28 (`D:\work\Bfd\Game\BuildOutput\FinalRelease.exe`:
  Rare's own engine, "Bfd" = Bad Fur Day).
- Base 0x00010000, image 0x881D20 (8.5 MB), **entry 0x0042F0E9**, kernel thunks at
  0x00561000 (start of `.rdata`), TLS index 0x0075F014 (144 bytes zero fill).
- `.text` 0x00011000-0x0048CF3C (4.6 MB, ~2x FO2): largest of all ports.
- 27 sections: `.text`, `D3DX` (0x648 bytes only), `XNET`, `XONLINE`, `DSOUND`
  0x004C3680, `XMV` 0x004E1EE0, `WMADEC`, `XGRPH` 0x00522D00, `D3D` 0x00535DC0
  (0x14B50), `PAGELK`, `XACTENG` 0x0054AFA0, `EFFECT_U`, `EFFECT_C`, `EFFECTS_` (x2:
  DSP effect images), `XPP` 0x005582E0 (0x8D08), `.rdata` 0x00561000, `.data`
  0x0064F980 (0x2320E4), `XON_RD`, `.data1`, `DOLBY` (DSP image), `$$XTIMAGE`,
  `$$XSIMAGE`, `dirtydisk_bitmap`, `font8_bitmap`, `font12_bitmap`, `.XTLID`.
- 13 libraries, **all XDK 5849**: XAPILIB, D3DX8, XONLINES, XVOICE, VOICMAIL,
  DSOUND (flags 0x400B: same build as Carbon/FO2, so the EP watchdog hook applies),
  XBOXKRNL, XMV, LIBCPMT, LIBCMT, D3D8LTCG (0x400F), XGRAPHCL (0x4009), XACTENLT
  (XACT audio engine on top of DSOUND).
- 145 kernel imports, incl. PsCreateSystemThreadEx (255), XeLoadSection/
  XeUnloadSection (327/328), KeConnectInterrupt, MmClaimGpuInstanceMemory,
  AvSendTVEncoderOption, Xc* crypto (Xbox Live), PhyInitialize (network).
- Engine: Rare's own (not RenderWare, not EA). Middleware: XACT + DSOUND (no FMOD),
  XMV movies, WMA decoder, Xbox Live (XONLINE/XNET, not needed offline).
- Closest donor: Carbon/FlatOut 2 (same XDK 5849, same DSOUND 0x400B build). No donor
  XBE is available here, so hooks are found by behaviour (library-hooks.md "No match").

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
