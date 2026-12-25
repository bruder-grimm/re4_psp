/* io.c - VI (vblank), PAD (PSP controls), ARAM (a RAM buffer), scripted input (input.txt), title and debug
 * switches. */
#include <pspkernel.h>
#include <pspsuspend.h>
#include <pspiofilemgr.h>
#include <psprtc.h>
#include <psppower.h>
#include <pspdisplay.h>
#include <pspctrl.h>
#include <string.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include "glue.h"

/* ------------------------------------------------------------------ VI */
typedef void (*VIRetraceCallback)(u32 retraceCount);
static VIRetraceCallback post_cb, pre_cb;
static volatile u32 retrace;
static void *next_fb;
static int vi_started;

void re4_fpu_noexc(void);
static int vi_thread(SceSize a, void *p)
{
    (void)a;
    (void)p;
    re4_fpu_noexc();
    u32 seen = 0, still = 0;
    for (;;) {
        sceDisplayWaitVblankStart();
        retrace++;
        { /* watchdog: 8 s without a presented frame -> dump the threads once (hangs on the device) */
            extern u32 glue_frames_presented;
            void glue_thread_dump(void);
            if (glue_frames_presented != seen) {
                seen = glue_frames_presented;
                still = 0;
            } else if (++still == 480) {
                glue_thread_dump();
            }
        }
        {
            void glue_lock_vi(void);
            glue_lock_vi();
        }
        if (pre_cb) {
            pre_cb(retrace);
        }
        if (post_cb) {
            post_cb(retrace);
        }
        glue_unlock();
    }
    return 0;
}
void VIInit(void)
{
    if (vi_started) {
        return;
    }
    vi_started = 1;
    SceUID t = sceKernelCreateThread("re4_vi", vi_thread, 0x11, 16 * 1024, PSP_THREAD_ATTR_USER, 0);
    sceKernelStartThread(t, 0, 0);
}
void VIConfigure(const void *rm) { (void)rm; }
void glue_gx_present(void);
void VIFlush(void) { glue_gx_present(); }
void VISetBlack(BOOL black) { (void)black; }
void VISetNextFrameBuffer(void *fb) { next_fb = fb; }
extern u32 glue_vsync_us;
void VIWaitForRetrace(void)
{
    u32 t0 = sceKernelGetSystemTimeLow(), r = retrace;
    while (retrace == r) {
        sceDisplayWaitVblankStart();
    }
    glue_vsync_us += sceKernelGetSystemTimeLow() - t0;
}
VIRetraceCallback VISetPostRetraceCallback(VIRetraceCallback cb)
{
    VIRetraceCallback o = post_cb;
    post_cb = cb;
    return o;
}
u32 VIGetTvFormat(void) { return 0; } /* VI_NTSC */
u32 VIGetNextField(void) { return retrace & 1; }
u32 VIGetDTVStatus(void) { return 0; }

/* ------------------------------------------------------------------ PAD: PSP buttons -> GameCube pad 0 */
enum {
    GC_LEFT = 0x0001,
    GC_RIGHT = 0x0002,
    GC_DOWN = 0x0004,
    GC_UP = 0x0008,
    GC_Z = 0x0010,
    GC_R = 0x0020,
    GC_L = 0x0040,
    GC_A = 0x0100,
    GC_B = 0x0200,
    GC_X = 0x0400,
    GC_Y = 0x0800,
    GC_START = 0x1000
};
BOOL PADInit(void)
{
    sceCtrlSetSamplingCycle(0);
    sceCtrlSetSamplingMode(PSP_CTRL_MODE_ANALOG);
    return 1;
}
/* test input script (ms0:/PSP/GAME/RE4PSP/input.txt, optional): lines "<read no> <buttons> [frames]", buttons
 * joined with '+' from A B X Y Z L R START UP DOWN LEFT RIGHT and SU SD SL SR (the stick); held for [frames] reads
 * (default 6), OR-ed with the real controls. For unattended test runs (title prompts, a route into the village). */
/* b: GC buttons, bits 16-19 stick up / down / left / right; bit 31 teleport */
typedef struct {
    u32 at, hold;
    u32 b;
    f32 tp[4];
    u32 room, rsf;
} PadEvt;
void re4_test_teleport(float x, float y, float z, float ry);
u32 re4_scene_test(u32 read_no); /* scenetest.txt: port/src/psp/scene_test.cpp */
u32 re4_test_walk(u32 read_no);  /* the stick and buttons of a route.txt run */
void re4_test_room(unsigned room, float x, float y, float z, float ry, unsigned rsf);
void re4_test_save(void);
void re4_test_aim(void);
void re4_test_pose(unsigned read_no);
void re4_test_goitem(void);
void re4_test_arm(unsigned item, unsigned part);
static PadEvt pad_evt[512];
static int npad_evt = -1;
u32 pad_reads; /* gx.c logs it with SHOTF shots (test) */
u32 glue_shotf[16];
int glue_shotf_n;    /* SHOTF frames (gx.c) */
u32 glue_quit_frame; /* QUIT (gx.c swap_now) */
int glue_shot_user;  /* SELECT + Circle: gx.c swap_now writes shot_rNNN_NN.png */
u32 glue_shot_req;   /* gx.c swap_now writes the finished frame */
int glue_pad_scripted(void) { return npad_evt > 0; }
int glue_stats;
static void stats_switch(int scripted)
{
    char value = scripted ? '1' : '0';
    SceUID f = glue_switch_open("stats.txt");
    if (f >= 0) {
        value = '1';
        sceIoRead(f, &value, 1);
        sceIoClose(f);
    }
    glue_stats = value != '0';
}
static void pad_script_load(void)
{
    npad_evt = 0;
    SceUID f = glue_switch_open("input.txt");
    stats_switch(f >= 0);
    if (f < 0) {
        glue_log("pad: no input script (%08x)\n", f);
        return;
    }
    static char buf[8192];
    int n = sceIoRead(f, buf, sizeof buf - 1);
    sceIoClose(f);
    if (n <= 0) {
        return;
    }
    buf[n] = 0;
    static const struct {
        const char *name;
        u32 b;
    } bn[] = {
        {"SU", 0x10000}, {"SD", 0x20000},   {"SL", 0x40000},   {"SR", 0x80000},     {"A", GC_A}, {"B", GC_B},
        {"X", GC_X},     {"Y", GC_Y},       {"Z", GC_Z},       {"L", GC_L},         {"R", GC_R}, {"START", GC_START},
        {"UP", GC_UP},   {"DOWN", GC_DOWN}, {"LEFT", GC_LEFT}, {"RIGHT", GC_RIGHT}, {0, 0}};
    for (char *line = strtok(buf, "\n"); line && npad_evt < 512; line = strtok(0, "\n")) {
        if (*line == '#') {
            continue;
        }
        char btn[64] = {0};
        unsigned at = 0, hold = 6;
        /* "<read no> TP x y z [rot y]": move the player there (test) */
        f32 tx, ty, tz, tr = 0;
        /* "<read no> SAVE": the typewriter's save screen (test) */
        if (sscanf(line, "%u %63s", &at, btn) == 2 && !strcmp(btn, "SAVE")) {
            PadEvt *e = &pad_evt[npad_evt++];
            e->at = at;
            e->hold = 1;
            e->b = 0x40000000u;
            continue;
        }
        /* "<frame> SHOTF": by presented frame (test) */
        if (sscanf(line, "%u %63s", &at, btn) == 2 && !strcmp(btn, "SHOTF")) {
            if (glue_shotf_n < 16) {
                glue_shotf[glue_shotf_n++] = at;
            }
            continue;
        }
        /* "<frame> QUIT": leave the game as HOME does, by presented frame (test). psplink's reset kills the game with
         * the Media Engine still running, which froze the PSP */
        if (sscanf(line, "%u %63s", &at, btn) == 2 && !strcmp(btn, "QUIT")) {
            glue_quit_frame = at;
            continue;
        }
        /* "<read no> SHOT": framebuffer to shot_<no>.tga (test) */
        if (sscanf(line, "%u %63s", &at, btn) == 2 && !strcmp(btn, "SHOT")) {
            PadEvt *e = &pad_evt[npad_evt++];
            e->at = at;
            e->hold = 1;
            e->b = 0x08000000u;
            continue;
        }
        /* "<read no> AIM": face the nearest enemy (test) */
        if (sscanf(line, "%u %63s", &at, btn) == 2 && !strcmp(btn, "AIM")) {
            PadEvt *e = &pad_evt[npad_evt++];
            e->at = at;
            e->hold = 1;
            e->b = 0x20000000u;
            continue;
        }
        /* "<read no> GOITEM": stand on the last dropped item (test) */
        if (sscanf(line, "%u %63s", &at, btn) == 2 && !strcmp(btn, "GOITEM")) {
            PadEvt *e = &pad_evt[npad_evt++];
            e->at = at;
            e->hold = 1;
            e->b = 0x10000000u;
            continue;
        }
        unsigned rm, rsf = 0;
        /* "<read no> ARM id [part]" (item ids, hex): get 10 of a weapon item, put the part on it as the case does,
         * equip it (test) */
        if (sscanf(line, "%u ARM %x %x", &at, &rm, &rsf) >= 2) {
            PadEvt *e = &pad_evt[npad_evt++];
            e->at = at;
            e->hold = 1;
            e->b = 0x02000000u;
            e->room = rm;
            e->rsf = rsf;
            continue;
        }
        /* "<read no> ROOM 101 x y z rot [room save flags, hex]": door jump (room tour) */
        if (sscanf(line, "%u ROOM %x %f %f %f %f %x", &at, &rm, &tx, &ty, &tz, &tr, &rsf) >= 6) {
            PadEvt *e = &pad_evt[npad_evt++];
            e->at = at;
            e->hold = 1;
            e->b = 0x04000000u;
            e->room = rm;
            e->rsf = rsf;
            e->tp[0] = tx;
            e->tp[1] = ty;
            e->tp[2] = tz;
            e->tp[3] = tr;
            continue;
        }
        if (sscanf(line, "%u TP %f %f %f %f", &at, &tx, &ty, &tz, &tr) >= 4) {
            PadEvt *e = &pad_evt[npad_evt++];
            e->at = at;
            e->hold = 1;
            e->b = 0x80000000u;
            e->tp[0] = tx;
            e->tp[1] = ty;
            e->tp[2] = tz;
            e->tp[3] = tr;
            continue;
        }
        if (sscanf(line, "%u %63s %u", &at, btn, &hold) < 2) {
            continue;
        }
        u32 b = 0;
        for (char *t = btn; *t;) {
            char *e = strchr(t, '+');
            size_t l = e ? (size_t)(e - t) : strlen(t);
            for (int k = 0; bn[k].name; k++) {
                if (strlen(bn[k].name) == l && !strncmp(bn[k].name, t, l)) {
                    b |= bn[k].b;
                }
            }
            t += l + (e ? 1 : 0);
        }
        pad_evt[npad_evt].at = at;
        pad_evt[npad_evt].hold = hold;
        pad_evt[npad_evt].b = b;
        npad_evt++;
    }
    glue_log("pad: %d scripted inputs\n", npad_evt);
}

static u8 debug_menu_combo; /* pad reads it stays valid */
/* SELECT + L + R was pressed (once per press): ss_pzzl.cpp, ss_item.cpp */
int glue_debug_menu_combo(void)
{
    int pressed = debug_menu_combo != 0;
    debug_menu_combo = 0;
    return pressed;
}

u32 PADRead(PADStatus *st)
{
    SceCtrlData d;
    sceCtrlPeekBufferPositive(&d, 1);
    /* What happened between two reads (one per game frame, 33-50 ms): a tap that is already over still counts as
     * pressed, and a button let go and pressed again shows its release for one read. Quick prompts lost presses. */
    SceCtrlLatch latch;
    static u32 last_buttons, last_read;
    u32 now_us = sceKernelGetSystemTimeLow(), gap = now_us - last_read;
    last_read = now_us;
    if (sceCtrlReadLatch(&latch) > 0 && gap < 100000) { /* longer: a load; presses made meanwhile stay ignored */
        u32 now = d.Buttons;
        d.Buttons = (now | (latch.uiMake & ~last_buttons)) & ~(latch.uiBreak & now & last_buttons);
    }
    last_buttons = d.Buttons;
    memset(st, 0, 4 * sizeof *st);
    u16 b = 0;
    /* in the game the d-pad is the right analog stick; menus read it as directions, like the nub (Key_type_tbl,
     * pad.cpp) */
    u16 dp = (d.Buttons & PSP_CTRL_LEFT ? GC_LEFT : 0) | (d.Buttons & PSP_CTRL_RIGHT ? GC_RIGHT : 0) |
             (d.Buttons & PSP_CTRL_DOWN ? GC_DOWN : 0) | (d.Buttons & PSP_CTRL_UP ? GC_UP : 0);
    if (d.Buttons & PSP_CTRL_CROSS) {
        b |= GC_A;
    }
    if (d.Buttons & PSP_CTRL_SQUARE) {
        b |= GC_B; /* layout set by the; cockpit.cpp picks the icons */
    }
    if (d.Buttons & PSP_CTRL_CIRCLE) {
        b |= GC_X;
    }
    if (d.Buttons & PSP_CTRL_TRIANGLE) {
        b |= GC_Y;
    }
    if (d.Buttons & PSP_CTRL_START) {
        b |= GC_START;
    }
    if (d.Buttons & PSP_CTRL_SELECT) {
        b |= GC_Z;
    }
    if (d.Buttons & PSP_CTRL_LTRIGGER) {
        b |= GC_L;
        st[0].triggerLeft = 255;
    }
    if (d.Buttons & PSP_CTRL_RTRIGGER) {
        b |= GC_R;
        st[0].triggerRight = 255;
    }
    if (npad_evt < 0) {
        pad_script_load();
    }
    b |= dp;
    u32 sb = 0;
    for (int k = 0; k < npad_evt; k++) {
        if (pad_reads >= pad_evt[k].at && pad_reads < pad_evt[k].at + pad_evt[k].hold) {
            if (pad_evt[k].b == 0x08000000u) {
                if (pad_reads == pad_evt[k].at) {
                    glue_shot_req = pad_reads;
                    re4_test_pose(pad_reads);
                }
            } else if (pad_evt[k].b == 0x10000000u) {
                if (pad_reads == pad_evt[k].at) {
                    re4_test_goitem();
                }
            } else if (pad_evt[k].b == 0x20000000u) {
                if (pad_reads == pad_evt[k].at) {
                    re4_test_aim();
                }
            } else if (pad_evt[k].b == 0x40000000u) {
                if (pad_reads == pad_evt[k].at) {
                    re4_test_save();
                }
            } else if (pad_evt[k].b == 0x02000000u) {
                if (pad_reads == pad_evt[k].at) {
                    re4_test_arm(pad_evt[k].room, pad_evt[k].rsf);
                }
            } else if (pad_evt[k].b == 0x04000000u) {
                if (pad_reads == pad_evt[k].at) {
                    glue_log("pad: room jump r%03x\n", pad_evt[k].room);
                    re4_test_room(pad_evt[k].room, pad_evt[k].tp[0], pad_evt[k].tp[1], pad_evt[k].tp[2],
                                  pad_evt[k].tp[3], pad_evt[k].rsf);
                }
            } else if (pad_evt[k].b & 0x80000000u) {
                if (pad_reads == pad_evt[k].at) {
                    glue_log("pad: teleport to %.0f %.0f %.0f\n", pad_evt[k].tp[0], pad_evt[k].tp[1], pad_evt[k].tp[2]);
                    re4_test_teleport(pad_evt[k].tp[0], pad_evt[k].tp[1], pad_evt[k].tp[2], pad_evt[k].tp[3]);
                }
            } else {
                sb |= pad_evt[k].b;
            }
        }
    }
    sb |= re4_test_walk(pad_reads);
    sb |= re4_scene_test(pad_reads);
    b |= (u16)sb;
    st[0].triggerLeft = sb & GC_L ? 255 : st[0].triggerLeft;
    st[0].triggerRight = sb & GC_R ? 255 : st[0].triggerRight;
    pad_reads++;
    /* SELECT + Circle = screenshot. The game sees neither of them, so SELECT alone (map) counts when it is let go.
     * SELECT + L + R = the inventory's debug menus (glue_debug_menu_combo). L and R pressed while SELECT is down stay
     * hidden until they are let go: each alone turns the inventory's page */
    {
        static u8 sel, combo, pulse;
        static u16 seen, hidden;
        u16 lr = b & (GC_L | GC_R);
        if (b & GC_Z) {
            hidden |= lr & ~seen;
        }
        hidden &= lr;
        seen = lr;
        b &= ~hidden;
        if (hidden & GC_L) {
            st[0].triggerLeft = 0;
        }
        if (hidden & GC_R) {
            st[0].triggerRight = 0;
        }
        if (debug_menu_combo) {
            debug_menu_combo--;
        }
        if (b & GC_Z) {
            if ((b & GC_X) && !combo) {
                combo = glue_shot_user = 1;
            } else if (lr == (GC_L | GC_R) && !combo) {
                combo = 1;
                debug_menu_combo = 2;
            }
            sel = 1;
            b &= ~(GC_Z | GC_X);
        } else {
            if (sel && !combo) {
                pulse = 2;
            }
            sel = 0;
            if (!(b & GC_X)) {
                combo = 0;
            }
            if (combo) {
                b &= ~GC_X; /* Circle still held after SELECT */
            }
            if (pulse) {
                pulse--;
                b |= GC_Z;
            }
        }
    }
    st[0].button = b;
    int x = (int)d.Lx - 128, y = 127 - (int)d.Ly;
    x = x < 0 ? -((-x <= 24) ? 0 : ((-x - 24) * 128 / 104)) : (x <= 24 ? 0 : (x - 24) * 127 / 103);
    y = y < 0 ? -((-y <= 24) ? 0 : ((-y - 24) * 128 / 104)) : (y <= 24 ? 0 : (y - 24) * 127 / 103);
    if (sb & 0x10000) {
        y = 127; /* scripted stick */
    }
    if (sb & 0x20000) {
        y = -128;
    }
    if (sb & 0x40000) {
        x = -128;
    }
    if (sb & 0x80000) {
        x = 127;
    }
    st[0].stickX = (s8)(x > 127 ? 127 : x < -128 ? -128 : x);
    st[0].stickY = (s8)(y > 127 ? 127 : y < -128 ? -128 : y);
    /* C stick (look / scope zoom); 59 = the game's C_RANGE (full GC deflection). A pad script's UP .. RIGHT are the
     * game's d-pad too */
    dp |= (u16)sb;
    st[0].substickX = (dp & GC_RIGHT) ? 59 : (dp & GC_LEFT) ? -59 : 0;
    st[0].substickY = (dp & GC_UP) ? 59 : (dp & GC_DOWN) ? -59 : 0;
    st[0].analogA = (b & GC_A) ? 255 : 0;
    st[0].analogB = (b & GC_B) ? 255 : 0;
    for (int i = 1; i < 4; i++) {
        st[i].err = -1; /* PAD_ERR_NO_CONTROLLER */
    }
    return 0;
}
void PADClamp(PADStatus *st) { (void)st; }
BOOL PADReset(u32 mask)
{
    (void)mask;
    return 1;
}
BOOL PADRecalibrate(u32 mask)
{
    (void)mask;
    return 1;
}
void PADSetAnalogMode(u32 mode) { (void)mode; }
void PADControlMotor(s32 chan, u32 cmd)
{
    (void)chan;
    (void)cmd;
}

/* ------------------------------------------------------------------ ARAM: 16 MB like the GameCube, DMA = memcpy */
/* The game uses fixed ARAM windows near the top (the sub screen at 0xD00000..0x1000000) as well as ARAlloc'd ones,
 * so the address space is the full 16 MB; it is backed by 64 KB pages taken on the first write that is not all zeros
 * (reads of a page never written give zeros). Pages of 1 MB held 8 MB for 4.1 MB of data: with the inventory, a file or
 * the radio open a PSP had no memory left for a thread's stack (OSCreateThread: 80020190, 2026-12-23). */
static int vol_held;
/* at exit: give the volatile partition and the power lock back (psp_main.c exit callback) */
void glue_volatile_release(void)
{
    if (!vol_held) {
        return;
    }
    vol_held = 0;
    sceKernelVolatileMemUnlock(0);
    scePowerUnlock(0);
}
#define ARAM_SIZE (16u << 20)
#define ARAM_BASE 0x4000u
#define ARAM_PAGE (1u << 16)
#define ARAM_CHUNK (4 * ARAM_PAGE)      /* taken from the partition or the C heap at once */
#define PARTITION_RESERVE (1024 * 1024) /* stays free for thread stacks, the movie modules and the save screen */
static u8 *aram_page[ARAM_SIZE / ARAM_PAGE];
static int is_zero(const u8 *b, u32 n)
{
    while (n && ((u32)b & 3)) {
        if (*b++) {
            return 0;
        }
        n--;
    }
    for (; n >= 4; n -= 4, b += 4) {
        if (*(const u32 *)b) {
            return 0;
        }
    }
    while (n--) {
        if (*b++) {
            return 0;
        }
    }
    return 1;
}
/* memmap.c: the pages held, one line per MB ('#' data, 'z' only zeros, '.' none) */
void glue_aram_usage(void)
{
    u32 data = 0, held = 0;
    for (u32 mb = 0; mb < ARAM_SIZE >> 20; mb++) {
        char map[17] = {0};
        int any = 0;
        for (u32 k = 0; k < 16; k++) {
            const u8 *page = aram_page[mb * 16 + k];
            map[k] = page ? 'z' : '.';
            for (u32 o = 0; page && o < ARAM_PAGE; o += 4096) {
                if (!is_zero(page + o, 4096)) {
                    map[k] = '#';
                    data += 4;
                }
            }
            any |= page != 0;
            held += page != 0;
        }
        if (any) {
            glue_log("  ARAM MB %2u %s\n", mb, map);
        }
    }
    glue_log("  ARAM: %u KB held, %u KB non-zero\n", held * (ARAM_PAGE >> 10), data);
}
static u32 aram_top = ARAM_BASE;
/* the next page: the 4 MB volatile partition first (outside the user partition), then the user partition down to the
 * reserve, then the C heap, and the reserve only when that is full too */
static u8 *aram_new_page(void)
{
    static u8 *next;
    static int left = -1; /* bytes at next; -1 = the volatile partition is not locked yet */
    if (left < 0) {
        void *p = 0;
        int sz = 0;
        int r = sceKernelVolatileMemTryLock(0, &p, &sz);
        next = r == 0 ? (u8 *)p : 0;
        left = r == 0 ? sz : 0;
        /* sleep / power-off wait while it is ours (it is not kept over sleep) */
        int pl = r == 0 ? scePowerLock(0) : 0;
        glue_log("ARAM: volatile memory lock %08x: %p, %d KB; power lock %08x\n", (unsigned)r, p, sz >> 10,
                 (unsigned)pl);
        vol_held = r == 0;
    }
    if (left < (int)ARAM_PAGE) {
        const char *from = "partition";
        next = 0;
        for (int pass = 0; pass < 2 && !next; pass++) {
            if (pass || sceKernelTotalFreeMemSize() >= PARTITION_RESERVE + ARAM_CHUNK) {
                SceUID id = sceKernelAllocPartitionMemory(2, "re4_aram", PSP_SMEM_High, ARAM_CHUNK, 0);
                if (id >= 0) {
                    next = sceKernelGetBlockHeadAddr(id);
                    glue_mm_note("re4_aram", next, ARAM_CHUNK);
                }
            }
            if (!next && !pass && (next = memalign(64, ARAM_CHUNK))) {
                from = "C heap";
            }
        }
        if (!next) {
            glue_fatal("ARAM: no memory (%u KB free)\n", (unsigned)(sceKernelMaxFreeMemSize() >> 10));
        }
        left = ARAM_CHUNK;
        glue_log("ARAM: %u KB from the %s at %p, %u KB free\n", ARAM_CHUNK >> 10, from, next,
                 (unsigned)(sceKernelTotalFreeMemSize() >> 10));
    }
    u8 *page = next;
    next += ARAM_PAGE;
    left -= ARAM_PAGE;
    memset(page, 0, ARAM_PAGE);
    return page;
}
static void aram_copy(u32 a, u8 *m, u32 len, int to_aram)
{
    while (len) {
        u32 at = a % ARAM_PAGE, n = ARAM_PAGE - at < len ? ARAM_PAGE - at : len;
        u8 **page = &aram_page[a / ARAM_PAGE];
        if (to_aram && !*page && !is_zero(m, n)) {
            *page = aram_new_page();
            sceKernelDcacheWritebackRange(*page, ARAM_PAGE); /* the ME mixer reads RAM (snd.c) */
        }
        if (!*page) {
            if (!to_aram) {
                memset(m, 0, n);
            }
        } else if (to_aram) {
            memcpy(*page + at, m, n);
            sceKernelDcacheWritebackRange(*page + at, n);
        } else {
            memcpy(m, *page + at, n);
        }
        a += n;
        m += n;
        len -= n;
    }
}
u32 ARInit(u32 *stack, u32 n)
{
    (void)stack;
    (void)n;
    return ARAM_BASE;
}
u32 ARGetBaseAddress(void) { return ARAM_BASE; }
u32 ARAlloc(u32 len)
{
    u32 a = aram_top;
    aram_top += (len + 31) & ~31u;
    if (aram_top > ARAM_SIZE) {
        glue_fatal("ARAM: %u KB requested, %u KB available\n", aram_top >> 10, ARAM_SIZE >> 10);
    }
    return a;
}
typedef void (*ARQCallback)(u32 request);
void ARQInit(void) {}
void ARQFlushQueue(void) {}
void ARQPostRequest(void *req, u32 owner, u32 type, u32 prio, u32 src, u32 dst, u32 len, ARQCallback cb)
{
    /* the SDK records the request (ARQRequest: next, owner, type, priority, source, dest, length, callback); the
     * game's callbacks read owner / length back from it */
    u32 *r = req;
    if (r) {
        r[0] = 0;
        r[1] = owner;
        r[2] = type;
        r[3] = prio;
        r[4] = src;
        r[5] = dst;
        r[6] = len;
        r[7] = (u32)cb;
    }
    if (type == 0) { /* ARQ_TYPE_MRAM_TO_ARAM */
        if (dst <= ARAM_SIZE && len <= ARAM_SIZE - dst) {
            aram_copy(dst, (u8 *)src, len, 1);
        } else {
            glue_log("ARAM: write %08x+%x past the end\n", dst, len);
        }
    } else {
        if (src <= ARAM_SIZE && len <= ARAM_SIZE - src) {
            aram_copy(src, (u8 *)dst, len, 0);
            glue_tex_range_written((void *)dst, len);
        } else {
            glue_log("ARAM: read %08x+%x past the end\n", src, len);
        }
    }
    if (cb) {
        glue_lock();
        cb((u32)req);
        glue_unlock();
    }
}

/* ------------------------------------------------------------------ audio: snd.c (AX / MIX on sceSasCore) */
/* the sound driver's ARAM samples: a host pointer when the range's pages lie next to each other in RAM (those filled by
 * one load do); a page never written: 0 */
u8 *glue_aram_ptr(u32 a, u32 len)
{
    if (!len || a > ARAM_SIZE || len > ARAM_SIZE - a) {
        return 0;
    }
    u32 first = a / ARAM_PAGE, last = (a + len - 1) / ARAM_PAGE;
    u8 *page = aram_page[first];
    for (u32 i = first; i <= last; i++) {
        if (!page || aram_page[i] != page + (i - first) * ARAM_PAGE) {
            return 0;
        }
    }
    return page + a % ARAM_PAGE;
}
void glue_aram_read(u32 a, u8 *dst, u32 len)
{
    if (a <= ARAM_SIZE && len <= ARAM_SIZE - a) {
        aram_copy(a, dst, len, 0);
    }
}
int glue_aram_valid(u32 a, u32 len) { return a <= ARAM_SIZE && len <= ARAM_SIZE - a; }

/* ------------------------------------------------------------------ debugger host files: none */
int PCinit(void) { return -1; }
int PCopen(const char *n, int m, int p)
{
    (void)n;
    (void)m;
    (void)p;
    return -1;
}
int PCcreat(const char *n, int p)
{
    (void)n;
    (void)p;
    return -1;
}
int PCread(int fd, void *b, int n)
{
    (void)fd;
    (void)b;
    (void)n;
    return -1;
}
int PCwrite(int fd, const void *b, int n)
{
    (void)fd;
    (void)b;
    (void)n;
    return -1;
}
int PClseek(int fd, int o, int w)
{
    (void)fd;
    (void)o;
    (void)w;
    return -1;
}
int PCclose(int fd)
{
    (void)fd;
    return -1;
}

/* TPL: the descriptor of texture `id` (TEXPalette: version, count, descriptor array of {TEXHeader*, CLUTHeader*}) */
void *TEXGet(void *pal, u32 id)
{
    u8 *arr = *(u8 **)((u8 *)pal + 8);
    return arr + id * 8;
}

/* title.txt next to the EBOOT: boot through the logos / title / New Game instead of the developer room menu */
int glue_title_flag(void)
{
    static int v = -1;
    if (v < 0) {
        SceUID f = glue_switch_open("title.txt");
        v = f >= 0;
        if (f >= 0) {
            sceIoClose(f);
        }
    }
    return v;
}
