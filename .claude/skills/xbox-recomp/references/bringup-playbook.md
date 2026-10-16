# Bring-up playbook: symptom → cause → fix

Collected from NFSU1/NFSU2/Carbon/FlatOut 2/Burnout 3 and the toolkit's `docs/pipeline/06-debugging.md`.
"Toolkit" = already fixed in `flatout2-sw/xboxrecomp`; check that your copy has the fix before
you debug it again. Rule from Burnout 3's `docs/boot.md`: **what changes from title to title is
the address, not the mechanism.**

## First look at every run log

```bash
grep -c 'ICALL] Failed' run.log          # missing seed / wild pointer
grep 'is not code' run.log               # null/wild function pointer skipped (in a loop = the hang)
grep 'UNIMPL' run.log                    # untranslated instruction reached (RECOMP_UNIMPL_TRAP=1 stops there)
grep '\[STUB\]\|\[ABI\]\|\[EVENT\]' run.log
python3 xboxrecomp/tools/doctor.py --runtime-log run.log
```

## Boot

| Symptom | Cause | Fix / how found |
|---|---|---|
| Exits cleanly after ~2 kernel calls | thread start routine not seeded | seed `PsCreateSystemThreadEx` StartContext1; `tools.seed_from_log` |
| Process exits during engine setup | kernel ordinals of another XDK (ordinal 49: `HalRequestSoftwareInterrupt` vs `HalReturnToFirmware`) | `tools/kernel_audit/gen_ordinal_remap.py` |
| `HalReturnToFirmware(2)` quick reboot | save dir missing | create it in `main.c` |
| Crash at 0x85000003 (Carbon) | direct call target lifted as silent `esp += 4` stub | seed it; make stubs log `[STUB]` on first hit |
| memcpy pointer null, Lua chunk reads broken, GC spins (FO2) | `cpuid` was a no-op | toolkit: Pentium III with SSE (`test_cpuid.py`) |
| Stall in vblank ISR `in al,dx` before `SetDisplayMode` (NFSU1) | D3D hooks missing | add vblank/PGRAPH wrappers |
| Spin in fence wait | nobody releases the GPU semaphore | `BlockOnTime` hook + `RECOMP_PB_EXEC=1` |
| Spin on DSP command word / AC'97 reset | no DSP; hoisted poll load | DSP-ack and AC'97 hooks (library-hooks.md) |
| Runs, vblank fires, never draws a frame | a startup probe failed and the title skipped init (audio: `DirectSoundCreate` failed → whole engine init skipped) | `RECOMP_AC97_READY=1`/`plain`; `RECOMP_NV2A_TRACE=1` (does `DMA_PUT` move?); `RECOMP_WATCHDOG_SECS=N` names the wait |
| Boots into dashboard-update path (B3) | bad seeds on memcpy jump-table arms | drop them; `fix/switch-table-offset-index` (toolkit) |
| Contiguous alloc returns page 0 (B3) | XPP owns page 0 | toolkit `fix/contig-skip-page-zero` |
| Stack overflow far below the stack | recursive `RECOMP_ICALL` dispatch burns the host stack | bigger host stack (Switch: game on a 16 MB pthread) |
| Crash after 30+ min | failed ICALLs leak 4-16 bytes of guest stack each | fix the ICALL (seed); watch the `g_esp` trend |

Where a hang sits (watchdog stack → what it waits for):

| Stack in | Waiting for |
|---|---|
| `D3D`, under `Present`/`Swap` | GPU progress at `device + 0x30` (fence hook) |
| `D3D` `CDevice::KickOff`, reading `nv2a + 0x100410` | write-combine flush bit (toolkit: `recomp_spin_wake` clears it) |
| `DSOUND`, `KeStallExecutionProcessor` | AC'97 codec → `RECOMP_AC97_READY` |
| `DSOUND`, `MmGetPhysicalAddress` then a tight loop | DSP doorbell → DSP-ack hook / `RECOMP_APU_DSP_ACK=<va>` |

A loop that looks frozen may be slow: sample the main thread 2-3 times seconds apart.
A wait forced to return without its cause only moves the stall: find the probe that failed.

## Movies

| Symptom | Cause | Fix |
|---|---|---|
| Intro stuck on frame 1 (B3) | frame counter never moves | `xbox_Nv2aFrameCounter(device, 0x1DE8)` |
| XMV never advances (B3) | `in al,dx` no-op; field bit never toggles | toolkit: `xbox_PortIn/Out`, bit 5 of port 0x80C0 flips each vblank |
| Intro frozen (Carbon) | `NtSetTimerEx` no-op + EP watchdog resetting the APU | toolkit timer fix + EP-watchdog hook |
| Logo cycles 3 frames (Carbon) | linear-texture hash sampled column 0 only | toolkit `bytes_hash_full` |
| Hang before Dolby logo (FO2) | instant reads wrap the stream ring; "primed" never true | per-title hook (FO2 0xE01D0) |
| Movie decoder threads zombie (FO2) | `GetExitCodeThread` always "exited" | toolkit: real dispatcher object |
| Movies at 4 fps on Switch | lifted MMX/SSE YUV converter | native converter (`-ffp-contract=off`, saturation exact); EA VP6 → LGPL FFmpeg |
| Movies slow, audio-paced | APU clock lost time on 10 ms Horizon slices | toolkit `EP_CATCHUP_US`; `[perf] APU n frames/s` = 1500 is real time |

## Menus and input

| Symptom | Cause | Fix |
|---|---|---|
| Pad enumerates, never attaches | XID `AddDevice` reached only via a table | seed XPP class-driver entries |
| Pad never enumerates (Carbon) | data byte decoded as `call` split the USB enumerator | toolkit `_prune_data_call_targets` + seeds; `--trace-functions` on XPP addresses |
| USB never starts on hardware | title starts USB late (25-130 s) | toolkit: OHCI thread never gives up |
| Menu hangs (FO2 Options) | code after int3 padding behind a jump table not lifted | seed it |
| Screen crashes after a gap-prologue split (NFSU1) | wrong function boundary | `-DRECOMP_ABI_CHECK` → `[ABI] sub_X: esi edi esp(epilogue never ran)` |

Drive menus with `RECOMP_PAD_SCRIPT="10000:start:300,15000:a:200"` (ms from the first pad read),
`RECOMP_PAD2_SCRIPT` for player 2. Dump frames with `RECOMP_GL_DUMP=<prefix>,60`.

## In game / rendering

| Symptom | Cause | Fix |
|---|---|---|
| Crash at level load (NFSU1) | D3D pushbuffer immediates taken as function starts | toolkit ignores D3D-section immediates |
| Car drives through props, scores 0 (Carbon) | flag-join materialisation; gap targets | toolkit fixes; method: `grep 'ICALL] Failed'` |
| Cars upside down (FO2) | `fcmovcc` dropped | toolkit `test_fcmov.py` |
| Function split at a lone int3 (FO2) | boundary rule | toolkit `test_cc_boundary.py` |
| NaN camera (B3) | `lahf` lifted as a comment | toolkit |
| Race frozen (B3) | x87 precision control PC=24 ignored | toolkit `fix/x87-precision-control` |
| RW frustum planes 0 (B3) | `cmpltss` unimplemented | toolkit SSE compares |
| Music hiss (NFSU2) | `pushad`/`popad` missing | toolkit `test_pushad.py` |
| Crash on 0xAAAAAAAA pointer | guest threads race (allocator fill) | guest lock (GIL, default on); guard the node (NFSU1) |
| Slow-motion below 20 fps | game-time cap per frame | raise the cap (NFSU2 `NFSU2_SIM_STEPS`; B3 run mode 1) |
| 3D world missing (B3) | composite quad via `SET_VERTEX_DATA2F_M` | toolkit (xemu behaviour) |
| Lights through walls | one depth buffer per colour surface | toolkit: depth per zeta address |
| Black loading screen | methods of every subchannel written into the 3D shadow | toolkit: only subchannel 0 |
| Light line on top/left edge | NV2A 1/16 px snap missing | toolkit `nv2a_snap` |

## Audio

| Symptom | Cause | Fix |
|---|---|---|
| No engine sound / noise (B3, FO2) | heap VA collided with contiguous physical address | toolkit `XBOX_PHYS_LOWVA_TAG`; check with `RECOMP_APU_VOICES=1`, FO2 `tools/adpcm.py <va>` |
| Engine/speech left only | C/LFE downmix | toolkit `s_downmix`; tune `RECOMP_APU_DOWNMIX`, `RECOMP_APU_BIN_STATS=1` |
| No DirectSound voice starts (non-Windows) | APU IRQ 5 raised only under `_WIN32` | toolkit |
| Scheduler at 2 Hz | `KeTickCount` frozen | toolkit `tick_count_thread` |
| APU pacing garbage after hours of host uptime | QPC scaling overflow | toolkit `qemu_qpc_scale()` |

Capture audio on Linux: `SDL_AUDIODRIVER=disk SDL_DISKAUDIOFILE=out.raw` (48 kHz s16 stereo) or
`RECOMP_AUDIO_DUMP=<path>,<start s>,<secs>`; one voice: `RECOMP_APU_VOICE_DUMP=`.

## Debug knobs (full list: `nfsu2-sw/README.md`, Configuration)

| Variable | Use |
|---|---|
| `RECOMP_WATCHDOG_SECS=<s>` (+`_KEEP=1`) | snapshot the main guest thread when it stops progressing |
| `RECOMP_WATCH=<va>` | name the guest code that writes a dword |
| `RECOMP_PEEK=<va,...>`, `RECOMP_PEEK_CHAIN`, `RECOMP_POKE=<va:val>` | read / follow / write guest memory |
| `RECOMP_UNIMPL_TRAP=1` | abort at the first untranslated instruction |
| `RECOMP_TRAP_NULL=1` | fault on null-page access |
| `RECOMP_NV2A_TRACE=1`, `RECOMP_PB_EXEC_VERBOSE` | pushbuffer progress |
| `RECOMP_GL_DUMP=<prefix>,N`, `RECOMP_GL_WATCH=<va>` | frame dumps; draws into/sampling an address |
| `RECOMP_VK_TRACE=<n>`, `RECOMP_VK_VALIDATION=1` | Vulkan steps; validation layer |
| `RECOMP_KERNEL_LOG_BUDGET`, `XBOX_LOG_LEVEL` | kernel call logging (synchronous: keep small) |
| `RECOMP_GIL=0` | no guest lock (to test a race hypothesis) |
| `RECOMP_NATIVE=0`, `RECOMP_NATIVE_CHECK=1` | lifted vs native leaves |

gdb: `set disable-randomization off`. Hardware watchpoints fire only on value changes: stamp a
nonzero value first when the writer stores zeros.

## Write every finding down

Port `CLAUDE.md`, one bullet: **symptom (date)**: cause, function address, fix, how it was
found, how to reproduce (menu path, save). Patterns repeat: most crashes come from 5-6 causes.
