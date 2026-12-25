# Performance handoff (rewritten 2026-11-19; measurements from 2026-11-14)

> Historical (rewritten 2026-11-19, later rounds appended). Current numbers and plan: [bugs.md](bugs.md).
> File names before 2026-12-20 are the old ones (`nr.h`, `gx_dl.h`, `gx_tex.h` ...): the map is in devlog.md, "gx.c split, clear names".

**Target: locked 30 fps on the real PSP. Not achieved.** Best builds: dev_90 23.1 fps (old renderer), dev_93 21.1 fps (native
subset), dev_97 18.9 fps (more native draws). Moving to native draws raised both CPU and GE cost so far.
ME: [me.md](me.md).

## Measurement protocol

- Device: PSP-2000, ARK, psplink. Same village input, frames **2640-3240**, six 120-frame windows. Clock is held by CFW
  (startup says 333 MHz; do not treat the getter as measured). PPSSPP is only a functional check.
- fps below are window averages, not frame-time percentiles. Before claiming a lock: frame-time stats and missed-vblank counts
  (`port/glue/frame_stats.h` and swap-submission logging in `gx.c` exist, only partly device-tested), several views, walk/turn/fight,
  room transitions, heap headroom. One run is not proof; run a control of the same binary next to any change.
- OSD CPU = frame time minus tracked GE and VI waits, not a retired-instruction timer.

## Results

2026-11-26, Phase 0 (clock + native audit) and the GE-native immediate path:
- Clock: the CFW runs the CPU at ~390 MHz (COP0 cycle counter 388-397 MHz; timed dependent-add loop ~387 MHz), while
  scePowerGetCpuClockFrequency reports 333. The old boot check (set 222, restore the getter value) could lower a CFW
  overclock; it is replaced by a read-only timed loop (psp_main.c). gx.c logs `clock: measured N MHz` every 120 frames.
- Immediate path GE-native (port/glue/ge_imm.h): game 2D / HUD / text / effects / filters emit GE vertices with a per-site
  GeMode; the GX vertex decoder, the runtime TEV reduction and the Re4WgPort byte reversal are deleted. GXBegin is a
  logging stub. trans.cpp ClearZbuf is a GE depth fill. EspCommonTrans sprites are drawn for the first time. GX calls per
  frame on the rapid route: 3592 -> ~700 (left: model-path state setters, translated by apply_state).
  Lost vs GameCube: indirect warps, screen-copy passes (negative, shimmer, blur), esp08 destination alpha, cloth second
  texture stage, shadow light-texture alpha inversion.
- 2026-11-27: EFB colour copies restored (gx.c copy_make): GXCopyTex formats 4/5/6 draw the draw buffer into a 240x136
  5650 VRAM target (68 KB off the texture arena end); imm_bind binds it for the copy destination. Live: codec video windows,
  IdShimmer / IdNegative, Espgen42. Off by default since 2026-12-19 (efbcopy.txt turns them on; they crashed the PSP). Still lost: A8 copies (filter03 depth of field, shadow.cpp projected
  light shadows: the alpha written by the caster pass; the 5650 framebuffer has no alpha. Possible later by rendering those
  passes into a colour channel of an offscreen target, not a hardware limit), esp08 / TransLightTexture destination alpha
  (5650: no dest alpha, hardware format choice for fill rate), indirect warps (shimmer draws the unwarped copy). Cloth
  second stage: not lost, the only Cloth::Set caller (esp4e) passes no second texture.
- 2026-11-27 Phase 2 (device, rapid route 840-1200, disc_cpu_bench): timer syscalls 355 -> 25 per frame (imm timers
  opt-in, immtime.txt): no measurable change (kernel bucket 14.8 -> 14.4-14.6 %). lights_select per-light precompute: tried
  three ways (per load, content key, load-gated key); lights 1.6 % -> 2.3 % (lights differ per model, so the cache never
  hits): reverted. TEV one pass: model path is already one GE draw per part (offline colour + mask pairs): nothing to fold.
  Bone passes already VFPU (concatScaledPart, MakeWeightPalette). CPU per 120 frames unchanged: 70.8 / 75.3 / 65.9 / 55.4 ms.
- 2026-11-27 audio: device counters on the rapid route: music underruns 0, SAS thread late 0. The big lock (LwMutex for
  OSDisableInterrupts) does not stop preemption: outermost holds of 3-7 ms in gameplay and 66 ms at a room change, the AX
  callback (re4_ax) waits that long (snd 5 s line: lock wait, big lock hold max + caller). Priority boost of the holder hung
  the load (reverted). Open, release blocker.
- Fixes: C heap 11264 -> 12032 KB (heap_kb.h): 5 sidecar reads (61-134 KB) failed with out of memory on the rapid route
  (device too), so 4-5 village models were not drawn. Effect texture ring VI_SIZE 192 -> 448 KB (no RAM-textured draws),
  and its uploads are GE copies (sceGuCopyImage + TexSync) instead of a CPU memcpy to uncached VRAM (memcpy was 2 % of
  device samples).
- Device, rapid route frames 840-1200, OSD CPU ms per 120 frames: control dev_ctl1126 70.8 / 76.1 / 59.5 / 54.7;
  dev_p2_1126 69.4 / 76.8 / 58.6 (+ more triangles drawn: the missing models). GE wait 0.4 ms. CPU-bound at ~13-18 fps.

- 2026-11-27 own audio mixer vs `__sceSasCore` (device, rapid route, OSD CPU ms for the five 120-frame windows to 1200,
  same binary per pair, toggle files in the snapshot):

  | Run | Mixer | OSD CPU ms | cadence mean ms (961/1081/1201) |
  |---|---|---|---|
  | dev_mixsas4 | sceSasCore (default) | 60.3 60.3 68.4 52.5 47.1 | 64.9 59.2 48.6 |
  | dev_nomix2 | none (`nomix.txt`, floor) | 60.1 59.9 68.0 52.4 46.9 | 64.5 59.0 48.4 |
  | dev_mixme3 | own, Media Engine (`ownmix.txt`), 250 us polls | 61.1 61.0 69.3 53.3 47.8 | 65.7 59.9 49.1 |
  | dev_mixme2 / dev_mixsas3 | own ME vs SAS (second pair) | 61.3 61.1 69.0 53.5 48.2 / 60.7 60.8 69.0 53.0 47.9 | |
  | dev_mixcpu / dev_mixsas2 | own, audio thread (`mixcpu.txt`) vs SAS | 62.2 61.9 71.3 55.2 49.7 / 60.5 60.6 68.9 53.1 47.7 | |

  Mixing itself costs SAS only 0.2-0.4 ms a frame (floor). The own ME mixer adds 0.3-0.9 ms (dispatcher trigger + polls
  per 1024-sample round), the CPU mixer 1.7 ms. **Rejected; SAS stays the default**, the mixer stays opt-in. PPSSPP: own
  mixer rms within ~5 % of SAS per 5 s window.


| Build | Change | fps mean |
|---|---|---:|
| dev_70 | baseline (strips, padded skin culling) | 13.97 |
| dev_76 | one-time CPU texture uploads, larger heap | 14.93 |
| dev_77 / dev_78 | exact-bone-set skin batches / unindexed rigid streams (each alone on dev_76) | 16.02 / 19.52 |
| dev_79 | both + 4 MB eDRAM + geometry residency + striped clears | 22.62 |
| dev_81 | cached skin draw CALLs | 23.38 |
| dev_82 | skip effect draw registration (`gxdbg 20000000`) | 24.03 |
| dev_83 | VFPU `C_MTXMultVec` (no proven gain) | 23.33 |
| dev_85 / dev_86 | lazy `calcWeightMat` / control of dev_83 | 23.62 / 23.35 |
| dev_90 | old renderer, FIFO capture compiled out, safety fixes | 23.12 |
| dev_92 / dev_93 | native subset, selective prefetch / + skin dispatch cache | 20.58 / 21.08 |
| dev_94 | VFPU palette blend: identical to dev_93, **rejected** | 21.08 |
| dev_96 / dev_97 | + em15 native package / + VRAM residency (CPU 44.5 ms, GE wait 8.8 ms) | 18.03 / 18.90 |

Several rows combine changes; dev_71-73 gains (cached command writer, support-point culler, texture-prefix reuse) were within noise.
Disabling the OSD (dev_87) gave nothing. dev_88 (Luna batch 1, VI blocking wait) 23.15 and dev_89 (FIFO store drop) 22.98 showed no gain.
Evidence: `build/run/dev_N.{log,out}`, frozen `build/link/dev_N`, assets `build/disc_*`.
Provenance trap: the village enemies load **em15.drs**, not em10.drs.

### 2026-11-27: round-2 list, device A/B, rapid route, frames 840-1200

All items sit behind `r2off.txt` (hex, a set bit turns the item off; control `ffffffff`). Control `dev_r2c_1127` (all off +
general light path) vs `dev_r2t_1127` (all on): mean swap interval **-2.30 ms** (67.64 -> 65.30, 61.18 -> 58.91, 50.25 -> 47.95 at
frames 960/1080/1200), logged CPU phases -2.70 ms. PPSSPP frame at 960 bit-identical with and without (fffffffe), and with the
lights cap toggled. Leave-one-out against `dev_r2t_1127` (swap delta with the item OFF; positive = the item gains):

| bit | item | swap ms | CPU phases ms | kept |
|---|---|--:|--:|---|
| 0x400 | esp_next_slot stores s_k = k + 1 | +0.50 | +0.70 | yes |
| 0x2 | de_Boor_Cox stack arrays (no 4 mallocs per call) | +0.38 | +0.50 | yes |
| 0x20 | SINF/COSF: no LIMIT_ANGLE within +-12 rad; low_RotMatrix through rotMatrixVfpu | +0.35 | +0.40 | yes |
| 0x2000 | cAtariInfo::getPos: rotated offset cached per body (64-entry direct-mapped) | +0.26 | +0.35 | yes |
| 0x100 | ExecOt/ClearOt bucket bitmap (tables >= 64 buckets) | +0.17 | +0.20 | yes |
| 0x4 | AddOt*PosRadius: cull before MakeOtData | +0.16 | +0.15 | yes |
| 0x40 | EspCommonTrans: closed-form R x diag(sx,sy,1)+t, no first concat | +0.14 | +0.20 | yes |
| 0x200 | ModelTrans: frustum sphere before the occlusion bone walk | +0.07 | +0.05 | yes |
| 0x1 | lights cap 4 (PS2 setModel2) | -0.01 | +0.05 | no (default off) |
| 0x10 | ChannelCol camera direction cached | -0.02 | -0.05 | no (default off) |
| 0x80 | penClothAtCkParallel one sqrt | -0.03 | -0.05 | no (default off) |
| litfast.txt | lights_select_nat (top-4 fast path) | -0.17 | -0.20 | no: slower, default off |

Defaults since: `re4_r2off = 0x91`, general light selection path. Not done: EspDelete live counters (the effect info words are
written in ~300 places and copied whole: a counter would go stale), Hermite inline.

### 2026-11-27: Render() <= 10 ms programme (coordinator order), device, rapid route 840-1200

Render (prof RENDER SETUP, mean of the window's two reports): 24.65 ms (round-2 build) -> **22.90 ms** after step 1.

| step | change | swap ms | RENDER SETUP ms | kept |
|---|---|--:|--:|---|
| 1 | foot shadows batched (nr.h nr_shadow_quad queues, nr_shadow_flush before the next non-model OT entry and at ExecOt end: one state setup, one GU_TRIANGLES draw per texture; black x alpha only scales dst, so quad order is free). r2off bit 0x4000 = old per-quad path | -1.03 | -1.75 (counter -2.10) | yes |
| 2 | ge_cap: one reciprocal per corner instead of two divides (dev_cap vs dev_shq) | -0.11 | -0.05 (counter -0.10) | yes |
| 3 | skin packets evicted after 4 unused frames when the 512 KB budget is full (skin_packets.h sk_packets_evict). Before: budget full of dead palettes' packets, 24-32 fallbacks a frame, each a full hash-chain walk + the slow bone path (dev_skev vs dev_cap) | -0.63 | -1.60 (counter -1.90) | yes |
| 4 | box_test in centre / half-extent form, straight line, abs planes cached per epoch (marker A/B in one binary, dev_bxb (old, r2off 0x10000) vs dev_bxc) | -0.26 | -0.05 | yes |
| - | per-model light-selection cache (32 entries, full key compare) in lights_select_new (marker A/B dev_bxl vs dev_bxc) | +0.75 slower | +1.00 slower | no, removed |
| - | record / replay of static models (key = model, lights, per info mesh/colour/blend/world matrix/LOD level; GE commands recorded once, replayed with one CALL; PPSSPP-exact). Device marker A/B dev_rcc (on) vs dev_rco (r2off 0x20000): only ~6 models a frame eligible (far ones are billboards, others cross a frustum plane or LOD band), half of them re-recording as the camera moves; the key + eligibility work on every batch costs more than the replays save | +0.85 slower | +1.55 slower (I-miss +2470/frame) | no, removed |
| 5 | record / replay code removed + sceGuEnable/Disable with a constant state written inline (one GE word; libgu's are 1 KB jump-table functions, ~100 calls a frame; light slots too). PPSSPP frame byte-exact. dev_gen vs dev_rco and dev_rco2 (two control runs, 21.05 / 21.00) | -1.08 / -1.07 | -1.85 / -1.70 (I-miss -3950/frame) -> **19.55** | yes |
| - | glue at -Os (RE4_GLUE_OPT=-Os, link.py): glue text -42 KB (nr_draw 7.8 -> 4.0 KB), but dev_os vs dev_gen | +1.89 slower | +2.80 slower (I-miss +5880) | no (env knob kept) |
| 6 | cached GE command writer on by default (cachedlist.txt existed, off): marker A/B dev_cl (on) vs dev_gen; uncached stores -7488/frame | +0.00 | -0.20 (counter -0.25) -> **19.35** | yes |
| - | hot_order.txt regrouped by render pass (ModelBatchAdd set 12.4 KB contiguous, then ModelBatchDraw set ~19.6 KB, then sprites): dev_hot vs dev_cl | +0.32 slower | +1.50 slower (I-miss +2704) | no, old order restored |
| 7 | model lights (LightModelCompute / natLightCompute) for the whole batch in one loop before pass D's first draw (trans.cpp nb_lights_all) instead of between each model's info culling in pass A; PPSSPP byte-exact. Marker A/B dev_lit vs dev_lito (r2off 0x8000 = old) | -0.24 | -0.20 (I-miss -495, D-miss -205) | yes |
| fix | nr.h wrote the texture function + 2x to register 199 (0xC7 TWRAP) instead of 201 (0xC9 TFUNC): billboards would have drawn with u-wrap REPEAT over their CLAMP (not observed: frame 960 byte-exact), and TFUNC kept libgu's context value (imm paths set TCC_RGB). Now 201; same word count. PPSSPP frame 960 byte-exact vs dev_lit | 0 (same words) | 0 | yes (correctness) |
| 8 | billboard queue (nr.h nr_bbq / nr_bb_flush): far billboards queued by nr_draw with their colour, drawn in one loop before the next other draw (blend mode 0 is src-alpha, so order is kept; deferring them past later draws gave halos: 515 px, rejected) and at the run end / immediate draws / frame end. ~3 billboards per run. PPSSPP byte-exact. Marker A/B dev_bbq vs dev_bbqo (r2off 0x20000 = old) | -0.18 | -0.10 (I-miss -970) | yes |
| 9 | nr_model_state sends depth test/func, depth mask, pixel mask, fog and blend only when they differ from its last call and no other GE writer ran (ge_ext_gen, bumped in apply_state_slow, ge_mode_set, frame_clear, osd_draw, glue_filter, copy_make, occl_pass, shadows_reset, nr_idp_begin). PPSSPP byte-exact. Marker A/B dev_nms vs dev_nmso (r2off 0x40000 = old) | -0.77 | -0.80 (20.75 -> 20.00; I-miss -1545, D-miss -371) | yes |
| 10 | pass D sets the camera projection once per model run (pass A set it; only a whole-model draw changes it) instead of per model (trans.cpp nb_proj). PPSSPP byte-exact. Marker A/B dev_prj vs dev_prjo (r2off 0x80000 = old) | -0.17 | -0.05 (19.95 -> 19.85) | yes |
| 11 | ESP two-pass: ExecOt collects each run of consecutive EspCommonTrans entries; pass 1 (espPrep) runs the matrix, ChannelCol, texture, mask, mode and colour for the whole run, pass 2 (espEmit) loads the TLUT and draws in the original order (esp_sub.cpp, trans_ot.cpp; EspGetAnmAddr cached within a run). ge_imm already merges consecutive same-state quads into one draw. PPSSPP byte-exact (frames 960, 1080). Marker A/B dev_esp vs dev_espo (r2off 0x100000 = per sprite) | -0.08 | -0.15 (20.00 -> 19.85; counter -0.20, I-miss -1374) | yes |
| 12 | ESP lit colour: the effect-light sum (ambient + lights x intensity) is computed once per run, not per sprite (EspGeColor; nothing in espPrep writes EspLightEnv). PPSSPP byte-exact. Marker A/B dev_litc vs dev_litco (r2off 0x200000 = per sprite) | -0.06 | -0.10 (20.40 -> 20.30) | yes |
| 13 | ME worker (meworker.txt): our own loop on the ME from the reset vector (psp-media-engine-custom-core; port/glue/me_worker.cpp, me_task.c me_worker_loop) polls the job ring and the mixer request in uncached memory. No MIST trigger, no re4_me dispatcher thread, no sema wakes, no me_lock: the CPU only publishes the write index and polls done. sceSasCore / sceAtrac need the firmware ME program, so the worker forces the own mixer and music is off until ATRAC is converted offline. Matched A/B dev_mw (worker) vs dev_mwo (MIST + ownmix.txt), both nomusic.txt: identical nr: workload, 5 clip jobs a frame, audio mixed with 0 late | -3.14 | -3.85 (18.25 -> 14.40; counter -5.15, I-miss -7248, D-miss -5090) | opt-in until music runs without ATRAC |
| 14 | ME worker default with music (2026-11-27): music converted offline to VAG at 44.1 kHz (sndconv.py --vgs: DSP -> PCM -> ffmpeg 44.1 kHz -> VAG; bgm/*.vgs, 297 streams, 450 MB, worst 21.7 dB SNR); mus.c only decodes VAG on its decoder thread into the ring (no runtime resampling) and loops exactly via the loop-frame history in the header. Default-flip A/B dev_mwv (worker + own mixer + VGS) vs dev_mwvc (MIST + sceSasCore + ATRAC, atrac.txt), both with music: 0 underruns, 0 late, VGS loop stream played. Final default dev_dflt2 vs dev_mwvc: Render 19.70 -> 14.75, swap -3.94, counter -6.10 | -3.70 | -4.75 (19.70 -> 14.95; counter -5.90, I-miss -8236, D-miss -5527) | default; mist.txt = old path |

Slow rooms found 2026-11-27 (device, outside the rapid route; next targets): r103 (rooms route, dev_rooms2_1127) RENDER SETUP
~60 ms, ~10 fps: 6.3 Mpx 3D fill a frame, 52 particle quads over 1/4 screen, 26 % of cpusamp samples in kernel/lib (GE wait),
then setModel2_full 7.3 %. r100 at the New Game start (dev_mov2_1127, after the opening movie) RENDER SETUP 94 ms, 8.6 fps:
CPU 78.7 + GE wait 36.8 ms, 2.5 Mpx fill, 26 big particles, 1 EFB copy a frame, 54k triangles. (Later the same day: the
CPU side was soft-double sqrtf; the fill figures overstated particles, see Render step 3 below.)

Render step 3, 2026-11-27 (device, r100 = New Game start after the opening movie, frames 6480-6720, cpusamp):
- Measured split before: r100 CPU 78.8 ms + GE wait 36.7 ms, 8.6 fps, RENDER SETUP 94 ms. cpusamp: 35 % of samples in the
  soft-double helpers (_fpmul_parts, __unpack_d, __ieee754_sqrt, _fpdiv_parts, __pack_d, __muldf3), all from the inline
  `sqrtf` in include/libc/math.h: prep turns `frsqrte` into a double 1/sqrt and the three Newton steps stay in double, so
  every `sqrtf` in the game was ~1 soft sqrt + 1 soft divide + 12 soft multiplies (clothTrans alone: 26 __muldf3 sites).
- Fix 1 (prep.py PATCHES include/libc/math.h): `sqrt.s` for normal finite x; denormal / inf inputs keep the original double
  steps. Device hangs seen during this work (GE draw sync never returns after a GXCopyTex: title 2x with plain sqrt.s, movie
  start 1x with the guarded version and gesig) are not the sqrt: the gesig ones were gesig's GE SIGNALs (see GE split below); the title one is open (STATE.md).
- Fix 2 (decomp light.cpp setModel2): the per-frame light table took only rooms with nArray <= 64; r100-r103 have 100, so
  every model ran setModel2_full (7.3 % of r103). Now any nArray (table of 128 qualifying lights, full scan above that).
  ltabv.txt check over r101-r103 in PPSSPP: 0 mismatches.
- Result dev_sq2s_1127 vs dev_r100s_1127 (r100): CPU 78.8 -> 38.8 ms, GE wait 36.7 -> 58.6 ms, RENDER SETUP 94.0 -> 78.2 ms,
  8.6 -> 10.2 fps. r100 is now GE bound (GE ~95 ms a frame).
- Fill numbers corrected: the imm "fill 3D" counted particle quads that ge_cap had already made degenerate. r103's 6.2 Mpx were
  mostly 36 full-screen additive strips (64x64 CI8, culled to 0 px by the cap); real big-particle fill is ~0.5 Mpx (r103) and
  1.3 Mpx (r100: 46 quads of one 128x128 I8 smoke texture). That texture has 73 % non-zero texels and an opaque box of
  0..126 x 2..127: a box trim saves nothing, a convex-hull trim at most ~18 % of 1.3 Mpx (alpha-0 texels already fail the alpha
  test, so the saving is raster + texture fetch only). Not done (under 1 ms). gxdbg 0x20 logs the big particle quads.

GE split (2026-11-27 late, device, sampled gesig: dev_lq_1127 r100 frames 6240-6600, dev_lq103_1127 r103 frames 2400-2640):
- gesig rewritten: GE SIGNALs hung the device GE when two came a few commands apart (an interrupt lost: the list stays
  DRAWING forever, the next list queued; seen at the opening-movie start and at the movie end). Markers are now NOPs with an
  index (the GE latches the last NOP word) and a thread samples sceGeGetCmd(0) and the list states every ~100 us.
- r100 (10.1 fps, CPU 52.1 ms with the sampler thread, GE wait 46.1): GE busy 95.2 ms a frame, stalled at the stall
  address 3.2, unmarked 7.5. Static models 69.4 ms (OT type 16 clipped 25.6 + unclipped 10.2, type 11 unclipped 20.9 +
  clipped 12.8), particles (type 19 imm, 0897de34) 13.9, type 17 imm 2.0, the rest < 0.6.
- r103 (9.6 fps, CPU 82.3, GE wait 20.9): GE busy ~92 ms, stalled ~9.7, unmarked ~9. Static models 67.3 ms (type 11:
  48.7 unclipped + 18.6 clipped), particles (type 19) 8.7, type 18 imm 2.7, type 17 imm 1.0, skinned (kind 3) < 0.1.
- So both rooms are GE bound on the static room geometry (~35k of 49-54k triangles), not on particles: the particle fill
  is 9-15 % of the GE frame. EFB copies: r100 1 a frame (GE side, 2 sprites), r103 0. Next: split the static cost into
  vertex vs fill / texture on the device. Correction (2026-11-28): in the code gecycle 6 is the 1-pixel scissor (every
  sceGuScissor in gx.c) and gecycle 7 the untextured static parts; the labels above were swapped. Both probe runs froze the
  whole PSP (dev_g7103_1127 title ~frame 200, dev_g6103_1127 r103 load ~frame 1920; psplink dead, power cycle): cause not
  proven, see docs/me.md "ME and GE safety rules". gecycle and the gesig sampler stay off on the device.

Bounded waits + lighting A/B (2026-11-28, device, r103 route from dev_lq103_1127, frames 2400-2640, no probes):
- dev_safe103_1128 (GE waits bounded at 1 s, me_lock 300 ms, ME address guard, me_dead stops the worker first): swap
  interval 96.5 ms (lq103 with the sampler: 99.8), osd CPU 57.5 ms, GE wait 42.8 ms; 0 GE timeouts, 0 ME bad jobs.
- dev_nl103_1128 (+ genolight.txt: GE lighting off on every draw): 96.6 ms, CPU 59.4, GE wait 40.8. No gain: GE vertex
  lighting is not what the statics cost in r103.
- So the static cost is fill / texture (or vertex fetch). Pointers: the clipped parts (near the camera, big on screen) were
  38 of the 67 static ms with only ~10.7k verts a frame tested by the clipper; budget scale already 0.37. Next probes have to
  be plain render state (texture filter, texture in VRAM vs RAM, draw order), not new GE modes.

Texture filter probes and the mip filter default (2026-11-28, device, same r103 route, frames 2400-2640):
- dev_tn103_1128 (texnear.txt probe: model textures GU_NEAREST, wrong look): swap 86.2 ms (-10.3), GE wait 24.4. The
  texture sampling is a large part of the static GE cost.
- dev_mf103_1128 (mipf.txt: textures that carry mip levels sample them, GU_LINEAR_MIPMAP_NEAREST): 74.6 ms, GE wait 8.3.
- Made the default (nomipf.txt = old). dev_mfd103_1128 (default build): **73.6 ms (13.7 fps), CPU 66.6, GE wait 6.1**;
  dev_nmf103_1128 (nomipf.txt, same build): 96.5 ms, GE wait 37.1. -23 ms per frame. Picture: device frame 2500 of both
  runs, mean |diff| 0.80 / 255, 0.5 % of pixels differ by > 32 (distant minified texels: the GameCube samples its levels
  too). r103 is now CPU bound (CPU 66.6 ms). The converter-made levels for one-level CMPR textures (mip.txt) stay off.

r100 / r103 after the mip filter and the copy-target move (2026-11-28, device, cpusamp):
- dev_cp100_1128 (r100, title route, frames 6240-6600): **67.4 ms (15.0 fps)**, CPU 39.5, GE wait 26.9 (was 98.5 ms in
  dev_lq_1127). Profile flat: kernel/idle 41.6 %, clothTrans 2.0, ModelBatchDraw 1.6, MakeWeightPalette 1.6, ModelTrans 1.6.
- dev_cp103_1128 (r103, frames 2400-2640): 76.7 ms, CPU 67.3, GE wait 8.3. Top: HermiteInterpolation 2.7 % (~2 ms; the hot PCs
  are the first loads of each key stream: D-cache misses on the motion data), ModelBatchDraw 2.4, lights_select_new 2.4
  (litfast / lights_select_nat measured slower on 2026-11-27), natLightCompute 2.2, cAtariInfo::getPos 2.0 (already cached
  per body; the hot PCs are misses on the cache entry, m->ang and the part's world). The CPU time is spread over memory-bound game
  code; the next cuts are structural (lights on the ME, ESP data layout, GE skinning for nr_dyn), not local.

Step 5 analysis (2026-11-28, from dev_cp103_1128 cpusamp; nothing built):
- natLightCompute (720 samples, ~1.7 ms): 523 samples are first-touch loads of the model (pMod fields, State) and the light
  objects (Type, World, DispCol); natFade 15. The gather cannot run on the ME (dirty CPU lines, getNormal walks EmMgr / parts,
  pLog / setTrans side effects), and the math left after it is a few tenths of a ms: an ME job would net about zero.
- lights_select_new (797 samples, ~1.85 ms) is the better ME candidate (pure math on glue data), but its input is the draw-time
  gmodel x first-part box centre, and nb_lights_all runs at the first ModelBatchDraw (no CPU work to overlap with). Needs the
  centre at pack time plus an on-device compare mode (PPSSPP runs ME jobs inline) before any A/B.
- GE skinning for nr_dyn: r100 and r103 logs show "gx: dyn 0 (0 verts)" and 0 dyn parts left on the CPU path: nothing to cut there.
- Hermite / getPos: miss-bound (first loads of each key stream; getPos cache entry, m->ang, parts world). No documented Allegrex
  prefetch; the core is in-order, so a blocking fill gains nothing. Not tried without a guarded device probe.

ESP cost in r103 (2026-11-28, dev_cp103_1128 cpusamp, ~1800 samples = ~4 ms over all esp functions): CommonMove 249, espPrep 243,
EspTrans 216, espEmit 170, EspMove 129, ChannelCol 116, ESP_IsActive 107, cEsp48::move 82. cEsp is 0x150 bytes (stride in
EspArray); the per-slot flags EspMove / EspTrans / ESP_IsActive read (0x00-0x2C) are already in the first 1-2 lines, m_Shimmer_type
and the vptr share the 0xC0 line. Cheap safe cut not yet built: EspTrans tests m_pMod->be_flag (a model-line miss) before
m_Release_time == 0xFF (same esp line): swap the order. A packed hot array needs every writer of m_Pos / m_Ang / m_Size_* /
m_Tool_flg / colour (all effect classes) to update it: a multi-run job.

Perf round 3 (2026-11-28, agent-perf r3):
- Step 1 EspTrans reorder (esp.cpp): `m_Release_time == 0xFF` (same line as m_pMod) before `m_pMod->be_flag & 2`. Same result (no
  side effects). PPSSPP count on the r103 route (dev_cp103 input, frames ~2600-4080): ~450 live slots a frame, of which only 9-36 a
  frame are attached with m_Release_time != 0xFF, the only slots where the reorder skips the model-line load. Expected gain
  ~0.01 ms: rides along in every later binary, no own device run.
- Step 2 ESP hot array: not built. The same count: 0 live slots a frame are skipped before move() in EspMove (inactive 0) and 0
  before the trans function in EspTrans (the release skip never fires). Every live slot's whole object is touched by move(),
  CommonMove, espPrep and espEmit anyway, so a packed hot array of the slot-loop fields saves nothing; the ESP cost is per active
  slot (~450 x 0x150 bytes = 150 KB a pass, larger than the 16 KB D-cache, each pass misses again).

- Step 3 light pre-selection, built and REJECTED (device marker A/B in one binary, r103 route of dev_cp103_1128, frames 2400-2640;
  dev_r3c_1128 = control r2off c00091, dev_r3t_1128 = both new bits on, dev_r3p_1128 = pre-selection only, dev_r3h_1128 = light-hit
  copies only). The pre-selection ran gx.c's light selection for every batch model in trans.cpp nb_lights_all (keyed by the world centre
  of the first info's mesh box, taken at draw only when centre and mask were bit-equal; presv.txt check 0 bad, 0 miss, ~258 hits a
  frame in PPSSPP and on the device). Device: swap +0.95 ms, logged CPU +1.0 ms; RENDER SETUP I-miss -1252 a frame but D-miss +2691,
  D-writebacks +1315 (the 288-byte results written per model and read back). So lights_select_new is not I-cache bound enough for a
  pre-pass to pay (5 I-misses a call saved, not 28), and the ME variant would carry the same result traffic plus the job overhead:
  not built. Code removed.
- Light-hit copies (light.cpp setModel2, r2off 0x800000 = old): the per-frame light table (LTabEnt) also copies World and Radius, so
  lightHitCheckSphere / BBox read the table (16 B a light, contiguous) instead of two lines of each cLight per model; cylinder models
  keep the original. ltabv.txt also counts copies that differ from the live light: PPSSPP r100-r103 0 stale, 0 mismatches. Device
  dev_r3h vs dev_r3c: swap -0.32 ms, logged CPU 0.00 ms (in noise). Kept (no cost found, "every sliver").
- getPos cache entries aligned to 64 bytes (atariInfo.cpp; 40-byte entries straddled two lines in half the slots). Rides along.
- Light hot copies for natLightCompute, built and REJECTED: the table also copied Intensity, normal.x, DispCol, LitIndex, Type, and
  trans_lit natLightCompute filled types 0-2 from the copy (lightHot, index map by array offset; r2off 0x1000000 = old). PPSSPP ltabv
  0 stale. Device dev_r4t_1128 vs dev_r4c_1128 (r103, 2400-2640): swap +0.38 ms, logged CPU +0.10 (RENDER SETUP D-miss +118 a frame:
  the larger table and the index map cost more lines than the three cLight lines saved; compare_cpu warned "Workload differs"
  (clip work kept/new parts differ), so the +0.38 is soft, the D-miss rise is real). Code removed; the hit copies stay (also at the
  noise edge, CPU 0.00).
- Round-end r103 (dev_r4c_1128 control = kept state, frames 2400-2640): frame ~75.5 ms (77.4 / 73.6), osd CPU 67.2, GE wait 9.0
  (start of round: 76.7 / 67.3). r100 not run this round. The final source tree (lightHot removed) compiles but was not run:
  next agent: one PPSSPP smoke with ltabv.txt, then a fresh control baseline (layout changed; do not compare against r4c).
- Not done this round (next agent): step 4b/4c (Hermite keys compact, offline in conv.py: runtime conversion banned), step 5 trees
  (EmMgr.move top: HermiteInterpolation 568 samples, getPos 567, EmAtCheck 422 = O(N^2) getPos refresh, unsafe to cache;
  objTrans top: ModelTrans 409, lightHitCheckBBox 288, setModel2 224), step 6 r100 GE fill.

Perf round 3b (2026-11-28, GE-wait call sites, agent-perf r3):
- Instrumentation (gx.c, log line `gewait:` every 120 frames): CPU us/frame blocked per ge_wait site, the swap wait by prof
  phase tag, the vblank wait (VIWaitForRetrace) separately, and the GE tail after each frame-list close from the GE FINISH
  interrupt (sceGuSetCallback(GU_CALLBACK_FINISH); frame lists end with sceGuFinishId(1 + buffer)). No gesig sampler.
- Device r103 baseline dev_b103_1128 (frames 2400-2640): frame 78.4 / 74.5 ms (cadence), osd CPU 68.2-73.8, GE wait 5.2-8.6.
  gewait: swap_now 4.9-6.2 ms a frame, every other site 0, vsync 0; GE tail after close 5.0-6.3 ms (max 11.5); close ->
  next draw 0.11 ms; the swap wait is all at phase tag 0 (frame start, before RENDER SETUP's first draw).
- Cause: main.cpp's loop runs Render() (the OT built last frame) first, then the move phase, and closes the list only at
  Render_done after the move. Draws after the last kick (kick every 6 draws, and nothing past an ME job unfinished at that
  kick) reached the GE only at the close, then the next frame's first draw (0.1 ms later) waited for them: the GE tail did
  not overlap the move phase. So r103's GE wait is serialization, not a GE limit.
- Fix: kick_flush() at every glue_prof_mark (ProcessTickGet): stall address to everything emitted so far (ME-limited, as kick()),
  non-blocking. r2off 0x2000000 = off. PPSSPP r103 route: 0 timeouts, swap wait 4 us.
  Device A/B dev_k103t_1128 vs dev_k103c_1128 (control r2off 2000091): swap -0.00 ms, logged CPU -0.20 (noise; "Workload
  differs"); GE tail after close unchanged (6.5 vs 6.7 ms). Kept (neutral; the GE gets the work as early as possible).
- So the cause above is wrong. Device dev_s103_1128 samples the frame list state at every phase mark (17 a frame, sceGeListSync
  poll, in the gewait line): r103 frames 2280-2640: drawing 1887-2040 of 2040 samples, stalled 0-153 (r101 on the way: drawing
  1244, stalled 796, tail 0.1 ms). The GE is busy through the whole r103 frame (render emission and the move phase), so the
  ~5-9 ms swap wait is GE load, not serialization: r103 is GE bound too (GE busy ~ the 75-78 ms frame), with the CPU
  (68-75 ms) just behind it. Both must halve; the GE side is the static room geometry (GE split 2026-11-27: static models
  ~67 of ~92 ms before mipmaps). r100 (GE wait 26.9) is GE bound by the same token.
- r100 baseline dev_b100_1128 not taken: the title GE hang came back at frame 159 right after the first GXCopyTex (list state 2
  forever, as dev_mf100t_1128 / dev_sqrt1), with the copy target already moved; the bounded waits kept the PSP up (psplink fine).
  So the copy-target move is not the fix; the hang is intermittent (dev_cp100_1128 and dev_b103_1128 passed the title).
- Title GXCopyTex hang (2026-11-28 r3c): copy_make's clear sprite used 12-byte vertices (s16 u,v,x,y,z + pad) for
  TEXTURE_16BIT | VERTEX_16BIT, which the GE reads as 10 bytes: the second vertex was (0, CP_W), a zero-width sprite (the
  target never cleared). Fixed (10-byte struct). Device title route (dev_cp100 input + title.txt, frames to 1080) 5 runs in a
  row: 0 GE wait timeouts, copy made every run (logs build/run/dev_t100_1128_1..5.log). Before: dev_b100 hung at frame 159.
  The vertex fix is the only change; the link to the hang is not proven (intermittent), keep watching for "GE wait timeout".
- r103 CPU budget (dev_b103_1128 frame 2520 window, wall ms/frame from the prof line, sum 73.5 of a 78.4 ms frame): RENDER SETUP
  32.6 (of which the swap wait 6.2), EmMgr.move 14.4, objTrans 6.8, Player 6.6, ObjMgr.move 4.5, EspMove 3.4, EspTrans 2.5,
  CameraMove 1.4, ScenarioMove 0.5, TaskScheduler 0.4, CamCtrl 0.2, rest 0.5; ~4.9 unmarked (frame start: vsync loops,
  Render_before, PadRead). Kernel / interrupts (cpusamp dev_cp103: `<kernel/lib>` 13.8 % of samples, ~10 ms) sit inside these
  phases: 6-7 % of every tag, 96 % of tag 0 (the swap wait).
- PS2 (SLUS_211.34, reading only): `lui 0x7000` (scratchpad) users: At_poly_line_ck (27, the SAT line test), the motion key
  sampler after MotionGetState (21: per-joint key results in the scratchpad, then RotMatrixZXY), AppendModelOt (10),
  partsWorldCalc (2), PenClothMove3 (3). EmAtCheck has none; cEmMgr::move / emMove have no rate throttle; the only
  off-screen reduction is MotionMove's pose skip (already ported 2026-11-27). PSP scratchpad 0x10000-0x13FFF is usable in
  user mode (0x11000 code test, 0x13FF8 / 0x13FFC profiler words).

Movies (2026-11-27, dev_mov1_1127 title demo over host0): 60 fps presented during playback, decoder never late, 0 audio
underruns; RENDER SETUP 0.2 ms (one DXT1 quad), inflate + XOR on a thread.

ESP after steps 11-12 (dev_litc cpusamp, render tags): 1244 of 12915 samples = ~2.0 ms (was 2.9 by fnprof). Left: espPrep 443
samples (matrix setup; mostly D-misses on the scattered cEsp objects), espEmit 206, ChannelCol 137, ge_imm 100, EspGeColor 71.
Under 1.5 ms needs the effect objects packed (data layout of the effect system), not fewer calls.

Not built (2026-11-27): static-placement CALL path. In split view (GU_VIEW = camera, lights in world space, glue_lights_native) a static part already costs one GU_MODEL + one CALL of its prebuilt list; far statics are billboards (queue, step 8), the others cross a frustum plane (nr_clip_part on the CPU) or an LOD band, and their lights are per model (natLightCompute). Record/replay found ~6 eligible models a frame. Remaining Render cost is per-model fixed overhead (~136 models/frame) plus ~19 % kernel time (interrupts, audio: the ME takeover). Characters already CALL prebuilt skin packets per part (skin_packets.h).


Binary-change A/Bs carry code-layout noise (lsc build vs skev: +1.18 ms, the same code by marker: +0.75): new speedups get an r2off
bit and a marker A/B inside one binary. Render now ~19.2-19.9 ms (dev_lit 19.95; layout noise between binaries ~0.6 ms). Earlier: ~21.0 ms (bxc window 22.00 includes the box_test gain; skev 21.25).

Sub-budget to reach 10 ms (from the 2026-11-27 profile, 27.4 ms tree): characters/items table 11 ~13 ms -> 4, world table 17 ~7.5 -> 2.5
(sprites 6.75 -> 1.5), model table 13 ~5.4 -> 2, tables 16/18/19 ~3.4 -> 1.5.

GC model geometry strip (conv.py `--strip`, 2026-11-27): models drawn only through GE sidecars keep a 2-vertex bounding box
(getBoundingBox reads nVtx s16 positions only), their display lists cut to the 32-byte GEID stamp, normals and UV arrays dropped;
shape models (ResetShape reads vtxOrig) and CPU-skinned models are kept (`models by reason kept: shape 2`). Route files: 163 models,
2.72 MB cut (r101.das 9.16 -> 7.46 MB, em15.drs 7.61 -> 7.21 MB, pl00.drs 3.37 -> 3.04 MB, ss_oc112 0.55 -> 0.36 MB). Control
conversion is byte-identical to build/disc_snd. PPSSPP rapid route on build/disc_strip: GC arena heap h4 top 12746 -> 10645 KB
(2.1 MB free), frame 960 bit-identical. The heaps are not shrunk yet: that needs the whole disc stripped and the h4 peak of every room.

## Where the time goes (dev_81-83 era, device)

- ~37-38 ms CPU-attributed + ~4 ms GE wait per frame (old renderer). ~36 % memory-stall cycles, ~1.17 M I-cache and ~2.34 M D-cache
  misses per 2 s (`dev_82_counters.txt`).
- CPU sample shares (dev_81): sk_draw 5.6, box_test 3.7, MakeWeightPalette 3.6, C_MTXConcat 3.4, partsWorldCalc 2.8, setModel2 2.3,
  nr_draw 2.2, LightSetModel 2.1. Spread over rendering, animation, lighting, collision and memory traffic: no single culprit.
- Native branch: more native draws (16,464 parts/120 frames vs 9,720) cost more CPU submission and GE time. em15 has 8 RGBA tiles of
  1.12 MB total (bandwidth suspect, not proven). The next draw still waits for the previous GE frame.
- The game already broad-culls models via ordering-table spheres before commonScreenMat; the finer box cull is later.

## Implemented and kept

- 2026-11-27 kernel bucket = audio (device, rapid route, SAMP 840-1200, cadence mean of the 4 windows):
  - The hot kernel PC 0x88025e78 is the instruction after `mtic` in sceInterruptManager's resume-interrupts routine:
    the sampler's alarm is held while interrupts are off and fires there, so those samples are time spent with
    interrupts disabled. Other kernel PCs: 0x88000ee0 sysmem whole-dcache loop, 0x88023ad4 syscall dispatch,
    0x8802e870 threadman idle `halt`, 0x881754xx sceAudio_Driver's software channel mixer (it mixes every reserved
    channel in its interrupt). The cpusamp thread field is 0x80020064 (illegal context), not a thread id.
  - nosound.txt (dev_p8n vs dev_p8): kernel 15.0 % -> 7.4 % of samples, resume PC 2390 -> 709, cadence 61.5 -> 57.2 ms.
    Audio cost ~4.3 ms a frame of CPU: `__sceSasCore` ~0.5 ms per call independent of the voice count (16 voices: no
    change), 4 calls a frame at grain 256; the music feeder thread (float gain lerp with a divide per sample); the
    driver mixing two channels.
  - SAS grain 256 -> 1024 (dev_a1g vs dev_a1): cadence 62.35 -> 60.05 ms (-2.3 ms), logged CPU phases -3.2 ms/frame
    (compare_cpu.py). Default now 1024 (sound start quantised to
    23 ms). sas.txt "NV GRAIN" overrides (control "32 256"). 2048 (dev_a2g vs dev_a2): a further -0.4 ms, but 46 ms
    rounds (sound lag up to ~140 ms): not default, left for an ear test.
  - Music mixed into the SAS buffer, one audio channel, Q15 integer gain ramp (dev_a2 vs dev_a2m with musthread.txt =
    old feeder thread): cadence -0.18 ms, logged CPU -0.6 ms/frame, driver mixer samples 426 -> 314 (the ms are near the
    run-to-run noise; the change only removes work). Level stats every 8th / 16th block.
  - Big-lock hold timing (2 sceKernelGetSystemTimeLow per outermost lock) off unless locktime.txt (dev_a1 vs dev_a1c):
    cadence -0.09 ms, logged CPU -0.10 ms/frame (noise level; ~30 locks a frame on this route; removes 60 syscalls).
  - Total audio/lock work today: 62.5 -> 59.2 ms cadence on the rapid route. The audio stutter is NOT verified fixed
    (not reproducible on psplink); grain 1024 changes latency (sound start in 23 ms steps, ~46 ms output buffer). Left: `__sceSasCore` still ~1.4 ms per
    1024-sample call (resume PC 1945 vs 709 without sound): an own VAG mixer would remove it.
- 2026-11-27 PS2 off-screen pose skip (`motion.cpp` MotionMove, PS2 0x230270): enemies with `Mot_flag` 0x02000000 (set in the
  R0_Init of em10..em20 (shared em10.cpp), em21, em23, em24, em26-em29, as on PS2) skip partsMatCalc/blend/IK/world/hokan/double
  joints when camera distance >= 3000 and the frustum misses the sphere pos+(0,1000,0) r 1000; keyframe time still advances.
  Port additions: 0x00800000 = posed once (no skip before the first pose); ModelTrans returns for a still-off-screen stale model
  and poses it late (`MotionPoseNow`) if the camera moved it on screen; shadowModelTrans poses a stale caster first. Toggle
  `noposeskip.txt`. Log line `pose skip: N skipped, N full poses, N posed late, N stale drawn` (stale drawn must stay 0).
  Rapid route: ~1300 of ~2040 poses per 120 frames skipped, 0-10 late. Device A/B (dev_p7_1127 vs dev_p7c_1127 with
  noposeskip.txt, disc_stamp, heap 12544): OSD CPU 64.2/64.0/72.8/55.8 vs 68.2/68.3/77.0/58.7 ms (-3.6 ms), EmMgr.move
  16.5/15.4 vs 19.1/17.8 ms. Free mem on the rapid route with heap 12544: 606 KB. Not done: the PS2 0x00200000/0x00400000
  depth flag (rooms 0x400-0x404) and the PS2 byte +0x2FF reset.
- 2026-11-27 items after the pose skip (device dev_p8_1127 vs dev_p8c_1127 with lightpart.txt, rapid route, disc_stamp):
  - VFPU list (PS2 VU0): partsWorldCalc (concatScaledPart / C_MTXConcat), MakeWeightPalette and PSMTXConcat were already
    VFPU. EspCommonTrans: the 4 x ge_xf + uv loop replaced by `ge_unit_quad` (ge_imm.h, corner adds; host check vs the
    scalar loop max rel error 4.8e-7; old loop under `RE4_ESP_QUAD_REF`): 642 -> 580 samples. At_poly_line_ck_dir: the
    hot PCs are the poly / vertex / normal loads (cache misses), not arithmetic; no VFPU version. InverseKinematics 0.2 %,
    matBlend 0.2 %, MotionHokan 0.1 % after the pose skip: not done.
  - Lights once per model (gx.c lights_select_at, toggle lightpart.txt): no device change (OSD CPU 63.7/63.7/72.6/55.3 both);
    the cache already held per model for <= 4 lights. lights_select_new itself is 1.6 % (once per model: 8 lights,
    sqrt, divides). Gate 1 r100/r101 metrics unchanged.
  - em10SomebodyDamageNowCk: Ganado slots listed once per frame (em10.cpp): 142 -> 63 samples.
  - box_test: 45 of ~560 parts culled per frame on the device; the same test gives the LOD depth, so it was not dropped.
  - Kernel bucket 14.8 %: 2390 of 4850 kernel samples at one PC, 0x88025e78 (sceInterruptManager), as before. The sampler
    reads EPC in an alarm handler, so this is most likely time in other interrupt handlers (GE, vblank, USB/psplink),
    not syscalls from game code. Not resolved.
- Persistent VRAM texture uploads (`gx.c:vram_tex`, monotonic allocator reset after GE completion); native textures/CLUTs use the bounded VRAM cache with RAM fallback.
- Rigid unindexed 10-byte streams (flag 0x04), exact-bone-set skin batches, offline batch coalescing; defaults in `gemodel.py` (`GEMODEL_SKIN_BATCH_MODE=bone_set`, `GEMODEL_UNINDEXED=1`). Not whole-disc reconverted.
- Extra Slim eDRAM: `port/devtest/edram4` PRX gives 4 MB; the boot stub loads it from the game folder; falls back to 2 MB.
- Cached skin draw packets (immutable VTYPE/address/PRIM/RET per batch); `cachedlist.txt` cached CPU command writes; support-point culler.
- Opt-in probe: `gxdbg 0x20000000` skips EspTrans/EspgenTrans (effects).
- VFPU `C_MTXMultVec` (`sdkmath.c`), lazy weight matrices (`prep.py`), runtime GX FIFO capture compiled out.
- Rejected: VFPU palette blend (no gain), `novram.txt` (slower), triangle splitting for the guard band.

## Next steps

The plan then (orders of 2026-11-28). The list that stood here (native migration, ME skin job,
frame scheduling, dev_84) dates from 2026-11-21 and is superseded. Frame A/Bs run with `PROFMOD=none` (cpusamp adds ~20 ms).

## Reproduce a device run

```sh
PATH="$HOME/pspdev/bin:$PATH" make -C port/devtest/edram4 && cp port/devtest/edram4/edram4.prx build/edram4.prx   # once
python3 port/tools/build.py -j 10 && python3 port/tools/link.py                                                   # smoke in PPSSPP first
port/tools/device/snap.sh NEXT                      # unused name: snap.sh removes an existing destination; copies re4.elf too
SAMP0=2640 SAMP1=3240 port/tools/device/devrun.sh build/link/dev_NEXT
```

- Match `cachedlist.txt` / `gxdbg.txt` to the control build.
- Runner resets psplink before and after; one run at a time. **Never edit devrun.sh during a run.**
- Snapshots read `build/disc_act` (PS2 assets, link in `build/run/snap_tpl`; GC disc_snd deleted 2026-12-11). The frozen `build/disc_perf_*` sets were deleted 2026-11-20.
- Tools: `unindex_rigid.py` (needs explicit GESC key selectors), `cpusamp.py`. Test: `python3 -m unittest port.tools.checks.test_unindex_rigid`.

Sources: [optimisation guide](https://themriron2.github.io/psp-survival-guide/optimisation.html),
[GE performance](https://www.ppsspp.org/docs/development/psp-internals/ge-performance/),
[eDRAM sample](https://github.com/mcidclan/psp-undocumented-sorcery/tree/main/edram-0x400000).

## Short device iteration route (2026-11-21)

Use the normal game benchmark after a change passes PPSSPP. The short route uses
the same debug room and teleport as the long village script, with earlier menu
inputs. Its enemy state and camera timing differ from the long route, so compare
short runs with each other.

```sh
# On APFS: pin the asset inputs once before an A/B series.
cp -cR build/disc_snd build/disc_cpu_bench
FAST=1 port/tools/device/snap.sh cpu_control
ln -sfn ../../disc_cpu_bench build/link/dev_cpu_control/disc
FAST=1 port/tools/device/devrun.sh build/link/dev_cpu_control
```

The default short window is 1440–1800. Use `PROFMOD=none SAMP1=1680`
for a quick cadence check or `SAMP1=1920` to include a longer tail. The
default sampler leaves two full cache-counter windows after startup.
Use `RUN_LABEL=dev_cpu_control_repeat` to archive a rerun of an
existing snapshot under its own name. The runner keeps raw samples and
counters alongside the log and stops on the closing cadence record.

The trimmed input begins combat earlier and reached frame 1440 in 85
seconds on hardware, down from about 100 seconds. Use it for new matched
probes and compare its 1080–1440 windows against a control on the same
route. Set `FAST_INPUT=port/tools/device/input_village_quick.txt` when
creating and running the snapshots, with `FAST=1 SAMP0=1080 SAMP1=1440`
for the device comparison.

`FAST_INPUT=port/tools/device/input_village_rapid.txt` reaches the same
combat sequence two reporting windows earlier. Use `FAST=1 SAMP0=840
SAMP1=1200` for both snapshots. The measured run took 74 seconds
versus 84 seconds for the quick script. Each 120-frame shortening
matched combat work on the PSP and the PPSSPP screenshot after
aligning frames. To rerun an archived route, use the snapshot's own
`input.txt` as `FAST_INPUT` and its original frame window.

Make another snapshot from the same binary and point it at the same pinned
assets. `immtime.txt` enables the immediate/HUD draw timers (off by default since 2026-11-27: ~330 timer syscalls a frame);
`kick.txt` contains the GE batch interval (default 6). Change one switch per
run. With `scopeperf.txt` and the default hardware sampler, the log reports
sparse cycle, stall, and cache-miss samples for the skeleton pass, SAT line
walk, and native model draw. The hardware counters include activity from interrupts or other threads
during each sample.

```sh
python3 port/tools/device/compare_cpu.py --require-matched --require-counters build/run/dev_cpu_control.log build/run/dev_cpu_candidate.log
```

Compare matched work and swap time against a control rerun. The comparator drops
the first partial hardware-counter interval and flags differences in draw count.

Build the isolated matrix-layout benchmark when investigating skeletal data
packing. Run it between game sessions; it finishes without starting the game.

```sh
mkdir -p build/posebench
make -C build/posebench -f ../../port/devtest/posebench/Makefile
~/pspdev/bin/pspsh -n -e 'ldstart host0:/posebench/posebench.prx'
cat build/run/posebench.txt
```

### Skeleton caller and static visibility pilots

- `scopeperf.txt` records each `partsWorldCalc` call site. Resolve the return
  addresses using the matching snapshot ELF and the `text` base from the
  device runner. The helper defaults to the last three complete short windows.

  ```sh
  python3 port/tools/device/bone_callers.py build/run/dev_hokan_control.log \
      build/link/dev_hokan_control/re4.elf 0x0884A700
  ```

- `hokanscale.txt` tests replacing the pre-Hokan world traversal with
  accumulated scales for contiguous, parent-first skeletons. The final pose
  pass still runs. `hokanverify.txt` hashes resulting matrices and scales for
  emulator comparison. Keep the verification switch off for device timings.
  `posefuse.txt` tests combining local and world matrix updates for verified
  parent-first skeletons in `matUpdate`. Put the presented frame at which
  to enable it in the file. The short combat test uses 1320.
- `occstaticdry.txt` counts eligible rigid room objects rejected by the
  existing predicted-camera depth map. The ordering table and submitted
  geometry are preserved. Use `trisdump.txt` with a combat frame number to
  compare the dry-run flags with ID-frame pixel coverage (1 for character,
  2 for rigid room placement). The predicted view
  and proxy occluders make these results suitable for candidate selection.

#### 2026-11-27 fnprof sub-budget of Render (dev_fn5_1127, render files instrumented, frames 840-888; instrumented ms are ~3.7x real, use the shares)

| item | share of Render | real ms (x 19.4) | per call |
|---|--:|--:|---|
| ModelBatchDraw (pass D, 140 models) | 53 % | 10.4 | nr_draw 30 % (nr_setup_lighting 7 %, nr_submit_rigid 6 %, nr_bb_draw 4 %, nr_submit_skin 3 %, dl_matrices 2 %), NatModelRender 6.5 %, LightModelSend 4 %, nr_model_state 2.6 % |
| ModelBatchAdd (pass A) | 19 % | 3.7 | LightModelCompute 5.4 %, nr_cull_prepared 3.7 %, nr_prepare 1.6 % |
| EspCommonTrans (212 sprites) | 15 % | 2.9 | ge_imm 4.4 %, EspGeTex 1.6 %, ChannelCol 0.9 % |
| other ExecOt entries (ge_imm, tlut, shadows) | ~3 % | 0.6 | |

Every hot render function misses the I-cache on nearly every call (I-miss per call: lights_select_new 28, ge_lit_send 40, nr_draw 27,
natLightCompute 23, EspCommonTrans 19): the per-model code path is larger than the 16 KB I-cache. What gains is less code per model
or the same code run for many models in a row (step 7); code placement alone did not (steps -, layout).

Perf round 4, step 1 (2026-11-28, agent-perf r4): is the GE the limit? Device, one binary, toggles per snapshot. r103 = dev_cp103
input, frames 2400-2640; r100 = dev_cp100 input + title.txt, frames 6240-6600. New probe nostatic.txt (nr.h, render state only):
`1` no rigid model part drawn (static room geometry and rigid objects), `2` only the guard-band clipped parts drawn.

| run | room | toggle | frame (cadence) ms | osd CPU ms | GE wait ms | GE tail after close ms | list at marks drawing/stalled |
|---|---|---|---|---|---|---|---|
| dev_r4a103_1128 | r103 | none | 77.5 / 78.4 / 74.2 | 68.1-74.1 | 4.2-7.7 | 4.8-6.0 | 2040/0, 1901/139 |
| dev_r4b103_1128 | r103 | gebusy.txt | 90.2 / 92.4 / 85.6 | 59.4-66.1 | 23-29 | **25.6-26.9** | 2040/0 |
| dev_r4s103_1128 | r103 | nostatic 1 | 61.4 / 65.5 / 61.7 | 60.3-65.4 | 0.0 | 0.06 | 530/1510 |
| dev_r4u103_1128 | r103 | nostatic 2 | 66.9 / 70.8 / 65.9 | 65.1-71.1 | 0.0 | 0.06 | 520/1520 |
| dev_r4a100_1128 | r100 | none | 67.8 / 68.7 / 66.9 / 66.6 | 40.3-44.8 | 23-26 | 24.4-26.9 | 2040/0 |
| dev_r4b100_1128 | r100 | gebusy.txt | 97.9 / 99.3 / 96.8 / 96.7 | 35.2-37.2 | 61-63 | **61.8-62.7** | 0/2040 |
| dev_r4s100_1128 | r100 | nostatic 1 | 39.0 / 40.6 / 40.6 / 38.4 | 38.1-40.6 | 0.0-0.7 | 0.1-0.4 | 1743-1837/203-297 |

- gebusy: the GE gets the whole frame list at the close and the CPU then waits for it (swap wait = tail), so "GE tail after close"
  is the GE's busy time for one frame with the CPU idle: **r103 ~26 ms, r100 ~62 ms**.
- The list state at the phase marks is not a busy measure: with nostatic r100 the GE has < 1 ms of tail and no wait, yet the list
  reads "drawing" at 85-90 % of the marks (it reads drawing while parked at the stall address). The round-3b conclusion "r103 GE
  bound" from those samples is withdrawn.
- **r103 is CPU bound** (CPU 68-74 ms; GE ~26 ms alone). The 5-8 ms swap wait is the GE's tail after the close (work kicked late,
  and the GE slowed by bus contention while the CPU runs: it overlaps a 75 ms frame for 26 ms of own work). Static parts cost the
  frame 13 ms (nostatic 1: CPU -5 ms from contention and draw work, GE wait -6), clipped parts ~5 of it.
- **r100 is GE bound**: GE 62 ms alone, frame 67 ms, CPU 40-45. Without rigid parts the frame is 39-40 ms (CPU bound): the static
  geometry is ~27 ms of the r100 frame and most of its 62 ms of GE time.
- r100 GE composition (device gedump, dev_r4g100_1128, frames 6360-6480): 143k textured verts a frame: DXT1 77.2k, DXT3 (colour
  + mask pairs) 30.5k, T4 34.1k, T8 1.5k; unswizzled 107.9k, no mip levels 112.8k; GE reads a frame: vertices 1506 KB main RAM /
  669 KB eDRAM, lists 415 KB RAM, textures 204 KB RAM / 968 KB eDRAM (texture arena resident 346 KB); every model vertex blended
  (blend 0x32, the GameCube's default model blend).
- Blend probe dev_r4nb100_1128 (gebusy + gxdbg 2 = model blending off): GE 61.7-62.6 ms vs 61.8-62.7: blending costs the GE
  nothing measurable. Not pursued.
- Clipped parts (task question): split on the ME (nr_clip_part -> me_clip_submit, sublist CALLed after the job), ~11 parts a frame
  in r103 (1740 kept + 150 new triangles, indexed GU_TRIANGLES); they cost ~5 ms of the r103 frame (nostatic 2 vs 1).

Perf round 4, step 2 (2026-11-28, agent-perf r4): mipmapped room CMPR -> swizzled T4 (conv.py `T4_GCMIP`, now default on)
- Cause: conv.py made single-level 3D CMPR textures T4 but left every GX-mipmapped one (r100: 40 headers, 653 KB) DXT1. Now they
  take the same path (level 0 cmpr_t4 + t4_mips, header LOD bytes zeroed; texture.cpp binds models with mip=0, so lv stays 1).
- Quality: cmpr_t4 vs DXT1 decode, r100: mipped set mean PSNR 35.6 dB (1 of 31 under 30), the already shipped single-level set
  36.4 (6 of 39 under 30). PPSSPP frame 6400 r100, old vs new disc: PSNR 36.8 dB, 0.28 % of pixels differ by more than 16.
- PPSSPP gedump r100: DXT1 verts 77.2k -> 5.0k, T4 34.1k -> 106.3k, unswizzled 107.9k -> 35.7k (DXT3 pairs 30.5k unchanged).
- Device A/B (same prx, disc build/disc_t4g = clone of disc_snd + r100.das/.ge delta, PROFMOD=none, frames 6240-6600):
  | run | disc | frame ms | CPU ms | GE wait ms | GE tail after close (gebusy) |
  |---|---|---|---|---|---|
  | dev_r4n100_1128 / dev_r4gn100_1128 | disc_snd | 48.1 / 47.4 / 47.4 | 46.5-46.6 | 0.6-2.2 | 61.2-62.9 |
  | dev_r4t100_1128 / dev_r4gt100_1128 | disc_t4g | 48.0 / 47.4 / 47.4 | 46.5-46.6 | 0.6-2.0 | **36.5-38.3** |
  GE time -25 ms (-40 %). The normal frame does not move because r100 is CPU bound without the profiler (see next point).
- Profiler effect: with cpusamp (the default PROFMOD) the same r100 window ran 66-68 ms with GE wait 23-26 (dev_r4a100_1128);
  with PROFMOD=none it runs 47.4 ms, GE wait ~1 ms. cpusamp inflates r100 by ~20 ms, so the step-1 "r100 GE bound" reading
  came from the profiler. Frame A/Bs must use PROFMOD=none; r103 baselines (dev_r4a103) were taken with cpusamp too.
  Not explained: gebusy GE tail 62 ms > the 47 ms overlapped frame (holding kicks to the close may itself slow the GE).
- Not yet in build/disc_snd: the full pipeline (whole-disc conv.py, `--snd`, `--ps2`, gedup.py) must be rerun for every room;
  the A/B used a byte delta (scratchpad t4merge.py: data bytes where the new conversion differs + new sidecar keys, v3 .ge).
- Rejected: motion key reads as unaligned loads (FCC_F32 lwl/lwr; bit-exact on a host test): dev_r4m103_1128 vs dev_r4a103_1128,
  HermiteInterpolation 1018 vs 1000 samples, Fcc_get_data_011 209 vs 183, frame 78.8/77.8/74.1 vs 77.5/78.4/74.2. Reverted:
  the sampler is bound by D-misses on the key streams, not by instructions.

Perf round 5, step 0 (2026-11-28, agent-perf r5): profiler-off baselines on the old disc (build/disc_snd_bak1128 = disc_snd
before the reconvert), build 18:47, PROFMOD=none. r103 = dev_cp103 route without its SHOT line, frames 2400-2640; r100 = dev_cp100
route + title.txt, frames 6240-6600.

| run | room | toggle | frame (cadence) ms | osd CPU ms | GE wait ms | GE tail after close | RENDER SETUP ms |
|---|---|---|---|---|---|---|---|
| dev_b5o103_1128 | r103 | none | 77.6 / 76.5 / 74.3 | 67.9 | 5.6 | 6.5 | 32.3 |
| dev_b5og103_1128 | r103 | gebusy | 90.1 / 89.6 / 85.5 | 59.1 | 28.8 | **25.6** | |
| dev_b5o100_1128 | r100 | none | 67.8 / 67.3 / 66.5 / 66.5 | 39.8 | 26.4 | 27.0 | 46.5 |
| dev_b5o100r_1128 | r100 | none (repeat) | 67.9 / 67.3 / 66.6 / 66.6 | 40.0 | 26.3 | 27.0 | |
| dev_b5og100_1128 | r100 | gebusy | 98.0 / 97.4 / 96.6 / 96.6 | 35.0 | 61.3 | **61.8** | |

- **r100 is GE bound with the profiler off** (67 ms, GE alone 62 ms; reproduced twice). The round-4 run dev_r4n100_1128
  (47.4 ms, GE wait 0.6, RENDER SETUP 27.7) does not reproduce with the same workload (same tris, instances, eDRAM, disc); its
  cause is unknown (the snapshot folder is gone). Withdrawn: "cpusamp inflates r100 by ~20 ms". cpusamp costs r103 ~0
  (77.5 / 78.4 / 74.2 with it, dev_r4a103). So the T4_GCMIP GE gain (62 -> 37 ms) should show in the r100 frame.
- r103: CPU bound (CPU 68, GE alone 26).

Perf round 5, step 1 (2026-11-28): colour + mask pairs as swizzled T8 + 256 x 8888 CLUT (texconv.pair_t8, gemodel.texture_pair_t8,
gx_tex.h tex_bind_pair psm 5; conv.py `PAIR_T8`, default 1 since 2026-11-28 evening). Quality (port/tools/t8q.py, r100*): 23
pairs, 12 exact (<= 256 colours), mean 72.8 dB, min 36.6, 0 alpha-class errors (a > 0 stays > 0). A/B disc build/disc_t8b =
disc_snd_bak1128 + the T8 rows of st1/r100.das.ge (only the pair entries replaced). PPSSPP r100: DXT3 verts 30.5k -> 15.2k, T8
1.5k -> 16.9k (the other half of the pairs is in files outside st1/r100*).

| run | disc | frame ms | CPU | GE wait | GE tail (gebusy) |
|---|---|---|---|---|---|
| dev_c5100_1128 / dev_c5g100_1128 | bak | 68.2 / 67.7 / 66.9 / 66.9 | 40.6 | 26.1 | 61.8 |
| dev_t8b100_1128 / dev_t8bg100_1128 | t8b | 67.7 / 67.1 / 66.2 / 66.2 | 40.8 | 25.2 | 61.1 |

Kept: frame -0.6 ms, GE -0.65 ms with half the r100 pairs converted.

Perf round 5, step 2 (2026-11-28): T4 mip levels reach VRAM. Cause of PPSSPP's "no mip" T4 draws: the offline levels sit at
blob+68 (never 16-aligned) and vram_tex refused unaligned sources, so every T4 texture lost its levels. Fix (gx_tex.h):
vram_tex_any(src, size, unaligned_ok) does a CPU memcpy for t4_find; later a guard `!vt_imm` (the immediate path's VRAM ring
is reused and its GE copy needs an aligned src). PPSSPP r100: "VRAM full" 29 -> 0, no-mip verts 116k -> 85.8k (the rest is
DXT1 on the old disc). Device, old disc (bak), before the !vt_imm guard:

| run | frame ms | CPU | GE wait | GE tail (gebusy) |
|---|---|---|---|---|
| dev_c5100_1128 / c5g100 (control) | 68.2 / 67.7 / 66.9 / 66.9 | 40.6 | 26.1 | 61.8 |
| dev_mip100_1128 / mipg100 | 68.3 / 67.8 / 67.0 / 67.0 | 40.2 | 26.5 | 61.9 |
| dev_b5o103r_1128 (control repeat) | 77.5 / 76.4 / 74.1 | 67.8 | 5.5 | |
| dev_mip103_1128 | **froze**: log stops at the r102 load (em18.drs, frame ~1200), no exception, no hang: lines; devrun timed out, psplink reset fine | | | |

- Perf: neutral on r100 (+0.1 ms). Quality: mips back (less shimmer).
- **Open: the dev_mip103 freeze.** Suspect: t4_find in immediate mode sent an unaligned src to vram_imm's sceGuCopyImage and
  cached a pointer into the reused ring. The !vt_imm guard is built and linked (build/link) but NOT device-tested; the PPSSPP
  check of it is void (the reconvert was writing r102/r103 at the time). Next agent: PPSSPP r103 route, then one device
  run of r103 with the guard; if it freezes again, revert vram_tex_any(…, 1) in t4_find to vram_tex (no T4 mips) first.

Round 5 paused 2026-11-28 ~20:05 (maintainer). The whole-disc reconvert was stopped at st1/r103 (em, etc, font, op, ss and
st1 up to r103 done, no --snd pass yet); build/disc_snd was restored byte-for-byte from build/disc_snd_bak1128 (rsync check:
0 differences), so disc_snd = the pre-round-5 disc. To resume: rerun the full pipeline (conv.py whole disc, then
`conv.py disc1.gcm disc2.gcm --snd`, `--ps2 --only 'em/*'` into build/disc_ps2 and copy em/ over, then gedup.py); it now
writes T8 pairs (PAIR_T8=1 default). build/disc_snd_bak1128 is kept until a new disc is verified.

### November 28 follow-up on physical PSP

The six-file r100 staging rebuild reduced mean frame time by about 19 ms on the same title route and executable. The candidate windows averaged 47.99–48.88 ms. The delayed r103 billboard test, format-5 motion sampler and VFPU collision kernel remain experimental. See [the work order and hardware comparisons](perf-steps.md#independent-verification-november-28) for workload differences and acceptance decisions. The six-file result does not establish whole-disc compatibility.

### PS2 asset and native CPU checks, November 28

Fresh PS2 player and enemy imports on the 12 m / 25% village profile completed the r103 hardware route with audio enabled. Four 120-frame windows averaged 52.89 ms. Final character build captures are in build/run/dev_ps2chars30_final.log. The source imports converted 20 Leon models and 24 textures and 120 Ganado models and 155 textures. This establishes compatibility for these packages on this route.

Model submission now reuses the light origin for the second type-7 ordering-table entry when the first entry computed it. Enemy route-cache reset traverses the active works. The combined trial averaged 52.83 ms versus 52.72 ms previously; there is no measurable speedup. Separately, the clipped-rigid state batching marker saved zero calls throughout the tested route. The 12 m village profile submitted 120 billboard draws in 120 separate runs over each final 120-frame window.

On a separate r100 route with a fixed binary, the reference averaged 47.465 ms, the corrected PS2 room import averaged 47.485 ms, and the simplified PSP sidecar averaged 47.514 ms across four 120-frame windows. The simplified sidecar reduced its stored near/far triangle counts from 64,731/20,562 to 59,230/16,168. The measured camera still exceeded 30 ms in every interval. The standalone PS2 room importer preserves the original room's sound and all 314 existing GE sidecar entries and adds two. See [the source data and staging instructions](ps2_assets.md#placement-inventory-from-the-source-discs).

### Exact route and floor reuse, December 5

The PSP-2000 rapid village same-binary comparison used frames 840–1200, audio enabled and the experimental
ME jobs disabled. The exact caches averaged 16.90 ms in EmMgr.move versus 16.93 ms with both off. Mean
swap intervals were 43.86 and 43.84 ms. The caches served 691 of 2,434 nearest-waypoint calls and 148
of 10,048 floor queries in the last three counter windows. Player checkpoints and draw counts matched.
Clip output counts varied, and the cache-enabled run logged one late SFX interval. The caches are
opt-in via satcache.txt. A separate PSP smoke test verified the final marker.

The follow-up PC sample captured 12,646 samples tagged to the enemy phase. Excluding the kernel bucket
from the ranking, the largest entries included HermiteInterpolation (814), cAtariInfo::getPos (598),
EmAtCheck (570), and At_poly_line_ck_impl (569). espDeleteOne had 401 samples and EspLiveEach had 177.

### Indexed sprite deletion, December 5

The sprite pool maintains owner-hash bitmaps. Owner-specific deletion visits candidate slots in their
original ascending order and retains the exact owner and effect filters. Unowned queries still use
the live-slot scan; r2off.txt bit 0x08000000 disables the index and its maintenance for A/B.

PSP-2000, rapid route frames 840–1200, audio enabled and experimental ME jobs and SAT caches off:
EmMgr.move was 18.9 / 16.6 / 15.2 ms with the old scan and 17.9 / 15.9 / 14.6 ms with the index.
The means were 16.90 and 16.13 ms. Mean swap intervals were 43.69 and 43.45 ms. Draw counts and
player checkpoints matched, clip output counts varied, and both runs logged zero late SFX intervals.
The index stays enabled by default.

### Four-wide dynamic body collision rejection, December 6

`atbodybatch.txt` enables an experimental PSP VFPU rejection test for groups
of four sphere candidates in `EmAtCheck`. It reads current collision centers
and applies a conservative XZ bound. Box pairs and surviving sphere pairs
follow the original response order. The scan discards the rest of the batch
after any response call, which may move either model or their linked bodies.
The origin refresh and old-position passes retain their original order.
Put `2` in the marker to compare the VFPU and scalar masks on device and use
the scalar mask for rejection during the diagnostic.

The initial condition-register implementation produced incorrect masks on
PSP-2000 despite a matching PPSSPP combat image. Its benchmark is invalid.
The implementation now stores the four results of the VFPU comparison before
constructing the mask on the CPU.

The PSP-2000 diagnostic reported 131,072 masks checked with zero differences
for the stored-lane implementation. PPSSPP matched the frame-1000 combat
capture outside the profiling overlay and the logged gameplay checkpoints.

The same-binary PSP-2000 timing A/B over rapid village frames 840–1200
averaged 16.30 ms in EmMgr.move with the filter off and 16.43 ms with it
on. Swap intervals averaged 43.32 and 43.33 ms. Player checkpoints and draw
counts matched, and clip output counts varied. The VFPU filter stays opt-in.

### First device run on PS2-only assets, December 6

PSP-2000, rapid village route frames 840–1200, audio on, profiler off, same binary (build Dec 6 15:53) on two discs:
`build/disc_act` (PS2 rooms, characters, LIT; all rooms reconverted 12-06) and `build/disc_snd` (GC control).
Logs: build/run/dev_ps2_1206_noprof.log, dev_gc_1206_noprof.log; cpusamp runs dev_ps2_1206.out, dev_gc_1206.out.

| | PS2 disc | GC disc |
|---|---|---|
| swap interval (4 windows) | 81.3 / 81.4 / 81.3 / 80.4 ms | 53.0 / 55.1 / 45.2 / 38.8 ms (the last two in a lighter view: compare 840-960, 81 vs 53 ms) |
| RENDER SETUP | 33.3 ms | 10.8 ms |
| EmMgr.move | 25.4 ms | 14.5 ms |
| Player / objTrans | 6.7 / 4.5 ms | 3.5 / 2.4 ms |
| GE wait | 3.8–6.6 ms | 1.8–6.4 ms |
| partition free | 2525 KB | 477 KB |

The PS2 frame is CPU bound. Differences in the `nr:` line (per 120 frames):
- far billboards: PS2 0 draws (no bbbake data for PS2 rooms); GC 8162 draws replacing 14,854 tris/frame;
- clip: PS2 4320 parts, 5.4 M verts / 13.8 M idx tested; GC 1320 parts, 0.8 M / 2.8 M (`me_clip_run` shows on the CPU, 1.7 % of samples);
- textures: PS2 rooms use psm 3 (32-bit) and T4 without mips (~11k + 12k binds); GC T8 / T4 with mips;
- LOD budget scale 1.00 (PS2) vs 0.58 (GC); lod2 20000 vs 11604.
The player path differs after frame ~960 (GC turns to -13259 7812, PS2 stays near -13762 5746), so EmMgr.move is not a
like-for-like comparison. cpusamp extra on PS2: motionPose, partsWorldCalc, nb_mats, mus_mix (music mixed on the CPU).
Next: bbbake + clip/LOD sidecar data for PS2 rooms, CLUT4/8 + mips for PS2 textures (plan step 2).

Follow-ups the same day (PS2 disc, same route):
- Far billboards for PS2 rooms: `lod_export.py ps2 build/lod_ps2 '*r101.das'`, `PS2=1 viewpaths.py r101`,
  `PS2=1 BB_MESHES=build/lod_ps2 bbbake.py r101` (106 models), reconvert r101. Device dev_ps2bb_1206: 81.3 -> 76.0 ms,
  RENDER SETUP 33.3 -> 29.6 ms. Kept. The other rooms still need the three steps.
- SAT collision of r101 is the same on both discs (polygons, block tree, leaves, attribute words): not the EmMgr gap.
- cpusamp per phase: EmMgr.move has the same function mix on both discs; Player on PS2 adds motionPose and matBlend.
- ME clip ring: PS2 r101 clips ~36 parts a frame; the 32-job ring and 128 KB arena overflow (ring full ~1500-1800,
  arena full 300-540 per 120 frames), the rest is clipped on the CPU or drawn unclipped. Ring 64 + arena 512 KB
  (dev_ps2me_1206): 80 ms, EmMgr.move 25 -> 18 ms but RENDER SETUP 35 ms and GE wait 4.6 -> 15.2 ms (the GE waits on the
  ME); the PSP crashed after the measured window. Reverted. The fix is in the data: smaller PS2 room parts, fewer
  crossing the guard band.
- Part cells (ps2swap._cells, `PS2_CELL` mm, default 2000): PS2 room parts are split into one part per grid cell (by
  triangle centroid) at BIN build time. r101 PPSSPP clip work per 120 frames: none 5.4 M verts / 13.8 M idx, 4 m cells
  4.1 M / 10.9 M, 2 m cells 1.3 M / 3.4 M (display lists 364 -> 806). Device dev_ps2c2_1206 (with billboards):
  **76.0 -> 55.9 ms**; frame 960: RENDER SETUP 26.7, EmMgr.move 16.0 (was 25.1), Player 3.2 (was 6.6), GE wait 0.
  The CPU clip fallback slowed every phase, not only the render thread (cache and bus pressure). GC disc, same scene:
  53 ms. Kept; all PS2 rooms reconverted with billboards + cells the same day.
- T4 mip levels (gx_tex.h t4_find): the sidecar puts them at blob +68, never 16-aligned, so vram_tex refused them and
  every T4 bound one level (device census `4:N/0` on GC and PS2 discs). Now a 16-aligned RAM copy when VRAM does not
  take them (gxdbg 1000 = one level). Device dev_ps2mip_1206: no freeze, 1506 mip binds per 120 frames, frame time
  neutral (55.8 / 57.6 / 56.1 / 56.0 ms; CPU bound), one 173 ms interval in window 2 (first copies). Kept.
- PS2 32-bit textures (census psm 3, ~190 binds a frame): effect packs (soft_t4, EFF), not room models. They stay 8888
  (as T4 some effects were not drawn, 2026-12-05, cause not found).

### OSD triangle counter, December 6

The device OSD showed 150k-225k triangles a frame in r101 while the `nr:` line said ~32k. Cause: the ME-side static
`me_cursor` shared a cache line with CPU counters; the ME's stale write-back undid the per-frame reset of `me_st_tris`.
After `me_cursor` got its own line (dev_mecur): 38k (nr 32k + ME-clipped 6k), CPU 57 ms, GE wait 0. Triangle count is
not the bottleneck; CPU time is. Rule: every ME-written variable gets its own 64-byte line.

### RENDER SETUP split and kernel time, December 6 (device, r101 rapid route, 57 ms frame)

cpusamp tags 100 + OT type (trans_ot.cpp ExecOt): tag 111 world/props 15.9 ms, 117 effects 5.4 ms, 113 characters
4.9 ms, 116 1.4 ms; EmMgr.move 14.4 ms. Tag 111 is flat (no function above 10%): per part loop in nr_submit_rigid +
box_test ~2.5 ms (2 m cells raised the part count), clip path (nr_clip_part, me_clip_run on the CPU, guard planes)
~1.2 ms, the rest per instance (ModelBatchAdd/Draw, nb_mats, lights, nr_model_state, matrices).

Kernel samples (10.6%): 6.1% on one PC, sceInterruptManager right after `mtic` (interrupts back on): time spent in
calls / handlers with interrupts off, attributed there. Syscall counter (`RE4_SCCOUNT=1 link.py`, port/glue/sccount.c,
`sc:` log line): 620 calls a frame; CPU on the game thread ~2 ms: DcacheWritebackRange 183 calls 706 KB 0.65 ms,
SignalSema 8.5 calls 0.67 ms (wakes the sound thread), GeListUpdateStallAddr 39 0.16 ms, GetThreadId 105 0.19 ms.
The rest of the kernel share is interrupts (psplink USB included; absent on a memory-stick run).
Note: the generic wrapper returns int, so 64-bit returns (sceIoLseek) must not be wrapped.

Intermittent device crash at r101 load (hard freeze, no exception): 2 of ~8 runs on 12-06, both with the default
PROFMOD (nothing differs before SAMP0), with and without the me_cursor fix; memory with mips on = mips off. Open.

## World part loop: plane mask and packed part boxes, December 6

- `box_need_mask` (gx.c) tests a model's whole box once. A frustum plane the box is wholly inside (margin 1 unit) is left
  out of every part test (`box_test_mask`). r101 combat: ~520 parts/frame in the loop, ~1.3 of 6 tests skipped per part.
  A probe compared the old and the masked test on every part: identical cull and depth.
- `NrMesh.pbox` (nr.h): the part boxes packed per mesh (16 B a part). The loop read them through `m->ent[i]->h`, two
  dependent cache misses per part (cpusamp lines nr.h "e->h" and "h->bmin": ~300 samples).
- Device A/B (rapid route, frames 840-1200, cpusamp on, same PS2 data): dev_pbox vs control dev_mecur2.
  - nr_submit_rigid + box test: 892 vs 1433 samples (about -0.95 ms).
  - prof RENDER SETUP: 30.2 / 28.1 vs 31.5 / 29.2 ms (-1.2 ms).
  - osd CPU: 57.1-62.0 vs 56.9-62.0 ms (no visible change; dev_pbox also draws the 4 models the control lost to the heap).
- C heap 12544 -> 12800 KB (heap_kb.h): after the 19:01 PS2 reconvert, 4 GE sidecar reads (2.6-9 KB) ran out of memory
  on the device (dev_sc, dev_mecur2) and in PPSSPP; models were not drawn. dev_pbox: 0.

## SMD scenery merge, December 6

r101 combat drew 130 SMD (kind 2) model instances a frame; tag 111 costs ~90 us per instance on the device, flat over
ModelBatchAdd/Draw, lights, state and matrices. 100 of the 209 r101 works are PS2 room pieces no script can address
(WorkNo 0xFE), static, at the origin, one scale and TPL, one head / weight each. ps2body.merge_works (`PS2_MERGE`, default
24000 world units, <= 120 parts) merges them per grid cell into the first work's BIN; the others get WorkNo 0xFF (setObj
skips them) and their BINs are dropped. Vertex positions are brought to one shift (the largest the range allows).
All rooms: 1435 of 19987 works eligible (r101, r111, r400, r500, r504 ~100 each).

- PPSSPP r101: kind-2 instances 130 -> 65 a frame, 0 refused / sidecar failures, framebuffer shots at frames 900 / 1150
  equal to the unmerged room. +3k tris: the merged models have no billboards until viewpaths / bbbake run again.
- Device (dev_pbox build, r101 only merged, two runs): osd CPU 55.4-60.3 vs 57.0-61.9 ms (-1.6 ms), RENDER SETUP 27.4 /
  27.3 / 24.8 vs 31.0 / 30.1 / 28.0 ms (-3.4 ms), but EmMgr.move 17.2-17.7 vs 15.4 ms (+2.1 ms, both merged runs; PPSSPP
  unchanged). Every enemy function slows evenly; clip work is identical. Suspect: bus pressure from the +3k far triangles
  the GE fetches during the enemy phase. Full reconvert with billboard rebake started 21:00; measure again after it.

## Enemy IK off, December 7

`motion.cpp` MotionMove: enemies skip the IK pass (the unscaled `partsWorldCalc` + `InverseKinematics`, which queries
`SatMgr.getFloor` per foot). Leon (`pPL`, aiming arm) and the partner (`pSUB`) keep it; r2off 0x40000000 turns enemy IK
back on. Device, rapid route 840-1200, same binary, ABBA (dev_ikon, dev_ikoff, dev_ikoff2, dev_ikon2): EmMgr.move
17.5-17.7 -> 16.9-17.0 ms, frame CPU about -0.4 ms (OSD 56.0/60.4/56.3/56.6 vs 55.0/59.8/55.8/56.1). PPSSPP frames match.
Main value: the enemy pose no longer reads the collision world, so it can be computed as a batch job (ME / VFPU) apart
from the enemy logic (plan in STATE.md).


## Deferred enemy pose, December 7

r2off 0x10000000: on-screen enemies are posed in one batch after EmMgr.move (MotionPoseFlush) instead of inside
MotionMove. Device ABBA (dev_dfoff / dev_dfon, rapid route): +0.4 to +1.0 ms CPU, EmMgr.move 17.0 -> 17.35 ms. Off by
default. It is the hook for the ME pose job (STATE.md split plan step 3), not a CPU win on its own.


Update (2026-12-07, later): the IK-off result is void. Skipping IK left enemy legs pointing up (the motion stores
only the foot target; the leg angles come from ikCalc). IK runs again; enemies skip only the floor query
(SatMgr.getFloor). Device cost of that variant: not measured yet (STATE.md RESUME HERE).

Update (2026-12-11): code survey items N1-N9. In: N1 clip reservation trim
(also a correctness fix: parts drawn unclipped and sprites dropped when the CPU clip path filled the vertex pool), N2
writebacks over 16 KB as WritebackAll. Measured and dropped in PPSSPP / by earlier device data: GE BBOX part culling (the
rigid packet path it extends was +0.20 ms), sorting additive sprites (4 % of sprites are additive), C++ without
exceptions (.text identical), folding updateOldPos into the pose and once-per-frame EmAtCheck positions (not exact).
Task fibers deferred: ~4 task wakes a frame. Device A/B pending.

## r208: the GE's vertex work halves the CPU's render speed, December 19 (device)

Benchmark (stable, 4 windows within 0.4 ms): enemies off (debug menu), `ROOM 208 -125 4000 -2000 3.142`, walk 155 frames,
frames 2040-2400. Script: build/link/dev_r208_0/input.txt. 32,411 triangles, 134 instances (121 rigid), 636 part draws a frame.
Binary of 17:01 (dev_sweep2) unless noted; tag ms = cpusamp tag share x frame time.

| Run | Frame ms | Scenery tag 111 | 113 | 116 | 117 | EmMgr | Note |
|---|---:|---:|---:|---:|---:|---:|---|
| default | 43.9 | 20.0 | 2.4 | 3.3 | 2.8 | 4.2 | OSD CPU 46, GE wait 0 |
| `gebusy.txt` (GE starts at the frame end) | 47.9 | 9.5 | 0.9 | 1.2 | 1.2 | 3.4 | **OSD CPU 25.3, GE alone 21.7** |
| `nostatic.txt` 1 (no rigid parts sent) | 34.2 (vsync) | 8.2 | 1.1 | 1.3 | 1.6 | 4.1 | 7.7k triangles left |
| `nostatic.txt` 2 (clipped parts only) | 33.4 (vsync) | 10.9 | 1.3 | 1.2 | 1.6 | 3.7 | |
| `novram.txt` (textures from main RAM, 530 KB) | 43.2 | 19.5 | 2.3 | 1.9 | 2.6 | 5.0 | no change |
| new build, default | 42.7 | 19.8 | | | | | |
| new build, `wire.txt` (scenery as line strips) | 43.2 | 19.8 | | | | | no change; GE alone 23.2 |
| new build, `gebusy.txt` + `genolight.txt` | | | | | | | GE alone 22.0 vs 22.1: lighting free (switch not checked by screenshot) |

Findings:
1. **The CPU work of this frame is 25 ms; the frame is 44 ms.** Frame = CPU alone + ~0.86 x GE alone. While the GE runs, every
   render function is 2-3 x slower (nr_draw_run x 2.8, ModelBatchDraw x 2.6, dl_matrices x 3.1, kernel x 5.4); tight loops on
   cached data are not (box_test_mask x 1.2). So it is the cost of a cache miss that rises, not the code. The older rule
   "GE-only savings are useless while CPU bound" is wrong: a GE ms saved is ~0.86 ms of frame.
2. **The GE's time is vertex work, not pixels.** Scenery as wireframe (PSP screenshot build/run/psp_wire2.jpg: scenery is
   lines; carpet, glows, clipped parts and billboards stay filled): GE alone 23.2 ms, frame unchanged. GE lighting off: unchanged.
   Texture source (eDRAM or main RAM): unchanged. gedump per frame: 90,217 vertices for 32,411 triangles (2.8 a triangle):
   48,000 as triangle lists (1,742 prims), 42,041 as strips (411 prims); 22.7k of them skinned. GE reads from main RAM:
   vertices 1,270 KB, lists 316 KB, indices 125 KB (eDRAM: vertices 399 KB).
3. The per-part CPU emit is not the 9 ms it looked like (nostatic): that was the contention going away with the GE's load.
4. Water reflection: not a second room draw (r208.cpp setTexRender takes one effect; MirrorTrans 0).
5. Offline probe on r208 (gemodel.py, removed again): 76,990 vertices, 61,708 triangles, 147,354 indices drawn (2.39 a
   triangle; strips are only 20 % shorter than lists). Vertices are already unique; welding equal position + texcoord with
   any colour / normal tolerance gives at most -7 % indices. The meshes are fragmented (1.25 vertices a triangle), so the
   greedy stripifier ends a strip after ~3 triangles. Welding is not the lever.

Vertices from eDRAM (2026-12-22, `gx/geometry_residency.inl`): they are cheaper for the CPU: RENDER SETUP 16.9 -> 15.3 ms in the village.
Not tested: a run with fewer vertices and the same CPU work (far level forced, `meshlvl.txt`).

Levers this points to, none built: fewer GE vertices a frame (what breaks the PS2 strips in the converter: the 70 % near
decimation, the 2 m clip cells, the guard split; the PS2 source strips are ~8 triangles = ~1.5 indices a triangle); skinned
batches as strips (gx_dl.h draws them as lists); a stronger far level (19.6k of the 32k triangles are level 2 here); and
running the GE while the CPU does work that misses little.

Tool fix kept: `wire.txt` now also covers the native renderer's rigid draws (nr.h), it only reached skinned models before.

## Scenery and skins as sequential separate strips, December 19 (device)

Cause of most of the GE vertex load above: the PS2 scenery (baked colours, GeHead col 2) was drawn **indexed** from main RAM (~190 ns a
vertex against ~40 sequential, gebench 2026-11-19) and its short strips were joined with repeated indices (2.4-2.6 fetches a triangle).
The November fix (unindexed streams) never covered entries with vertex colours.

r208 benchmark (`build/link/dev_r208_0/input.txt`, enemies off, 32,411 triangles), swap means of frames 2281 / 2401:

| Build | ms | Note |
|---|---|---|
| dev_split0, joined indexed strips | 43.9 / 41.6 | control |
| dev_split1, the same strips without joins (still indexed) | 41.3 / 39.3 | one PRIM word per strip, the GE reads on after a PRIM |
| dev_stream1, the same strips as sequential vertices | **33.7 / 33.7** | at the 30 fps cap; real cost is lower |

Now offline: `port/tools/strips.py`, called by `cliptab.py` (whole disc 99 s). Scenery 2.57 -> 1.81 vertices a triangle, skinned 3.00 -> 1.82;
ge.pak 694 -> 560 MB; mesh memory of r208 -839 KB, r101 -967 KB, pl00 -128 KB, em10 -462 KB (files, not resident peaks). Runtime: `gx_dl.h` dl_fill (GeHead small
bit 2; SkHead.strips), `nr.h` nr_part (e->scn). First probe hung the GE: nr_plain repointed a col 1 model's vertices to the
colourless copy; col 2 entries are never drawn colourless (NR_VCOL), so only they use the scenery form.
Old discs still load (both forms are read). Test disc: `build/disc_s2` = disc_amb + this pass. Skinned strips not measured yet.

Offline form on the PSP (dev_s2, disc_s2): r208 benchmark 33.5 / 33.6 ms. Room sweep with enemies (dev_s2w, build/run/sweep_s2, 10 rooms, 0 hangs; r209
hung or crashed in the old sweep), same camera at the spawn, old -> new CPU ms: r201 39.3 -> 33.3 (cap), r205 42.0 -> 37.2. r219 holds 30 fps with 49,700
triangles. Still over: r208 with enemies 49-57, r205 37-44, r209 39-44, r10d 41-44 in places, r224 35-38, r31c 35-45, r101 34-41.


## Enemy poses on the Media Engine, December 21

`mepose.txt` + `r2off.txt` 10000091 (STATE.md split plan step 3). The ME runs the game's own pose code, not a rewrite:
build.py `me_pose` compiles motion.cpp, model.cpp, ik.cpp, math_sub.cpp and src/psp/me_pose_math.cpp a second time with
`RE4_ME_POSE`, keeps what `MotionPoseBatch` reaches (15 KB) and renames every function `me_X`. The build stops on a VFPU
instruction, a syscall or a call out of the copy; report in build/me_pose.txt (reads 7 game variables, writes none, no
statics, no indirect calls). me_pose_math.cpp: the SDK's C matrix / quaternion code and Cephes sin / cos / acos.

Protocol (motion.cpp MotionPoseFlush, me.c me_pose_*, me_task.c ME_JOB_POSE): the ME gets deferred enemies with no
blend motion, no hokan, parts in one parent-first array, root on the model, and no 64-byte line in common with a model
the CPU poses meanwhile. CPU: sceKernelDcacheWritebackAll, kick, pose its own, spin until done (100 ms bound, then
me_dead and CPU pose), sceKernelDcacheInvalidateRange over the ME models. ME: WritebackInvalidateAll before and after.
The CPU cannot run other game code while it waits: the next phases read and write the same enemies.

PSP-2000, fast village route, frames 1440-1800, PROFMOD=none, prof EmMgr.move (mean of 3 lines), each run twice or more:

| Run | EmMgr.move | ME / CPU poses per 600 frames | CPU wait at the join |
|---|---|---|---|
| control (mp_ctl1-3) | 5.33 ms | - | - |
| deferral only (mp_def1) | 5.40 | - | - |
| ME takes half the parts (dev_mp_me, mp_me2, mp_me3) | 5.53-5.57 | 1293 / 2017 | 210 us a frame |
| ME takes a quarter (mp_q1, mp_q2) | 5.43-5.47 | 807 / 2503 | 50 us a frame |

No gain: +0.1 to +0.2 ms. 0 ME bad jobs, 0 timeouts, no freeze in 6 runs; one PSP screenshot (build/run/psp_mepose1.jpg)
shows whole enemies. Why: the route defers only ~5.5 poses a frame (223 of 3310 kept back for hokan, ~300 for a shared
line), the ME is the slower processor for this code (no VFPU, software sin / cos, every model line a miss), and the
cache hand-over costs the CPU more than the 1.3-2.2 poses it gives away. Off by default. It would need a scene with
many more on-screen enemies, or the key decode (MotionMoveCore, the D-miss part) in the batch, to pay.


## Ganado cap off, occlusion culling on, December 21

Big boss's order. Defaults changed: the 6-Ganado cap (em_set.cpp EmCap*) is off (`enemyoff.txt` 10 = cap again), runtime
occlusion culling of characters (occl.c) was on for these runs (`nooccl.txt` = off; only r101 has an occluder file).
Later the same day big boss turned it off again after the numbers below: default off, `occl.txt` = on, the hang fix stays.

Occlusion had rotted: with it on the PSP drew garbage triangles and the GE hung at the first village frame (dev_e_new,
`GE wait timeout` at frame 277; hang dump: the GE inside frame_clear's vertex block, executing data). The pass sat at
the list head and does two block transfers; after a transfer the PSP's GE runs past the released stall address (the
map-freeze fault of 2026-12-19, still unexplained) into commands the CPU had not written. Fix: occl_pass is the last
thing in the frame's list (frame_end / frame_end_nowait), occl_frame_end runs at the next frame_begin after the wait
for the GE. The hang dump now also prints the commands before each GE return address and at the pc.

PSP-2000, fast village route, frames 1440-1800, PROFMOD=none (prof = mean of 3 lines, ms; swap = the first three
120-frame windows, ms):

| Run | Active Ganados | EmMgr.move | RENDER SETUP | ge wait | swap interval |
|---|---|---|---|---|---|
| old default: cap, no occlusion (e_old1) | 6 (6 parked) | 5.40 | 14.27 | 0.0 | 35.1 / 33.4 / 34.2 |
| cap off, no occlusion (e_noocc1, 2) | 12 | 8.87-8.90 | 14.27 | 0.0 | 37.0 / 37.0 / 36.1 |
| new default: cap off, occlusion (e_new1, 2) | 12 | 8.90 | 16.20 | 1.8 | 40.0 / 40.7 / 38.2 |
| new default + mepose.txt (e_me1, 2) | 12 | 8.97-9.00 | 15.83-15.93 | 1.7-1.8 | 40.0 / 40.0 / 37.6 |

- Cap off: +3.5 ms in EmMgr.move, the route drops from 30 fps to about 27.
- Occlusion: +1.9 ms RENDER SETUP, +0.3 objTrans, +1.8 GE wait (the 5338 occluder triangles now run at the list end,
  where the CPU waits for the GE) and it hides 1-3 of 17-25 tested characters a frame: about 3-4 ms lost, 25 fps.
- ME poses with 12 Ganados: still ~5.7 deferred poses a frame (the others are off screen and skipped), 902 of 3418 on
  the ME, wait 100 us. EmMgr.move +0.1, RENDER SETUP -0.3, swap -0.0 to -0.6: no clear gain. Off by default.


## Where the village's slow frames come from, December 23

Tools (test only): `frametrace.txt` records every presented frame (gx/frame_trace.inl, reader port/tools/debug/frame_trace.py);
`route.txt` lets Leon run a way with the stick (compat.cpp re4_test_walk, made by port/tools/device/route.py from the floor
collision); port/tools/device/route_run.sh does one run, `SAMP=frame` adds the PC sampler for 20 s. Two runs of the same route put Leon on the same
places at the same frames, so they can be compared window by window.

r101, 228 m through the whole village, PSP-2000 at ~387 MHz: 28.1 fps, 13 % of the frames slow (three vertical blanks). They are not
spread out: the outskirts hold 30, the village centre (x 3000 to 15000, z -3000 to 8000) runs at 23 to 25 fps for as long as Leon is there,
and the house at (-6000, -9000) at 25 to 26.

| ms a frame, village centre | |
|---|--:|
| RENDER SETUP | 13.5 in good, 17.4 in slow frames |
| EmMgr.move (12 Ganados and 5 others active) | 10.4 / 12.4 |
| Player | 4 |
| objTrans | 2 / 3 |
| everything else on the CPU | about 6 |
| waiting for the GE | 0.6 |
| CPU with the GE held back (`gebusy.txt`) | 33 to 36 |
| GE alone | 21 to 26 |

- The CPU alone is over the budget in the centre: about 7 ms have to go. The GE costs another 4 ms through the shared memory bus.
- **Occlusion culling is not the cause outdoors.** The scenery tests are off there on purpose (they start when a frame waits over 3 ms for the
  GE, which never happens). Forced on (`occlforce.txt`) they take away 1000 to 2000 of 25000 triangles in the centre and cost 1 to 2 ms:
  23.5 instead of 24.6 fps. Only at the house they hide a third of the triangles, for no gain in time.
- Single long frames (48 to 54 ms) are display lists read from the sidecars: 13 to 21 in one frame when new models come into view.
- Leon is 5300 triangles in 9 draws in every frame, 10400 when the near pass draws him a second time (camera against a wall).
- Enemy logic, function by function: key decoding (Hermite, Fcc) about 14 %, the rest of the pose 20 %, lines against the collision
  world 18 %, body against body 13 %. **12 of the 17 characters are off screen a frame; MotionMove decodes all their keys and then throws
  the pose away** (the pose skip starts after MotionMoveCore). Next step: advance the time only, decode when the pose is needed.
- What was left after that (frames of 60 to 120 ms with an idle CPU) was a file open on every sound request, see devlog.md, December 23.
- **How to find a cost in the GE** (r514, December 23): `genolight.txt`, `texnear.txt` and `texprobe.txt` one by one while Leon stands still. If none
  explains it, draw one more model every three frames and read the GE wait over the count. Cost that follows the pixels and
  not the triangles is the texture cache: bind every texture as 16x16 once and compare.
- An instrumented build (`RE4_FNPROF=1`) hangs when it starts the Media Engine, and the reset after that froze the PSP. Do not run one on
  the PSP before that is understood. spot.sh now refuses to start after a hang (`build/run/psp_stuck`).

## Switches and dead ends of December 14 to 16

Kept from the notes of that week (PSP-2000, village route, ms a frame). Each file holds a hex number, a set bit = the old path.

| File | Bits |
|---|---|
| `fxoff.txt` | 1 cosmetic effect ids created again, 2 feathers and ash at full density, 4 no sprite cap, 8 effects use the game's random numbers again (changes the fight, so comparisons fail), FF00 the cap (0 = 160) |
| `meoff.txt` | 1 sound mixed only between job batches, 4 clip inputs not published early, 800 clip jobs on the CPU; 100, 200, 400 measurements only |
| `kernoff.txt` | 1 music decoder polls every 3 ms, 2 libc lock with kernel calls, 4 sound through the firmware's mixer, 8 thread priorities asked for |
| `smalloff.txt` | 1 jacket at 30 Hz, 4 music on the CPU, 8 trigger areas every frame, 10 bone boxes without occlusion, 40 no area link table |
| `worldoff.txt` | 1 small clip ring, 2 no draw distance under fog, 4 and 8 never built; a second number sets the distance |

Worth it: sound through the SRC channel -0.9, the music decoder on a semaphore -0.3, clip jobs all on the ME -0.5, draw distance 18 m instead
of the fog's end -8.8, -O2 for the modules -0.2, music on the ME -0.2, effect cuts -0.5.

Not worth it, with the reason:
- Skin palette, collision, routes and effects on the ME: at most 0.2 to 0.35 each. The ME has no VFPU (a matrix blend takes 5 times as long as on
  the CPU), collision answers are needed at once, and the copies cost what the work saves. The ME was 16 to 21 % busy.
- Fewer texture binds for 2D and effects (replay cache, address hints, grouping sprites that do not overlap): each 0.1 to 0.2 slower. All binds
  together cost 1.0; it is cache misses, not work.
- Sorting additive sprites (4 % qualify), collision positions once a frame, folding `updateOldPos` into the pose (other models read the old
  position), `-fno-exceptions`, a whole-model draw packet (+0.2): dropped.
- Game tasks as fibers: at most 0.2 left after the changes above, with a deadlock risk.
- Jacket at 15 Hz, trigger areas at 15 Hz: no gain.

One kernel call costs 0.3 to 0.5 us, a thread switch about 7, writing back the whole data cache 9 (1 KB alone 1.5). PSPLink itself costs next to
nothing. Compare only runs of the same binary: another code layout alone moves a frame by up to 0.7.

## How the PS2 does it (read from its program, November 27)

### Poses off the screen

Source: `build/ps2/iso/SLUS_211.34` (stripped ELF, but it carries a name table: 12-byte entries {name ptr, address, hash},
~6800 mangled names, e.g. `move__6cEmMgr` = 0x1BAF90). Enemy code is in SN Systems `SNR2` overlays inside
`DATA/BIO4DAT.AFS` (em10 = AFS entry 422), also with names.

- `cEmMgr::move` and `emMove` are the same as on GameCube: no distance or rate throttle in the loop.
- `MotionMove` (PS2 0x230270, 2880 B vs GC 2140 B) adds a visibility test when `Motion.Mot_flag & 0x02000000`:
  visible if camera distance < 3000, else a VU0 frustum test of a sphere at pos + (0, 1000, 0), r 1000
  (`CameraViewFrustumPtr` + `collision_sphere_hexahedron`; a camera-space z test in one special mode).
- Not visible: it still runs `MotionMoveCore` + `MotionSequenceCtrl` (keyframe time advances), sets
  `Mot_flag |= 0x00100000` (pose stale) and returns. Skipped: `partsMatCalc`, blend motion, IK, `partsWorldCalc`, hokan,
  double joints. Next visible frame: the stale bit is cleared and byte +0x2FF (PS2 offset) zeroed, then the full pose runs.
- `Mot_flag & 0x00200000`: camera-space depth below -10000 sets `0x00400000`; rooms 0x400-0x404 set it for non-player models.
- em10 (village Ganados) sets `Mot_flag |= 0x02200000` at two places (overlay offsets 0x6970, 0x17170). GC em10 does not.
- All SNR2 overlays in BIO4DAT.AFS scanned (`lui` with bit 0x200 + `sw ..,0x2E0`) on 2026-11-27. Modules that set it:
  em10 GANADO (every stage copy; 444 KB and 676 KB builds, 3 sites each), em21 DOG, em23 CROW, em24 SNAKE S, em26 COW,
  em27 BLACKBASS, em28 CHICKEN, em29 BAT (one `|= 0x02200000` each). Not set: em09, em18, em22, em25, em2a-em3f
  (bosses, El Gigante, insects, Saddler, Regenerator, Armor, Truck, Helicopter), em4e, the player/partner (main ELF).
  So PS2 culls the crowd and animal enemies, never bosses or the player.
- Port: add the same test and early return to `decomp/src/game/motion.cpp` MotionMove and the flag set in the modules above. The GC field is
  `Motion.Mot_flag` (cModel 0x1D8 + 0x44); bits 20-25 are unused on GC. Use the VFPU/existing frustum for the sphere test.

### Other hot functions vs PS2 (2026-11-27)

- Main ELF callers of the visibility tests (`CameraViewFrustumPtr`, `collision_sphere_hexahedron`, `InScreenCheck`): only
  `MotionMove` is new on PS2. No other hot function gained a cull or early out.
- Same logic as GC: `cEmMgr::move`, `emMove`, `getPartsPtr` (array with be_flag 0x2000, else list walk), `EmAtCheck`,
  `hitCheck2`, `lineOverlap`, `MotionMoveCore`, `partsMatCalc`, `updateOldPos`.
- Vectorised on PS2 (VU0 macro instructions / total): `partsWorldCalc` 143/492, `MakeWeightPalette` 129/1180 (other signature:
  writes 3x3 palettes for VU1), `At_poly_line_ck` 85/348, `InverseKinematics` 84/894, `MotionHokan` 63/460, `matBlend` 56/306,
  `PSMTXConcat` 28/30, `EspCommonTrans` 26/950. These are the VFPU targets (user step 8); our versions are scalar.
- Our `walkLineBlocks` / `At_poly_line_ck_dir` are port restructurings of the SAT line test: compare against PS2
  `At_poly_line_ck` + `hitCheck3`, not 1:1.

### Render and lighting vs PS2 (2026-11-27)

- PS2 render is its own file (`ps2trans.cpp`): `Trans` -> `AppendModelOt(cModel*)` (one model-level OT sort by sphere,
  7x `PSMTXMultVecSR`, no per-part culling) -> `InsertPacket(cModel*)`: one `PSMTXConcat`, `calc_src_col` (lighting),
  `TexBlend`, `specular_setup`, `BuildTex`, then DMA packets. Per-part matrices, skinning and clipping run on VU1
  (`PS2SET::clip_matrix` once per frame). No per-part CPU work at draw time.
- Port per-part CPU work with no PS2 counterpart: `box_test` (1.5 %), per-part `lights_select_new` (1.6 %) +
  `ge_lit_send` (1.1 %), `ModelBatchDraw`/`ModelBatchAdd`/`nr_draw` (4 %), `dl_matrices`/`GXLoadPosMtxImm` (1.4 %).
- Lighting: PS2 `LightSetModel` runs once per model (from `calc_src_col`), picks lights by `GetDistance3` to the model.
  The port selects up to 4 lights per part box. Do it once per model like PS2 (rigid room parts: once per placement).
- `EspMove`: same logic as GC (PS2 drops only the debug counters).
- `em10SomebodyDamageNowCk` (0.9 %): every Ganado scans the whole EmMgr array each call (n^2 over all works, cache misses
  on every cEm). Same in the GC source; cheap fix: build the list of damaged/dying Ganados once per frame, scan that.

### PS2 skinning (2026-11-27)

- `InsertPacketSS(cModel*)` (13 KB, the skinned-model packet builder) calls `MakeWeightPalette(const WEIGHT*, cModel*, n,
  out)` once per model. For each of the n palette entries (one per distinct weight combination in the mesh) it zeroes a
  4x4 and, for each bone in the entry (`WEIGHT` byte 3 = count, bytes 0.. = part index, bytes 4.. = weight in %, x 0.01):
  `M = View (pG+0xC0) x partWorld (part+0x10) x invBind (part+0x120)`, then `entry += w x M`. All 4x4 on VU0 macro
  (`vmulax/vmadday/vmaddaz/vmaddw`), 64-byte entries.
- So the CPU pre-blends one model-view matrix per weight combination (`MakeWeightPalette` has one caller,
  `InsertPacketSS`). VU1 still has a per-vertex blend loop (next section), so plain parts can send bone matrices unblended.
- GE analogue: one draw per palette entry with `GU_MODEL` = the pre-blended matrix and no weights in the vertex (option A,
  generalised to multi-bone vertices by pre-blending per combination offline-indexed). Trade: more draws/matrix uploads,
  GE does 1 matrix per vertex instead of up to 8 weighted. Compare against the current bone-set batches (step 5).

### PS2 VU1 microcode (2026-11-27)

Decoded with a small VU disassembler (scratchpad `vudis.py`; binutils has no VU micro mode). `VIF1Vu1SetMpg` picks one
of 15 programs from the table at 0x326DA8 (`ps2_draw_{normal,para1,para2,pnt3,pnt4,para1pnt1,para1s,para2s,
specular_para1s,specular_para2s,specular_pr1pn1,sscrn,r20eorg}_display_list`, ~1400-1700 VU instructions each). The
variant is chosen by `cLightMgr::setEnv`: they differ in the light setup (parallel/point counts, specular, screen effects),
not in the transform. `normal` (0x3385f0) per vertex:

1. Input: 3 qwords per vertex, all integers: position xyz (scaled by a per-batch float), normal xyz (x 1/127), UV (x 1/256).
   Position `.w` = offset of a weight record in the same VU buffer (records are shared by vertices).
2. Weight record: indices (up to 3, `.w` = count) + float weights. Loop: `M += w_i x Palette[vi5 + idx_i]` (4x4,
   `mr32` rotates to the next index/weight). Palette and constants are double-buffered at VU qword 667 / 742.
3. `pos = M x p`, `normal = M3x3 x n`, then view-proj (VU qwords 0-3) and a clip matrix (4-7) + `clipw` per vertex.
4. Lighting per vertex: 4 point lights (`erleng`/`rsqrt` = 1/distance, attenuation, N.L clamped by `max 0`) + ambient.
5. `ftoi4` to GS 12.4 fixed point, store to an output buffer, `xgkick` per batch (`xtop` double buffering).

All 8 checked variants have the same blend loop (r20eorg has none: unskinned effect program). So the PS2 per-vertex work is
exactly what the GE does in hardware: weighted bones (GE: up to 8 per vertex), 4 lights with attenuation, clip, project.

GE analogue (what the port should do):
- Send per-part bone matrices once per model and let the GE weight them (`GU_WEIGHTS`, `sceGuBoneMatrix`). No CPU
  pre-blend: the GE blend is free, the PS2 needed `MakeWeightPalette` only because VU1 memory is small.
- Bake the inverse bind matrix into the vertex data offline (vertices stored in bone space). Then bone matrix = part world
  matrix from `partsWorldCalc` as is: zero per-frame concat (PS2 does View x World x invBind per bone per frame).
- View goes in `GU_VIEW` once per frame, not into every bone matrix.
- Lights: up to 4 GE lights per model (PS2: one `LightSetModel` per model), set once per model, not per part.

### PS2 filters, memory, kernel bucket (2026-11-27)

- PS2 filters (`ps2_Bio4_Prog_filter.cpp`): `FILTER::copy_frame/copy_screen/paint_over/ga_convert/depth_map/trans_clut`,
  `FILTER00` contrast/spread/blur, `FILTER01` bokashi (blur, DOF by camera Z), `FILTER03` glare. All GS work: the
  frame and Z buffers sit in GS VRAM and are re-read as textures in another pixel format; a channel is pulled out with a
  CLUT (`ga_convert` = colour channel to alpha, `depth_map` = Z bytes through a CLUT). No CPU pixel work.
- GE analogue: the frame buffer is in VRAM and can be a texture directly. Read the 32-bit buffer as a T8 texture 4x as
  wide with a CLUT (byte offset picks the channel), depth through the VRAM depth mirror as a 16-bit texture. So the
  "A8 EFB copy" of filter03 = one GE sprite pass, no CPU.
- Memory: PS2 had 32 MB EE + 4 MB GS VRAM + 2 MB IOP + 2 MB SPU2, and loaded one native copy of each model (VIF packets).
  The port holds the GC model files in the GC heap (`re4_m_main` 18.8 MB) and the GE sidecars in a second heap
  (`RE4_HEAP_KB` 12544 KB): geometry is held twice. Fix like PS2: strip the GC vertex/display-list data offline from
  files whose draws come from the sidecar (keep headers, skeleton, collision), then shrink the GC heap.
- Kernel bucket (14.8 %, sampled PC 0x88025e78 in the interrupt manager): not psplink (user: memory-stick run, same fps).
  The PSP syscall exception is dispatched by the interrupt manager, so this is most likely our syscalls. Every
  `OSDisableInterrupts`/`OSRestoreInterrupts` (os.c `glue_lock`/`glue_unlock`) does 2x `sceKernelGetSystemTimeLow` for
  lock-hold stats; plus per-draw dcache writebacks, `sceKernelDelayThread(100)` yields, LwMutex contention. Count
  syscalls per frame per call site; take timing out of the lock path in release builds.
