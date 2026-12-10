# Conker: Live & Reloaded (Xbox) static recompilation — notes for Claude

Goal: lift the original Xbox **Conker: Live & Reloaded** (Rare, 2005) to C with the
vendored `xboxrecomp/` toolkit and run it natively on Linux first, then Nintendo
Switch (libnx NRO). Same method as antoxa2584x's NFSU1/NFSU2/Carbon/FlatOut 2/
Burnout 3 ports.

**Read first: the project skill `.claude/skills/xbox-recomp/SKILL.md`** and its
`references/`. Follow its phases and gates. Write every finding into this file
(section "Findings": symptom, cause, address, fix, how found, date).

## State (2026-10-16, updated)

> **For the user, next console run (2026-10-27; NROs FROM main e141789: `0.51.e14178-vk` for `clx-vulkan.nro` (sha1 4ae1c054) and `0.51.e141789` for `clx.nro` (c6cbb12c); on the console, SHA-1 read back; grey number under the FPS digits: 51). Tests the freeze fix (the guest now sees its IRQL), the skip confirmation and the new hang report:**
> 1. Launch `clx-vulkan.nro` (hold R on a game). Check 0.51.e14178-vk in hbmenu and the grey 51.
> 2. Same save, same settings as in your report (FXAA on). Play 10-15 minutes through the Queen Bee bridge and the worm hill.
> 3. A, + or L on a cutscene shows "SKIP THIS CUTSCENE? PRESS AGAIN"; the next press within 3 s skips. The boot movie asks the same.
> 4. Slingshot and baseball bat: try them once with the menu set to Aspect 4:3 and Frame rate 30 (frame rate applies after a restart). If the problem is gone at 4:3/30, it comes from 16:9 or 60 fps.
> 5. If the game freezes: wait 10 seconds (it writes a report after 3-6 s), close it with HOME, start it again. Then send `sdmc:/switch/clx/clx_log_vk.prev.txt` (the frozen run) and `clx_log_vk.txt`. After a crash also the newest file in `sdmc:/atmosphere/crash_reports/`, and the folder `sdmc:/switch/clx/game/UDATA/4d530051/`.
> 6. If sound or anything else got worse, add the line `RECOMP_IRQL_MIRROR=0` to `sdmc:/switch/clx/clx_env.txt` (undoes only the freeze fix) and say so.

- Base: a copy of `antoxa2584x/flatout2-sw` @ 375edee (newest toolkit and game
  layer). FO2's own notes: `docs/donor/flatout2-CLAUDE.md`, `docs/donor/flatout2-README.md`.
- **Phase 1 done** (game layer adapted, no XBE needed):
  - prefix `fo2x` → `clx`: `sdmc:/switch/clx/`, `clx_env.txt`, `clx_log.txt`,
    `clx_options.txt`, `clx.nro`/`clx.nacp`, CMake project `clx_recomp`, work dirs
    `/root/clx/{game,gen,build-switch}`; env `FO2_*` → `CLX_*` (`CLX_XBE`,
    `CLX_GEN_DIR` in `tools/regen.sh`, `CLX_DOCK_BOOST`). `NFSU2_*` names kept.
  - `src/recomp_manual.c`: only the generic CRT/D3D/DSOUND hooks (memmove, `_ftol2`,
    BlockOnTime, vblank/PGRAPH, DSP ack, EP watchdog, AC'97 reset), now at Conker's
    addresses.
  - `src/main.c`: `NFSU2_ENTRY_POINT` = 0x0042F0E9 (only printed). FO2's
    `RECOMP_APU_DOWNMIX` (FMOD) default removed. CMake: FO2's `RECOMP_FOLD_TILED=0`
    removed (Switch default folds); re-check for Conker before turning it off.
  - `tools/regen.sh`: `--mmio-sections DSOUND,XPP,D3D,D3DX,XGRPH,XMV` (FO2's list);
    Conker has all six. Its other library sections (XACTENG, WMADEC, XNET, XONLINE)
    talk to hardware only through DSOUND/XAPI, so they stay out.
- **Phase 0 done**: facts in "XBE facts" below.
- **Phase 3 hooks found** (by behaviour, no donor XBE) and live in `src/recomp_manual.c`;
  table in "Hook addresses" below. Seeds: 7 XPP table targets.
- **Phase 2 done** (gate passed): `CLX_XBE=$PWD/game/default.xbe CLX_GEN_DIR=$PWD/gen
  bash tools/regen.sh` → disasm 176 s, 21271 functions (1545 thiscall), 21269
  translated, **0 failed**, 3.95 M lines in 86 files (192 MB), 1636 MMIO functions,
  308 unresolved call targets stubbed, 2 functions excluded + 6 wrapped by
  `recomp_manual.c`. Whole run ~10 min on 4 cores / 15 GB.
- **Phase 4 started** (Linux boot loop). Build: `cmake -S . -B build/linux -G Ninja
  -DNFSU2_GEN_DIR=$PWD/gen && ninja -C build/linux -j4` (~20 min from scratch, 37 MB
  binary). Run from `run/` (git-ignored): `NFSU2_GAME_DIR=$PWD/../game
  SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy RECOMP_WATCHDOG_SECS=15
  ../build/linux/clx_recomp > run.log 2>&1 &`, kill by PID with -9.
  Milestones 1 and 2 reached with `default.xbe` only: thread created, 0 failed ICALLs,
  `[D3D] GPU semaphore`, `SetDisplayMode` twice, 3 frames drawn (GL on llvmpipe),
  OHCI operational with a pad attached.
- **Full disc in `game/`** (2026-10-16): release `gamedata-xbox` of this repo (2-part
  .7z, sha1 c232483...; `curl -L -H "Accept: application/octet-stream"
  https://api.github.com/repos/rashevskyv/conker-lr-xbox/releases/assets/<id>` works
  through the proxy, `gh` is not logged in), unpacked with `tools.xiso unpack`: 881
  files, 4.5 GB, `dvddata/{Audio,aid,fmv}`, `media/`. With it the boot reads fonts,
  boot packages, localisation and multiplayer text (189 file opens) before the next
  blocker.
- **Milestones 3-5 reached on Linux (GL, llvmpipe), 2026-10-16:** first frames, the
  Microsoft Game Studios logo and `dvddata\fmv\frontend\BootIntro.xmv` play
  (~4 fps on llvmpipe, CPU-bound here), then with
  `RECOMP_PAD_SCRIPT` (START/A every 5 s from 15 s) the front end reaches the
  Profiles screen and the New Profile on-screen keyboard: menus render and the pad
  works. 0 failed ICALLs before the menus; the Profiles menu found 0x00123600.
  Frame dumps: `RECOMP_GL_DUMP=$PWD/f,120` (BMP every 120 frames).
- **Profile, save and a level (2026-10-16, Linux):** with `preferences.bin` present the
  boot goes intro → a dark title screen ("press A") → the multiplayer front end
  (Xbox Live / System Link / Dumbots / Profiles). New Profile "123" was created and
  saved (`UDATA\4d530051\003100320033\{profile.bin,SaveMeta.xbx}`), then Dumbots →
  Solo → Beach Dead → team → class loaded the level: briefing (binoculars) and the
  in-level cutscene render. Then an unresolved ICALL (0x00359E00) and the loader
  spun; seeded.
- **Single player plays (2026-10-16, Linux):** the title scene, menus, the opening
  cutscene and the first field (Hungover) render; Conker moves with the stick. Main
  goal (user): the single-player campaign; multiplayer is low priority. Fixed on the
  way: x87 `fincstp` (camera), table-only methods after a `jmp` (opening crash),
  A8L8 textures (fur). See Findings.
- **Driving menus:** `RECOMP_PAD_LIVE=$PWD/pad.live` + `RECOMP_GL_DUMP=$PWD/f,10`; append
  one line per press (`a:400`, `down:150`, `right:120`, `start:400`) and look at the
  newest BMP. At ~4-8 fps on llvmpipe: hold A/START 400 ms (shorter ones are missed),
  directions 120-150 ms (longer ones auto-repeat), one press per line and wait a few
  frames between them. On the New Profile keyboard START does nothing; from "0",
  right wraps to Create. Scratch helpers: `waitf.sh N` (wait N frames, montage).
- **Renderer plan** (user agreed): GL first (Eden can run it, debugging), then the
  Vulkan/NVK build; deko3d only if a hardware profile shows the driver's CPU cost
  dominating. Blocker for deko3d: its shader compiler `uam` is a PC tool, while our
  shaders are generated at run time (nfsu2-sw CLAUDE.md, "Vulkan?"); a path would be
  `uam` built for the Switch, or compiling `progcache.bin` programs offline.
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

## Hook addresses (Conker, found 2026-10-16)

Scratch helper used: capstone over the XBE sections (search bytes, sweep a section,
disassemble). Every hook is a function start in `functions.json`.

| Hook | Conker | FO2 | How found |
|---|---|---|---|
| Entry / main thread StartContext1 | 0x0042F0E9 / 0x0042F075 | 0x13216D / 0x1320F9 | entry calls CreateThread(.., 0x42F075, ..): entry - 0x74 as in FO2; XAPI StartRoutine 0x0042DF42; PsCreateSystemThreadEx thunk slot 0x005610CC |
| CRT memmove | 0x0046E670 (one copy) | 0x218550, 0x21BFD0 | prologue bytes `55 8B EC 57 56 8B 75 0C 8B 4D 10 8B 7D 08`; jump tables at 0x46E7BC/0x46E750 |
| `_ftol2` | 0x00471288 | 0x218FD4 | body `fst [esp+18h]; fistp/fild qword [esp+10h]`; 646 callers |
| D3D BlockOnTime | 0x0053C190 | 0x240240 | ret 8, loads `[0x5499E8]`, spins `*(dev+0x30)` against `dev+0x2C`, waits on event `dev+0x1DCC` |
| D3D device global | 0x005499E8 | 0x24C9D8 | the D3D section's most used absolute global (143 refs) |
| vblank handler | 0x00540F70, **block in eax** | 0x242AF0 (ecx) | writes `[blk+0x600100]`, spins on `[blk+0x100]` bit 24; `in al, 0x80C0` field bit; all 6 callers `mov eax, esi/edi` |
| PGRAPH handler | 0x005411D0, ecx | 0x243060 | reads `+0x400100`, `+0x400108`, acks with 0x1000; same 6 callers |
| flip retire helper | 0x00540EA0 (block in esi) | | bumps retire index `+0x1BC`; `+0x1C0` = vblank count |
| DSOUND DSP ack | 0x004C763D, thiscall, ret 4 | 0x252E89 | only `add reg, 0x810` in DSOUND, store + `cmp [reg],0; jne` spin; scratch `***(this+8+0x10)` |
| DSOUND EP watchdog | 0x004C7DBF, skip return 0x004C80A3 | 0x25360B / 0x2538EF | called when `cmp [[0x4E1C60]], 0xCCCCCC` fails; return - function = 0x2E4 as in FO2 |
| DSOUND AC'97 reset | 0x004CE34C | 0x2596A8 | `mov byte [eax+0FEC0010Bh], 2` + hoisted poll; lock 0x4C36B0/0x4C36D2, re-arm 0x4CE156, NABM table 0x4E1608 |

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

## Switch build on the user's PC (local session, branch `switch-local-build`)

**Layout (2026-10-16).** WSL Ubuntu-24.04's disk is `D:\WSL\Ubuntu\ext4.vhdx`. Never put
the disc inside WSL: the first unpack grew the vhdx, filled D: and turned WSL read-only
(ext4 I/O errors, `wsl` could not start a shell). The disc lives outside the vhdx:

| What | Where |
|---|---|
| Unpacked disc (881 files, 4.5 GB, `default.xbe` SHA-1 checked) | `E:\Switch\Eden\user\sdmc\switch\clx\game` = Eden's `sdmc:/switch/clx/game` |
| Toolkit copy for regen (tool outputs need room) | `/root/clx/xboxrecomp` (rsync from the repo, `XBOXRECOMP_DIR`) |
| Lifted C, builds | `/root/clx/gen`, `/root/clx/build-switch`, `/root/clx/build-linux` |
| Eden | `E:\Switch\Eden\eden.exe`, portable `user\`; a second, unrelated Eden may run from another folder |
| Run logs and archived `save/` dirs | `E:\conker-data\eden-runs\` |

- Regen: `XBOXRECOMP_DIR=/root/clx/xboxrecomp CLX_XBE=/mnt/e/Switch/Eden/user/sdmc/switch/clx/game/default.xbe
  CLX_GEN_DIR=/root/clx/gen bash tools/regen.sh` (full: ~15 min; 21295 functions, 0 failed).
- GL NRO: `XBOXRECOMP_DIR=/root/clx/xboxrecomp NFSU2_GEN_DIR=/root/clx/gen
  NFSU2_GAME_SRC=/mnt/e/Switch/Eden/user/sdmc/switch/clx/game SD_ROOT=/mnt/e/Switch/Eden/user/sdmc
  JOBS=6 bash switch/build.sh` (from scratch ~40 min, 57.6 MB NRO; the game layer built
  with no changes). It stages straight into Eden's sdmc; rsync of the disc onto itself is a no-op.
- Eden: `eden.exe -g E:\Switch\Eden\user\sdmc\switch\clx\clx.nro`, close with
  `CloseMainWindow()`, force only after 15 s. Close Eden before moving `save/` (it holds files).
- Linux reference build (same gen, ~10 min with -j12): `cmake -S . -B /root/clx/build-linux -G Ninja
  -DNFSU2_GEN_DIR=/root/clx/gen -DXBOXRECOMP_DIR=/root/clx/xboxrecomp && ninja -C /root/clx/build-linux`;
  run from `/root/clx/run` with `NFSU2_GAME_DIR=/mnt/e/Switch/Eden/user/sdmc/switch/clx/game
  SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy`; its save is `~/.local/share/xboxrecomp`.
- Shell traps: `wsl -- bash -lc '...'` expands `$VAR` once more on the way in (`$?`
  printed the wrong value, `$D` became empty), and Git Bash turns `/mnt/...` arguments into
  `C:/Program Files/Git/mnt/...`. Pipe a script instead: `wsl -u root -- bash -s < script.sh`.
- Logs: Switch sets `RECOMP_QUIET=1` by default; `RECOMP_QUIET=0` in `clx_env.txt` brings back
  the `[READ]` lines. `RECOMP_KERNEL_LOG_BUDGET=1000000` logs every kernel call (1 MB/5 s).

**Eden results (2026-10-16).** Boots, plays `BootIntro.xmv` at 33-37 fps and reaches the
front end ("Xbox Live & Co" bar scene, ~13 fps in Eden, render scale 200%). Before the fix
below the title stopped at ~5 s on its dirty-disc screen (`XeLoadSection(dirtydisk_bitmap)`,
main thread in `jmp $` at 0x001F04F0, 0 fps, vblank 0 Hz).

- **Dirty-disc screen: file times were 0 on Horizon (fixed).** Conker copies its XACT
  banks (`dvddataudio\*.xwb`) into the Z: cache and copies a bank only when the copy's
  time differs from the disc file's. libnx's `fstat`/`stat` leave every time at 0 (seen in
  Eden), so the empty Z: copy looked current, nothing was copied, two bank requests read
  back empty and ended with status 13 (ERROR_INVALID_DATA), and 0x002AA990 sent the title
  to the dirty-disc screen. Fix (`kernel_file.c` `handle_stat`, `__SWITCH__`): a time of 0
  becomes 2005-04-28 for files under the game dir and the current time for everything
  else, as Linux reports in effect. Console not checked (it may report real times; then
  the fix does nothing there). No Python test: the code is Horizon-only.
  How found: `CLX_IO_PROBE=1` named the requests and status 13; a Linux build here from the
  same gen and disc passed; gdb on Linux (`set disable-randomization off`; registers are
  `*(unsigned*)&_rr`, memory at `g_xbox_mem_offset + va`) showed the copy pipeline
  (0x002AB260 -> 0x001F63A0 -> 0x002A37B0 -> 0x000601D0 -> 0x000606B0 writes; jobs queued by
  0x0005FFE0 -> 0x00060130 -> 0x000602E0) and a hardware watchpoint on its job slot showed
  no job on Switch; a temporary `[QINFO]` print in `NtQueryInformationFile` showed mtime 0
  on Switch and real times on Linux. Not the cause (tested): native `_ftol2`, the extended
  VMA, RAM mirrors (`RECOMP_NO_MIRRORS=1` on Linux passes), a poisoned cache, slowness
  (Linux throttled ~10x passes), the FileFsSizeInformation fallback (8 GB = 2^33).
**Console results (2026-10-17, handheld, 150% scale, clocks 1785/768/1600, GL NRO 09c4706).**
Boots with title takeover, the intro movie plays, the front end renders. `[perf]`: 28-33
fps in the movie and some scenes (exactly 30.0 there: the title's own 30 fps cap), 13-15
fps in the front-end bar scene, 8-9 fps while shaders compile. Crash at 310 s:
`[ICALL] Failed to resolve VA 0x0014FE60`, then exception 257 at guest 0x44200014.
0x0014FE60 is a function right after `jmp [eax*4+0x597C58]` (0x0014FE59), referenced
from two .rdata tables: the class the cloud's disasm fix 79fc849 takes; this gen predates
it, so a full regen with the current toolkit is the fix (verify it is in functions.json).
- Profile (`prof.bin` + `tools/prof_report.py`, ELF of the same build) in the 13-fps scene:
  - game main thread: 25% of a core busy; 44% in `KeWaitForSingleObject`, ~15% in the D3D
    fence wait (BlockOnTime 0x0053C190 from 0x0053D700 < 0x002A4610), 6% file I/O (the Z:
    cache copy on first boot), 2% `xbox_log` flushes.
  - executor (`nv2a_ack_thread`): 31% `memmove` in `draw_primitive` (vertex ranges copied
    for the GL thread), 40% waiting for the guest to take PGRAPH NOP traps (~750 traps/s,
    `[PB] NOP trap handled`), 7% `fetch_attr`.
  - GL thread: idle 44% (queue empty); `gl_draw_raw` 10%.
  - No thread is saturated: the frame is a chain of hand-offs (title -> executor -> trap ->
    guest ISR -> title), not GPU or CPU bound. Render scale will not help much.
- Levers, in the order to try (switch.md "Performance levers", nfsu2-sw CLAUDE.md):
  1. The trap round trip: ~750 NOP traps/s each stall the executor until the guest ISR
     takes them (needs the GIL). NFSU2 fixed the same chain with DPC locking and vblank/
     PGRAPH handlers at DISPATCH (nfsu2-sw CLAUDE.md "Hang starting Quick Race").
  2. `RECOMP_FRAME_LAG`-style wrapper: wait on the previous frame's fence, not the one just
     built (NFSU2: Eden 9-18 -> 21-24 fps). Needs Conker's main-loop fence call (from
     0x002A4610 -> 0x0053D700 -> BlockOnTime).
  3. The 30 fps cap: NFSU2 rewrote the presentation interval in the flip NOP trap word
     (`(bits << 5) | 1`) in its PGRAPH wrapper; Conker's is 0x005411D0.
  4. Vertex copies: 31% of the executor in `memmove`.
  5. Vulkan NRO (NVK) later; GL thread is not the limit now.
- FPS on screen: `RECOMP_FPS_OSD=1` (nv2a_gl.c `osd_fps`): seven-segment digits top-left
  and `[fps1] N` in the log every second. GL build only.

- **Performance levers measured in Eden (2026-10-17, front end after the skipped intro,
  mean `[fps1]` over 30-75 s, `measure.ps1` in the session scratchpad):**
  1. **D3D write-combine flush no-op: 14.6 -> 29.2 fps** (= the title's 30 fps cap). The
     PGRAPH/vblank wrappers were already at DISPATCH with the trap lock handshake; the cost
     was inside the handler. `RECOMP_TRAP_STATS=1` showed ~1090 NOP traps/s (classes by low
     5 bits: 12 = `addr|0x0C/0x8C` ~880/s, 8/0x28 ~120/s, 1 = flip `0x41` 30/s, 13 = fixups)
     and a 480 us round trip, 52% of the executor's time: delivery 0.9 s, handler 3.8 s,
     executor wake 0.2 s per 10 s. gdb sampling (Linux, handler 300 us there too) put the
     handler in `0x00541410 -> 0x0053C630 -> recomp_spin_block`: 0x0053C630 sets PFB
     `+0x100410` bit 16 after an sfence and spins until the hardware clears it (NFSU2 hit
     the same flush in its KickOff). Override in `recomp_manual.c` (same registers, no write,
     no spin); main-thread time there (~12%) went too. Round trip now 97 us.
  2. **Frame-lag wrapper: not applicable.** D3D Present (0x0053D700, called from the main
     loop at 0x002A499B) already waits on the fence of the frame before (two slots,
     `[dev+0x2478]-1 & 1` at `+0x1974`), not the one just built as NFSU2's main loop did;
     0.5% of the main thread in Eden.
  3. **30 fps cap: no change (29.9 fps).** The flip trap is `NOP((interval << 5) | 1)`,
     Conker posts interval 2; `CLX_FPS_CAP=60` rewrites it to 1 in the PGRAPH wrapper
     (`[fps] flip interval 2 -> 1`), but flips stay at 30/s: the title paces itself to 30
     elsewhere. Left off by default.
  4. **Vertex memmove (31% of the console executor): not done.** `raw_batch` has no vertex
     copies of its own; the console profile's `memmove < draw_primitive.part.0` is inlined
     code of a build whose ELF is gone. Needs a console profile of the new build first.
  - Eden's `prof.bin` only samples the main thread (`RECOMP_NX_PROFILE=2` too); use Linux
    gdb sampling (`thread apply all bt`) for the other threads.
- Section-aware disassembly matters: D3D/XPP/DSOUND have their own raw offsets in the
  XBE (D3D VA 0x535DC0 at file 0x52A000); mapping them as `.text` gives garbage.

- **Shadows: dark green ground rectangles and flicker (fixed, GL, 2026-10-17).** Conker
  renders a 128x128 R5G6B5 shadow map per caster (cleared with 0x0000FFFF, Conker drawn in
  grey), blurs it in place (4 taps of the map drawn into the map, shader 0x8421, factors
  0x40) and projects it onto the ground (main surface, stage-0 projective texture).
  1. `gl_clear` read every clear value as ARGB; a 16-bit surface takes it as a packed pixel
     of its own format (0xFFFF in R5G6B5 = white, no shadow). As ARGB it was cyan, and every
     receiver of an empty map turned dark green. Now unpacked for R5G6B5/X1R5G5B5 (format
     from `SET_SURFACE_FORMAT` 0x208).
  2. The in-place blur sampled the GL texture it was rendering into (a feedback loop,
     undefined in GL). `bind_stage` now samples a copy taken just before the draw
     (`surf_snapshot`, a blit into a scratch texture).
  Found with `RECOMP_FRAME_TRACE=<flag file>` on Linux (touch the file, the next frame's
  draws go to the log: surfaces, textures, formats, combiners). Before/after frames:
  `E:\conker-data\flick\`. No Python test (needs a GL context). The Vulkan back end may
  need the same two fixes.
- **Open: cutscene close-ups are blurred all over (DOF/bloom chain).** Trace of a blurry
  frame: 11 alpha-blended full-screen quads on the main surface from last frame's copies
  (80D9D000/80D4C280/80CEC180), then 128x128 downsample of the frame, bloom (src_alpha/one,
  alpha 0.2), a 256x256 pass reading the frame **and its depth buffer (80BC0000) as a
  LIN_R8G8B8A8 texture** (format 0x41, shader 0x21), a 3-pass blur into 128x256, and an
  additive composite. GL keeps depth in a renderbuffer, so the depth texture reads stale
  guest memory. A constant instead (experiment) shows the mask uses it (0xFF washes the
  frame white) but 0x00 stays blurred: the 11 quads also blur. Next: give a depth buffer
  sampled as a texture its real bytes (depth texture + conversion pass to Z24S8 bytes),
  then check the 11 quads' inputs.

- **Title starts on Game 1; single-player path checked in Eden (2026-10-17).**
  `CLX_START_SINGLE` (Switch default; wrapper on the title menu handler 0x00045730 sets the
  cursor byte 0x0077625D (+1, +2) to 3 after its first two calls; 0 = Xbox Live & Co,
  3/4/5 = Game 1/2/3, left/right wrap; writer 0x001FD0F0). Found on Linux: four guest-RAM
  dumps across left presses, kept addresses constant within a state and equal for Live
  before/after (0x0076FFA0 and frame counters were false leads), then a gdb watchpoint.
  Eden run (pad script, frame dumps every 90, ~30 fps): title on Game 1 -> A -> New Game ->
  A -> "Microsoft presents", "A Rare Game", throne room, Berri's phone, the pub, the
  street, the castle, the Panther King (~6.7 min) -> Hungover field: the stick moves Conker,
  29.5 fps; 12 min, no crash, 0x0014FE60 gone. On a saved slot A -> Play loads the field
  in ~20 s. Cutscene skip is the title's own: **L trigger, only for cutscenes already
  watched in that save slot** (TrainingLevel text `cutscene_W1_TRAINING_8`); a new game's
  opening cannot be skipped (Start/Back/A/B/X/Y/White/Black/L all tried). Text tool:
  `nastys/conker-live-and-reloaded-decensor` `caff_tool.py unpack default.bin out.toml`.
  Eden pad driving: `RECOMP_PAD_SCRIPT` (times from the first pad read); the earlier
  "`pad.live` does not work in Eden" was a script bug (PowerShell `$p` = `$P`).

- **Shader program cache was never saved on Switch (fixed 2026-10-18).** Both back ends
  had FO2's folder built in (`sdmc:/switch/fo2x/progcache.bin`, `vk*.bin`); it does not
  exist here, so every boot compiled every program again. Console run (a22c4f5, handheld,
  1785/768/1600, 62 s, title only): 93 programs compiled in 7.5 s, 86 `[hitch]` frames
  (18.7 s), `[fps1]` 5-15 for ~22 s, then 30 (the cap) from 25 s. Profile of that run:
  main thread 37% in the Present fence wait (0x0053D700 -> BlockOnTime), 19% in
  KeWaitForSingleObject, 5% `xbox_log` writes to SD; GL thread 18% idle, the rest
  `gl_draw_raw`, Mesa GLSL compile/link, `ring_alloc` orphans (`nouveau_bo_new` + nvmap
  ioctls, ~6-8%), `memmove` 3.6%. Fix: toolkit `RECOMP_CACHE_DIR` (GL and Vulkan, with the
  trailing separator); `main.c` sets `sdmc:/switch/clx/` on Switch. Linux: run 2
  precompiled 102 programs in 141 ms. Eden: 105 programs precompiled at boot in 5-7.5 s.
  Eden fps were not comparable that day (host CPU at 100% from an unrelated job: with and
  without the cache 20-27 fps). Console after-numbers still to measure; the first boot
  writes the cache, later boots precompile at start (console ~80 ms per program, so
  ~8-9 s more before the first frame: not a hang). The check is the Linux two-run result
  (no `test_*.py`: `prog_cache_path` is static). `nv2a_vk.c` takes the same variable but
  was not compiled here (the Linux build is GL only). Keep `CLX_IO_PROBE`/watchdog lines
  out of the console env for perf runs (log writes cost; the watchdog is off by default).
  Save slot 3 (`10C2167B1952` in `game/UDATA`) is a new game from 2026-10-18; the one
  before it is in `E:\conker-data\eden-runs\udata-bak`.
- **Cutscene skip on the first viewing: done (`CLX_SKIP_CUTSCENES`, Switch default, 2026-10-18).**
  0x0004FF00 is N64 CBFD's `func_1501E05C` (the per-frame "skip this cutscene?", edi =
  slot, eax = 1 skips; driven by 0x00050020, which fades out and ends it via 0x0004FDC0).
  The title's rules there: L (pad block 0x00763260 + 0 or 0x14*0x1B0, word +0xA0) only for
  a cutscene watched before (0x0004EBE0: bit per scene/cutscene at 0x00765608, byte
  0x007655E9 = all watched), never when the script marks it unskippable (0x007655F7), scene
  0x1D only cutscene 5, scene 0x18 never cutscene 1 (the opening's throne room), scene 0x21
  only START after 5 s. The wrapper in `recomp_manual.c` lifts all of them for the call and
  takes L or START from the player's raw pressed bits (`[[[0x8470FC]+8]+8]`; 0x0004D320
  copies L to +0xA0 only while 0x008471A0 is clear). Each skip logs `[skip] cutscene N (slot
  S) in scene 0xX skipped`. Linux: L every 4 s took a new game from the opening to the
  Hungover field in ~100 s (skips in scenes 0x18, 0x1D, 0x06, 0x18, 0x29). Eden: the field's
  intro cutscene (0x29) skipped on L. Found from the N64 port's `mods/skip_cutscenes`
  (constants 0x12D, 0x1E; L&R kept the scene numbers) and a gdb dump of the check's inputs.
  The earlier notes below (state 10 is quit-to-title) stay true.
  Modes: `CLX_SKIP_CUTSCENES` unset = L, + (START) or A skips (Switch default);
  `=1` = every cutscene ends as soon as it starts (in `switch/clx_env.txt` while testing);
  `=0` = the title's rules. Eden (frames in `E:\conker-data\skip-evidence\`): with `=1`,
  Game 1 -> Play reached the field ~7 s after Play, its intro cutscene (scene 0x29) skipped
  with no press, 30 fps; with presses, Game 3 -> New Game went from "Microsoft presents"
  to the field in ~30 s (+ and A alternating every 4 s; 5 skips). With `=1` the front
  end's bar scene (scene 0x1D, cutscene 1) also counts as a cutscene and is skipped at boot;
  the menu still works.
- **Blurred cutscenes fixed: the Z buffer is now sampled (GL, 2026-10-18).** The depth of
  field pass reads the scene's Z buffer as a LIN_R8G8B8A8 (0x41) texture. GL depth is now a
  texture (`depth_tex_new`, was a renderbuffer), and a texture address equal to a Z buffer's
  goes through `depth_as_color`: a pass packs GL depth as the NV2A's Z24S8 dword
  `(z << 8) | s`, i.e. R = z >> 16, G = z >> 8, B = z, A = stencil (0). With A and R
  swapped the frame washed out white. Linux: the throne room close-up is sharp with a soft
  background, as on the Xbox. Eden renders. Vulkan back end not changed.
- **Quit (2026-10-18).** `HalReturnToFirmware` -> `ExitProcess` -> `exit()` returned to
  hbl while the guest's threads ran (the N64 port crashed that way). `switch_nx.c` registers
  `switch_exit_now` first in `atexit` (so it runs last): clocks back, `[switch] exit` in the
  log, `__appExit()`, `svcExitProcess()`. Not from `userAppExit`: libnx's `__appExit` calls
  `userAppExit` first, so calling `__appExit` from it recurses (the N64 port's userAppExit
  does that). HOME -> Close: nothing locks exit, the system ends the process. Not run on
  the console yet.
- **Other ports' updates, ported 2026-10-18** (clones in `/root/ref/<repo>`; every
  `xboxrecomp/` is MIT; the nfsu1/nfsu2/nfsc game layers have no licence: ideas only).
  FPS on the console not measured yet (needs a run of NRO 2c84f8ec; Eden sits at its 30 cap).

  | Commit | What | Applies to Conker | Ported | FPS effect |
  |---|---|---|---|---|
  | flatout2-sw 7c8478f | lifter: ZF join snapshot, fprem C2/quotient, shl/shr count & 31 | yes | yes (patch merge, lift-only regen: ~1400 lines changed) | correctness |
  | flatout2-sw 7c8478f | APU limiter, voice volume glide (pops) | yes | yes (patch merge) | none (audio) |
  | flatout2-sw 7c8478f | raw CMP normals, Vulkan self_snapshot | Vulkan only | yes (merged, idle on GL) | later (Vulkan) |
  | flatout2-sw 7c8478f | flip interval 2 -> 1 (60 fps) | tried 2026-10-17 | no | none: Conker paces itself to 30 |
  | flatout2-sw 7c8478f | frame-start fence on the last frame (latency) | no | no | Present already waits on the frame before |
  | flatout2-sw a89f73d, nfsu2-sw 236ebb4 | square pixels (Vulkan surfaces with AA) | Vulkan only | a89f73d merged | later |
  | nfsu2-sw e3cbdd8 | early Z: shader without the alpha-test discard when the test is off | yes (GL too) | yes: key bit `NV2A_PSH_NO_ALPHA_TEST`, cache records "NVPD" | GPU side; console to measure |
  | nfsu2-sw e3cbdd8 | Vulkan fewer barriers, async present, uniform reuse | Vulkan only | no | later |
  | nfsu2-sw de0f62f | cutscene speed when uncapped, VK snap | no (not uncapped) | no | none |
  | nfsu1-sw 99ead07 | executor core 1, renderer core 2 (0x3A), timer thread 0x2C (`RECOMP_NX_PIN`, `RECOMP_NX_TIMER_PRIO`) | yes | yes (GL thread pinned like their VK thread) | console to measure |
  | nfsu1-sw 99ead07 | PulseEvent woke nobody; KeSetTimer reset before publishing; interrupt hold/ack serialised | yes | yes | correctness |
  | nfsu1-sw 99ead07 | threaded Vulkan recording, VK kick/pace/pools | Vulkan only | no | later |
  | nfsc-sw 476283d | 60 fps flip rewrite, SaltyNX hook | flip no; hook already here | - | none |
  | nfsc-sw 77a6ee2 | flag-join translator, cvtss2si rounding, flip stall | yes | already in our base (Oct 14) | - |
  | burnout3-sw 778a4c9 | present crop (`RECOMP_PRESENT_CROP_Y`) | no (Conker fills 480) | no | none |

  Checked: Linux new game with auto-skip to the field, picture unchanged; Eden saved slot to
  the field, 30 fps, `[NX]` pin lines in the log, no crash.
- **Renderer decision (2026-10-18): Vulkan/NVK next to GL; deko3d not now.**
  - Why Vulkan: on the console the front-end bar scene ran at 12-15 fps with ~800 draws per
    frame, 66 ms frames and 0 shader compiles; the executor and the GL thread sat at 83-87%
    of a core (GL thread idle 9-26%). Mesa nouveau GL costs ~35 us per draw (nfsu2-sw notes),
    and all five antoxa2584x ports ship their Switch builds on NVK (NFSU2 v0.5.12 races to
    60 fps). The toolkit's `nv2a_vk` came with flatout2-sw.
  - Why not deko3d now: its shader compiler (uam) is a PC tool and our NV2A shaders are
    generated at run time; weeks of work. Reopen only if the Vulkan NRO's profile shows NVK's
    own CPU cost dominating.
  - Not measured on the console yet: one GL run (`clx.nro`, NRO 2c84f8ec) and one Vulkan run
    (`clx-vulkan.nro`) are needed. The Vulkan NRO writes `clx_log_vk.txt` and `prof_vk.bin`.
- **Vulkan build (2026-10-18).**
  - Switch: `VULKAN=1 NVK_SDK=/root/clx/nvk-sdk GLSLANG_DIR=/root/clx/glslang-switch
    XBOXRECOMP_DIR=/root/clx/xboxrecomp ... switch/build.sh` -> `clx-vulkan.nro` (69 MB),
    build dir `/root/clx/build-switch-vk`. `nvk-sdk/lib/libvulkan.a` links to the N64 session's
    mesa-switch NVK (`/root/cbfd/nvk-sdk-real`, danfromtico/mesa-switch 0ff5207, no GPL
    patch), `nvk-sdk/include` to its tree's headers. That Mesa needs zstd: added to the link.
    glslang 15.4.0 for Switch: `cmake -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/Switch.cmake
    -DBUILD_SHARED_LIBS=OFF -DENABLE_OPT=OFF -DGLSLANG_TESTS=OFF -DENABLE_GLSLANG_BINARIES=OFF
    -DENABLE_HLSL=OFF` into `/root/clx/glslang-switch`. Eden cannot run NVK.
  - Linux: `-DNFSU2_VULKAN=ON` in `/root/clx/build-linux-vk` (needs `glslang-dev
    glslang-tools libvulkan-dev spirv-tools`, `vulkan-validationlayers` for
    `RECOMP_VK_VALIDATION=1`); `VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.json
    RECOMP_VK_HEADLESS=1`. On lavapipe the opening (throne-room close-up sharp, the depth of
    field right) and the field (grass, Conker's fur and shadow) render as on GL.
  - Fixed for Vulkan: R5G6B5/X1R5G5B5 clear values now converted for masked clears too
    (was only the full-mask path). Early Z key bit as on GL. Program records in their own
    file `vkprog.bin` (GL's `progcache.bin` records carry the early-Z key bit).
  - Open: validation reports once a point-list pipeline whose vertex shader writes no
    PointSize (VUID-...-topology-08773). Depth sampled as colour is not ported to Vulkan
    (the lavapipe frames looked right without it; check on the console).
  - ELFs of pushed NROs: `/root/clx/elf/clx-<sha1>.elf`, `clx-vulkan-<sha1>.elf`.
- **Vulkan made the default and sped up (2026-10-19, no console run yet).** All from
  antoxa2584x's MIT toolkit copies (attribution in the code comments and commits):
  - nfsu2-sw e3cbdd8 (patch, 2 hunks by hand): early Z (no-discard shader variant, PipeKey.nat,
    `nv2a_gl_psh_no_alpha_test`), barriers only where a pass depends on earlier work
    (`RECOMP_VK_SYNC`), present on a worker thread (`RECOMP_VK_ASYNC_PRESENT`, Switch default),
    uniforms/constants/descriptors reused (`RECOMP_VK_STATE_CACHE`).
  - nfsu2-sw 3911d7e: one "rendered" semaphore per swapchain image; texture cache key with
    DXT mip bytes; the executor's merge survey only with `RECOMP_DRAW_MERGE_STATS=1`.
  - nfsu1-sw 99ead07 (patch, 5 hunks by hand): recording on its own thread
    (`RECOMP_VK_THREAD`, now default on the Switch), early submits every 300 draws
    (`RECOMP_VK_KICK`), image memory pool, `xbox_vblank_count` for its frame pacing. Its own
    constant reuse was left out (nfsu2's state cache does it).
  - Linux, lavapipe, Hungover field (~750 draws/frame), CPU ms per frame on the executor
    (threads named `nv2a-executor` / `renderer` on Linux): all off 22.7; nfsu2 changes 14.2
    (barriers 25 full -> 8 full + 11 partial + 7 none, descriptor writes 5271 -> 544,
    uniforms 1506 new -> 68); + early submits 14.6; + recording thread 8.8 (recording 16.5 ms
    on its own thread), fps 20 -> 23 (lavapipe paces to 30/20). Frames (opening, throne-room
    depth of field, field) match GL. Bench script: `/root/xt/bench_vk.sh TAG ENV=...`.
  - Instancing merges none of Conker's draws (texture and per-object constants change on every
    draw: "shape 513, regs 208" per frame); `RECOMP_CULL=1` skips 211 of 752 draws but costs
    2.9 us per tested draw on x86 (executor 8.6 -> 9.0 ms): stays off.
  - `switch/build.sh` builds Vulkan by default (`VULKAN=0` for GL); SDK paths `/root/clx/nvk-sdk`,
    `/root/clx/glslang-switch`. Eden GL regression after all this: field at 30 fps, no crash.
  - Also (not in any port yet): depth images without TRANSFER_DST, cleared by their first
    pass's loadOp CLEAR, so NVK can use ZCULL (StevensND/nfsmw-nx: ~2 ms GPU per frame;
    item 6 of nfsu2-sw VULKAN_NOTES.md); vertex shaders write `gl_PointSize = 1.0`
    (VUID-...-topology-08773). Lavapipe with validation: clean, frames right.
  - NROs staged in Eden's sdmc: `clx-vulkan.nro` (sha1 2a96bb70) and `clx.nro` (2382579f), with the shadow-border fix,
    ELFs in `/root/clx/elf/`. The console was off when they were built: pushed by a waiting
    job when it comes up (check `cls -l /switch/clx/`).
- **Console run 3 (GL NRO 2c84f8ec, handheld 150%, 132 s, 2026-10-20; log
  `E:\conker-data\hub-logs\clx_now.txt`, report `crash_1792512449.log`).**
  - Shader cache: "0 precompiled ... (file ends in a bad record)": that boot met records of
    an older format, removed the file and compiled again (179 programs, 266 hitch frames,
    e.g. 612 ms with 7 programs, entering the tall grass). A record cut short by a killed
    process put every later append out of step; the loader now cuts the file back to its
    whole records. A warm `progcache.bin` (and Vulkan `vkprog/vkspirv/vkpipes.bin`, made on
    Linux and in Eden: the records hold only guest state) is shipped with the NROs.
  - The title quit at 132.6 s: `HalReturnToFirmware(2)` after `launch data ... path
    '\Device\CdRom0;dashupdate.xbe'` (launch data 7): it starts the Xbox dashboard updater
    (Xbox Live). Then the exit handler closed libnx's services while the USB pad thread still
    polled: abort (Result 0x1159) in `_hidGetNpadInternalState` < `nx_assign`
    (xinput_nx.c:99) < `xbox_InputGetState` < `usb_gamepad_report` < `ohci_do_td` (resolved
    with `/root/clx/elf/clx-2c84f8ec.elf`). Fix: `switch_exit_now` writes the log, stops the
    profiler thread, pauses every other tracked thread, then `__appExit()` and
    `svcExitProcess()`.
  - The dark stripes in the user's console screenshot
    (`E:\conker-data\screenshots\xbox-console-shadow-stripes.jpg`) are the border-colour bug
    below; that build predates the fix.
  - Picture (2026-10-21): the user wants the native panel resolution, so the defaults are
    handheld 150% (960x720) and docked 225% (1440x1080); the console's `clx_options.txt`
    (written by the main session with those values) is never overwritten by a push.
    **The GL build had ignored `clx_options.txt` and drawn at 1x (640x480)**: only Vulkan read
    the scale. `mode_apply` now hands the boot mode's scale to `RECOMP_GL_SCALE` ("2.25";
    GL keeps fractions: Eden docked log `[GL] rendering at 2.25x`, frames 1440x1080). GL cannot
    rescale later, so docking/undocking keeps the boot scale until the next start.
  - With any GL scale above 1x a bright band showed along the right and bottom edges: the
    constant-shift pixel snap dropped the last column/row of the frame's copies and the glow
    pass added stale pixels back. GL now uses nfsu2-sw de0f62f's per-edge snap (as Vulkan);
    Linux frames at 1.5x and 2.25x match 1x.
  - Exit checked in Eden with `CLX_EXIT_AFTER=60` (test switch: `exit(0)` from a side thread,
    the route the title's own exit takes): `[switch] exit`, then Eden's log shows the applet
    closing and `ExitProcess: Process 81 exiting`, no abort. The title's dashupdate launch did
    not happen in Eden from the Xbox Live menu.
  - Warm caches: GL `progcache.bin` = console's + Linux run through the whole opening + Eden's
    runs, merged by whole record without duplicates (`/root/xt/merge_prog.py`, 219+ records);
    Vulkan `vkprog/vkspirv/vkpipes.bin` from a lavapipe run at 2x through the opening and the
    field (`/root/clx/warm-vk/cache`; `vkpipecache.bin` is driver-specific: not pushed).
- **Dark rectangles beside objects in the first field (fixed 2026-10-20, GL and Vulkan).**
  Conker projects each caster's 128x128 R5G6B5 shadow map onto the ground meshes again
  (stage 0 PROJECT2D, shader program 1, combiner multiplies by it) with
  SET_TEXTURE_ADDRESS 0x00010404 (CLAMP_TO_BORDER u and v) and SET_TEXTURE_BORDER_COLOR
  0x00FFFFFF (white). Both renderers ignored the border colour (black), so each receiver was
  dark outside its map: the rectangles beside the plant, the canisters and the stump. GL now
  sets GL_TEXTURE_BORDER_COLOR from the register; Vulkan picks opaque white / opaque black /
  transparent black (sampler key bits 0x2000/0x1000). Found with the frame trace, which now
  prints `tex addr ... filt ... border ...`. Frames: `E:\conker-data\shadow-border\`
  (`gl_before_after.png`, `vk_after.png`).
- **Eden, GL NRO 2382579f, 4 min of the first field (2026-10-20, audio muted):** no crash, no
  failed call; `[perf]` 29-30 fps most of the time, 20-25 in some view directions (more
  draws); the field's two intro cutscenes skipped by themselves. Frames:
  `E:\conker-data\eden-gl-run-1020\` (`montage.png`).
- **Eden, `clx-vulkan.nro`:** NVK starts (Tegra X1 device, 1280x720 swapchain, all options
  logged), then the log stops at 2.5 s, at the first GPU wait: Eden cannot run NVK.
- **Vulkan on the PC's GPU through WSL: not possible.** WSL has `/dev/dxg` and the RTX 5060 Ti,
  but its only Vulkan driver is Mesa's Dozen (on D3D12; built here, `/root/clx/dzn`, Mesa
  25.2.8): Vulkan 1.2 without push descriptors or dynamic vertex input, and the renderer
  stops at `vkCreateDevice failed (needs push descriptors, dynamic vertex input, Vulkan 1.3)`.
  So the CPU-side numbers come from lavapipe (above); the console is the only real test.
- Also ported: nfsu2-sw de0f62f's Vulkan pixel snap for render scale >= 2 (the Switch Vulkan
  build renders at 2x), validation clean at 2x on lavapipe.
- **Console run 4: Vulkan NRO ea7fad67, handheld 150%, 66 s, 2026-10-21** (log
  `E:\conker-data\hub-logs\clx_log_vk.txt`, NUL-stripped `vk.txt`; `prof_vk.bin`; report
  `prof_vk_report.txt` from `tools/prof_report.py` with `/root/clx/elf/clx-vulkan-ea7fad67.elf`).
  - Picture and shadows right; no FPS digits (the OSD was GL-only); ~15 fps by eye.
  - Frames are whole vblanks: 50 ms (3) in the front end (~680 draws), 67 ms (4) in the field
    (~750 draws), 83 ms (5) in frames that also upload a 1.3 MB texture (28 ms). Cause of the
    period: the title flips with interval 2 and its flip waits for a vblank, so a frame takes
    the executor's work rounded up to the next vblank (minimum 2). The work was >50 ms.
  - Profile (whole run, % of each thread's samples): executor (`nv2a_ack_thread`) 51%
    `memmove` -- 90% of it at `nv2a_vk.c` q_draw's `memcpy(rec + attrs_at, b->attrs, nv * 16
    * 16)` and 9% at the vertex-run copies -- 12% `fetch_attr`, 17% waiting for the trap
    round trip; recording thread (`q_vk_thread`) 48% idle (queue empty), 15% `vk_draw_raw`;
    game main thread 62% in `KeWaitForSingleObject`, 3.5% `xbox_log` flushes, ~5% file I/O.
  - Cause: the threaded back end `s_backend_q` (Switch default) lacked
    `NV2A_BACKEND_RAW_CMP`, so batches with CMP normals were converted on the executor and the
    whole 256-byte-per-vertex attribute array was copied into the queue. Fixed: RAW_CMP on
    `s_backend_q` (the recording thread runs the same `vk_draw_raw`), and `q_copy_conv` copies
    only converted rows (Vulkan and GL). Linux lavapipe: executor 20.4 ms/frame (field, old)
    -> 5-6.6 ms/frame (title, new; host loaded by another job, the field not reached, so the
    scenes differ). Console numbers still to measure.
  - Field only (samples from 30 s on): executor 52% `memmove`, 12% `fetch_attr`, 18% waiting
    for the guest trap, 1% `q_reserve`, 0% `q_flip`; recording thread 59% idle (queue empty),
    ~0% in acquire/present/fence waits. `[perf]` at 40-50 s: executor 85-86% of a core, "held
    back 0%"; the 30-34% "held back" was at 10-20 s (front end and loading). So no present,
    vblank or two-frames-queued wait set the 67 ms: the executor's work did.
  - `[VK] rendering at 1 x 1` at 0.43 s was the start value; the boot mode's 1.5x applied at the
    first flip (`rendering at 1.5 x 1.5` at 5.7 s). Now the start value is the option's scale
    already (`nv2a_vk_scale_pct`, set by `mode_apply` before the renderer starts).
  - Heap 582 -> 658 MB while the field loads, then flat (659 MB at 60 s); "free in the arena"
    is malloc's free list, not a limit. Texture pool 4 blocks of 32 MB (47 MB used).
  - `vkpipecache.bin` (2.5 MB) is written after the prewarm and every 20 s when pipelines were
    added (not at exit); the first boot had none, the next one loads it.
  - FPS OSD on Vulkan now: `RECOMP_FPS_OSD=1` draws the digits with clear rectangles in the
    FXAA present pass (so only with FXAA on) and logs `[fps1]`; `RECOMP_OSD_TAG` (the commit
    count, set by `switch_nx.c`) is drawn small under them, on GL too.
  - GL console run of the same day (`clx_log_gl_1021.txt`, 26 s): 20 s of prewarm (230
    programs), then the front end at 18-20 fps.
- **Console run 5: Vulkan 0.78.3df91a-vk, 2026-10-21** (`clx_log_vk_078.txt`, `vk078.txt`,
  `prof_vk_078.bin`). 25-30 fps by eye; `[perf]` 28.3 fps at 20 s, 29.5-30.1 from 40 s to
  110 s (the title's cap); `rendering at 1.5 x 1.5` from the start. Threads in the field: game
  41%, executor 26%, recording 30% of a core; held back 0%. Dips at 10 s and 30 s (7.6-7.8 fps)
  are loads with shader compiles (208 -> 261 programs); rare 50 ms frames with 740-850 draws.
  The console's Vulkan caches (vkprog 611 KB, vkspirv 11 MB, vkpipes 54 KB) are now the warm
  cache in `/root/clx/warm-vk/cache` (old one in `cache-1020`).
  User report: input lag, footprints flicker in the mud, cutscenes should play.
- **Input lag (2026-10-21).** Present (0x0053D700) waits on `fence[(count - 1) & 1]` (+0x1974),
  stored by 0x0053D6C0 (after `count++`) two Presents ago: two frames in flight between
  reading the pad and the executor. The BlockOnTime wrapper hands Present (returns
  0x0053D75E / 0x0053D7A0) `fence[count & 1]`, the last Present's (flatout2-sw 7c8478f's
  change; `CLX_LOW_LATENCY=0` off). 0x0053BEA0 inserts a fence: time `[dev+0x2C]`, then +2.
  `recomp_lat_game_seq` = `[dev+0x2C]`, so `RECOMP_LAT_TRACE=1` logs `[lat]` lines (in
  `clx_env.txt` for the next console run). After the executor, nothing queues in steady state
  (recording thread idle, held back 0%); present is FIFO with swap interval 1. Not measured
  on the console yet; Linux lavapipe could not reach the field (host loaded).
- **Footprints flicker: polygon offset was ignored (fixed 2026-10-21, GL and Vulkan).**
  NV097 `SET_POLY_OFFSET_FILL_ENABLE` 0x338, `SET_POLYGON_OFFSET_SCALE_FACTOR` 0x384,
  `SET_POLYGON_OFFSET_BIAS` 0x388 (floats, as glPolygonOffset; xemu does the same). Conker's
  decals use factor -4, units -16 and -100 on Z24S8 surfaces (format 0x128); without the
  offset they z-fought with the ground. Vulkan: `VK_DYNAMIC_STATE_DEPTH_BIAS`, pipelines with
  `depthBiasEnable` (0, 0 when off); GL: `glPolygonOffset`. A Z16 surface's units x256 (our
  depth is 24-bit). The first three offsets are logged (`[VK] polygon offset: ...`). Not yet
  seen in the mud on screen (Linux runs stayed on the title).
- **Cutscenes play by default (2026-10-21).** `clx_env.txt`: `CLX_SKIP_INTRO=0` (BootIntro.xmv
  plays; A or START is the title's own skip), `CLX_SKIP_CUTSCENES=press` (+, A or L skips a
  cutscene, also on the first viewing).
- **Console run 6: 0.80, 2026-10-21** (`clx_log_vk_080.txt`, `vk080.txt`). User: no lag, steady
  30 fps. `[lat]`: pad change -> next frame decoded ~55 ms, GPU done ~95 ms (about 3 frames at
  30 fps). Prewarm at boot: 261 programs, 166 pipelines in 1.57 s (driver cache 4.5 MB). The run
  still compiled ~110 programs (261 -> 338): cutscenes and the boot movie now play, plus the
  pause menu at 77-82 s (3 and 6 programs: 270 and 646 ms frames). They are new programs, not
  rebuilt ones; the console's cache keeps them for the next boot (vkprog 611 -> 887 KB). The
  warm cache in `/root/clx/warm-vk/cache` is the console's again. A background prewarm would
  not help programs never seen before.
- **Widescreen: Conker has no 16:9 mode (2026-10-21).** XGetVideoFlags (0x0042E5A9, XC_VIDEO
  >> 16 & 0x5F) has three callers; they test 0x08 (480p: D3D progressive flag at 0x002A6DDB,
  byte 0x007F9ED0) and 0x40 (PAL 60 Hz constant at 0x002A7B0F), never 0x01 (widescreen). Linux
  frames of the title scene with `RECOMP_WIDESCREEN=1` and `=0` have the same projection. The
  "16:9"/"4:3" strings in Menus text belong to the multiplayer setup; the single-player Options
  page has only Vibration and Invert Aim. The toolkit's 16:9 default stretched the picture by
  4/3; `main.c` now sets `RECOMP_WIDESCREEN=0` (4:3 with side bars; `=1` stretches). Also fixed
  (generic): `ExQueryNonVolatileSetting` index 0xFF (XC_MAX_OS) / 0xFFFF (XC_MAX_ALL) answer the
  EEPROM layout (`xbox_eeprom.h`, `test_eeprom_user.py`); other code (the Xbox Live library)
  reads those, about once a frame.
- **Camera up/down speed (2026-10-21).** 0x002F99A0 (ecx = camera, eax = input block) turns the
  right stick into rates. Settings at [camera]: +0 pitch speed (50.29 in the first field;
  x1.25 in the code), +4 yaw speed (120), +0x18/+0x1C pitch limits (-45/55). Pitch input is
  stick / 63, yaw input stick x 1.25 / 63 clamped to 0.9: up/down at about half the left/right
  speed (the title's tuning). Wrapper scales +0 for the call only: `CLX_CAM_PITCH` (Switch
  default 2; 1 = original). Found: right-stick reads by gdb watchpoints (0x0004D470 copies
  the pad to the block 0x00763260: right X at +0x14, right Y negated at +0x18), heap snapshots
  while the stick was held (pitch at camera+0x8C ran to -45), a write watchpoint, the
  disassembly. The x2 effect is from the code (the rate is linear in +0), not measured; the
  camera object's heap address changes per run (find the settings by their values). Needs a
  lift-only regen (new `_gen` name); recomp_funcs.h changes, so every chunk rebuilds.
- **BACK opened the Xbox Live sign-up (2026-10-21).** The UI word 0x00776238 (built by
  0x001FAB90) maps A 0x10, B 0x20 (cancel), X 0x1000, Y 0x2000, triggers 0x4000/0x8000,
  white/black 0x10000/0x20000; START and BACK are not in it, and no read of the copied pressed
  word tests BACK. Toolkit `RECOMP_PAD_MASK` (digital buttons the title never sees); `main.c`
  sets 0x20 on Switch. `RECOMP_PAD_MASK=0` gives BACK back.
- Pad script: `rsl rsr rsu rsd` hold the right stick (`usb_gamepad.c`).
- **Hor+ 16:9 option (2026-10-21): `aspect=16:9` in clx_options.txt or `CLX_ASPECT=16:9`.**
  Default stays 4:3 with side bars. Conker's camera context (pointer `[0x0084B868]` = the
  current one; the first field's is on the heap): flags +8 (bit 0 off-centre, bit 1 ortho,
  neither = perspective), viewport +0xD4..+0xE0 (x, y, w, h floats: 0, 0, 640, 480), view
  +0x10, inverse view +0x50, projection +0x90, fov +0x104 (51.4 deg), aspect +0x108 (1.212 =
  4/3 x 10/11), near +0x10C (10), far +0x110 (150000), frustum data from +0x114. 0x003FB030
  rebuilds the projection every frame (perspective: 0x003E2A30) and the frustum planes from
  the same parameters (0x003FAE90); 0x003FB250 -> 0x00539600 sends the projection to D3D.
  Wrapper `sub_003FB030`: for a perspective 640x480 context, aspect x 4/3 for the call only,
  so projection and culling widen together; main.c sets `RECOMP_WIDESCREEN=1` (16:9 present,
  square-pixel surfaces). Linux lavapipe (`/root/clx/bench/a169`, `opt` session): title scene,
  save-slot screen and the first field show more at the sides with correct proportions; the
  bright shapes at the top edges in the field are sky through the cave openings (they move
  with the world). Known: 2D (menu text, HUD, movies) is stretched (one projection per
  context, not per draw; narrowing 2D contexts would also shrink full-screen fades); the
  pause menu's 3D board ends before the right edge (black strip). Cutscenes use the same
  context path (not watched in 16:9 yet). Found: RAM search for 4x4 matrices with m23 = -1,
  m33 = 0 and m00/m11 = 0.75, gdb access watchpoints, the disassembly.
- Switch builds without staging into Eden's sdmc: `scratchpad/build_nostage.sh` (re-runs
  cmake on the existing build dirs for the git version, then ninja); push from
  `/root/clx/build-switch{,-vk}/clx_recomp.nro` with `waitpush5.sh` (push_verified).
- **NRO version from git (2026-10-21).** `CMakeLists.txt` sets the NACP version to
  `0.<commit count>.<sha7>` (GL) and `0.<count>.<sha6>-vk` (Vulkan; nacptool keeps 15 bytes);
  the Vulkan NACP name ends in ", Vulkan". `switch_nx.c` logs `[switch] clx <version>, built
  <date>` first. The define is on `switch_nx.c` only (on the target it rebuilds the lifted code).
- **Console run 2 (icon build, 78 s, 2026-10-18):** shader cache precompiled 108 programs
  in 8.8 s at boot; the front-end bar scene still 12-15 fps for its first ~12 s: frames of
  66 ms with ~800 draws, 0 compiles; two threads at 83-87% of a core (GL thread idle 9-26%).
  Then 30 fps. Its ELF was rebuilt over, so the profile has no names; ELFs of pushed NROs
  are now kept in `/root/clx/elf/clx-<NRO sha1 prefix>.elf`.
- **Cutscene skip on the first viewing: investigation notes (2026-10-18, before the fix).** The "first video" after
  the intro alias is the new game's in-engine opening, not an XMV (the console log opens
  no movie besides the aliased BootIntro). Facts found on the way (Linux, gdb):
  - Pad: XInputGetState 0x0055BDF8, called only from the pad poll 0x003D1A80; per-pad
    state at `[0x806FD8]` + pad*0x140: +0 held, +8 pressed, +0xC released; bits = XINPUT
    digital buttons (START 0x10, BACK 0x20) | A 0x100, B 0x200, X 0x400, Y 0x800, black
    0x1000, white 0x2000, L 0x4000, R 0x8000 (analog >= 0x1E). Player copy:
    `[[0x8470FC]+8]` (+4 held, +8 pressed). Per frame 0x001FC390 copies player 1's
    pressed bits to 0x007761F0. UI word 0x00776238 (0x001FAB90; L held = 0x4000).
  - Mode state machine: `[0x776574]`, handlers at table 0x0059B358 (called from
    0x001FC731). 0 = gameplay **and** cutscenes (the opening runs in 0 from start to the
    field), 3 = title menus, 7 = loading. State 10 (0x001FB9F0, set only by script command
    20 at 0x00377E79) checks L and goes to state 4 (0x001FBC10) and then 7 with callback
    0x001FBA70, which loads level 0x1D/0x46: a quit to the title, not a cutscene skip.
  - Cutscene player globals 0x007655E8-0x007655FF (code 0x0004E9E0-0x00056050):
    0x7655F6/0x7655F9 are 1 during the opening and 0 after; 0x0004FDC0 ends a cutscene.
    The seen-cutscene check was not found; the L read of a seen cutscene never ran in an
    unseen one (read watchpoints on the pad words caught only menu/attract readers).
  - Save diff (fresh slot vs. after the opening): byte 0x132C goes 0 -> 1 in both slots
    that watched it (candidate "opening seen"). Script flag bits live at `[0x84B290]`
    (commands 0/1/10 of the interpreter 0x00377A80 set/clear them).
  Next step: watch a seen cutscene's L read (replay a cutscene in a slot that saw it),
  then force its seen check.

- **Boot movie skipped by default on Switch (`CLX_SKIP_INTRO`, 2026-10-17).** The title opens
  one boot movie, `dvddata\fmv\frontend\BootIntro.xmv` (24 MB: the MS Game Studios logo and
  the multiplayer montage). Deleting it hangs the boot (open fails 0xC0000034, fatal screen,
  0 fps); the disc's blank `dvddata\fmv\black.xmv` (4 KB) in its place goes straight to the
  front end (<10 s in Eden). Mechanism (toolkit, generic): `RECOMP_FILE_ALIAS="tail=repl[;...]"`
  in POSIX `xbox_translate_path`, test `tools/recomp/test_file_alias.py`. `main.c` sets it
  when `CLX_SKIP_INTRO` is not 0 on Switch (1 needed elsewhere). Other movies keep the
  title's own skip (A/Start). Never delete movies from the disc copies.
- The "crash when gameplay starts" from the first console run is the 0x0014FE60 ICALL at
  310 s (above), fixed by the full regen; the console log fetched afterwards was still that
  run's.

- **Extended VMA: off on Horizon, as on Linux.** Conker reserves and commits its own memory at
  guest 0x74000000+ (above RAM + mirror range). On Linux that host reservation always fails
  (`Extended VMA: FAILED ... error 8`), the title's commit is refused and it falls back to RAM:
  the tested path. On Horizon it succeeded, every commit was its own code-memory object and
  the third failed with 0xCE01 (KernelError 103, OutOfResource). Now `xbox_memory_layout.c`
  does not reserve it on `__SWITCH__`; buffers are back in RAM (0x0135C890). It was not the
  cause of the dirty-disc screen (same failure with it on, committed at once, or off).
- **Kernel exports refused buffers in committed extended-VMA pages (fixed, all platforms).**
  `bridge_va_mapped` knew only RAM and the contiguous window: `NtReadFile` of the font into
  0x7402C8CC and `NtWriteFile` from 0x7400C860 answered STATUS_ACCESS_VIOLATION. Fix:
  `guest_vmem_committed()`; test `tools/recomp/test_vmem_committed.py`.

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

- **2026-12-10 · Release v0.58.0 prepared, not published (waits for the owner's word in the building session). The cheese face works on the console (owner).**
  Packages, notes and `publish.sh` in `E:\conker-data\release\r058`. Switch NRO `clx-deko3d-0.58.0-dk.nro` sha1 c4ba440e8f6a21d03520132049752027bc18a7e1
  (`waitpush.sh` uploads it when the console's FTP answers). **Gate before `publish.sh`:** its log must show `663 DKSH read from romfs:/dksh/`
  and no skipped draws at the cheese; then change the "has not been run" line in the notes.
  **To port next (0.57 has them, deko3d does not):** the dispatch-lock lend (autosave freeze, `kernel_hal.c`/`kernel_bridge.c`/`kernel_rtl.c`),
  the wait-timeout/DPC ordering fix (`kernel_bridge.c`), damage rumble (`clx_rumble.c`), language, aim speed, vignette, grass wind, 21:9.
  with 663 DKSH in romfs (`0ec811f`: romfs first, SD `dksh/` adds). The set: the console's 657 + every `vkprog.bin` we have + `missing/`
  (`r058/shaders.sh`; WSL copy `/root/clx-async/dksh-build/romfs`). DKSH are game-derived: in the NRO only, never in git.
  Public source = local branches `rel058` (public main + 10 Vulkan-line commits) and `rel058-dk` (one squash of this branch's code on top,
  with the LAHF-fixed lifter; no CLAUDE.md, logo or icon). Never push `deko3d-port` itself: its history holds game-derived files.
  Not on deko3d yet: AIM SPEED, rumble lines, vignette, grass wind, language, render scale, video overlay, bump water.
  Not run: this NRO on a console, the Windows exe, the APK. Linux: 90 s headless boot, 0 failed ICALLs.
- **2026-12-10 · Cheese with no eyes (deko3d): draws skipped for lack of DKSH. 9 DKSH added to the console; not yet seen in game.**
  Run of 0.223.5d538c-dk: `8142 skipped (no DKSH)` in `clx_log_vk.txt`, 3 new texts in `sdmc:/switch/clx/missing/` (19:27), 6 older
  ones (Nov 22) never compiled. All 9 compiled with `tools/deko3d/k1.py --glsl-dir <missing/> --uam /root/renut-tmnt/uam-build/uam`
  and uploaded to `sdmc:/switch/clx/dksh/` (648 -> 657 files, SHA-1 read back); local copy `out-dksh-cheese/`. No new NRO.
  A missing object on deko3d: check `skipped (no DKSH)` and `missing/` first. The shaders are read at boot, so restart the game.
  Every new area can need more: compile `missing/` again after play.
- **2026-12-10 · Six fixes from other ports on `deko3d-port` (452e6fa..5d538c8, local, not pushed; NRO `clx-deko3d-0.223.5d538c-dk.nro`, sha1 ac408103a1cd28ccfed2e43f87d52f8e35153de3, on the console with SHA-1 read back; not yet played).**
  Ported from `gbatemp17`: ground drag + floor lift, airborne substeps, weapon run speed (all fps=60), It's War exit, bullet sound,
  pause sound. Each has `CLX_FIX_<NAME>=0` and logs `[fix]`. Their four mid-function sites are in `tools/fix60_patch.py` (regen.sh runs
  it after `fps60_patch.py`). Not ported: the cutscene start and barn roof fixes, because this branch has its own (`[fps60]`,
  `CLX_FPS60_FIX=0`). Build: `/root/clx-async/{src,gen,build}`, LIFT_ONLY regen with `/root/clx/xboxrecomp` (LAHF grep = 1), ELF
  `/root/clx/elf/clx-deko3d-ac408103.elf`. 60 fps under deko3d: the 0.217 console log shows interval 2 -> 1 and the ticks fix active,
  but `[fps1]` median 30 (max 60): the mode works, the speed is not there. This branch reads `aspect=21:9` as 4:3.

- **2026-11-22 · deko3d frame meter and early flush (`nv2a_dk.c`; builds, NOT run).** `dk_flip` now calls `dkQueueFlush` right after the scene submit,
  before the acquire (as hcu does), so the GPU starts the scene at once. `CLX_DK_EARLYFLUSH=0` in `clx_env.txt` turns it off (log line `early flush on|off`).
  One `[ft]` line per 60 flips in `clx_log*.txt`: average ms per flip of `total` (flip to flip), `fence` (wait for the GPU in frame_next), `submit`, `flush`,
  `acquire`, `present`; and per flip `imgs` (img_make calls), `mk`/`rm` (image memory blocks created/destroyed). No GPU timestamps.
- **2026-11-18 · 60 fps game logic (branch `deko3d-port`; builds, NOT run).** Addresses from Mabec-games/live-and-recompiled
  d498f0c (GPL-3.0: facts only, no code) and cdetv/conker-live-recompiled (MIT: the roof and cutscene findings); the code and
  comments in `src/recomp_manual.c` are our own. All of it acts only at interval 1 ([0x6C0268] == 1, the 60 fps option);
  `CLX_FPS60_FIX=0` turns it off. Log lines start with `[fps60]`.
  - Ticks (sub_002A7B60, label 0x2A7CBC, `tools/fps60_patch.py`): the game took ticks = interval + vblanks counted by 0x2A8020, at
    most 60. Now ticks = the frame time (qword [esp+0x10], microseconds) x 60, rounded, the error (at most half a tick, kept in
    millionths of a tick) carried to the next frame, clamped 1..60.
    **Bug until 0dbc546:** the lifter keeps this function's registers in locals (`#define g_ecx L_ecx`); the bare hook call wrote
    `_rr->r_ecx` and the function went on with its own ecx, so the fix never applied. The hook line now stores esp/ecx, calls,
    loads ecx back; `tools/test_fps60_patch.py` compiles a local-register sample and fails on the old form.
  - Death on the barn roof (sub_002D9FD0 wrapper): it eases [edi+0x1D4] toward [edi+0x1D6] once per call; skipped when
    [0x7FA250] (console 30 Hz frames this frame) is 0, so it runs at 30 Hz as on the Xbox.
  - Character script timer (sub_002D5540, label 0x2D5662 -> 0x2D5674): byte +0x214 is decremented once per frame; skipped when
    [0x7FA250] is 0. Hazard and timer use the global frame byte, not a per-character clock (a character on its own clock differs).
  - Black cutscenes (one sub_00056050 wrapper): a mode-0 dispatch on a playing slot ([0x76F0E0+s] == 1) with the opening not done
    ([0x76F0D8+s] == 0) and last == now == the first clock value (word [0x7655F4]) fires nothing but marks the opening done; the
    wrapper clears the byte right after. Only the clock step 0x501F0 reads it (setters: 0x4E9E0 init, the dispatcher), so when the
    clock moves it sets last = -1 and the opening fires once. The window is (last, now], so the empty run fired nothing and there is
    no second start. Until the rewrite the clear waited for the next clock step (sub_000501F0 wrapper, now gone) and did not check
    the slot state.
  - Gen check (0.174.fps60-dk): `fps60_patch: 2 sites`, `_gen` bodies, LAHF fix present. Not checked: any run, the cutscenes,
    the barn roof, the script timer in play.
  - The deko3d NROs before this one were built from the stale `/root/clx/gen` without the LAHF fix (slingshot aim). This build
    regenerates into `/root/clx-async/gen` with `/root/clx/xboxrecomp` (the worktree's lifter lacks the LAHF fix too).

- **2026-11-18 · deko3d exit, FXAA, diagnostics (branch `deko3d-port`, 0.176-0.179; all build, NOT run).**
  - Exit (ab5fbcf): main's d51edbd ported as is (wrap `__syscall_thread_create`, pause every pthread, applet Exit). It ends the
    process to the HOME menu, not to hbmenu.
  - FXAA (ab5fbcf): `present_fxaa` in nv2a_dk.c runs nv2a_vk's `s_pp_fs` text into the swapchain rectangle when `nv2a_vk_fxaa` or
    `RECOMP_VK_FXAA=1`; else the old linear blit. DKSH `269cc75caf0c35e8.frag.dksh` (+ the zc vertex one). Without it: blit.
  - `CLX_ASPECT_LOG=1` (cbcae40): "[aspect] persist: N of M calls found a new game aspect" every 600 persist calls. Log only.
  - "not decodable: magenta" (1b438a2): once per format in nv2a_vk and nv2a_dk, without the trace (pink walls in the hive).
  - `CLX_DT_LOG=1` (d3594de): "[dt]" once a second, ticks / 60 against the sum of frame times, with `CLX_FPS60_FIX` on or off.
    With the fix on the two match by construction (carry +-0.5); the off case at ~45 fps needs a run.
  - Not done: deko3d render scale (no scaled surfaces at all), deko3d speed (no profile yet). Aniso is read from `nv2a_vk_aniso`.
  - `RECOMP_VK_THREAD` / `RECOMP_VK_ASYNC_PRESENT` default on only under `__SWITCH__`; elsewhere `=1` turns them on. Not made a
    default for <=2-core PCs: the recorder adds a third busy thread (game, executor, recorder) on two cores; the only gain measured
    is Switch-on-lavapipe (executor 14.6 -> 8.8 ms). No <=2-core host was measured. Also read, not measured: queue mode returns
    from `nv2a_vk_install` before `g_nv2a_overlay_tick` is set; the MinGW Windows build on main renders with GL
    (`XBOXRECOMP_WIN_GL`), so these switches act only in a build with `NFSU2_VULKAN=ON`.

- **2026-11-17 · deko3d port, branch `deko3d-port` (worktree `D:\git\dev\renut-wt\conker`, local, not pushed): K5 warm cache, K1 gate passed, K2-K4 skeleton.**
  Why: the Vulkan build stutters ("jelly") when NVK compiles a new program at draw time. deko3d takes Maxwell code precompiled on the PC.
  - **K5.** `switch/build.sh` `WARM_CACHE=<dir>` (Vulkan only) stages `vkprog.bin`, `vkspirv.bin`, `vkpipes.bin` next to the NRO when the
    card has none; never `vkpipecache.bin`. No default: a plain build ships no cache. Source used: the console's cache
    `E:\conker-data\review1110\console-1110\` (vkprog 6.3 MB = 2804 records, 305 unique; vkspirv 16 MB, 602 entries; vkpipes 584 KB).
    The records are guest state and SPIR-V only. Checked with a stubbed toolchain (staged, a card's own file kept, GL and a missing dir
    fail). The release zip is made outside the repo (`E:\conker-data\release\r057\pkg.sh`, copies by name): the next release must add
    `cp $SD/switch/clx/vk{prog,spirv,pipes}.bin $R/pkg/switch/clx/`, and its game-file check (`grep ... \.bin$`) then counts these three.
  - **K1 (gate 95 %): PASSED, 305/305 programs = 100 %.** `tools/deko3d/k1.py` (+ `prog2glsl.c`): each unique vkprog.bin record -> the
    Vulkan GLSL nv2a_vk makes (gl_vsh.c/gl_psh.c, Vulkan mode, depth clamp on) -> uam rewrite -> uam -> DKSH. 141 vertex + 308
    fragment texts (fragment = with and without the alpha test), 449/449 compiled, 0 warnings, 1.2 MB DKSH; the 4 fixed shaders of
    nv2a_vk.c (push constants, `gl_VertexIndex`) also compile (4/4). Text hashes equal the console's vkspirv.bin keys for 141/141
    vertex and 289/308 fragment texts; the 19 others are all no-alpha-test variants the console never built, so the cache is not stale.
    uam rewrite: no `set`, bindings per stage and class in declaration order (vertex UBO 0 VsU, 1 VsC; fragment textures 0-3, UBO 0
    FsU), push constants -> std140 UBO 15, `gl_VertexIndex`/`gl_InstanceIndex` -> `gl_VertexID`/`gl_InstanceID`. VsC (192 x 16 vec4 =
    48 KB) fits a 64 KB UBO. uam: renut base `app/thirdparty/uam` unchanged, built in WSL into `D:\git\dev\renut-ref\uam-build`
    (`cmake -S .../uam -B D:/git/dev/renut-ref/uam-build -G Ninja -DCMAKE_BUILD_TYPE=Release && ninja uam_tool`; removed after the
    run). Run: `python3 tools/deko3d/k1.py --vkprog vkprog.bin --spirv vkspirv.bin --uam <uam> --out <dir>`; `--glsl-dir <missing/>`
    compiles texts nv2a_dk dumped.
  - `prog_cmp_glsl` moved from nv2a_vk.c to gl_vsh.c (`nv2a_gl_vsh_cmp`): nv2a_vk, nv2a_dk and prog2glsl must hash the same text.
  - **K2-K4 skeleton** `xboxrecomp/src/nv2a_dk` (own CMake project, Switch toolchain; not wired into the game build): device, queue,
    8 MB code block; draw_raw makes the text, looks up `<cache>/dksh/<hash>.vert|frag.dksh`, skips a draw without DKSH and writes the
    text once to `<cache>/missing/`. No vertex/uniform/texture upload, no render targets, no draw, no present: black screen. Picture
    correctness cannot be checked without a console run.
    Proven: `libxbox_nv2a_dk.a` compiles with the Switch toolchain (deko3d 0.5.0, no warnings) and `libxbox_nv2a_vk.a` still compiles
    after the CMP move; K1 gives the same numbers after it. Not proven: the NRO link (nv2a_dk is not in the game build) and any run.
    Next (K5+): vertex/UBO/texture upload, render targets and state, the draw, present; wire `NFSU2_DEKO3D` into the CMake and main.c.
  - **K6 draw path (`nv2a_dk.c`, `DEKO3D=1 switch/build.sh` -> `clx-deko3d.nro`): builds and links; never run.** The picture cannot be
    checked without a run (console or Eden): nothing below is verified on screen. What it does: two frames in flight (8 MB command
    memory in 512 KB chunks, 48 MB data ring, fence each; a full ring/command memory submits and waits mid-frame), surfaces RGBA8 and
    Z24S8 depth as nv2a_vk keeps them, dk_clear = vk_clear (rect as scissor, channel mask native), nv2a_vk's texture cache, keys and
    decoders, samplers, stored vertex formats, VsU/VsC/FsU, blend/depth/stencil/cull/scissor/polygon offset from the same registers,
    present = letterboxed linear 2D blit into the swapchain. A draw without DKSH is skipped, the frame goes on.
    Deviations from nv2a_vk (not mapped, or mapped from reading only):
    - No render scale (`nv2a_vk_scale_pct` ignored), FXAA only since 0.176 (see 2026-11-18), no PVIDEO overlay (movies played through the
      overlay are not shown), no frame pacing, no dumps; `RECOMP_VK_MIPS`/`RECOMP_VK_SKIP_BLEND`/`RECOMP_VK_NAT` not read.
    - Since dk7 (2026-11-17, not run on a console): the port's overlay (L3+R3 menu) is a 640x360 RGBA8 image blitted by the 2D
      engine with `DkBlitFlag_ModeAlphaBlend` over the picture rectangle; the FPS digits (`RECOMP_FPS_OSD`, `ovl_fps_osd`,
      `RECOMP_OSD_TAG`, `[fps1]`) are scissored `dkCmdBufClearColorFloat` on the swapchain image, without FXAA.
    - dk6 died with svcBreak in `dkQueuePresentImage`: the deko3d release build aborts through libnx's weak `diagAbortWithResult`
      (no error callback) when `Queue::flush` fails, and logged nothing. dk7 adds a strong `diagAbortWithResult` (switch_nx.c:
      `[CRASH] abort, result ...`) and `--wrap=nvGpuChannelKickoff` (nv2a_dk.c: `gpfifo kickoff failed: rc ...`); the cause is open.
    - Cube maps made of rendered faces (`cube_from_surfaces`, car-style reflections) sample a transparent black dummy cube.
    - Since 2026-11-18 (0.175.zc-dk, not run): a texture stage that reads a depth buffer goes through `depth_as_color` as in
      nv2a_vk: a fullscreen pass packs Z24S8 into an RGBA8 image (`(z << 8) | s`, byte order by `nv2a_depth_texel_order`),
      cached by depth slot, `DkDepth.gen` (bumped by draws and depth clears) and order. The depth image is sampled directly
      (deko3d needs no SAMPLED remake). The texts are nv2a_vk's `zc_pipe` texts, so their DKSH are
      `9c8cc4e85c7187d3.vert.dksh` + `83bd5506687574fc.frag.dksh` (k1.py now names nv2a_vk's helper shaders by text hash; made
      with `/root/renut-tmnt/uam-build/uam`). Without them the log says "no DKSH for the pack shaders" and the dummy is sampled.
      Not done: render scale of the blur targets (deko3d has no render scale at all).
    - No instancing: one `dkCmdBufDrawIndexed` per batch. Since 2026-11-17 binds equal to the last ones in the list are skipped (see below).
    - Line loops and quads are rewritten as nv2a_vk does (`prim_indices`): strip + first index, 6 indices per quad. Indices always
      32-bit. (Before 2026-11-17 they went to Maxwell natively; see the Eden crash entry below.)
    - Linear (pitch) textures are packed tight on the CPU before the copy; nv2a_vk copies with a row length.
    - `fogp` uploaded as 0, as nv2a_vk does (it fills it after its upload).
    - Front face (0x901 -> CCW), the Y orientation (viewport swizzle -Y, origin upper left) and the depth bias units follow nv2a_vk
      from source reading only; the bias numbers are passed unchanged, Maxwell's units against NVK's are not checked.
    - Provoking vertex = first (Vulkan's default); depth clamp on, as nv2a_vk's pipelines.
    - Swapchain fixed 1280x720 RGBA8 (no docked 1080p); one memory block per image; no HwCompression on surfaces.
    - Sampler table full (512 keys) -> sampler 0. Image descriptors full (4096) -> the image is not made (the dummy is sampled).
    - Surfaces are RGBA8 (nv2a_vk: B8G8R8A8); the swapchain is RGBA8 too, so the present blit is format to format. Sampling reads
      the same channels; only a byte-level reinterpretation would differ. Depth is Z24S8 as nv2a_vk's D24S8.
    - A texture level larger than the data ring minus 64 KB (4096x4096 decoded = 64 MB) samples the dummy; nv2a_vk's 48 MB ring
      fails the same allocation and skips the upload.
    - Vertex formats are not queried for support (nv2a_vk asks the device and converts unsupported ones to float4); Maxwell
      fetches all formats used here.
    - Zcull: left as deko3d sets it with a depth target; nothing in nv2a_vk maps to it.
    - Missing DKSH: `<cache>/missing/<hash16>.vert|.frag` plus one line per text in `<cache>/missing/missing.log`
      (`<hash16> vert|frag flip <n>`), written every 60 flips. Without `<cache>/dksh/` every draw is skipped (black screen); the DKSH
      come from `tools/deko3d/k1.py` (K1 above).
    - The NRO still links `libxbox_nv2a_vk.a` for the `nv2a_vk_*` menu variables (aniso and cube maps are read from them).
  - **Eden crash at ~10 s with 515 DKSH (2026-11-17; cause NOT proven).** Symptom: 453 -> 515 DKSH, exit 0xC0000409; Eden log
    36x `fermi_2d.cpp:67 Source depth is not one`, `maxwell_to_vk.cpp:378 Unimplemented topology=1522`. Bisection (Sonnet): the crash
    needs both halves of the new 62 (q1 = 14 vert + `1a49f06894ccd237.frag`, q2 = 16 vert), lists in `E:\conker-data\dksh-test\`.
    Facts from reading: 1522 = 0x5F2 = the low half of deko3d's `BindIdxBuffer` header (`IndexArrayStartIova`), so Eden's draw macro
    took a command word as its primitive (a stream or HLE-macro misparse, not our NV2A->DkPrimitive table, which is right for 1..10).
    The same topology line and ~1.9 GB of `Unmapped Device ReadBlock` are in the Eden log of the 465-DKSH run that stayed alive
    (`E:\conker-data\dksh-test\eden_log_crash_pre-fix.txt`, by its timestamps), so they are not enough to crash. The Fermi asserts
    come from `gen_mips` on cube maps: a layered view gives the 2D engine `src depth` = 6 (deko3d `m_arrayMode`).
    Changes: quads -> triangles and line loops -> strip + first index on the CPU (no Maxwell quad/loop for Eden to emulate);
    `gen_mips` blits each cube face through a 2D view with `layerOffset` (depth 1); log line every 60 flips with executed draws
    per NV2A prim and a one-time line when prim 3 or 8..10 first runs.
    Run (NRO sha1 00a0a6e0626f29b573bd476d611a6e93aeb2b571, 515 DKSH, one Eden run): **still crashes**, 0xC0000409 at 29 s wall;
    our log ends at 10.025 s, the last `[DK]` line is flip 60 at 6.5 s: 1789 draws, all run, 0 skipped; quads 544 and quad strips
    232 already from flip 1-2, so quads/strips do not cause it. Eden's own log stopped at 2.8 s (not flushed): no crash line.
    Next: find what changes between flip 60 and ~flip 110 (e.g. a per-draw log near 10 s, or Eden with `use_debug_asserts`/flushed log).
  - **Command-chunk overrun in deko3d 0.5.0 (2026-11-17; likely cause of `topology=1522` and of the Eden crash, NOT proven by a run).**
    Run of `out-dk4\clx-deko3d-0.dk4-late.nro`: crash 0xC0000409 at ~35 s wall; our log stops 1308 draws into flip 125 (draw 82888; flip
    124 had 1497). "ring 16985 KB" in the draw log is `F->used`, the 48 MB data ring (35 %), not command memory; commands, calculated as
    draws x 1084 B, were ~1.4-1.7 MB per flip of 8 MB, so no mid-frame flush is expected (its counter prints only every 300 flips); the
    whole log has no "command memory exhausted", "error state" or "GPU 2 s late" line. Source read (`/root/deko3d-src`,
    v0.5.0 tag and HEAD the same): `dkCmdBufBindVtxBuffers` does `reserve(5*numBuffers)` but writes 6 words per buffer (two 3-word `Cmd` with an
    `Iova`). Our 16 buffers write 96 words against 80 reserved; when 81..95 words are left in a 512 KB chunk it writes 1..15 words past
    `m_cmdEnd` (user cmdbufs have 0 reserved words). The chunks are contiguous in one memblock, so the next chunk's first commands
    (`BindIdxBuffer`, then the `DrawIndexed` macro) overwrite that tail, while the old gpfifo entry still counts it. The old entry then ends
    in a mix of the cut `VertexArray` commands and the new `BindIdxBuffer`/`DrawIndexed` words; how the parser reads them depends on Eden.
    A macro that takes the `BindIdxBuffer` header 0x200205F2 as its first parameter gives topology 0x5F2 = 1522, as Eden logged twice:
    consistent, not derived word for word. Other cuts give garbage counts/addresses (hypothesis: Eden's crash, and the ~1.9 GB of `Unmapped
    Device ReadBlock`). Expected rate from the numbers: ~3 chunk ends per flip, ~15/271 of them in the window: about one overrun per 5 flips.
    Check on the next Eden run: no `topology=1522` line; if it is still there, this hypothesis is wrong.
    Fix (nv2a_dk.c `DK_CMD_SLACK`): each chunk is given to deko3d 4 KB short of its 512 KB stride, so an overrun lands in unused memory.
  - **Bind cache and program key (same day).** Per draw before: ~271 command words (1084 B: shaders 28, rasterizer 15, colour/blend/depth/
    stencil/bias 31, scissor 3, 3 UBOs 15, textures 7, vertex attrib state 33, buffer state 32, 16 vertex buffers 96, index 4, draw 7) and
    4352 B of data ring for a 4-vertex strip (VsU 256 + VsC 3072 + FsU 512 aligned + vertices/constants). Now every bind is compared by
    value with what the current list last sent (`dc_same`, `ubo_bind`; cleared in `list_start` and before the present) and skipped when equal;
    VsU/VsC/FsU and the absent-attribute constants are uploaded only when their bytes change; vertex buffers are bound one by one, only the
    changed ones. A repeated draw (same program/state/textures, new VsC, 5 attributes) is ~46 words (184 B) and ~3.3 KB of data; with the same
    VsC ~41 words and ~0.2 KB. Worst case (all changed) stays 271 words. Program table: keyed by the vertex program words (`prog_hash`, as
    nv2a_vk's `prog_get`) instead of `vp_prog_gen`; the draw log showed 145-250 new table slots per flip for 70-85 real shader pairs (the
    1024-slot table wrapped every ~5 flips), so the GLSL texts were regenerated and hashed every frame. Check: the `prog` index in the draw
    log stops climbing (distinct indices per flip near the 70-85 vs+fs pairs). The real mix of repeated and changed draws is not measured.
    Not done: merging tstrip draws. The per-draw log (flips 100-140, two flushes per draw) is still in: judge speed outside those flips.
    NRO `out-dk5\clx-deko3d-0.dk5-bind.nro` sha1 74db4675b231fcd6136b647c4b2081690ec82799 (version `0.dk5-bind`). Not run.
- **2026-11-10 · Review after v0.57.0: open-items page https://claude.ai/artifact/RAm1jhqM3KXyu7fmatGgLu; test build 0.57.1-rv (gbatemp17 3e2cfd4 + 74f6d88, local, not pushed; on the console as `/switch/clx/clx-vulkan-0.57.1-rv.nro`, SHA-1 read back; not yet played).**
  Report source: scratchpad `conker-open-items.html`; evidence `E:\conker-data\review1110\`. Test NRO `out/clx-vulkan-0.57.1-rv.nro`, sha1
  6584e55ee2fbe58e9fd22be395db564519927e80, version string `0.57.1-rv-vk` (ELF `/root/clx/elf/clx-vulkan-6584e55e.elf`); goes to the console as
  `/switch/clx/clx-vulkan-0.57.1-rv.nro` (own name; `clx-vulkan.nro` stays the user-verified 0.56.6-g17 = release code). GL NRO not built.
  - **BUMPENVMAP implemented (GL and Vulkan; `RECOMP_BUMPENV=0` reverts).** Conker's water uses it: shader words 0x4C1 / 0xC1, stage 0 = G8B8 du/dv
    (fmt 0x28, 8 mips, all-signed filter flags 0xF2062000), stage 1 = BUMPENVMAP on an A8R8G8B8 texture, stage 2 = 2D. First field: 1 draw (the
    river, idx 12192); Queen Bee area: 3 draws (waterfall idx 11365, river idx 3584, idx 438). The port sampled stage 1 as plain 2D (smooth
    water). Now `uv1 += M * (du, dv)` with the stage's 2x2 matrix (`nv2a_bump_params`, `u_bm`/`u_bs`); G8B8/R8B8 decode biased (`^ 0x8080`) so
    the shader reads signed values. Linux lavapipe: ripples, no garbage; the distant river in the Queen Bee area is lighter and speckled at 4x
    zoom (`qb2_water_x4.png`: release / bump off / bump on). Not compared with an Xbox frame: the console run decides the default.
  - **Vulkan fog parameter order (code bug, no visible effect in Conker).** `nv2a_vk.c` called `nv2a_fog_params` after `uniform_upload`, so
    `u_fogp.w` was always 0 (raw `clamp(vFog)`). Conker sets fog on with mode 0x2601 (linear) and params 1.0, 1.0, 0 (834 of 932 draws in the
    Queen Bee area, colour FF715211): linear f = p0 + d*p1 - 1 = d, the same as the raw path. Only the fog-disabled draws change (factor 1.0, as
    GL and xemu). Before/after frames equal within noise. Pitfall: I first concluded "no Vulkan build had distance fog" from the code alone; the
    new trace line (`[FTRACE]   fog en .. mode .. color .. params ..`, permanent) showed the registers and disproved it. Measure before claiming.
  - **Menu lines RUMBLE WHEN HURT / RUMBLE ON HIT** (`rumble_damage`, `rumble_hit` were file-only; the menu saves them now). Not seen on screen.
  - **Not reproduced in 0.57 (Linux):** the half-copied Z: cache hang (kill -9 in the bank-copy phase and in the package phase: the next boot was
    fine both times) and START swallowed in a level with `CLX_SKIP_INTRO=1`.
  - **Windows 0.57:** boot movie 58 s at 24-27 fps, 0 failed ICALLs, title not reached in the test. `CLX_SKIP_INTRO=1` does nothing on Windows
    (`RECOMP_FILE_ALIAS` is in the POSIX path translation only).
  - **Issues (2026-11-10, no replies after 2026-11-07):** open #15 (Great Mighty Poo's Lair; needs the reporter's save), #16 (lady box eyes,
    Linux radeonsi), #17 (GBAtemp list: 1/3/7 not reproduced, 4/5 want a warm shader cache in the next release, 6 the game's own DoF, 8 fixed),
    #18 (Android slingshot: fix is in v0.57.0, APK never run by us, waits for the reporter). Closed: #1, #2, #4, #6, #14.
  - **Open in the port (effort):** GET_REPORT visibility tests / lens flares (~1 day); title candle flame off the console (cause unknown);
    16:9 2D stretch and pause-board strip (1-2 days); DOT_* texture modes (not seen in a trace); `fps=60` hazards (giacomozama c4a39f6, 70c98b4:
    0.5 day each); Z/arrow/Start/Back icons (0.5 day); gyro on a Joy-Con pair / Pro (user test); camera pitch return (not found); Dumbots
    matches end at once; Ukrainian text (toolkit only); 6 s stall dump fires during long loads; warm `vk*.bin` in the release zip (1 h; the
    console's caches are in `E:\conker-data\review1110\console-1110\`); rebuilt v0.56.0 packages in `r059b` never uploaded (leave them).
  - Pitfalls: `wsl -u root -- bash /root/...` from Git Bash mangles the path (exit 127): pipe a script with `bash -s <`. Two lavapipe runs with
    the same pad script end with different camera angles (pad holds are in ms, fps varies): compare a settled frame of a loaded save
    (`/root/clx/game_qb`, after ~900 frames), not a camera turn.
- **2026-11-07 · Release v0.57.0 published: https://github.com/rashevskyv/conker-lr-recomp/releases/tag/v0.57.0 (prerelease; tag v0.57.0 = gbatemp17 db1617e, now `recomp/main`).**
  The classifier had refused push and `gh release create` while the request came through the hub; the user's own words here
  ("сам давай роби") let them run: push main 10dbf49..db1617e, push tag, `gh release create` with 5 assets, `gh release download`
  read-back into `r057/readback`: all 4 `sha256sum -c` OK. GBAtemp post: the user posts the draft.
  The user approved (via the hub): "По конкуру все чудово. Можеш конкур запускати в реліз." Release folder `E:\conker-data\release\r057`
  (`pkgwin.sh` MSYS2, `pkg.sh` WSL, `fill_notes.py`, `RELEASE_NOTES_v0.57.0.md`, `pkg.out`; packages in `out/` with `SHA256SUMS.txt`).
  Scratchpad `b57.sh` built VK/Linux/Android in WSL.
  - Source: `git archive` of db1617e -> `/root/clx/rel057-src` (Windows `git archive` gives CRLF text files: the APK's
    `assets/clx_env.txt` came out CRLF; converted to LF before the APK stage, the C sources compile either way). Gen `/root/clx/gen-056`
    and `E:\conker-data\release\cdetv\gen-056` (LAHF grep = 1 both). No regen needed: `git diff recomp/main..v0.57.0 -- xboxrecomp/tools`
    is empty, so the tag's lifter equals v0.56.0's, whose lift-only regen equalled gen-056 on 2026-11-06.
  - VK NRO: incremental in `/root/clx/build-g17-vk` (source `/root/clx/g17-src` = rel057-src in every code file; the console ran its
    0.56.6-g17 output) with `NFSU2_SWITCH_VERSION_OVERRIDE=0.57.0-vk`: `clx-vulkan.nro` sha1 bdf7364439ddf282f16d025419826624e2eda599
    (ELF `/root/clx/elf/clx-vulkan-bdf73644.elf`), log line `[switch] clx 0.57.0-vk, built Nov  7 2026`. Linux `/root/clx/build-057-linux`
    (fresh, 86 chunks, 3.5 min), Android `/root/clx/work-057-android` with `DEPS=/root/clx/work-056-android/deps` (86 chunks, 5 min),
    Windows incremental in `cdetv/build-win-base` from `r055/pub` moved to db1617e (0 chunks, game layer only; pub has local edits in
    `xboxrecomp/tools/xmv/*.py`, not shipped). New strings (`AIM SPEED`, `vertical aim`) are in all four programs; `aapt2` says
    versionName 0.57.0, versionCode 57.
  - APK signing: `android/build.sh` makes a key per `WORK` dir; the first APK had a new certificate (8f6347f5...). Fixed by copying
    `work-056-android/android/debug.keystore` into the new WORK: certificate 1df488ef... as v0.54-v0.56 (`adb install -r` works).
    Rule: always `cp` the old `debug.keystore` into a new Android WORK dir before `build.sh`.
  - Packages (`pkg.out`): file lists have no game files; diff against the live v0.56 assets differs only in the programs, the APK
    manifest/signature and the rebuilt hook .so files. The NRO and the APK carry the XBE title image as icon (as every release so far):
    the hub confirmed the user's rule: the XBE icon is never committed to git, but inside the NRO and the APK it is allowed
    ("no Xbox icons" meant separate icon files in the packages and the repository). Packages unchanged.
  - Linux check: one 90 s headless boot of `clx-linux-057` (`/root/clx/run57/run.log`, offscreen, dummy audio) reached the title and
    flipped frames, 0 failed ICALLs. `RECOMP_WATCHDOG_SECS=30` prints a "no exit after 30s" state dump, not a hang.
  - Not run: the Windows exe, the APK, the release NRO itself (same code as 0.56.6-g17).
  - `gh release view` hangs (>60 s) here; `curl https://api.github.com/repos/<r>/releases/tags/<t>` answers (v0.56.0 is a prerelease).
  - GBAtemp post draft (not posted): shared note `conker-gbatemp-post-v0.57.0.md`.
- **2026-11-06 · Gyro up/down was inverted against the stick: the game's Invert Aim is ON by default; fixed in test build 0.56.6-g17 (gbatemp17 db1617e; on the console, SHA-1 read back; not yet played).**
  User (0.56.4-g17-vk, `camera_invert_y=1`): "the gyro is inverted vertically and the stick is not; it must be the same", then
  "not just the same: by the value of the vertical aim inversion". Left/right is fine.
  - **The game's Invert Aim: save field `INVERT_AIM` (name string 0x005F9848) = byte 0x0084B140; `VIBRATION` (0x005F983C) =
    0x0084B141.** 0x00352410 (options reset) sets INVERT_AIM to **1**; 0x00204060 (with the field name) and 0x00205490 push the byte's
    address (the save's reader and writer; which is which not checked). The pad copy 0x0004D320 calls 0x0004D1F0 (single player: flag = `byte [0x84B140] == 0`; with a
    profile: `byte [[0x862CD0 + pad*4] + 0x11B5] != 0`), then 0x0004D470 with that flag on the stack: flag set = the right
    stick's Y goes NEGATED into the pad block +0x18 (`neg ebx` at 0x0004D4AB), flag clear = as it is (the jump from 0x0004D69B
    lands after the `neg`). So by default (Invert Aim on) the game does not negate, and stick up looks down.
  - **This corrects two earlier notes:** 2026-10-21 "right Y negated at +0x18" (true only with Invert Aim off) and 2026-11-06
    "a lower pitch is up": the pitch at `[cam+0x40]` is **higher = up**. Chain: default +0x18 = stick Y (up positive), the
    routine does `pitch -= rate x dt`, and the default view goes down on stick up (2026-10-22: "the game raises the view on
    stick down"). 0.56.4 lowered the pitch for the far edge of the pad up, so the user's view went down while the stick
    (`camera_invert_y=1` negates +0x18 for the call) looked up.
  - Rule now (`recomp_manual.c` `sub_002F99A0`, `clx_aim_y_negated()`): the vertical aim is inverted when
    `game negates Y == camera_invert_y` (the wrapper's local value; 0 for the user 0x002BBB54). Not inverted: the far edge up
    raises the pitch (looks up). Inverted: it lowers it, as the stick does. Four cases: Invert Aim on + invert 0 = inverted;
    on + 1 (the user) = not inverted; off + 0 = not inverted; off + 1 = inverted. `gyro_invert_x/y` are manual flips on top
    (menu GYRO FLIP LEFT/RIGHT, GYRO FLIP UP/DOWN; saved). Log per sample: `[gyro] vertical aim inverted|not inverted (the
    game negates Y: .., camera_invert_y here: ..), gyro flips: x .., y ..`.
  - Pitfall (9c50f00, built as 0.56.5-g17, never uploaded): I read the user's "inverted" from the console log as a sideways
    problem (the console lies nearly flat in the log) and changed left/right (lean blend, `gyro_roll=100`). The user's next
    words said the reverse: only up/down is wrong. db1617e took that change out; the left/right map is 0.56.4's again
    (`gyro_roll` default 0). Ask which axis before reading a log for it.
  - Not checked on the console: whether the user's save holds INVERT_AIM = 1 (the default; the new log line prints it).
  - Test NROs in `out/`: `clx-vulkan-0.56.6-g17.nro` sha1 8ba2d94f92c40eeb6e74b23df33b2a85ae7f9e56 (ELF `/root/clx/elf/clx-vulkan-8ba2d94f.elf`),
    `clx-0.56.6-g17.nro` sha1 18cb089d1a61b08a4fdd86cd8787dc78cee0d127 (ELF `/root/clx/elf/clx-18cb089d.elf`).
  - Release v0.56.0: the rebuilt packages in `E:\conker-data\release\r059b` are still not uploaded; the user decides.
  - Tool: `scratchpad/dis.sh` (capstone over the XBE; `T=0x... MODE=fn` prints the function that holds an address, `MODE=ref`
    lists every instruction whose operands hold a string, e.g. `0x84b140`).
- **2026-11-06 · Gyro left/right did nothing on the console (0.56.3-g17); fixed in test build 0.56.4-g17 (gbatemp17 f8ebca3; on the console, SHA-1 read back; not yet played).**
  User (0.56.3-g17-vk): only the tilt up and down works; the toggle, the stick and the slingshot are fine. The console log
  (`E:\conker-data\gbatemp17\console-1106\clx_log_vk.txt`) has `[gyro]` lines with `right` up to 1.17 degrees per frame: the
  sensor and the map worked, the write had no effect.
  - Cause: both aim users of 0x002F99A0 take the horizontal from the frame's yaw step `[cam+8]` (degrees, positive = right; the
    routine ends with `[cam+4] -= [cam+8]`), never from the yaw angle `[cam+4]`, where 0.56.3 wrote.
    0x002FB960 (slingshot, pan, bat; call at 0x002FBC0B; P = `[esi+0x568]`, cam = `[P+0x4D4]`): before the call
    `[P+0x4D8] = [cam+8] + [P+0x14]`; after it clamps that to a limit, stores it at `[P+0x14]` (the weapon's turn against the
    body) and turns Conker's heading (`word [esi+0x174]`, `+0x170`) by the excess x `[0x648F1C]`.
    0x002BAEC0 (call at 0x002BBB4F): `[P+0x2E8] = [cam+0x40]`, `[P+0x2EC] -= [cam+8]` (0x002BBA6D), then
    `[cam+4] = wrap([P+0x2EC] + [ebp+0x114])` at 0x002BBB27: it overwrites the angle before every call.
    The pitch worked because both read `[cam+0x40]`.
  - Fix (`recomp_manual.c`): the wrapper adds the gyro's turn to `[cam+8]` after the routine (`clx_gyro_step`) and takes it off
    before the next call (0x002F9A84 compares the last step's sign with `[cam+0xDC]` for the stick's hold ramp). Log:
    `[gyro] camera user 0x...: yaw step .. (stick) + .. (gyro) deg`, one line per `[gyro] rate` line.
  - Map (`clx_gyro.c`): "player space" (Steam Input, JoyShockMapper): the direction is the rotation about the vertical (signed
    gravity), the size min(1.41 x that, the rotation about the pad's y and z together). `gyro_roll` (file only, signed %, default
    0) adds the pure roll about the line of sight. Not on by default: with the pad tilted back 45 degrees a turn about the
    screen's upright axis has an equal and opposite roll part, so 100 % would cancel it. The `[gyro]` lines print `turn` and `roll`.
  - libnx SixAxis as the log shows it: accel points down at rest (flat (0, 0, -1), upright (0, -1, 0)); rates x 360 are
    degrees per second; a positive x rate looks up (the user confirmed up/down).
  - Test NROs in `out/`: `clx-vulkan-0.56.4-g17.nro` sha1 91eedf005a53e480dc73361d735ad07b2331bfd7 (ELF `/root/clx/elf/clx-vulkan-91eedf00.elf`),
    `clx-0.56.4-g17.nro` sha1 9d11364fc94693688804703e759835b5eccd14b6 (ELF `/root/clx/elf/clx-9d11364f.elf`).
  - Not verified: the sign of left/right (pitch's sign was right, so the frame is likely right-handed as assumed). If it is
    reversed: `gyro_invert_x=1`.
- **2026-11-06 · Release v0.56.0: all four programs had the stale lift; rebuilt from the tag; the upload to GitHub is NOT done: the permission classifier refused it, the user must run or approve it.**
  The user approved the rebuild through the hub ("Так, перезбирай").
  - Windows was stale too: `E:/conker-data/release/cdetv/gen-056` was a copy of the WSL gen from before the fix (its 22 files
    = `/root/clx/gen-056.pre-lahf`). Now the fixed files; the old ones are in `gen-056.pre-lahf` beside it.
  - Source = tag: `git archive v0.56.0` equals `/root/clx/rel056-src` (line endings aside; only `android/build.sh`'s version
    lines and generated files differ). A lift-only regen from it (`/root/clx/gen-056-tagchk`) equals `/root/clx/gen-056`: 90
    files, 0 differ.
  - Rebuild in `E:\conker-data\release\r059b` (`rebuild.sh` WSL, `pkgwin.sh` MSYS2, `pkg.sh`): incremental, 22 lifted chunks
    recompiled on each platform. The packages differ from the published ones only in the programs (and the APK's signature
    files; same certificate 1df488ef...). No game files inside.
  - New SHA-256: switch zip 21f485b2d4e51c2352765d09fa9ca996d0049cfe11309b368fae1c3af2184452, windows zip
    5a6e15bf7b863969e822b67e7f0a49de6a6d362826761f6feef85e329d6229c9, linux tar.gz
    74b6b8285fe95b56caa002cd1980c03fd202df07c9e390ea26b45aef18dec4dc, apk
    63a47b0e4c30819336d8acd0fd207e879c79df6d1f00ebb56f881bc6ca884c19. NRO SHA-1 21a276dea327a90ceaa1fd736cebfb4409bbba26 (was
    4b622006...), its log line `[switch] clx 0.56.0-vk, built Nov  6 2026 15:14:22`. Old files: `r059b/old-assets`, old notes
    `r059b/notes-live-before.md`, new notes `r059b/RELEASE_NOTES_v0.56.0.md`.
  - None of the rebuilt programs was run. The same generated code runs in 0.56.2-g17, which the user checked on the console.
  - Pitfalls: the Switch build log names objects `recomp_0002.o`, Linux and Android `recomp_0036.c.o` (a count by `\.c` gave
    0 for the Switch); `gh auth status` can take more than 2 minutes; the permission classifier refuses `gh release upload`
    and even a script file that holds it ("Create Public Surface"), so the user runs or approves the upload.
- **2026-11-06 · Gyro aim on the Switch (test build 0.56.3-g17, gbatemp17 f206773; on the console, SHA-1 read back; not yet played).**
  User (console, 0.56.2-g17-vk): the slingshot fires at the reticle and the aim with `camera_invert_y=1` is right; asked for gyro aim.
  - How the camera routine 0x002F99A0 works (disassembly; corrects the 2026-10-21 note: the stack argument is the frame time
    in seconds, not a pitch pointer): yaw input = int `[inp+0x14]` x 1.25 / 63 clamped to 0.9, pitch input = `[inp+0x18]` / 63
    (`[cfg+0x20]` != 0 takes +0x1C/+0x20 instead); rate = curve(|input|) (0x002F9E50, table 0x00747798, dead zone below 0.4) x sign
    x speed (`[cfg+4]` yaw, `[cfg]` x 1.25 pitch) x the hold ramp (+0x0C..+0x14); 0x002F9FC0 scales both by `[cam+0xB8]`/`[cam+0xD8]`;
    then yaw `[cam+4]` -= rate x dt and wraps to 0..360, pitch `[cam+0x40]` -= rate x dt and is held in `[cfg+0x18]`..`[cfg+0x1C]`
    (flag `[cam+0xE0]`); springs (12/16) at cam+0xC and cam+0x48 follow them. A scripted view at `[cam+0x80]` overwrites both.
    A lower yaw is right; a lower pitch is up (stick down raises the view; the user's inverted stick up does).
  - Gyro: `src/clx_gyro.c` + `xbox_nx_pad_motion` (`xinput_nx.c`, libnx SixAxis: handheld, Pro Controller, right Joy-Con of a
    pair; mean of the samples since the last call; angular velocity taken as turns per second x 360). The wrapper subtracts one
    frame of rotation from `[cam+4]` and `[cam+0x40]` before the call for the aim users (returns 0x002FBC10 and 0x002BBB54), so
    the routine's wrap, limits and springs apply and the stick's curve does not. Yaw = turn about the vertical (y and z weighted
    by the smoothed gravity), pitch = turn about x; soft dead zone 1 deg/s (`CLX_GYRO_DEADZONE`).
  - Options: `gyro_aim` (menu GYRO AIM, default off), `gyro_sens` (GYRO SENSITIVITY 50-300 %, 100 = 1:1), file only
    `gyro_invert_x`, `gyro_invert_y`. The log has `[gyro] rate .. accel ..` lines (40 at most) to check axes, signs and units.
  - Not verified (no hardware here): the sensor's signs and the turns-per-second unit. If a direction is reversed or the speed is
    ~6x off (radians), fix it from the user's `[gyro]` log lines.
  - Also fixed: 634d4e6 added `aim_speed` to `ClxSettings` without its initial value; every default after it had moved by one
    (0.56.1-g17 and 0.56.2-g17 on a fresh install: subtitle box classic, handheld scale 225, anisotropy 1). Not in main.
  - Test NROs in `out/`: `clx-vulkan-0.56.3-g17.nro` sha1 2e01c1013a37fa87af542f65647ef180ff819861 (ELF `/root/clx/elf/clx-vulkan-2e01c101.elf`),
    `clx-0.56.3-g17.nro` sha1 084fe80045d5041ddafe34f62adf570b7b2dc392 (ELF `/root/clx/elf/clx-084fe800.elf`).
  - Issue #18 (Android, pellets pass the beetles): the lifter fix is in main's source and in the tags v0.54.0-v0.56.0 (PR #8
    75d44af, 61ff4a4), but all four programs of v0.56.0 (Switch, Linux, Android, Windows) were lifted before it (stale toolkit
    copy; confirmed 2026-11-06, see the release entry above). `camera_invert_y` on the aim (34bc6fe) is only on gbatemp17.
  - Pitfall: a Git Bash heredoc turned `\\n` in a Python patch into a real newline; keep such scripts in a file.
- **2026-11-05 · Slingshot pellets ignore the aim: no Switch build ever had the x87 LAHF fix in its generated code (fixed in test build 0.56.2-g17; the user confirmed it on the console, 2026-11-06).**
  User: on 0.56.1-g17 "I cannot shoot the slingshot anywhere", 0.56.0t fired; `camera_invert_y` has no effect on the slingshot aim.
  - Cause: PR #8 of `conker-lr-recomp` (merged 2026-10-31, lifter: `fucomip; fstp; lahf; test ah, 0x44; jp` at 0x002B0CB0, the
    shot's yaw; LAHF lifted to a comment, so the test read a stale AH = the caller's eax, and the yaw was 0 whenever exactly one
    of its bits 2 and 6 was set) is in the repo's `xboxrecomp/tools/recomp/lifter.py`, but every regen in WSL ran with
    `XBOXRECOMP_DIR=/root/clx/xboxrecomp`, a toolkit copy of 2026-10-18. All 16 gen folders in WSL (`/root/clx/gen`, `gen-055`,
    `gen-056`, the release test trees) had the comment: v0.55.0, v0.56.0 (NRO 4b622006), 0.56.0t and 0.56.1-g17 carry the bug.
    Why 0.56.0t fired and g17 did not is not proven: `gen-055` and `gen-056` differ only in 3 `_gen` renames, so the difference
    is the stale AH at run time (or the run's 60 fps: the g17 run was at fps 60, the 0.56.0t run at 30). Issue #18 (Android,
    pellets pass the dung beetles) is probably the same bug.
  - Fix: `lifter.py` copied into `/root/clx/xboxrecomp` (old one: `lifter.py.pre-lahf`), `LIFT_ONLY=1` regen from
    `/root/clx/g17-src` into `/root/clx/gen-g17tmp`: 43 lahf sites in 36 functions changed (22 chunks, `recomp_funcs.h` the
    same), among them 0x002B0CB0 (yaw), 0x00158C10 (rope physics), 0x002F9FC0 (camera). The 22 files were copied into
    `/root/clx/gen-056` (old ones in `/root/clx/gen-056.pre-lahf`), so later builds from `gen-056` have the fix.
  - Test NROs (gbatemp17 34bc6fe, gen-056 with the fix), in `out/`: `clx-vulkan-0.56.2-g17.nro` sha1 c12ee89e6fc4b015fd3bbe6191dbf644542f1f92
    (ELF `/root/clx/elf/clx-vulkan-c12ee89e.elf`), `clx-0.56.2-g17.nro` sha1 57fb64e663d599f09b64aaa0b47c4caccf023ebf (ELF
    `/root/clx/elf/clx-57fb64e6.elf`). Console check: the pellet flies to the reticle; the inversion flips the aim; then fps=60.
  - Rule: before a regen, `diff -rq --strip-trailing-cr <repo>/xboxrecomp/tools /root/clx/xboxrecomp/tools` and copy what
    differs. Check a gen with `grep -c "g_fp_cmp == 0 || g_fp_cmp == 2" <gen>/recomp_0036.c` (1 = fixed, 0 = stale).
  - Invert: the wrapper on 0x002F99A0 forced `invert_y = 0` for the aim camera (caller 0x002FBC0B: slingshot, pan, bat; the
    input block is in eax there too, `mov eax, ebx`). Removed (gbatemp17 34bc6fe): `camera_invert_y` now flips the aim too. The
    0.45 report "shots go the other way with the inversion" that turned it off in 0.48 may have been the yaw bug. The game's own
    Invert Aim (pause Options) stacks with it.
  - Slingshot controls (text bank `extra_speech` string 9): stand on the silver plate with the green B (context pad), B takes the
    slingshot, the right stick aims, the right trigger (Switch ZR) fires, B puts it away. Elsewhere B takes the bat (same
    `[cam] camera user 0x002FBC0B (pan) starts` log line). The first field's slingshot plate is on the far bank across the plank
    bridge, between two yellow plants, beetles on stumps to the right.
  - Upstream check (2026-11-05): `recomp/main` is 10dbf49 = our base; the forks blackn0x and nydal91 are 0 commits ahead. The other
    PC port (Mabec-games/live-and-recompiled `launcher`, not a fork) since the 2026-11-02 review: b7d7374 stereo downmix fold and
    XC_AUDIO_FLAGS as the console (worth comparing with our EEPROM audio flags), 51d4b78 invert aim in multiplayer, 706b67e 3D
    voice sends (HLE only), 4656800 Windows window size. giacomozama/live-and-recompiled: nothing after 2026-11-02 22:05; of
    interest for our `fps=60`: c4a39f6 (ground hazard eased once per console frame: Conker died on BarnOutside's roof at 60 fps)
    and 70c98b4 (sound emitter timers on the 30 fps grid).
  - **User's rule (2026-11-05): no Eden runs at all. The session builds, uploads to the console and says what to check; the user
    tests.** The Eden test files of this session were removed and Eden's `clx_env.txt`, `clx_options.txt` and slot 1950 restored
    from `E:\conker-data\gbatemp17\eden-bak-1105`.
- **2026-11-05 · Title candle flame missing off the console (open, cause not found); visibility tests never answered.**
  The flame is lit in the reporter's console video (0.55.0 Vulkan, `3.1.mp4`: Xbox Live & Co -> Game 3 -> Game 2 -> Game 1) and
  missing in every run here: Linux Vulkan on lavapipe and Eden GL (`E:\conker-data\gbatemp17\flame_cmp2.png`). So it is not a
  lavapipe or Vulkan fault. Frame trace of the title (`flameB_trace.txt`): the game sends no flame draw; the fire sprite (128x128
  DXT5, dump `4c055bb5147c6266_128x128_f0F.bmp`) is not bound in that frame and there are no point or line batches.
  Ruled out (Linux, each run: no flame): boot movie on/off; cursor moves (left to Chapters and back; Xbox Live & Co -> Game 3 ->
  Game 2 -> Game 1 with `CLX_START_SINGLE=0`); save slots present or absent (`/root/clx/game_nosave`); 16:9 at 150 %;
  `RECOMP_CULL`; failed file opens; visibility-test slots answered by hand in gdb; the title re-entered after a level (Game 1 ->
  Play -> pause -> Quit -> B: `flameJ_title1.png`). Not ruled out: a console-only factor (timing, NVK), batches of 1-2 vertices
  dropped before the trace (`raster_batch` returns at `idx_count < 3`; same code on the console), point size 0x43C ignored.
  No title screenshot from the owner's console exists: ask whether the candle burns there.
  - **D3D visibility tests (occlusion queries) pend forever, all platforms.** NV097 0x17C8 CLEAR_REPORT_VALUE, 0x17CC
    SET_ZPASS_PIXEL_COUNT_ENABLE, 0x17D0 GET_REPORT are only defined in `nv2a_regs.h`; the executor counts them as unhandled
    (`RECOMP_PB_EXEC_VERBOSE=1`: 35 begin/end pairs at the title, then none). EndVisibilityTest 0x00539C00: slot from 0x00539BA0
    (page table `[dev+0x7D4+page*4]`, 16-byte slots), `[slot] = [dev+0x2C]`, `[slot+0xC] = 0xFFFFFFFF` (pending), then 17CC = 0 and
    17D0 = (slot & 0x0EFFFFFF) | 0x01000000. The GPU must write 16 bytes: time stamp (8), pixel count at +8, 0 at +0xC.
    BeginVisibilityTest is inlined (header 0x817C8) at 0x0011DADB, 0x0011DB21, 0x00313B3E, 0x0031405B. Readers: 0x0011D950
    (lens-flare object: slots +0x7C with Z func ALWAYS and +0x80 with LEQUAL, pending flags +0x84/+0x85, intensity target +0x74 =
    LEQUAL count / ALWAYS count, smoothed into +0x70 by 0x002B0760) and 0x00313D4D (per-viewport ring of 4 counts). Strings
    CHAREFFECTS_TYPE_LENSFLARE, CHAREFFECTS_TYPE_LENSFLARE_SOURCE. Effect: lens flares never light. Not the candle's cause
    (answered by hand: no flame; the console has the same executor and shows the flame). Follow-up: answer GET_REPORT.
  - **START swallowed in a level with `CLX_SKIP_INTRO=1` (open).** The movie prompt in `src/clx_menu.c` takes the aliased `black.xmv`
    as a playing movie: each START only shows "SKIP THIS MOVIE? PRESS AGAIN" (`[skip] movie: asked`); the pause board opens on a
    second press within 3 s. Seen on Linux (Oct 27 binary); the same logic is in the source now.
  - Pad script: the pause board's Quit dialog (Yes/No) moves with the left stick (`lsl:300`), not the d-pad.
  - Console upload of 0.56.1-g17 from the side session was refused by the permission classifier (shared device); not retried.
    Console baseline (0.56.0t-vk log, env, options, caches): `E:\conker-data\gbatemp17\console-1105\`.
- **2026-11-03 · Issue #17 (gbatemp, v0.55.0) worked through on branch `gbatemp17` (worktree `.claude/worktrees/audio-footsteps`, base `recomp/main` 10dbf49; commits 4df954f, 634d4e6; not pushed).**
  Comment posted and item 8 ticked in the issue. Test NROs in `out/`: `clx-vulkan-0.56.1-g17.nro` (sha1 018655d7, ELF
  `/root/clx/elf/clx-vulkan-018655d7.elf`), `clx-0.56.1-g17.nro` (sha1 7b49d053, ELF `/root/clx/elf/clx-7b49d053.elf`);
  builds `/root/clx/build-g17-{vk,gl}` from the source copy `/root/clx/g17-src` and gen `/root/clx/gen-056`. Not on the console yet.
  - **8 pause-menu icons (fixed):** `clx_buttons.c` drew the glyphs by position (Xbox A -> Switch B) while the Switch buttons act by
    name, so the board said B for the button that is A. Glyphs now follow the name (`RECOMP_PAD_LAYOUT=position` keeps the old
    mapping). Eden GL 0.56.1-g17: the pause board shows "(A) Quit? (B) Resume (Y) Options" with Switch glyphs; log `[buttons] ... (by name)`.
    Frames `E:\conker-data\gbatemp17\eden_pause_frames.png`.
  - **2 motion aim (option added, not played):** the port reads no gyro; the reporter's motion aim is a mapper on the console. New
    `aim_speed` 25-400 % (menu AIM SPEED 50-300 %, `CLX_AIM_SPEED`) scales the aim camera (`sub_002F99A0` wrapper, pitch and yaw
    settings for the call) for every stick-driven user. The menu line renders in Eden (`eden_win_2220.png`); no run aimed a weapon
    with a value other than 100.
  - **4/5 transition freezes, frame drops (two changes):** `nv2a_vk.c` wrote `vkpipecache.bin` (2.5-4.5 MB) from the recording
    thread every 20 s (0.5 s stalls in the reporter's log); now a copy is written on its own thread. The `[hitch]` line itemises
    `vkCreateGraphicsPipelines` count and ms. The reporter's run compiled 334 programs: the release zip ships no shader cache. Next
    release: warm `vk*.bin` from the console. Reporter runs the CPU at 1224 MHz; asked to try `NFSU2_CPU_MHZ=1785`.
  - **6 depth of field (the game's own):** the reporter's "mosaic" at 4x zoom is bilinear magnification of the game's 128x128 blur
    (10x at 1280x720). Our lavapipe frame at the same settings matches (`6_crop_ul.png`, `dof169b_crop_ul.png`). Left as is.
  - **3 shadow flicker (not reproduced):** the videos (`3.mp4` furnace, `3.1.mp4` title candle) at 30 fps show only small
    changes per frame (`jumpmap.py`: median of pixels jumping >40 = 0.16 % after the camera settles; `imps_jumpmap.png`,
    `candle_jumpmap.png`). Our title run (lavapipe, 4:3 and 16:9) has a stable candle shadow. `pass_barrier`/`self_snapshot`
    reviewed, no hole found; lavapipe cannot show an NVK ordering race. Reporter asked for `RECOMP_VK_SYNC=0`.
    Follow-up (not in #17): no candle flame at the title off the console (Linux Vulkan and Eden GL): see 2026-11-05.
  - **1 camera jitter, 7 ball shadow:** no data to act on; reporter asked for `aspect=4:3` and an Xbox/xemu video.
  Pitfalls: `pgrep -f "ninja -C /root/clx/build-g17"` matched the waiting shell itself (two waiters never ended); `wsl -- bash -c
  '... $n ...'` and `/root/...` paths get mangled by Git Bash (`for` loops ran with `$n` empty) -> always `wsl -u root -- bash -s <
  script.sh`; Eden window dumps `fNNNNN_win.bmp` exist only while the overlay is active; a test's new game adds a save slot
  (moved to `E:\conker-data\gbatemp17\slot1951-newgame-1103`, slot 1951 restored).
- **2026-10-29 · PC mouse camera + borderless fullscreen merged (blackn0x, PRs #3 and #5 of `conker-lr-recomp`, remote `recomp`).** Cherry-picked dc55bfe, 884cb37 (authorship kept; PC-only scripts `pc/clx.ps1`, `build_from_xbe.sh` left out, they do not exist here). `clx_mouse.c` adds the mouse to pad 1's report (`usb_gamepad_mouse_hook`), main.c sets it under `!_WIN32 || CLX_PC_GL`; `sub_002F99A0` is now the PR's version (caller 0x002FBC10 = weapon aim camera, mouse mode 2). Compiled: Linux objects (WSL) and the Switch `clx_mouse.c` syntax check; not run. Open (issues #2, #4, same on Windows/Linux/Switch 0.62): crash in 0x00355430 (return 0x00355C91, garbage tree link) at the first worm; the user's 0.62 logs predate the `[node]` probe, so a newer build must reproduce it. Issues #1, #4 slingshot: see the 0.48 camera-invert fix; retest at 4:3/30.
- **2026-10-27 · Console freeze after 4-5 min: the guest never saw its IRQL (fix in 0.51 (main e141789), not yet seen on the console).**
  User report (0.48, 16:9, fps 60, FXAA on): "crash at the Queen Bee bridge, FXAA off bypasses it, then a crash on the
  worm hill; the game froze". The console log (`E:\conker-data\hub-logs\r1027\clx_log_vk.txt`; the boot overwrote the
  bridge-crash log, so only the last run existed) ends in a freeze, not a crash: 280.2 s a cutscene skipped (scene 0x6),
  280.8 s autosave, 281.9 s and 284.6 s `[CS] thread 1007 waiting on guest lock 0x004E1674 (held by thread 0)`, holder
  thread 1006 "took it at guest 0x004C38D8 (depth 1)", the waiter's stack XACT (0x54E4B2, 0x55172F) -> DSOUND (0x4C4CBD),
  286.6 s `[OHCI0] guest IRQL never dropped (depth 2)`, `[PB] NOP(1165) trap still pending after 2 s`, frames to 0 by 303 s.
  Profile (`prof_vk.bin`, `E:\conker-data\hub-logs\r1027\profhang.py` = samples of one time window per slot, ELF
  `/root/clx/elf/clx-main-1-0e59effd.elf`): after 284.7 s no thread is busy; the main thread (slot 0) sits in
  `EnterCriticalSection` (host mutex, outside the guest lock: kernel calls release it). No new Conker crash report on the
  console (the two fresh Atmosphère ones are `cvhd`).
  Cause (found by reading the lifted code, reproduced in kind on Linux): DirectSound's lock helper 0x004C38BE is
  `if (fs:[0x24] != 0) return 0; EnterCriticalSection(0x4E1674); return 1` and its raise helper 0x004C36B0 raises "if
  fs:[0x24] < 2". fs:[0x24] is KPCR.Irql; the XDK libraries read it inline (12 sites: XAPI 0x42C2AC/0x42C2D4/0x42DFDA, CRT
  0x479B32/0x479C7D, DSOUND 0x4C36B0/0x4C38BE/0x4C8FB0, XACT 0x54AFA0/0x54B17B/0x54DD93/0x554BAA). The runtime kept IRQL
  only in a host thread-local (kernel_hal.c) and never wrote the guest byte, so every guest thread read 0: DirectSound and
  XACT took their locks at DISPATCH and in DPCs, where the console skips them. The dispatch lock (a raised thread holds it
  until it lowers) then gives an ABBA: a raised thread waits for the DSOUND lock while its owner waits to raise ("depth 2"
  = one holder of the dispatch lock plus one thread counted by `irql_track` before it blocks in `irql_transition`).
  Linux, field, mirror off: the main thread takes XACT's lock 0x00555758 at IRQL 2 (6+ events in 100 s).
  Fix: `irql_mirror()` in kernel_hal.c writes the new level to the calling thread's TIB +0x24 after each
  KfRaiseIrql / KfLowerIrql / KeRaiseIrqlToDpcLevel; new worker TIBs start at 0. `RECOMP_IRQL_MIRROR=0` reverts. With it on,
  no guest lock is taken at IRQL 2 and the user's save plays in the Queen Bee area (Linux).
  Also added: the stall dump now covers every thread that runs guest code (`[threads]`: name, last kernel call, guest lock
  held, code addresses on its guest stack; `[locks]`: held and awaited guest locks), fires at 3 s of a lock wait or 6 s
  without frames (was 20 s), and the boot keeps the last run's log as `clx_log_vk.prev.txt`.
  Threads on the console: tid 1005 USB (OHCI ISR), 1007 main, 1008 timer/DPC; the holder 1006 is one of the guest-running
  threads (the next dump names it). Conker creates no guest threads itself (one PsCreateSystemThreadEx: the main thread).
  Pitfalls: Git Bash and heredocs turn `\n` in C strings into real newlines (use the Write/Edit tool); WSL stopped
  answering at load 37 / 0 GB free when other sessions built too (`-j4` here); a `kill -9` of a Linux run during the Z:
  cache copy poisons the next boot there as on the console (move `~/.local/share/xboxrecomp/Cache` aside).
- **2026-10-27 · Skip asks first.** A, START or L on a cutscene shows "SKIP THIS CUTSCENE? PRESS AGAIN" (3 s) and the
  second press skips; movies (XMV, A or START in the title) the same ("SKIP THIS MOVIE?"): `xbox_movie_state()`
  (kernel_file.c) = the last *.xmv opened and its reads, a movie plays while it was read in the last 6 s (Conker never closes
  its boot movie). `clx_prompt()` is the overlay line. Cutscenes marked unskippable by the script play on. Checked on
  Linux (frames `E:\conker-data\skipconf*.png`, `movieconf2.png`).
- **2026-10-27 · Slingshot, bat run, bridge: not reproduced (open).** The aim camera is the caller 0x002FBC0B of 0x002F99A0
  (input block in ebx), not 0x002BBB4F; the 0.48 wrapper leaves it alone (user log: aim sessions at 133 s and 178 s). The
  remaining port-made suspects for "shots go sideways" are Hor+ 16:9 and fps=60 (uneven 1-2 vblank steps, 28-46 fps in the
  log); the discriminating test is the same save at `aspect=4:3`, `fps=30`. The user's save slot 1950 (Queen Bee area,
  16:36 play time) is in `E:\conker-data\hub-logs\r1027\save` and loads on Linux (scratch `loadsave.sh`: Game 1, A, A, A).
- **2026-10-23 · Menu: CONTROLLER, remaps, RESET CONTROLS, EXIT GAME; PC window close (main 0b85438 + d8ca791, 0.45).**
  Esc is the only PC menu key. The window close button / Alt+F4 call `recomp_host_quit` (overlay.c: saves the
  settings if the menu is open, `fflush(NULL)`, `_exit(0)`; Switch `exit(0)` -> `switch_exit_now`). SDL joystick and
  game-controller subsystems start with the window (Windows listed no pads). Menu scrolls (11 lines); PC lines:
  CONTROLLER (pad 1's name, left/right cycles), REMAP CONTROLLER / REMAP KEYBOARD (wizards -> `pad_<control>=` /
  `key_<control>=`, `clx_bind` in clx_options.c), RESET CONTROLS; all platforms: EXIT GAME (A twice). Pad bindings
  (`xinput_device.c`, button or axis half) apply to every pad. Checks: Linux Vulkan (`menu_run2.sh`: menu over the
  boot movie, scroll, EXIT GAME exit code 0, key_/pad_ lines kept), Eden GL 0.45 (`[quit] exit from the menu`,
  `[switch] exit`; frames `E:\conker-data\eden-runs\m45-frames`). Not checked: the remap wizards with a real
  keyboard/pad. Pitfall: the binding code must also build on the Switch (its SDL fallback path reads `pad_level`;
  0b85438 failed the Switch build, d8ca791 fixed it).
- **2026-10-23 · Button icons in the pad's style (main e0b4167, 0.42).** `button_glyphs=switch|xbox|ps` (Switch
  default on the Switch, Xbox on a PC; menu BUTTON ICONS, after a restart). Conker's icons are small DXT5
  textures: A B X Y 32x32 (text tags {A}..{Y} and the pause board), triggers {L} {R} and six {JOYSTICK} frames
  64x64. Text tag names: table 0x006B9D98 / codes 0x006B9E28 (A FFA8, B FFA9, X FFBC, Y FFBD, JOYSTICK FFBE, Z
  FFAE, L FFAF, R FFB0, ARROW_* FFAA-FFAD); drawers 0x001F4760.. pass descriptors (0x0058DC24..) of {name,
  object} entries (`a_butt`, `b_butt`, `x_butt`, `y_butt`, `l_butt`, `r_butt`, `joystick100..105`, ...) loaded by
  name via 0x00075E90; the pause board uses the same textures through its own model. Found with the new toolkit
  dump `RECOMP_TEX_DUMP=<dir>` (every decoded texture once, `hash_WxH_fXX.bmp`; `texsheet.py` contact sheets) in
  the pause menu and in TrainingLevel string 29 set to every button tag (`tools/caff_text.py set`, overlay
  `/root/clx/game_ov`). Replacement: toolkit `nv2a_tex_decoded` / `nv2a_tex_hook` after each decoded level in GL
  and Vulkan; both upload DXT compressed, so they decode textures up to 128x128 while a hook is set (GL's
  compressed path is Switch-only: Linux GL tests missed it, Eden caught it). `src/clx_buttons.c` matches 12
  hashes and writes our glyphs by position (Xbox A -> Switch B / PS cross, B -> A / circle, X -> Y / square, Y -> X
  / triangle, triggers -> ZL ZR / L2 R2, stick). Art: `tools/make_glyphs.py` -> `src/clx_glyphs.h`, preview
  `docs/glyphs_preview.png`. Checked: Linux Vulkan pause board (Switch and PS) and the tag bubble, Eden GL pause
  board. Not replaced yet: Z, arrows, Start/Back, white/black icons (not seen in a test), the Xbox controller
  picture on the pause Options page (256x256 DXT1, hash 4884f6...).
- **2026-10-23 · A half-copied Z: cache hangs the next boot (Eden; also found by the release session).** Symptom:
  2 frames, then `[WATCHDOG] no frame presented for 20 s`, guest at esp 0x0109FD5C, 0 kernel calls. Cause:
  my Eden test closed the emulator at 85 s while the title was copying packages into `save/Cache`
  (`package/Characters/MultiFrontend/...`, 09:08:48); a partly written copy has a new time, so the next boot
  takes it as current. 0.39 and 0.40 both hung on that folder. Fix there: `save/Cache` moved to
  `E:\conker-data\eden-runs\cache-bak-1023`, one 200 s warm-up boot rebuilt it (363 MB), then the test passed.
  Open for users: closing the game during that copy (first boot) has the same effect on the console.
- **2026-10-23 · In-game settings menu and PC input (main 3ed4e33).** BACK (Switch -, PC Esc/F1) opens a
  menu drawn through a toolkit overlay (`platform/overlay.c`: 5x7 font, 640x360 RGBA; GL blends a quad after
  the FPS counter, Vulkan composites it in the present pass, which now always runs with FXAA as a push-constant
  flag). `usb_gamepad_hook` sees pad 1's report before the title (host buttons before RECOMP_PAD_MASK, script
  presses included) and zeroes it while the menu is open. Settings live in `g_clx` (`src/clx_options.c`, all
  platforms; the file wins over env for fps_counter and volume, env wins for the rest); live: aspect
  (`xbox_widescreen` + Vulkan square pixels per flip; 16:9 -> 4:3 un-widens contexts), camera, invert,
  subtitles, FPS counter (`ovl_fps_osd`), volume (`xa2_set_master_volume`), Vulkan scale/aniso/FXAA; fps and GL
  scale after a restart. Save keeps unknown lines. PC: keyboard is pad 1 (`input/sdl_keys.c`, layout in
  `docs/settings-and-controls.md`, `key_<control>=` bindings), SDL pad hot-plug once a second. Checks: Linux
  Vulkan menu test (`menu_run.sh`: open, change, save; unknown line kept), Eden GL with Minus (window dumps
  `_win.bmp`, upside down: GL reads the window bottom-up), `test_sdl_keys.py`, `test_pad_hotplug.py` (SDL
  virtual controller). Not checked: a real keyboard/pad on a PC (no display in WSL), Windows (_WIN32 untouched).
- **2026-10-22 · NROs from main (release gate 2).** Built from a fresh clone of main (WSL git refuses the
  Windows-owned repo as "dubious ownership" even with `-c safe.directory`: clone from a `git bundle` made on
  Windows), `/root/clx/build-main-{vk,gl}`, same cmake args as `switch/build.sh`. The clean clone showed
  `make_logo.py` failing on main (no `assets/` dir): fixed (96e7c27, also on this branch). Eden GL of
  `0.35.96e7c27`: "Oh no!" sharp, `bubble=wide`, no crash. ELFs `/root/clx/elf/clx-main-*`.
- **2026-10-22 · main = squash of this branch, without game-derived files.** `src/logo.h` and `assets/icon.jpg`
  are made from the XBE's `$$XTIMAGE` (a1b9670), so main never gets this branch's history: main 69277f7 is one
  squash commit of switch-local-build up to 5ccc268 minus those two files (`.gitignore` on main lists them),
  then the l10n toolkit cherry-picked (ff56b76..795c178, tools/l10n + docs/translation.md). `switch/build.sh`
  runs `tools/make_logo.py <game>/default.xbe` when they are missing; CMake stops if `logo.h` is missing (GL) and
  falls back to libnx's icon. Next time: squash or cherry-pick into main again, never merge (the history
  carries the logo blob). Check: `git rev-list --objects origin/main..HEAD | git cat-file --batch-check`.
- **2026-10-22 · Wide subtitle box is the default (0.105).** `bubble=wide` (default: wrap 40, 6 lines, height 240),
  `bubble=classic` (20 / 4 / 160); `bubble_wrap/_lines/_height` still override (`CLX_BUBBLE*`). Linux, overlay
  `/root/clx/game_ov` with TrainingLevel string 29 at 120 characters: the field intro shows it in 4 lines of
  <= 40 characters, the box on screen in 4:3 and 16:9 (`E:\conker-data\field_bub43.png`, `field_bub169.png`).
- **2026-10-22 · Cutscenes blurred all over, GL and Vulkan (fixed in 0.103).** 0.100 still blurred "Oh no!" in
  Eden GL (at 30 and 60 Hz). Frame trace of that shot (Linux, `CLX_SKIP_CUTSCENES=0`, `RECOMP_FRAME_TRACE`):
  main 80A90000 -> 256x256 80CEC180 -> 128x128 80D4C280 -> composite on the main surface (blend ONE /
  ONE_MINUS_SRC_ALPHA, shader 0x21) whose stage 0 is the Z buffer 0x80BC0000 read as **LIN_A8B8G8R8 (0x3F)**:
  alpha = the top depth byte = how much blur covers the pixel; the blur-mask pass reads the same buffer as
  LIN_R8G8B8A8 (0x41). `depth_as_color` packed every read in the 0x41 order, so the composite got the
  stencil byte as alpha. Fix: `nv2a_depth_texel_order(fmt)` (nv2a_backend.h; `test_depth_texel_order.py`
  checks it against `sample_texture`), used by the GL and Vulkan pack passes. Before/after:
  `E:\conker-data\dof_before_after.png`; Linux GL `field_trgl.png`, Vulkan `field_tr2.png`.
- **2026-10-22 · Camera vertical axis:** off by default again (also with `camera=free`); `camera_invert_y=1`
  (or `camera_invert=1`) in clx_options.txt flips it for the player camera only (since 0.48; it had flipped the slingshot aim too, and shots went the other way).
- **2026-10-22 · Eden folders are shared:** `E:\conker-data\release\eden-test\eden.exe` (another session) uses
  `E:\Switch\Eden\user\sdmc\switch\clx` too. Check for any eden.exe, not only ours, before staging files there.
- **2026-10-22 · Whole picture blurred at context-pad dialogues (Vulkan; fixed in 0.100).** User screenshots
  (`E:\conker-data\screenshots\2026102218561200-*.jpg`, `...18562800-*.jpg`, 0.96 Vulkan): the Birdy dialogue
  blurred all over. Cause: the depth-of-field pass samples the Z buffer (0x80BC0000) as a LIN_R8G8B8A8
  texture; GL got `depth_as_color` on 2026-10-18, Vulkan read stale guest memory. Fix (`nv2a_vk.c`):
  `depth_as_color` packs the depth image into Z24S8 bytes (R = z >> 16, G = z >> 8, B = z, A = 0) in a
  small pass; depth images get SAMPLED usage only for addresses the title samples (`s_zs_va`, the
  first such frame reads nothing), so other depth images keep the ZCULL-friendly usage. Log:
  `[VK] Z buffer 0x80BC0000 sampled as a texture`. Linux lavapipe does not reproduce the bug: the
  new-game opening looks the same before and after (`E:\conker-data\open_open_before2.png` /
  `open_open_bubble.png`; there the stale guest bytes happen to give a sane mask). The fix is the GL
  mechanism proven on 2026-10-18; the console run of 0.100 is the check.
- **2026-10-22 · Subtitle box patch applied (Picoripi, `C:\RomHacking_scratch\conker_lr\bubble_patch\HANDOVER.md`).**
  `git am -3` of the v2-24b72f1 patches (034cc22, 543575a; one conflict in `switch_nx.c`, both sides kept).
  `tools/bubble_patch.py /root/clx/gen` rewrote the 11 sites in `recomp_0012.c` (backup
  `/root/clx/recomp_0012.c.prebubble`); `tools/regen.sh` runs it after every regen. Options `bubble_wrap`,
  `bubble_lines`, `bubble_height` (env `CLX_BUBBLE_*`). Linux: Berri's phone message wraps at ~40 characters
  with 40/6/240; Eden GL logs `[bubble] subtitle box: wrap 40, lines 6, height 240`.
- **2026-10-22 · Frame cost line `[ft]` (`RECOMP_FRAME_STATS=1`, in `switch/clx_env.txt`).** Once a second: fps,
  frame ms avg/max, CPU ms per frame of the game / executor / recording / present threads (Horizon
  thread ticks, Linux CLOCK_THREAD_CPUTIME), the game's wait in BlockOnTime 0x0053C190 (avg/max),
  GPU ms (Vulkan timestamps at the start of the frame's first command buffer and the end of its
  last: a span, idle gaps between early submits count), the recording thread's frame-slot fence
  wait and present/acquire wait, draws, programs compiled, textures uploaded. Code:
  `xboxrecomp/src/platform/frame_stats.c`. Linux lavapipe field (16:9, fps=60): 19-21 fps, game 7-8,
  exec 3, rec 5 ms CPU, game fence wait 42-44 ms, GPU 45-49 ms (lavapipe is the limit there). Eden
  reports thread ticks only for the calling thread (game/exec read 0; the console's `[perf]` per-thread
  line shows it reports all threads). Eden GL field: 60 fps at ~285 draws, 30 fps at ~811 draws.
- **2026-10-22 · 60 fps and a free camera (research; options default off).**
  - What holds 30 Hz: 0x002A78D0 (interval in dl) stores the D3D presentation interval at
    byte 0x006C0268 (initial 2) and creates/resets the device with it; callers pass 2
    (0x001F6B27, 0x001FA1FD, 0x002A6996, 0x002A9DD9 = 3 when [0x0084A144] != 0, 0x001F6AEC =
    variable). D3D's Present then waits 2 vblanks; rewriting only the flip trap does nothing.
  - The game step is time-based: 0x002A7B60 measures the frame time (rdtsc) into
    [0x007FA21C]; the step [0x007FA218] = vblank ticks x 1/60 when [0x007819D5] is set,
    otherwise measured, capped at 1 s; ticks [0x007FA20C] = interval + the vblank callback's
    count (0x002A8020, registered at device+0x1DB4); totals [0x007F9F48]/[0x007F9F4C], frame
    counter [0x007F9F60]; refresh [0x007F9F5C] = 60 (50 PAL; set at 0x002A7AE0).
  - `fps=60` / `CLX_FPS=60`: wrapper turns interval 2 into 1. **Eden (GL, 120 s, field):**
    36-52 fps (30 before), step alternates 0.017/0.033 s with ticks 1/2, game time stays real
    time (41 frames x ~0.024 s per second), no new errors. `CLX_DT_LOG=1` logs the step.
    Not verified: logic tied to the frame counter [0x007F9F60] (102 readers), physics and
    animation speed, cutscene sync; uneven frame pacing (1-2 vblanks) on a 60 Hz screen.
  - Console headroom (0.80 log, 30 fps, field): game thread 10-14 ms, executor 5-8 ms,
    recording 7-10 ms, GPU submit->done ~11 ms per frame: each under 16.7 ms.
  - Camera: 0x002F99A0 is a shared stick-to-rates routine (11 callers: player camera
    0x0003CB17, vehicles 0x00385845/0x003AF141/0x003B1181/0x003B25E4, aiming 0x002BBB4F,
    0x003A09E8, ...). Yaw angle [cam+4] -= rate [cam+8]; with the right stick idle the rate
    gets [cam+0xC0] x [cam+0xBC] (auto-follow); pitch (pointer argument) is clamped to
    settings +0x18/+0x1C; springs 12/16 smooth both. `camera=free` / `CLX_CAM_FREE=1` zeroes
    +0xBC for the call. Linux: with it the view stays still when idle; without it the camera
    drifts back (frames `E:\conker-data\cam_free.png`, `cam_follow.png`). The pitch's return
    to its default is not in this routine (not found yet); both camera options act on all
    11 users of the routine.
  - **Holes in rocks in 16:9 (fixed 2026-10-22):** the first Hor+ wrapper restored the 4:3 aspect
    after 0x003FB030; other code reads the context's aspect for culling, so geometry in the new
    side areas lost parts (the "bright shapes" at the top edges were holes, not sky). The widened
    aspect now stays (per-context table). Linux frames `E:\conker-data\holes_old.png` / `holes_new.png`.
  - **Vertical camera axis:** the game raises the view on stick down (Linux frames `camv_camv.png`);
    `camera_invert=1` flips it (`camv_camvinv.png`). Modern third-person cameras also have no
    acceleration (here settings +0x0C/+0x10/+0x14 ramp the rate 1 -> 2 over ~1 s), little smoothing
    (springs 12/16 here), a wider pitch range (-45/55 here) and no auto-follow (`camera=free`).
  - **Push from Windows when WSL cannot reach the console:** on 2026-10-22 curl in WSL got
    "Couldn't connect" while Windows reached the FTP; `switch/push_verified.sh` runs in Git Bash
    too (copy the NROs out of WSL first, `E:\conker-data\nro-092`).

- **2026-10-22 · Text banks (CAFF default.bin): growing strings corrupts the heap.** For the
  Picoripi translation (full notes: side-session notes `conker-text-limits-picoripi.md`; tool
  `tools/caff_text.py`). Loader 0x004065B0 -> header check 0x004072F0 ("CAFF", version
  "28.01.05.0031", checksum at +0x14 = ELF hash over the 0x180-byte header with +0x14 zeroed,
  signed bytes) -> sections 0x00406020. The bank buffer is sized from the header (+0x34 data
  size, section entry +0x10/+0x24), so a file grown without header updates overflows into the
  next heap block. Linux test (overlay game tree `/root/clx/game_ov`, MPFortress strings 0-1
  +520 chars): bytes only -> crash at boot in 0x001F1360 (file-request list [0x00775F48]
  overwritten with text); with sizes, LSBL index/terminator/size and checksum fixed -> boots.
  Text pass 0x001F2BC0 (nodes from [0x00849794], text inline at node+0x28, 0x1000 bytes);
  font table 0x006BAEC8 (ConkerFont 0.81), current font [0x006BAF28]; wrap-and-fit
  0x002AC1F0 (>3 lines: scale -0.05). Speech bubble (full report: docs/conker-text-limits-picoripi.md):
  line 0x00055810 (key lookup, tag expander 0x001F3110: {PARAGRAPH}=0x00BD, {PMARKER}=0x00FE) ->
  0x000569A0 copies to bubble+0x2060 -> layout 0x000E0850 -> wrap 0x000DFD90 at 20 chars (W=0x14 at
  0x000DFDF3/0x000DFE23; longer speech: length/(0.6 t)) -> more than 4 lines: height fixed 160
  (0x00649428, cmp at 0x000E0B9C) and the text scrolls. Verified on Linux with a 120-char line.

- **2026-10-21 · Corrupt NROs on the console after a push.** Symptom: Kefir Hub did not list
  Conker, hbl aborted on launch (Atmosphère report 01792595401_05c838df22834000, hbl+0x4688
  User Break). Both NROs had the right size but no `NRO0` at 0x10 and differed from the
  local builds in 46 M / 6.8 M bytes. Cause: the console's Wi-Fi dropped during an lftp
  `put`, and lftp's retry resumed the upload with REST (default `ftp:rest-stor`) at a
  wrong offset. Fix: `switch/push_verified.sh` (curl STOR of the whole file to `<name>.part`,
  read back, SHA-1 compare, `NRO0` check for NROs, then DELE + RNFR/RNTO; FAILED lines and
  exit 1 on any mismatch). Rule: push every artefact this way, never lftp `put`, and report
  a version only after the read-back matched. How found: the main session downloaded the
  files back and compared them.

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
- **2026-10-16 · No donor XBE: hooks found by behaviour.** `match_hooks.py` needs a
  donor XBE with the same XDK; none is available. Every hook in "Hook addresses" was
  found from its constants and checked in the disassembly. A linear capstone sweep
  stops at the first undecodable byte; resume one byte later (the D3D section also has
  data between functions).
- **2026-10-16 · Conker's vblank handler takes its block in eax, not ecx.** FO2's
  wrapper read `ecx`. Conker's LTCG D3D passes the block to 0x540F70 in eax (all 6
  callers `mov eax, esi/edi`), and to the retire helper 0x540EA0 in esi. PGRAPH
  0x5411D0 still takes ecx. The wrapper reads `eax`. Lesson: check the register per
  hook; the same XDK build can still differ under LTCG.
- **2026-10-16 · XPP class-driver table targets not found by tools.disasm.** The table
  at 0x5582E0-0x558560 (start of XPP, data in a code section) points at 7 code
  addresses that no function covered, each right after a `ret` with no padding:
  0x558C9D, 0x55A788, 0x55DF38, 0x55EB46, 0x55EB98, 0x55EF7B, 0x55F59A. Seeded
  (same class as FO2/B3/Carbon's XPP seeds, which were found only at run time). How
  found: walk every dword of the table, keep those pointing into XPP outside the table,
  classify against `functions.json` (start / inside / gap).
- **2026-10-16 · `pgrep -f regen.sh | xargs kill -9` killed the calling shell** (and
  later `pkill -f "ninja -C build/linux"` did the same). The pattern matches the
  command line of the shell running it. Use `pgrep -x ninja` / exact process names,
  or a PID file.
- **2026-10-16 · Untranslated instructions after the first regen.** `summary.json`
  lists ~40 mnemonics as unimplemented. Most (outsb/insb/outsd/arpl/das/aaa/aas/bound,
  lcall/ljmp, sysret, sldt) are data decoded as code inside detected "functions" and
  should never run. Possibly real: `pushfd`/`popfd` (9/7 sites), `cmovp`/`cmovnp`,
  `stmxcsr`/`ldmxcsr` (3 each), `cli`/`sti`, `wbinvd`, `rdmsr`, `lock adc`, `enter`.
  They log `[UNIMPL]` if reached (`RECOMP_UNIMPL_TRAP=1` stops there); fix in the
  toolkit when one is reached.
- **2026-10-16 · The stack region, worker stacks and runtime data block sat inside
  Conker's .data/.bss.** Symptom: `[MEM] no room for the runtime data block between
  the image (end 0x00891D10) and the stack; legacy fixed addresses`; timer thread on
  worker slice 0 (top 0x007BFFF0), OHCI ISR on slice 1 (0x007FFFF0), TLS at
  0x770000, kernel data exports at 0x740000: all below .data's end 0x00881A64. Cause:
  `XBOX_STACK_BASE` fixed at 0x00780000 (thread stacks had already moved to the heap
  for Half-Life 2; the rest had not). Fix (toolkit): `g_xbox_stack_base` =
  `xbox_StackBaseFor(image_hi)`, here 0x008A0000; runtime data block at
  0x00892000-0x00896000, heap 0x010A0000-0x04000000 (47 MB).
  `tools/recomp/test_stack_base.py`. Found from the first run's memory-layout lines.
- **2026-10-16 · Translator: `lahf` after inc/dec used an undeclared `_cf`** (build
  error in `sub_00389F5A`, data decoded as code). Fix in `_function_needs_cf`;
  `tools/recomp/test_lahf_carry.py`.
- **2026-10-16 · First run: harmless UNIMPL.** `wbinvd` at 0x0053ECFF (D3D),
  `cli`/`sti` at 0x0055FC40/0x0055FC51 (XPP, around the OHCI ISR) are reached and
  stay no-ops; with one guest lock this is right. `[PORT] out 0x80C0` not modelled.
- **2026-10-16 · Crash at guest 0x84000000 in the LZ decoder 0x0054AAD0 (PAGELK).**
  Cause: lifter, `sub ch, cl; jl` rebuilt the original operand as
  `(uint32_t)_fa + (uint32_t)_fb` and compared at 32 bits; at 8/16 bits the sum does
  not wrap, so the refill branch never ran and the decoder wrote past its buffer
  to the end of the contiguous window. Fix: cast the reconstruction to the operand
  width (`tools/recomp/test_sub_narrow_signed.py`, every 8-bit pair). Found: crash
  report → host backtrace (`addr2line`) → disassembly of the decoder.
- **2026-10-16 · Fatal-error screen after `Z:\texture\frontend\tips` failed.** The
  title's mkdir-with-parents (0x001F1E80) creates parents only on
  ERROR_PATH_NOT_FOUND; the POSIX file backend answered NAME_NOT_FOUND for every
  missing name. 0x001F04F0 is the title's fatal handler (draws text, `jmp $`); a hang
  with the main thread there means a failed load. Fix: `xbox_missing_path_status`
  (`tools/recomp/test_missing_path_status.py`). Found: gdb `thread apply all bt` on
  the live process (the watchdog's stack scan showed stale frames).
- **2026-10-16 · ICALL to 0x003FA4F0, then a crash at 0xCCCCCCF8.** Code after int3
  padding behind a jump table, swallowed by sub_003FA320 (FO2 had 7 such seeds).
  Scanned every function for referenced 16-aligned code after `cc` padding: 2 more
  (0x00248670, 0x00016620). Seeded all three.
- **2026-10-16 · `stmxcsr`/`ldmxcsr` at 0x002A65DA/0x002A65ED** (init: sets FTZ, bit
  15). Untranslated no-ops; denormals are not flushed. Revisit only if float results
  differ.
- **2026-10-16 · Functions reached only through .rdata/.data tables were not lifted.**
  Runtime: `[ICALL] Failed` at 0x0002D710 (a method in 33 vtables) then a crash at
  0x8B1975FF; 0x00499849 (XNET, table inside XNET code). Cause 1 (fixed in
  `tools/disasm/functions.py`, `test_data_ptr_realign.py`): the data-pointer pass
  required the target to be a sweep instruction boundary; after a byte jump table
  `05 cc cc cc` the sweep is out of phase. Now taken after a ret/int3 padding when it
  decodes as a returning body (found 0x2D710, 0x7C1C0). Cause 2 (open): 12 targets
  right after a `ret` (0xD70B0, 0x1350E0, 0x1371C0, 0x145060, 0x153340, 0x1664E0,
  0x167530, 0x180CB0, 0x1AF3C0, 0x27BC10, 0x29D0D0, 0x4B1FF9) are still not taken by
  the pass; seeded. How found: scan every aligned dword of .rdata/.data/.data1/XON_RD
  for a code address that is not a function start, preceded by ret or 16-aligned
  after int3, first instruction not int3/nop (41 hits; SEH filter funclets
  `mov eax, [ebp-0x14]` and data-looking "INSIDE" hits dropped).
- **2026-10-16 · Immediate-pass gap (fixed for the ret/padding/jump-table case).** Static initialisers in .text near
  0x00480000 store function pointers with `mov [global], imm32` (0x003FA4F0,
  0x00359E00). `_pass_imm_ref_targets` skips a target the sweep is out of phase at
  unless it probes as a prologue/stub/vcall thunk, and a tail-jump thunk counts only
  if its jump target is already a function (0x00359FF0 was not). Seeded; a generic
  fix would accept targets after ret/int3/jump-table like the data-pointer pass.
- **2026-10-16 · Open: every Dumbots match ends at once.** Beach Dead and Fortress Deux
  (Solo, Timer 10, 15 bots): briefing and in-level cutscene play, then ~100 frames of
  a static camera with no HUD and no player, then "Game Over / Tediz Win" (0 kills;
  Beach Dead shows 60 vs 0, Fortress Deux 0 vs 0). 0 failed ICALLs, no UNIMPL beyond
  the known ones. In the lobby every SHC bot is listed under "Not started".
  Hypotheses to test next: the round timer expiring at once (set Timer off via
  X/Configure on the level screen), bots/players never spawning (join SHC instead),
  a float/int translation bug in the round logic (run with `RECOMP_NATIVE=0` to rule
  out the native `_ftol2`). Single player (Bad Fur Day) not tried yet: it is not in
  this front end (Xbox Live / System Link / Dumbots / Profiles).
- **2026-10-16 · Single player reached.** The dark title screen is the
  single-player front end (`aid\text\English\UIFrontend`: GAME_1..3, CHAPTERS, LIVE).
  On it **left + A** picks Bad Fur Day (a new save `UDATA\4d530051\10C2167B1952\
  conker.bin` is created, then "A Rare Game" and the opening play); A, up+A, down+A
  pick Live (the multiplayer front end). START does nothing there.
- **2026-10-16 · Title/attract frames were black: the flip showed an offscreen pass.**
  The executor and back ends presented the last surface drawn; this front end ends
  each frame with a 128x128/256x256 offscreen pass. Fix (toolkit): remember the
  scanned-out buffers (PCRTC_START) and present the last of those drawn
  (`g_nv2a_present_va`, `test_present_scanout.py`). The attract mode now shows.
- **2026-10-16 · Single-player camera degenerate: `fincstp` was lifted as a no-op.**
  Symptom: title scene and the opening cutscene drew only the sky colour; frame
  trace (`RECOMP_FRAME_TRACE` + `RECOMP_FTRACE_CONSTS=1`) gave view rows c[96..98]
  like (-0.028,1.986,-0.118,-178), (0.436,2.108,1.824,-194), (0.019,1.998,0.079,-180)
  (not orthonormal); the 128x128 portraits were sane. Chain: 0x000646A0 copies the
  view from `[0x762E44+i*4]` (per-viewport) to 0x76F8C0; sub_00046490 builds it with
  a lookAt 0x0029BCA0 (eye in xmm3/xmm4/xmm6, target and up on the stack: output
  correct), then multiplies it in place (0x0042841D, SSE, alias safe) by a roll
  matrix from 0x003E2E60. That builder parks a value with `fmul st(6); fincstp;
  fmul st(5), st(0)` and reads it back as st(6); the lifter emitted `fincstp` as a
  comment, so every later st(i) was one slot off. Fix: `fincstp`/`fdecstp` rotate
  `g_fp_top` (`tools/recomp/test_fincstp.py` runs Conker's bytes). Two sites in
  Conker. How found: gdb hardware watchpoints on the guest matrix (poison it first:
  `watch` only fires on a changed value), then a breakpoint on the lifted
  function reading `_rr` (= `$fs_base - 0x11FE0` in this build: see the TLS add in
  the function prologue). Pitfall: in gdb `$esp`/`$edx` are the real registers;
  `set $esp=...` corrupted the process. Use other names.
- **2026-10-16 · Crash in the single-player opening: vtable methods after a `jmp`.**
  After the fincstp fix the opening (Microsoft presents ... throne room, Bad Fur Day
  logo, phone call) ran ~4 minutes, then 565 `[ICALL] Failed` at 0x0014FE60 and a
  crash. 0x0014FE60 (in two .rdata tables) sits right after `jmp [eax*4+0x597C58]`
  and runs 134 instructions to its first jump; the data-pointer pass probes a gap
  target with a 64-instruction cap and refused it. Same for 0x000CF610 (after a tail
  `jmp`, 109). Fix (toolkit): no cap when nothing can fall into the address (ret,
  padding, jump table or unconditional jmp right before it), `_follows_jmp`;
  `test_data_ptr_realign.py`. How found: crash report, then a scan of every .rdata/
  .data dword pointing into .text at a non-function address that follows a `jmp`
  (4 hits, 2 real).
- **2026-10-16 · Single-player gameplay reached (Linux, GL).** Title menu = camera
  moves between Game 1/2/3, Xbox Live & Co, Options (left/right, 150 ms). Game 1 ->
  A -> New Game (or Play on a saved slot) -> opening (~4.5 min at ~4 fps, START does
  not skip) -> the first field (Hungover): the stick moves Conker and the camera
  follows. On a saved slot Game 1 -> A -> Play loads the level directly (~300
  frames). The title ignores the first presses after it appears: A (opens Live),
  B (back), then left x3 is reliable.
  Audio (`RECOMP_AUDIO_DUMP=$PWD/audio.raw,5,90`): never silent; intro movie peak
  ~7400, title music RMS ~350-500. XACT plays.
- **2026-10-16 · Conker was a pink egg: A8L8 textures were not decoded.** The fur
  shells (5 passes of the same mesh, shader stages 0x422) sample an A8L8 (0x1A)
  texture; `sample_texture` had no case for it, so both back ends uploaded the 1x1
  magenta "not decodable" texture. Also missing: AL8 (0x01/0x1B), G8B8 (0x28/0x17,
  a bump-map source here), R8B8 (0x29/0x16). Fix (toolkit): decode them, first
  named channel in the high byte (`test_tex_two_channel.py`). How found: frame trace
  in gameplay, draws at the blob's screen position, their `tex fmt` colour bytes
  against the decoder's switch. From behind, Conker is then a big fuzzy shape: his
  tail, right (side view shows head and ears). The trace now also prints the
  combiner registers (`rc control`, per stage colour/alpha ICW/OCW, factors);
  the shells' alpha is T2.a through stages 1-3. Still open: BUMPENVMAP and the DOT_* texture modes
  sample as plain 2D on GL (gl_psh.c).
