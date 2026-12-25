// game/filter09 (D:/Bio4/Prog/filter09.cpp): the pause / stop screen filter that blends a copy of
// the last frame back every frame. FilterTrans skips every other filter while it is in use.
#include "filter.h"
#include "light.h"
#include "gx.h"
#include "main_sub.h"
#include "main_mem.h"
#include "os_vi.h"
#include "db_log.h"
#include "trans_ot.h"
#include "view.h"
#include "ge_imm.h"

// Screen fade-out filter: keeps a half-size copy of the last frame and blends it back,
// spreading it outwards (g_bSpred) while the game is stopped.

#define BAND_Y 56            // the scissor of Filter09Render
#define BAND_H (SCR_H - 111)

int GetDrawTmpBufType();
extern "C" int glue_codec_copy;    // port/glue/gx/framebuffer_copy.inl

void Filter09Render();
void Filter09GetEFB(int div, int div2);
static void Filter09GXDraw(f32 x, f32 y, f32 z, f32 u, f32 v, f32 alpha, f32 s, f32 ofs, int div);
void Filter09DrawBuffer();
void Filter09GetEFB_801D19E0();
void Filter09SetbUse(int use, int spred);

void* filter09_buff = 0;
static int g_bUse;
int g_bSpred;
int g_bGet;

// Boot: same as the room init.
void Filter09Init()
{
    Filter09RoomInit();
}

// Room init: off, no capture pending.
void Filter09RoomInit()
{
    filter09_buff = 0;
    g_bUse = 0;
    g_bGet = 0;
}

// Queues Filter09Render (called from the stop screen code, not FilterTrans).
// Never called (the original linker dropped the body; its 0.0f pool constant stayed).
static void Filter09Trans()
{
    if (Render_checkBlurPermission()) {
        AddOtDirect(0x12, (void*) 0xCDCDCDCD, Filter09Render, 7, 0x400, 0, 0.0f);
    }
}

// Copies the frame at 1/div x 1/div2 into the filter buffer.
void Filter09GetEFB(int div, int div2)
{
    GXRenderModeObj* rm = &Rmode;
    static u8 vfilter[7] __attribute__((aligned(32))) = { 32, 0, 0, 0, 0, 0, 32 };

    GXSetCopyFilter(0, rm->sample_pattern, 0, vfilter);
    GXSetTexCopySrc(0, BAND_Y, SCR_W / div, BAND_H / div); // PSP: the visible band only, whole rows (the edge crept in)
    GXSetTexCopyDst((SCR_W >> 1) / div2, (SCR_H >> 1) / div2, 6, 1);
    int others = glue_codec_copy; // PSP: screen copies are off except where one is asked for
    glue_codec_copy = 1;
    GXCopyTex(filter09_buff, 0);
    glue_codec_copy = others;
    GXSetCopyFilter(rm->aa, rm->sample_pattern, 1, rm->vfilter);
    GXPixModeSync();
    GXInvalidateTexAll();
}

// OT callback while in use: takes temp buffer 12 (error when someone else holds a temp buffer and no
// capture was requested) and draws the stored frame.
void Filter09Render()
{
    if (g_bUse == 0) {
        return;
    }
    if (g_bGet == 0 && GetDrawTmpBufType() != 0) {
        pLog->err(0, 0, "Filter09SetbUse() : someone use TmpBuffer!!");
        return;
    }
    filter09_buff = GetDrawTmpBufAddr(12);
    if (filter09_buff == 0) {
        pLog->warn(0, 0, "Filter09Trans() : not enough memory");
        return;
    }
    DCInvalidateRange(filter09_buff, 0x38000);
    GXSetScissor(0, BAND_Y, SCR_W, BAND_H);
    Filter09DrawBuffer();
    SetScissorState();
    LightMgr.setFog();
}

// Draws the buffer as a screen quad scaled by ofs around the centre. PSP: GE vertices
// (GX: blend SRCALPHA/INVSRCALPHA, no z, colour = texture, alpha = vertex).
static void Filter09GXDraw(f32 x, f32 y, f32 z, f32 u, f32 v, f32 alpha, f32 s, f32 ofs, int div)
{
    static const GeMode m = { GE_ALPHA, GE_NOZ, GE_NOAT, GE_T_DECAL, 0 };
    GXTexObj tex;
    u32 c = ge_rgba(0xFF, 0xFF, 0xFF, (u8) alpha);

    GXInitTexObj(&tex, filter09_buff, (SCR_W >> 1) / div, (SCR_H >> 1) / div, 6, 0, 0, 0);
    GXInitTexObjLOD(&tex, 1, 1, 0.0f, 0.0f, 0.0f, 0, 0, 0);
    GeVtx* q = ge_imm(&m, GE_QUADS, 4, &tex, 0);
    // 1.5: the viewport's rounding left the last row open, the clear colour came in there
    f32 y0 = y + (f32) BAND_Y, y1 = y0 + (f32) BAND_H / s + 1.5f, oy = ofs * (f32) BAND_H / (f32) SCR_H;
    ge_v(&q[0], x - ofs, y0 - oy, z, u, v, c);
    ge_v(&q[1], x + (f32) SCR_W / s + ofs, y0 - oy, z, u + 1.0f, v, c);
    ge_v(&q[2], x + (f32) SCR_W / s + ofs, y1 + oy, z, u + 1.0f, v + 1.0f, c);
    ge_v(&q[3], x - ofs, y1 + oy, z, u, v + 1.0f, c);
}

// Captures the frame when requested, draws it back, and with g_bSpred adds the expanding
// fade_alpha/fade_scale copy and recaptures (feedback ripple).
void Filter09DrawBuffer()
{
    Mtx44 proj;
    f32 y = 0.0f;
    f32 z;
    int a;
    static f32 fade_alpha = 64.0f;
    static f32 fade_scale = 20.0f;

    C_MTXOrtho(proj, 0.0f, (f32) SCR_H, 0.0f, (f32) SCR_W, 0.0f, -65536.0f);
    GXSetProjection(proj, 1);
    y = 0.0f;
    z = 65530.0f;
    if (g_bGet == 1) {
        g_bGet = 0;
        Filter09GetEFB(1, 1);
    }
    a = 0xFF;
    Filter09GXDraw(y, y, z, y, y, (f32) (u8) a, 1.0f, 1.0f, 1);
    if (g_bSpred == 1) {
        Filter09GXDraw(y, y, z, y, y, fade_alpha, 1.0f, fade_scale, 1);
        Filter09GetEFB(1, 1);
    }
    GXSetZMode(1, 3, 1);
    GXSetAlphaUpdate(1);
}

// Requests a fresh capture of the frame on the next render.
void Filter09GetEFB_801D19E0()
{
    g_bGet = 1;
}

// Turns the stop filter on/off and selects the spreading variant.
void Filter09SetbUse(int use, int bSpred)
{
    g_bUse = use;
    g_bSpred = bSpred;
}

// 1 while the stop filter is in use (FilterTrans then skips the other filters).
int Filter09GetbUse()
{
    return g_bUse;
}

asm(".section .sdata,\"aw\"\n\t.balign 32\n\t.text");
asm(".section .sbss,\"aw\",@nobits\n\t.balign 8\n\t.text");
