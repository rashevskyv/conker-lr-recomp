# Conker: the HCU ideas, in order (started 2026-11-22)

Source: `C:\Users\Administrator\.claude\skills\xbox-recomp\references\hcu-lessons.md`. Branch `deko3d-port`
(worktree `D:\git\dev\renut-wt\conker`). Rule for every item: one change per build, test on the same scripted run,
keep the numbers in `CLAUDE.md`. After a deploy, delete the old builds from the console SD card (only the newest stays).

## 0. Before anything
- [ ] 0.1 Run the newest deko3d NRO on the console once (the notes say "builds, NOT run"). Log what boots, what draws, what crashes.
      Gate: the title screen and the first field scene run for 5 minutes without a crash.
- [ ] 0.2 Decide the base: continue on `deko3d-port` (156 commits ahead of `main`, not pushed). Push the branch to a private remote first as a backup (ask the owner).

## 1. Automatic play (most important)
Goal: the game plays itself on the console, the same way every run, and quits, so builds can be compared.
- [ ] 1.1 Read how `RECOMP_PAD_SCRIPT` (Eden, START/A every 5 s from 15 s) and `RECOMP_PAD_LIVE` work in the toolkit
      (`xboxrecomp/src/usb/usb_gamepad.c`, `main.c`).
- [ ] 1.2 Make the same script work on the console through `sdmc:/switch/clx/clx_options.txt`: keys `input_replay=1`,
      `bench_seconds=N` (the HCU names). The game feeds the recorded pad, then exits cleanly after N seconds.
- [ ] 1.3 A recorded script format: lines `<frame or ms> <buttons> <sticks>`; a small tool to record a real play session on
      the console (pad state per frame) so the owner records a route once.
- [ ] 1.4 One fixed test route: title, load a save, walk a known path in the field, a fight scene. Document it in `CLAUDE.md`.
- [ ] 1.5 Host test for the script parser (like HCU's `tests/input_replay_tests.cpp`).

## 2. Clock logging and the on-screen display
- [ ] 2.1 Log the clocks: one `[clock]` line at start (the pair asked, read back, who owns each module: game or sys-clk),
      and a line at each change. Use the HCU wording so the log tools match.
- [ ] 2.2 Overlay on screen with the current CPU, GPU and memory MHz, read back every second (`xboxrecomp/src/platform/overlay.c`
      exists; the fps digits `osd_fps` are there for GL, Vulkan and deko3d). Menu or `clx_options.txt` key `clock_overlay=1`.
- [ ] 2.3 Per-second log line: fps shown, game speed, draws per frame, the rung.
- [ ] 2.4 Per-build log names `clx_log_<version>-<flavour>-<time>.txt`; old logs stay (small).

## 3. The clock governor
- [ ] 3.1 Measure first: with the scripted run, the fps at fixed pairs (1020/307, 1224/384, 1581/460.8, 1785/768) in the title,
      the front end and the field. Conker paces itself at 30 fps, so find the lowest pair that holds 30.
- [ ] 3.2 Port `clock_ladders.h` (pure C++ with a host test) and the governor: judged every 0.1 s on the last second, one
      rung up at 3 or more lost frames, down after 5 checks of 2 s under 1 lost frame.
- [ ] 3.3 Erista: GPU held at 460.8 (`splGetConfig`), sys-clk ownership check, dock mode ladder.
- [ ] 3.4 Compare battery and temperature against the fixed 1785/768/1600 over a 10-minute scripted run.

## 4. Audio balance
- [ ] 4.1 Find where DSOUND voices are mixed in the Switch host (`recomp_manual.c`, DSOUND hooks) and where sample data is decoded.
- [ ] 4.2 Three gains (SFX, voice, music) with the menu items and `clx_options.txt` keys; saturate; gain 1.0 skips the write.
- [ ] 4.3 Voice versus SFX split needs Conker's own data: look at the XACT banks / stream names first, then decide a rule.
- [ ] 4.4 `[audio]` log line each second (peak, rms, gains).

## 5. Build speed
- [ ] 5.1 GCC LTO for the NRO (HCU: `HCU_SWITCH_LTO`); measure the fps change on the scripted run.
- [ ] 5.2 PGO: profile run on the console (the scripted route), merge, rebuild with `-fprofile-use -Wno-coverage-mismatch`.
- [ ] 5.3 Hot-function hooks from a profile (`tools/prof_report.py`) in the new flavour.

## 6. Release gate (before any public release)
- [ ] 6.1 Run the exact release NRO on the console once.
- [ ] 6.2 Notes checked against the code; zip listing without game data; licence texts included (libnx ISC, deko3d zlib too);
      no LAN IP or owner paths in tracked files.
