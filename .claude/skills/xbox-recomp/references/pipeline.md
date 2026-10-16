# Pipeline: disc → lifted C → Linux and Switch builds

All Python tools run from inside the toolkit directory (`xboxrecomp/`), as modules.
On Linux/WSL use `python3`; the toolkit docs write `py -3` (Windows launcher).
Python needs: `capstone` (disasm), `Pillow` (`tools/make_logo.py`), `numpy` (`tools/adpcm.py`).
Linux build deps: `bash xboxrecomp/tools/linux/install_deps.sh` (cmake, SDL2, GL/epoxy, OpenSSL, libav*).

## 1. Unpack the disc

```bash
cd xboxrecomp
python3 -m tools.xiso ls     "/path/Game.iso"
python3 -m tools.xiso unpack "/path/Game.iso" -o /root/<x>/game
```

The runtime and the Switch build read the unpacked tree. Keep `default.xbe` there.

## 2. Parse the XBE (facts + section layout)

```bash
python3 -m tools.xbe_parser /root/<x>/game/default.xbe --json /root/<x>/game/default_analysis.json
```

`tools.disasm` reads `<xbe stem>_analysis.json` next to the XBE; `regen.sh` (FO2 version) creates
it when missing. Write down: entry point, XDK build numbers, section names, kernel imports.

**Kernel ordinals depend on the XDK version** (Burnout 3 XDK 5849 vs Halo 3911: 50 of 147
imports differ). If the process exits during engine setup with a strange kernel call, check
`tools/kernel_audit/gen_ordinal_remap.py` and `xbox_kernel_set_ordinal_remap`.

## 3. `tools/regen.sh` (the four lift steps)

FlatOut 2's version. Edit four things: the `FO2_` env prefix, the `/root/fo2x` paths,
`--game-name`, and `--mmio-sections`.

```bash
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TK="${XBOXRECOMP_DIR:-$HERE/xboxrecomp}"
XBE="${FO2_XBE:-/root/fo2x/game/default.xbe}"
GEN="${FO2_GEN_DIR:-/root/fo2x/gen}"
cd "$TK"
if [ "${LIFT_ONLY:-0}" != "1" ]; then
    ANALYSIS="${XBE%.xbe}_analysis.json"
    [ -f "$ANALYSIS" ] || python3 -m tools.xbe_parser "$XBE" --json "$ANALYSIS" --quiet
    python3 -m tools.disasm "$XBE" --seed-functions "$HERE/config/seed_functions.json"
    python3 -m tools.func_id "$XBE"
    python3 -m tools.abi_analysis "$XBE"
fi
mkdir -p "$GEN"
rm -f "$GEN/recomp_types.h"     # written only when absent; a stale copy hides register-model changes
python3 -m tools.recomp "$XBE" --game-name "FlatOut 2" --all --split 250 \
    --gen-dir "$GEN" --exclude-manual "$HERE/src/recomp_manual.c" \
    --mmio-sections DSOUND,XPP,D3D,D3DX,XGRPH,XMV \
    ${TRACE_FUNCS:+--trace-functions "$TRACE_FUNCS"}
```

| Step | Output | Note |
|---|---|---|
| `tools.disasm` | `tools/disasm/output/functions.json`, `xrefs.json` | seeds add entry points the static pass cannot see |
| `tools.func_id` | categories CRT / RW / XDK / GAME / STUB | |
| `tools.abi_analysis` | `tools/abi_analysis/output/abi_functions.json` | **never skip**: without it every function becomes cdecl / 0 params, silently |
| `tools.recomp` | `recomp_NNNN.c`, `recomp_dispatch.c`, `recomp_funcs.h`, `recomp_types.h`, `recomp_stubs*.c` | 5-15 min |

Flags:

- `--split 250`: functions per C file. 1000 made a 257 MB translation unit that OOM-killed a
  15 GB machine. If the compiler dies with a signal, check `dmesg` for the OOM killer.
- `--exclude-manual src/recomp_manual.c`: every `void sub_X(void)` defined there is not
  generated. `extern void sub_X_gen(void);` in that file keeps the lifted body as `sub_X_gen`
  (for wrappers). `#if 0` blocks are ignored by the scan.
- `--mmio-sections`: POSIX and Switch have no fault-trapping MMIO, so these sections get their
  `MEMn` accesses rewritten to `MMIO_RDn/WRn` (`tools/recomp/mmio_rewrite.py`). Choose from the
  section names in the XBE: NFSU1/NFSU2 `DSOUND,XPP`; Carbon `DSOUND,XPP,D3D,D3DX,XGRPH`;
  Burnout 3 `DSOUND,XPP,D3D,XGRPH`; FO2 adds `XMV`. A section that writes the tiled aperture
  (0xF0000000+) on Switch must be in the list (Carbon crashed at 0xF3E96000 without D3DX).
- `--trace-functions FILE` (`TRACE_FUNCS=`): log entry of the listed functions at run time
  (`RECOMP_TRACE_ARGS`, `RECOMP_TRACE_BUDGET`).
- Translator switches at regen: `RECOMP_LEAF_LOCALS=0`, `RECOMP_REG_LOCALS=0`,
  `RECOMP_X87_LOCALS=0` turn off register/x87 localisation (to bisect a translator bug).

Regen modes:

- `LIFT_ONLY=1 tools/regen.sh`: after `recomp_manual.c` or translator edits.
- Full run: after any seed change or disassembler change.
- `tools/disasm` rewrites `functions.json` from scratch: Ghidra names
  (`tools/ghidra_naming/run_ghidra.sh` + `merge_names.py --apply`) must be re-applied after it.
- A regen from a second worktree needs `tools/{disasm,func_id,abi_analysis}/output` (symlink
  them; don't commit the links).

## 4. Seeds (`config/seed_functions.json`)

```json
[
 {"start": "0x001320F9", "note": "PsCreateSystemThreadEx StartContext1 (same body as Burnout 3 0x1D2793)"},
 {"start": "0x0005D960", "observed": true, "note": "code after int3 padding behind a jump table; Options hung"}
]
```

What needs a seed (static analysis cannot see it):

1. **Thread start routines**: only pushed as an argument to `PsCreateSystemThreadEx`. Missing →
   the process exits cleanly after two kernel calls ("built and did nothing").
2. **Indirect-call targets** (vtables, callbacks stored by address): log line
   `[ICALL] Failed to resolve VA 0x...`.
3. **Code after int3 padding / after a no-return call**, back-to-back functions with no padding,
   library sections where zero functions were found (entered through tables, e.g. XPP class
   drivers).
4. **Direct call targets lifted as unresolved stubs** in gaps (`[STUB]` with Carbon's
   stub-trace approach; `recomp_stubs_unresolved.c`).

Grow them from a run log:

```bash
python3 -m tools.seed_from_log run.log /root/<x>/game/default.xbe \
    --functions tools/disasm/output/functions.json \
    --seeds <repo>/config/seed_functions.json
```

Review every addition: **a seed inside a function splits it** (Burnout 3 seeded two memcpy
jump-table arms and booted into the dashboard-update path). Write in `note` how it was found.
XPP / thread seeds carry over between games with the same XDK: find their new address with
`scripts/match_hooks.py`.

## 5. Linux build and run

```bash
cmake -S . -B /root/<x>/build-linux -G Ninja -DNFSU2_GEN_DIR=/root/<x>/gen
cmake --build /root/<x>/build-linux -j12
NFSU2_GAME_DIR=/root/<x>/game SDL_AUDIODRIVER=dummy /root/<x>/build-linux/<name>_recomp 2>&1 | tee run.log
```

- Vulkan: add `-DNFSU2_VULKAN=ON` (build dir `build-vk-linux`). Headless on lavapipe:
  `VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.json RECOMP_VK_HEADLESS=1`
  (+ `RECOMP_VK_VALIDATION=1`). GL headless: `SDL_VIDEODRIVER=offscreen`.
- Lifted code builds `-O1` on Linux, `-O2` on Switch, always `-w -fno-strict-aliasing -fwrapv`.
- ABI checker build: `-DRECOMP_ABI_CHECK` (must be an `add_compile_definitions` before the
  toolkit's `add_subdirectory`); prints `[ABI] sub_X: esi edi esp(epilogue never ran)`.
  Known always-reported CRT helpers: `__SEH_prolog/epilog`, `_chkstk`, `_aulldvrm`,
  `_alldvrm`, `_trandisp`.
- Health report: `python3 tools/doctor.py --runtime-log run.log`.
- Crash stack: guest-stack dump lines through `python3 tools/stackwalk.py functions.json`.
- Profile: `/usr/lib/linux-tools-*/perf record -e cpu-clock -F 499 -p <pid>` (the `/usr/bin/perf`
  wrapper fails on the WSL kernel).
- Headers: changes in `templates/runtime/recomp_types.h` reach `gen/` only through regen.

## 6. Switch build

```bash
NFSU2_GEN_DIR=/root/<x>/gen NFSU2_GAME_SRC=/root/<x>/game switch/build.sh            # GL NRO
VULKAN=1 JOBS=6 NFSU2_GEN_DIR=/root/<x>/gen switch/build.sh                          # Vulkan NRO
```

- Needs `DEVKITPRO=/opt/devkitpro` with `switch-dev`, `switch-sdl2`, `switch-mesa`.
- `VULKAN=1` also needs `NVK_SDK` (mesa-switch static NVK, built with the nfsmw-nx patch) and
  `GLSLANG_DIR` (glslang for Switch). Their build is documented in `nfsu2-sw/CLAUDE.md`,
  section "Vulkan build".
- `JOBS=6` fits `-O2` in RAM. `LTO=1` builds `<x>[-vulkan]-lto.nro` beside the normal one.
- It stages `switch_sd/switch/<x>/` (NRO, `<x>_env.txt` only when absent, the disc via rsync).
- The copy step fails with "Permission denied" while Eden has the NRO open.
- FO2's `CMakeLists.txt` has hard-coded `fo2x` names (NACP, app name, author, version) and
  `RECOMP_FOLD_TILED=0`: rename and re-check them.
