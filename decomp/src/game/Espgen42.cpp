// game/Espgen42.cpp: effect controller 42, the simulated room water surface. The rest of the game
// uses AddWaterPower / GetWaterHeight / GetWaterCrossPos for splashes, floating and bullet hits.

#include "light.h"
#include "atari.h"
#include "global.h"
#include "esp.h"
#include "espgen.h"
#include "math_sub.h"
#include "rnd.h"
#include "camera.h"
#include "os_vi.h"
#include "db_log.h"
#include "main_sub.h"
#include "joy.h"
#include <dolphin/base/PPCArch.h>
#include "trans_lit.h"

// Effect controller 42: room water surface. A (nx+1) x (ny+1) height field simulated on two
// ping-pong buffers, rendered as triangle strips through a display list with an indirect bump
// texture built every frame from the normals. Shared with the weather water (espgen45):
// AddWaterPower / GetWaterHeight / GetWaterCrossPos test both generators.


void AddWaterPowerSub(cEspgen* w);
void GetWaterHeightSub(cEspgen* w);
void GetWaterCrossPosSub(cEspgen* w);
void Espgen42_Move00(cEspgen* w);
void Espgen42_TransSub(cEspgen* w);
cEspgen* SetWaterWork(cEspgen* w, Vec* pos, Vec* rot, u32 nx, u32 ny, f32 size, f32 rate);

static cEspgen* g_pWater;
static Vec Chk_pos;
static f32 Height_ret;
static f32 Add_power;
static int Height_find;
static Vec Cross_Chk_pos;
static Vec Cross_Chk_dest;
static Vec Cross_Ret_pos;
static int Cross_find;
int g_bNoWater = 0;


// Room start: forgets both water generators (42 room water, 45 weather water), resets the
// Espgen45 override state and clears the no-water debug switch.
void EspWaterInit()
{
    Estgen45SetTargetCamera(1);
    g_pWater = NULL;
    g_pWater45 = NULL;
    Espgen45_static_init();
    g_bNoWater = 0;
    Estgen45SetTargetCamera(1);
    Estgen45SetTargetHeight(0);
    Estgen45SetSizeOverWrite(0);
    Estgen45SetColorOverWrite(0);
    Estgen45SetColorMul(0);
    Estgen45SetParamOverWrite(0);
}

// PSP port: the waves run on the Media Engine around the camera (port/glue/gx/water_ripples.inl); the grid here only says
// where the water is.
extern "C" u32 glue_ripples_bytes();
extern "C" void glue_ripples_open(void* memory, f32 plane);
extern "C" int glue_ripples_close();
extern "C" void glue_ripples_push(f32 x, f32 z, f32 power);
extern "C" void glue_ripples_step();
extern "C" void glue_ripples_draw();

// A splash of Add_power at Chk_pos, inside the grid.
static inline void AddWaterPowerCore(cEspgen* w, Vec v)
{
    ESPGEN45_WK* p = (ESPGEN45_WK*) w->Free.buff;

    PSMTXMultVec(p->Inv_mat, &v, &v);
    if (fabsf(v.x) <= (f32) (p->Width / 2) && fabsf(v.z) <= (f32) (p->Height / 2)) {
        glue_ripples_push(Chk_pos.x, Chk_pos.z, Add_power);
    }
}

static inline void AddWaterPowerCore45(cEspgen* w, Vec v)
{
    ESPGEN45_WK* p = (ESPGEN45_WK*) w->Free.buff;
    u32 x;
    u32 z;
    u32 idx;
    int i;

    PSMTXMultVec(p->Inv_mat, &v, &v);
    if (v.x < (f32) (-p->Width / 2)) {
        return;
    }
    if (v.z < (f32) (-p->Height / 2)) {
        return;
    }
    if (v.x > (f32) (p->Width / 2)) {
        return;
    }
    if (v.z > (f32) (p->Height / 2)) {
        return;
    }
    z = (u32) (v.z + (f32) (p->Height / 2));
    x = (u32) (v.x + (f32) (p->Width / 2));
    idx = z * (p->Width + 1) + x;
    u32 k = 0;
    f32 pw = 1.0f;
    if (x <= 1) {
        return;
    }
    if (z <= 1) {
        return;
    }
    if (x >= (u32) (p->Width - 2)) {
        return;
    }
    if (z >= (u32) (p->Height - 2)) {
        return;
    }
    for (i = 0; i < 5; i++) {
        switch (i) {
        case 0:
            k = idx - 1;
            pw = 0.8f;
            break;
        case 1:
            k = idx + 1;
            pw = 0.8f;
            break;
        case 2:
            k = idx;
            pw = 1.0f;
            break;
        case 3:
            k = idx - p->Width;
            pw = 0.8f;
            break;
        case 4:
            k = idx + p->Width;
            *(f32*) &pw = 0.8f;  // COMPILER-DIFF: store through a pointer cast (a plain store schedules differently)
            break;
        }
        if (k < (u32) (p->Width * p->Height)) {
            f32* h;
            if (pG->Frame_cnt & 1) {
                h = p->pSpdBuf + k;
            } else {
                h = p->pPosBuf + k;
            }
            *h += Add_power * pw;
        }
    }
}

// Applies the pending Add_power at Chk_pos to generator `w` (id 0x42 or 0x45 layout).
void AddWaterPowerSub(cEspgen* w)
{
    if (w->Id == 0x42) {
        AddWaterPowerCore(w, Chk_pos);
    } else if (w->Id == 0x45) {
        AddWaterPowerCore45(w, Chk_pos);
    }
}

// Public splash entry (footsteps, bullets, bodies): pushes the water height field down by
// power x 5 at `pos` on every live water surface. No-op unless a water surface exists this frame
// (Status_flg[0] 0x200).
void AddWaterPower(Vec& pos, f32 pow)
{
    if (StaFlagChk(pG, STA_WATER_ALIVE)) {
        Height_find = 0;
        Add_power = pow * 5.0f;
        Chk_pos = pos;
        if (g_pWater != NULL) {
            u8 flg = g_pWater->Be_flg;

            if ((flg & 1) && !(flg & 2)) {
                AddWaterPowerSub(g_pWater);
            }
        }
        if (g_pWater45 != NULL) {
            u8 flg = g_pWater45->Be_flg;

            if ((flg & 1) && !(flg & 2)) {
                AddWaterPowerSub(g_pWater45);
            }
        }
    }
}

// Same shape as AddWaterPowerSub: a by-value Vec inline called once per id; jump2 cross-jumps the
// two copies into one body (w allocated before p: r30/r29).
static inline void GetWaterHeightCore(cEspgen* w, Vec v)
{
    ESPGEN45_WK* p = (ESPGEN45_WK*) w->Free.buff;

    PSMTXMultVec(p->Inv_mat, &v, &v);
    if (v.x < (f32) (-p->Width / 2)) {
        return;
    }
    if (v.z < (f32) (-p->Height / 2)) {
        return;
    }
    if (v.x > (f32) (p->Width / 2)) {
        return;
    }
    if (v.z > (f32) (p->Height / 2)) {
        return;
    }
    v.y = 0.0f;
    PSMTXMultVec(p->Wld_mat, &v, &v);
    if (v.y > Height_ret) {
        Height_ret = v.y;
    }
    Height_find = 1;
}

// Runs the height test for Chk_pos on generator `w` (only ids 0x42 / 0x45).
void GetWaterHeightSub(cEspgen* pGen)
{
    if (pGen->Id == 0x42) {
        GetWaterHeightCore(pGen, Chk_pos);
    } else if (pGen->Id == 0x45) {
        GetWaterHeightCore(pGen, Chk_pos);
    }
}

// Debug switch: makes GetWaterHeight report "no water" everywhere.
void Espgen42SetNoWater(int flg)
{
    g_bNoWater = flg;
}

// Surface height under `pos`: 1 and *height when the point (in grid space) lies inside the room
// water or the weather water (an unbounded weather surface answers its plane height); 0 when no
// live water covers it or no water exists this frame.
int GetWaterHeight(Vec* pos, f32* Ret)
{
    if (!StaFlagChk(pG, STA_WATER_ALIVE)) {
        return 0;
    }
    if (g_bNoWater == 1) {
        return 0;
    }
    Height_find = 0;
    Height_ret = -100000000.0f;
    Chk_pos = *pos;
    if (g_pWater != NULL) {
        if (!(g_pWater->Be_flg & 1) || (g_pWater->Be_flg & 2)) {
            if (g_pWater45 != NULL) {
                if (!(g_pWater45->Be_flg & 1) || (g_pWater45->Be_flg & 2)) {
                    return 0;
                }
            }
        }
    }
    if (g_pWater != NULL && (g_pWater->Be_flg & 1) && !(g_pWater->Be_flg & 2)) {
        GetWaterHeightSub(g_pWater);
    }
    if (g_pWater45 != NULL && (g_pWater45->Be_flg & 1) && !(g_pWater45->Be_flg & 2)) {
        ESPGEN45_WK* p = (ESPGEN45_WK*) g_pWater45->Free.buff;
        if (p->flag & 1) {
            GetWaterHeightSub(g_pWater45);
        } else {
            Vec v = {0.0f, 0.0f, 0.0f};
            PSMTXMultVec(p->Wld_mat, &v, &v);
            Height_find = 1;
            Height_ret = v.y;
        }
    }
    *Ret = Height_ret;
    return Height_find;
}

// Intersects the segment Cross_Chk_pos -> Cross_Chk_dest with the room water plane (id 0x42)
// and stores the hit in Cross_Ret_pos when it lies inside the grid.
void GetWaterCrossPosSub(cEspgen* pGen)
{
    ESPGEN45_WK* p;
    Vec d;
    Vec hit;
    Vec v;
    Vec v2;
    f32 t;

    if (pGen->Id == 0x42) {
        PSVECSubtract(&Cross_Chk_dest, &Cross_Chk_pos, &d);
        p = (ESPGEN45_WK*) pGen->Free.buff;
        v.z = 0.0f;
        v.y = 0.0f;
        v.x = 0.0f;
        PSMTXMultVec(p->Wld_mat, &v, &v);
        t = (v.y - Cross_Chk_pos.y) / (Cross_Chk_dest.y - Cross_Chk_pos.y);
        if (t < 0.0f) {
            return;
        }
        PSVECScale(&d, &d, t);
        PSVECAdd(&Cross_Chk_pos, &d, &hit);
        PSMTXMultVec(p->Inv_mat, &hit, &v);
        if (v.x < (f32) (-p->Width / 2)) {
            return;
        }
        if (v.z < (f32) (-p->Height / 2)) {
            return;
        }
        if (v.x > (f32) (p->Width / 2)) {
            return;
        }
        if (v.z > (f32) (p->Height / 2)) {
            return;
        }
        Cross_Ret_pos = hit;
        Cross_find = 1;
    } else if (pGen->Id == 0x45) {
        PSVECSubtract(&Cross_Chk_dest, &Cross_Chk_pos, &d);
        p = (ESPGEN45_WK*) pGen->Free.buff;
        v2.z = 0.0f;
        v2.y = 0.0f;
        v2.x = 0.0f;
        PSMTXMultVec(p->Wld_mat, &v2, &v2);
        t = (v2.y - Cross_Chk_pos.y) / (Cross_Chk_dest.y - Cross_Chk_pos.y);
        if (t < 0.0f) {
            return;
        }
        PSVECScale(&d, &d, t);
        PSVECAdd(&Cross_Chk_pos, &d, &hit);
        if (p->flag & 1) {
            PSMTXMultVec(p->Inv_mat, &hit, &v2);
            if (v2.x < (f32) (-p->Width / 2)) {
                return;
            }
            if (v2.z < (f32) (-p->Height / 2)) {
                return;
            }
            if (v2.x > (f32) (p->Width / 2)) {
                return;
            }
            if (v2.z > (f32) (p->Height / 2)) {
                return;
            }
        }
        Cross_Ret_pos = hit;
        Cross_find = 1;
    }
}

// Where the segment pos -> pos + dir crosses a live water surface: 1 and *out on a hit
// (bullet splashes, item drops), 0 otherwise.
int GetWaterCrossPos(Vec* pos, Vec* dir, Vec* Ret)
{
    if (!StaFlagChk(pG, STA_WATER_ALIVE)) {
        return 0;
    }
    if (dir->x == 0.0f && dir->y == 0.0f && dir->z == 0.0f) {
        return 0;
    }
    Cross_find = 0;
    Cross_Chk_pos = *pos;
    PSVECAdd(pos, dir, &Cross_Chk_dest);
    if (g_pWater != NULL) {
        if (!(g_pWater->Be_flg & 1) || (g_pWater->Be_flg & 2)) {
            if (g_pWater45 != NULL) {
                if (!(g_pWater45->Be_flg & 1) || (g_pWater45->Be_flg & 2)) {
                    return 0;
                }
            }
        }
    }
    if (g_pWater != NULL && (g_pWater->Be_flg & 1) && !(g_pWater->Be_flg & 2)) {
        GetWaterCrossPosSub(g_pWater);
    }
    if (g_pWater45 != NULL && (g_pWater45->Be_flg & 1) && !(g_pWater45->Be_flg & 2)) {
        GetWaterCrossPosSub(g_pWater45);
    }
    *Ret = Cross_Ret_pos;
    return Cross_find;
}

// Bump texture (I8, 8x4 tiles) index of grid point (x, y). x/8 before y/4 (the two signed divisions are
// separate blocks, so their order is the source order) and `(y / 4) << 5`: with `* 32` fold would
// reassociate the constant onto `(w1) >> 3` and hoist `(w1 >> 3) * 32`; the target keeps `srwi` in the loop.
#define BUMP_INDEX(x, y, w1) (((x) / 8) * 32 + (((y) / 4) << 5) * ((w1) >> 3) + (((y) & 3) << 3) + ((x) & 7))
// Noise texture (0xFE) index of grid point (x, y).
#define NOISE_INDEX(x, y) ((((y) << 6) & 0xB00) + (((x) << 2) & 0xA0) + (((y) & 3) << 3) + ((x) & 7))

// Step 0, every frame: sets Status_flg[0] 0x200 (water present) and moves the waves.
void Espgen42_Move00(cEspgen* pGen)
{
    StaFlagOn(pG, STA_WATER_ALIVE);
    glue_ripples_step();
}

// Espgen move entry for id 0x42: runs the step function unless Stop_flg 0x40000 freezes water.
void Espgen42_Move(cEspgen* pGen)
{
    static void (*Espgen42MoveTbl[])(cEspgen*) = {Espgen42_Move00};

    if (SpfFlagChk(pG, SPF_WATER)) {
        return;
    }
    Espgen42MoveTbl[pGen->Rno0](pGen);
}

// Queues Espgen42_TransSub in the world OT (0x10, layer 1, priority 0x80) while the generator is
// live and not suspended.
void Espgen42_Trans(cEspgen* pGen)
{
    if ((pGen->Be_flg & 1) && !(pGen->Be_flg & 2)) {
        AddOtDirect(0x10, pGen, (void (*)()) Espgen42_TransSub, 1, 0x80, NULL, 0.0f);
    }
}

// Draws the waves (the water's surface itself is an effect sprite or part of the room).
void Espgen42_TransSub(cEspgen* pGen)
{
    if ((pGen->Be_flg & 1) && !(pGen->Be_flg & 2)) {
        glue_ripples_draw();
    }
}

// Dead-stripped from the DOL (string kept): pulls a generator and sets the surface up.
static cEspgen* SetWater(Vec* pos, Vec* rot, f32 size, u32 nx, u32 ny, f32 rate)
{
    cEspgen* w;

    if (PullEspgen(&w) == 0) {
        pLog->err(0, 0, "Espgen42 : work pull failed");
        return NULL;
    }
    return SetWaterWork(w, pos, rot, nx, ny, size, rate);
}

// Places an nx x ny water grid of cell `size` at pos / rot (y scaled by size x 0.05 + 100, then `rate`) and takes the memory
// of its waves.
cEspgen* SetWaterWork(cEspgen* w, Vec* pos, Vec* rot, u32 nx, u32 ny, f32 size, f32 rate)
{
    ESPGEN45_WK* p = (ESPGEN45_WK*) w->Free.buff;
    Mtx m;

    w->Id = 0x42;
    p->Prm_a = 0.05f;
    p->Prm_dmp = 0.95f;
    p->Width = nx;
    p->Height = ny;
    p->Size = size;
    RotMatrix(p->Wld_mat, rot);
    PSMTXScale(m, p->Size, p->Size * 0.05f + 100.0f, p->Size);
    PSMTXConcat(p->Wld_mat, m, p->Wld_mat);
    PSMTXTransApply(p->Wld_mat, p->Wld_mat, pos->x, pos->y, pos->z);
    PSMTXInverse(p->Wld_mat, p->Inv_mat);
    if (rate == 0.0f) {
        rate = 0.0001f;
    }
    p->Wld_mat[1][1] *= rate;
#line 1050 "D:/Bio4/Prog/Espgen42.cpp"
    p->pPosBuf = (f32*) MEM_ALLOC(glue_ripples_bytes(), 1, 13);
    if (p->pPosBuf == NULL) {
        pLog->err(0, 0, "Eg42:not mem");   // still water; the height queries work
        return w;
    }
    glue_ripples_open(p->pPosBuf, pos->y);
    return w;
}

// Frees all grid buffers and forgets the room water generator.
void Espgen42_Destruct(cEspgen* pGen)
{
    ESPGEN45_WK* p = (ESPGEN45_WK*) pGen->Free.buff;

    if (p->pPosBuf != NULL && glue_ripples_close()) {
        Mem_free(p->pPosBuf);
    }
    p->pPosBuf = NULL;
    g_pWater = NULL;
}

// Espgen SetFreeWork for id 0x42: sets up the room water from the room's effect data. It needs
// the noise texture 0xFE and runs one move step at once.
int Espgen42_SetFreeWork(cEspgen* pGen, cEspSeqTbl* pSeq, cEspSeqHead* pSeqHed, cModel* pMod, u16 Null_parts_no, Mtx* pMat,
                         Vec* pOffset, Vec* pAng, ESPSEQ_CONTROL* pSct)
{
    ESPGEN45_WK* p = (ESPGEN45_WK*) pGen->Free.buff;
    Vec r;
    u32 nx = 0x40;
    u32 ny = 0x40;
    f32 rate;

    if (EspGetTexObj(0xFE, 0) == NULL) {
        pLog->err(0, 0, "Espgen42 : WaterTex(0xfe) not found!");
        return 0;
    }
    if (pSeq->WorkSp8[0] != 0) {
        nx = pSeq->WorkSp8[0];
        if (nx > 0xB8) {
            nx = 0xB8;
            pLog->warn(0, 0, "ESP_WATER : width > 184");
        }
    }
    if (pSeq->WorkSp8[1] != 0) {
        ny = pSeq->WorkSp8[1];
        if (ny > 0xB8) {
            ny = 0xB8;
            pLog->warn(0, 0, "ESP_WATER : height > 184");
        }
    }
    if (nx & 7) {
        u32 n = nx - (nx & 7);
        pLog->warn(0, 0, "ESP_WATER : width (%d -> %d)", nx, n);
        nx = n;
    }
    if (ny & 7) {
        u32 n = ny - (ny & 7);
        pLog->warn(0, 0, "ESP_WATER : height (%d -> %d)", ny, n);
        ny = n;
    }
    rate = 1.0f - (f32) (int) pSeq->WorkSp8[2] / 255.0f;
    PSVECScale(&pSeq->Ang, &r, 6.28f / 360.0f);
    if (SetWaterWork(pGen, (Vec*) &pSeq->Pos.x, &r, nx, ny, pSeq->Size_base_x, rate) != NULL) {
        p->Color.r = pSeq->Col_start_r;
        p->Color.g = pSeq->Col_start_g;
        p->Color.b = pSeq->Col_start_b;
        p->Color.a = pSeq->Col_start_a;
        p->Amb.r = pSeq->Col_d_r * 255.0f;
        p->Amb.g = pSeq->Col_d_g * 255.0f;
        p->Amb.b = pSeq->Col_d_b * 255.0f;
        p->Amb.a = pSeq->Col_d_a * 255.0f;
        p->Type = pSeq->Work8[0];
        if (p->Type == 2) {
            p->Prm_a = 0.5f - (f32) (s8) pSeq->Work8[1] * 0.005f;
            if (p->Prm_a > 0.5f) {
                p->Prm_a = 0.5f;
            }
            if (p->Prm_a < 0.0f) {
                p->Prm_a = 0.0f;
            }
            p->Prm_dmp = 0.99f - (f32) (int) pSeq->Work8[2] * 0.001f;
        }
        p->Spec_Tex = pSeq->Tex_id;
        p->Shimmer_pow1 = pSeq->prm.h.xCE;
        p->Shimmer_pow2 = pSeq->prm.h.xD2;
        p->Refrect_type = pSeq->Work8[3];
        g_pWater = pGen;
        Espgen42_Move(pGen);
        return 1;
    }
    return 0;
}

asm(".section .sdata; .balign 8");
