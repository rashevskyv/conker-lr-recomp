# Conker: Live & Reloaded (Xbox) static recompilation — notes for Claude

Goal: lift the original Xbox **Conker: Live & Reloaded** (Rare, 2005) to C with the
vendored `xboxrecomp/` toolkit and run it natively on Linux first, then Nintendo
Switch (libnx NRO). Same method as antoxa2584x's NFSU1/NFSU2/Carbon/FlatOut 2/
Burnout 3 ports.

**Read first: the project skill `.claude/skills/xbox-recomp/SKILL.md`** and its
`references/`. Follow its phases and gates. Write every finding into this file
(section "Findings": symptom, cause, address, fix, how found, date).

## State (2026-10-16)

- This repo is a copy of `antoxa2584x/flatout2-sw` @ 375edee (newest toolkit and
  game layer). Nothing is adapted to Conker yet: `src/`, `config/`, `tools/regen.sh`,
  `switch/build.sh`, `CMakeLists.txt` still hold FlatOut 2's addresses and `fo2x`
  names. FO2's own notes: `docs/donor/flatout2-CLAUDE.md`, `docs/donor/flatout2-README.md`.
- Phase 0 and Phase 1 of the skill are the next work.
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

(none yet)
