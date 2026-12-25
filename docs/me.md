# Media Engine notes

The default is our own worker loop on the ME (`port/glue/me_worker.cpp`, started by `port/glue/me.c`; jobs in `me_task.c`),
built on psp-media-engine-custom-core (see "ME worker" below). `mist.txt` in the game folder switches to the firmware ME + MIST
path instead. The first standalone reset-vector worker (`port/me`) was deleted 2026-11-20.

> File names before 2026-12-20 are the old ones (`nr.h` ...): the map is in devlog.md, "gx.c split, clear names".

## ME and GE safety rules — 2026-11-28 (read before touching ME or GE wait code)

Written after two device hard freezes (psplink and the watchdog dead, power cycle needed): dev_g7103_1127 and dev_g6103_1127.
Sources: uOFW src/kd/me_wrapper/me_wrapper.c (ME boot, RPC, the SceMeRpc sysevent handler), uOFW src/kd/ge/ge.c
(sceGeBreak, sceGeDrawSync, sceGeListSync), psp-media-engine-custom-core (~/pspdev/src: me-lib.c, me-core-custom.h/.c,
samples/sleep-wake), psp-media-engine-mist, the psp-developer skill (references/media-engine.md, power-exit-sleep.md).

Cache coherency (no hardware coherency between the CPU and the ME):
1. The producer writes its data back (CPU sceKernelDcacheWritebackRange, ME meCoreDcacheWritebackRange), then `sync`, then
   publishes the flag / index. The consumer invalidates before it reads. (publish_job: job written back, sync, then `wr`.)
2. Flags and indices are read and written through the uncached alias (| 0x40000000) or written back at once.
3. Fields written by different sides never share a 64-byte line. MeCtl: CPU line (jobs, arena, wr, mix, quit) at offset 0,
   ME line (rd, ntask, nkern, quit_ack, bad) at offset 64; MeMix: req (CPU) ends line 0, done (ME) starts line 1.
4. A CPU field that also lives in a cached copy (ctl.wr, ctl.quit) is written in the cached copy and written back: an
   uncached store alone is undone when the dirty cached line is evicted later (fixed 2026-11-28 for quit).
5. Ranges handed to cache ops are 64-byte aligned (the ME's inv/wb round outwards; the CPU's Invalidate rejects unaligned).

Memory the ME may touch:
6. The custom core lifts the ME's RAM and register limits (README: "removes main RAM and hardware register access
   restrictions"), so a bad pointer lets the ME write kernel RAM or hardware registers: a hard freeze, not a crash log.
   me_task.c me_job_ok: every output range must lie in VRAM (0x04000000-0x04200000) or user RAM (0x08800000-0x0C000000);
   a job that fails is skipped and counted (`ME bad jobs` in the me: line; a clip job's sublist becomes a RET).
7. The ME's control area 0xBFC00600-0xBFC0071C and the firmware ME image 0x88300000-0x883FF000 belong to the firmware /
   library: never written by our code. The reset vector (0xBFC00000) only through the library's boot.
8. Never from the ME: libc, syscalls, the GE, VFPU code, clock registers (0xBC200000..), jump tables / memset loops
   (no-tree-loop-distribute-patterns, no-jump-tables). An ME exception is a silent hang: meLibExceptionHandlerInit first.

Interrupts, reset, boot:
9. The firmware boots the ME with reset enable -> bus clock -> boot code at 0xBFC00040 -> writeback-invalidate all +
   sceDdrFlush -> status -3 -> reset disable, then polls the status (me_wrapper.c). Its waits have no timeout; ours must.
10. The firmware kicks the ME with sceSysregInterruptToOther after sceDdrFlush(5); the ME's done interrupt sets an event
    flag. With the worker we poll instead (no interrupts): every CPU poll has a deadline.
11. RESETEN 0xBC10004C is written read-modify-write (bit 2 = ME). Exit: stop the loop (quit / quit_ack, 50 ms bound), then
    the ME halts (meLibHalt).

11a. (2026-12-22) The library's start broke rule 9: it copied the start code under the running ME, pulsed the reset without any length,
    never cleared the cache tags, and never flushed the memory controller (0xBD000004 = 4, wait for 0). Seen as "Starting..." freezes and `worker ping timeout`.
    First fix (tags, order): 19 logged starts, 1 needed the second reset, 1 froze the console. Second fix: the DDR flush, VME released before the
    ME, the unused video bus setup left out (DISABLE_AVC_CONFIG: it waits without a limit), and the worker only starts with a checked control block (magic): with a stale
    address it could write anywhere. port/third_party me-core.h, me-core-custom.c; port/glue/me_worker.cpp. Check: `port/tools/device/boottest.sh SNAP 20`.

Sleep / suspend:
12. me_wrapper's SceMeRpc handler saves ME eDRAM on suspend (command 399) and waits for the ME; uOFW notes this is what
    hangs mediaengine.prx on standby. No ME RPC during suspend.
13. The custom core's default suspend handler (ME_LIB_SETUP_DEFAULT_SUSPEND_HANDLER) spins `while (GET_SRAM_SHARED_VAR(0))`
    with no timeout in meLibOnSleep / meLibOnWake (sysevent 0x402 / 0x10005, CPU side): a dead ME hung the sleep.
    Replaced 2026-11-28 (me_worker.cpp): no context save; sleep sets quit, waits a bounded spin (400k polls) for
    quit_ack, then holds the ME in reset either way; wake clears quit and releases the reset, the ME cold-boots into
    meLibOnProcess and the loop resumes at ctl->rd (a job cut off mid-way runs again; clip / occl jobs are idempotent).
    A worker stopped on purpose (me_dead / me_exit) stays in reset after wake. A sleep cancelled after 0x402 leaves the
    ME in reset: the CPU's drain timeout -> me_dead. Not testable over psplink (USB drops on sleep): the user's stick test.

Waits (rule since 2026-11-28):
14. Every wait on the ME, the GE or a ring has a deadline and a fallback that logs. ME: task 100 ms, drain 200 ms,
    ping 50/200 ms, mix 100 ms, me_lock 300 ms, exit 50 ms -> me_dead (worker told to quit, 50 ms for the ack, pending
    sublists rewritten as CPU draws, CPU paths from then on). GE: gx.c ge_wait, 1 s per wait, polls sceGeDrawSync(1) /
    sceGeListSync(id, 1) every 100 us; on a timeout one error line + hang dump, then the frame goes on.
15. No sceGeBreak as a GE fallback: uOFW sceGeBreak / _sceGeReset spin on HW_GE_EXEC / HW_GE_RESET without a timeout, so
    on a wedged GE they freeze the PSP in the kernel.
16. Test hooks for the fallbacks (PPSSPP runs the ME jobs inline, so the ME paths never fail there): getimeout.txt
    (frame: the next GE wait takes the timeout path), medead.txt (frame: me_dead). Both checked 2026-11-28 in PPSSPP:
    the game keeps running at 30 fps.
17. Before any device run: PPSSPP first, then review the diff for unbounded loops, cached/uncached mixups, kernel
    addresses, GE register writes, writes near the ME reset vector. Experimental GE probe modes (gecycle, gesig sampler)
    stay off on the device until the freezes below are explained.

The two hard freezes (cause not proven):
- dev_g7103_1127 (gecycle 7 = static parts untextured, nr.h; plus the gesig sampler): title, ~frame 200, the log ends 2
  lines after "GXCopyTex ... (not copied)". Same place as dev_sqrt1_1127's soft hang (no probes: re4_game blocked in a GE
  event-flag wait, other threads alive), but here the whole PSP stopped.
- dev_g6103_1127 (gecycle 6 = every sceGuScissor in gx.c at 1 pixel, including copy and UI passes; plus the sampler):
  r103 room load (em28 prolog), ~frame 1920+.
- Shared: ME worker, gesig sampler (sceGeGetCmd + list polls every 100 us), a gecycle mode. Sampler-only runs
  (dev_lq_1127, dev_lq103_1127) were clean. A GE or game-thread deadlock leaves psplink alive (the SIGNAL hangs did), so
  a dead psplink points at kernel memory overwritten or a bus lock: an ME write outside user RAM (now guarded, rule 6) or
  the GE running a half-written ME sublist (me_dead now stops the worker first).

## Frame dependencies

`main.cpp` consumes the previous tick's ordering tables in `Render()`,
then updates the game and builds the next tables. Arrows show data or
ordering dependencies. Dashed boxes are proposed ME work.

```mermaid
flowchart LR
    subgraph CPU["Main CPU"]
        R["Render tick N: read ordering tables"]
        C["Prepare visible models and camera matrices"]
        L["Resolve lighting and emit GE state in draw order"]
        S["Run gameplay tick N+1: scenario, enemies, player, objects"]
        F["Finalize pose, camera, effects and lights"]
        O["Trans: build ordering tables for N+1"]
        R --> C --> L
        L --> S --> F --> O
    end
    subgraph ME["Media Engine"]
        G["Clip guard-band triangles"]
        A["Proposed: prepare lights from a visible-model snapshot"]
        P["Proposed: pack final poses into bone command words"]
    end
    subgraph GE["Graphics Engine"]
        D["Consume submitted draws"]
        E["Fence before clip sublist"]
        V["Finish, then present and recycle buffers"]
        D --> E --> V
    end
    L -->|"draw-space planes and vertices"| G
    C -.->|"read-only light/model records"| A
    A -.->|"light results ready"| L
    L -->|"ordered commands"| D
    G -->|"publish sublist and vertices"| E
    F -.->|"read-only final pose"| P
    P -.->|"completed palette consumed at next render"| R
    O -->|"next tick"| R
```

The clip producer currently runs during ordered submission. The ME
publishes a clip result before the GE reaches its CALL. The main CPU can
continue submitting other draws while the ME is busy. In matched village
combat the queue handled five or six clip jobs across two or three ME
triggers per reporting window frame. The measured trigger-to-completion
time totaled about 6.5–8.6 ms per frame, with zero recorded end-of-list
drain wait. GE stall clamps count how often submission encounters an
unfinished clip job. Use hardware wait timing for idle duration.

A background occlusion job has no GE CALL. The queue must still stop at
the first unfinished clip CALL if an occlusion job is ahead of it.
Vertex and index producers publish dirty cache lines when loading
sidecars, applying prelight colors, or updating dynamic meshes.
`meclipwb.txt` enables a same-binary A/B that relies on those producer
writebacks and skips two redundant ranges per clip submission.

The first matched PSP run with that switch saved 0.15 ms in render CPU
and 0.17 ms in mean swap time. Enemy CPU rose 0.05 ms. The runs agreed on
clip part, input and output counts, and the GE clamp counts stayed close.
The audio-on full-route repeat matched workload and saved 0.16 ms in
mean swap time with no profiler loaded. Both runs logged eight active
SFX reports with zero late mixer intervals. Maximum SFX gap was
8.164 ms on control and 7.810 ms on trial. The short runs also had zero
music underruns and zero late SFX reports. The switch stays opt-in
pending a device frame comparison.

`mekick.txt` enables coalesced dispatcher wakes from the selected
frame. The producer publishes the new write index before inspecting
completion. A queue that was still busy already has a dispatcher wake.
The dispatcher reads completion before the write index so it observes
the publication or receives the wake from the producer. The drain
keeps its wake path. The ME log counts publication wakes and skips.
In the matched PSP run it skipped 1,677 of 2,053 publication wakes
across three combat windows. Render setup saved 0.20 ms, the sum of
logged phases saved 0.05 ms, and mean swap time fell 0.13 ms. Both
active audio paths reported zero late events. The change remains
opt-in pending a cumulative comparison.

## Offload order

Validate each live offload with release audio enabled. For the timing
capture, keep the heavyweight function profiler out of the build and
verify that both SAS and ATRAC open audio channels. Run the full combat
route and compare SFX mixer gaps and late callbacks, music underruns and
late buffers, and frame cadence against an audio-on control. Keep ME
job slices bounded so the audio threads can acquire the existing ME
lock between tasks. The audio-off profiler configuration is for hotspot
attribution.

1. **Guard-band clipping.** Measure queue delay, GE fence clamps and
   frame time together. Try submitting immutable clip inputs earlier
   while preparing the model batch, with the original display-list
   order and exact geometry retained. Keep dynamic vertices tied to
   their generation until the relevant job completes.
2. **Render lighting.** Split the pure math out of `natLightCompute`
   after the CPU has captured camera, model and selected-light inputs.
   The current routine uses shared scratch and has an error path that
   mutates a light. Keep those side effects on the CPU and give the
   worker bounded records for a run of models. The CPU can emit earlier
   draw records while the worker prepares later ones.
3. **Bone command preparation.** After a final pose is known, process
   immutable matrices into a separate palette. Existing CPU VFPU
   transforms stay on the main CPU for the first comparison. The ME
   has scalar floating point and can compute vector operations with
   scalar instructions. Bit-check output and measure the wait at the
   first skinned draw that consumes it. Use buffer generations to
   prevent the next tick from overwriting inputs in flight.

   Tried and removed: packing 64 bone matrices took 124 µs on the ME and 86 on the CPU, blending and packing them 352 against 74
   (the ME has no VFPU).
4. **Gameplay math.** Consider batches of animation samples and
   collision queries against immutable room geometry after extracting
   their pure math. Preserve parent-before-child pose order and the
   serial commitment of hits, AI state, triggers and RNG. A job that
   the CPU immediately waits for needs a faster kernel or lower memory
   cost to pay for submission.

### Jobs that did not pay (removed December 25)

Each worked and gave the CPU's results, but saved nothing on the PSP-2000 (village route, frames 840-1200):

| Job | Without | With |
|---|---|---|
| Nearest route points of enemies (EmMgr.move) | 16.93 ms | 16.80 ms, frame 43.74 to 43.67 |
| Depth order of effects (EspMove + EspTrans) | 3.07 ms | 3.13 ms |
| Preselection of collision blocks (EmMgr.move) | 16.67 ms | 16.87 ms, and 78 KB of memory |

Copying the input, checking that the answer still fits and the waiting cost what the job saves.

Budget approximation by projected error at 480 × 272. First test earlier
selection of an existing lower-detail stream for small distant rigid
parts. Include the actual camera projection so aim zoom promotes detail,
and compare silhouettes, material cutouts and temporal popping along a
camera turn. Keep precise collision, damage and event triggers on their
original measurements while experimenting with render LOD.

## ME via MIST — 2026-11-19 (current route)

The library author (mcidclan) recommends psp-media-engine-mist instead of taking over the reset vector: the firmware's ME
program stays, so sleep/resume, sceSas and ATRAC keep working; our code runs as an injected ME syscall (index 13,
DMACPLUS writes the task address into the ME syscall table). Installed: ~/pspdev/src/psp-media-engine-mist (68c9532),
built with -DPRX_FREE=1 (ARK kubridge, link -lme-mist -lme-core-mapper -lpspkubridge). Probe port/devtest/me_mist
(build/me_mist_probe) on PSP-2000/ARK: register 0, FPU job 640/640 bit-identical to the main CPU, 1000 trigger-to-done
round trips 0 failures, min 121 / mean 123 / max 177 us. Tasks end with meMistFinish (MIST_TASK macro) and do their own
ME cache ops (meCoreDcache*). Rules for jobs: the ME is one core, so a running task delays firmware SAS/ATRAC requests:
keep each task short (~1 ms slices) once audio is back; batch work per trigger (~120 us round trip). Not yet tested:
sceSas/ATRAC running alongside tasks, sleep with tasks in flight, Phat. The reset-vector worker below is superseded.

## ME FPU evidence — 2026-11-19

Device probe (PSP-2000/ARK, new me-core 0197c99 installed in ~/pspdev): `me_worker_call(fn, arg)` runs a C function on
the ME. port/devtest/me_worker/fpu_test.c (clipper/light float ops: mul-add, divide, lerp, sqrt.s, 1/x, s16/u8
rounding casts, trunc, compares) over 64 inputs: 640 results bit-identical between main CPU and ME. FCSR: main CPU
0x00001E04 (traps on invalid, divide-by-zero, overflow), ME 0x00000000 (no traps: a bad op gives a default value instead
of a silent ME hang). Rounding mode nearest and no flush bit on both. Scalar float code is fine on the ME; still no VFPU.
Note: an int overflow in trunc.w.s traps the MAIN CPU (FPU Exception IV); the first probe run hit that in its own test.


## ME worker (default; mist.txt = off) — 2026-11-27

On the PSP the game boots the ME into our own loop instead of the firmware's ME program.
- Library: psp-media-engine-custom-core (~/pspdev, libme-core + libme-core-lib, MIT, mcidclan). `meLibDefaultInit` writes
  and loads a small kernel PRX (`./kcall.prx`, next to the EBOOT), then resets the ME into `meLibHandler`, which jumps to
  `meLibOnProcess` (port/glue/me_worker.cpp).
- Loop: `me_worker_loop` (me_task.c) runs the same pass as the MIST task (`me_pass`: mixer request first, then ring jobs),
  without the 3-jobs-per-task cap, and waits ~2 us between empty polls.
- CPU side (me.c): no re4_me dispatcher thread, no MIST trigger, no sema wakes, no me_lock. `publish_job` only writes the
  write index; `me_drain` and `me_mix` poll. `me_exit` (psp_main.c exit paths) sets `quit` and waits for `quit_ack`.
- Sleep: the library's default suspend handler (ME_LIB_SETUP_DEFAULT_SUSPEND_HANDLER) saves the ME context before sleep
  and restores it after wake.
- Boot on the PSP-2000: table 2, boot + ping 5.9 ms. A MIST run right after a worker run boots normally (a program
  reload resets the ME).

Limits of this mode:
- sceSasCore and sceAtrac run on the firmware ME program, so they do not work. The worker forces the own mixer
  (snd.c own_mix 1) and mus.c plays bgm/*.vgs (VAG at 44.1 kHz, resampled offline by ffmpeg, sndconv.py --vgs; the CPU thread only reads the file
  and copies raw VAG frames into a ring; the ME mixer decodes them, snd.c mus_raw_ok, me.h MeMusIn; no runtime resampling). No AV modules are loaded in this mode. atrac.txt forces the .at3 files (MIST mode only).
- Movies (2026-12-20): H.264 in a PMF, decoded by the firmware's ME program. `me.c` gives the ME away for the length of a
  movie (`me_request_firmware`, kernel helper `mefw.prx`) and boots the worker again afterwards; the sound is mixed on the CPU
  meanwhile. Give away 0.38 s, take back 25 ms.
- Not tested on the device: sleep/resume, HOME exit (psplink runs end with a psplink reset).

Device A/B (rapid route, frames 840-1200, both nomusic.txt): worker vs MIST + ownmix.txt, identical nr: workload.
Render 18.25 -> 14.40 ms, swap -3.14 ms. Audio mixed on the ME with 0 late reports.

Default flip (2026-11-27, both with music): worker + own mixer + VGS vs MIST + sceSasCore + ATRAC: Render 19.70 -> 14.95 ms,
swap -3.70 ms (final build with offline 44.1 kHz VGS, dev_dflt2: Render 14.75, swap -3.94), 0 music underruns, 0 late mixes. A loop stream (bgm s001, loop 371818..1654642) opened and played.
