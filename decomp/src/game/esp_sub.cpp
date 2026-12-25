// game/esp_sub: the shared part of the effect sprites (D:/Bio4/Prog/esp_sub.cpp), with the cEsp base
// members, the common sprite draw and EspSeqSet, which turns an effect sequence record into a live esp.
#include "atari.h"
#include "light.h"
#include "gx.h"
#include "global.h"
#include "math_sub.h"
#include "esp.h"
#include "espgen.h"
#include "obj.h"
#include "scroll.h"
#include "rnd.h"
#include "main_sub.h"
#include "db_log.h"
#include "tpl.h"
#include "trans_ot.h"
#include "view.h"
#include "trans.h"
#include "trans_lit.h"
#include "ge_imm.h"


int GetDrawTmpBufType();        // game/TmpBuf.cpp (C++ linkage)

static void loadEffectNormalMatrix(Mtx model)
{
#ifdef __psp__
    // The PSP GX shim flushes pending draws without reading the matrix.
    GXLoadNrmMtxImm(model, 0);
#else
    Mtx inv;
    PSMTXInverse(model, inv);
    PSMTXTranspose(inv, inv);
    GXLoadNrmMtxImm(inv, 0);
#endif
}

GXTexObj* EspGeMask(cEsp* esp, GXTexObj* tex, int slot = 1);
void EspCommonTransShimmer(cEsp* esp, int type, u32 blur);
void EspCommonTransNega(cEsp* esp, u32 type);
int EspEstSetSelect(int owner, int id, int no, cEsp** out, int bNoSuspend);
void GetPosXY(Vec* p0, Vec* p1, Vec* p2, Vec* p3, f32 u, f32 v, Vec* out);
void Esp1b_SpTrans(cEsp* esp, const GeMode* m, GXTexObj* tex, GXTexObj* mask, u32 c, const f32 (*tm)[4]);


// The effect code converts with 3.14, not PI.
#undef DEG2RAD
#define DEG2RAD (3.14f / 180.0f)


#define ESP_PARTS_SCREEN(esp) ((s8) (esp)->m_Parts_no >= -8 && (s8) (esp)->m_Parts_no <= -3)

// Texture coordinate corners for the sprite orientation (flags bit1: flip s, bit2: flip t;
// screen sprites are drawn upside down). One combined condition and corners built from a `zero`
// variable: each leaf is a jump target where cse knows neither operand of `zero + z`, which
// keeps the adds (nested ifs with literals fold 0 + z). The flip-s leaves add first, copy after.
#define ESP_FLIP_T(esp)                                                                           \
    ((ESP_PARTS_SCREEN(esp) && !((esp)->m_Tool_flg & 4)) || (!ESP_PARTS_SCREEN(esp) && ((esp)->m_Tool_flg & 4)))
#define ESP_TEXCOORD_SET()                                                                        \
    if (esp->m_Tool_flg & 2) {                                                                         \
        if (ESP_FLIP_T(esp)) {                                                                    \
            s0 = zero + z;                                                                        \
            s1 = zero;                                                                            \
            t0 = s0;                                                                              \
            t1 = s1;                                                                              \
        } else {                                                                                  \
            s0 = zero + z;                                                                        \
            t0 = zero;                                                                            \
            s1 = zero;                                                                            \
            t1 = s0;                                                                              \
        }                                                                                         \
    } else {                                                                                      \
        if (ESP_FLIP_T(esp)) {                                                                    \
            s0 = zero;                                                                            \
            s1 = s0 + z;                                                                          \
            t1 = s0;                                                                              \
            t0 = s1;                                                                              \
        } else {                                                                                  \
            s0 = zero;                                                                            \
            s1 = s0 + z;                                                                          \
            t0 = s0;                                                                              \
            t1 = s1;                                                                              \
        }                                                                                         \
    }

// PSP: GX blend factor (effect data) -> GE factor
static const u8 esp_ge_fac[8] = { GE_ZERO, GE_ONE, GE_F_SC, GE_F_ISC, GE_F_SA, GE_F_ISA, GE_F_DA, GE_F_IDA };

// PSP: the sprite draws' GE state (was CommonStateSet + the effect's GX blend): no cull, alpha > 1 (> 0x80 with
// Tool_flg 0x100000), z LEQUAL, z write with 0x200000, the room's fog and the particle fill cap in 3D.
void EspGeMode(cEsp* esp, GeMode* m)
{
    m->op = esp->m_Blend_mode == 1 ? 1 : esp->m_Blend_mode == 3 ? 3 : 0;   // GX subtract: dst - src, factors ignored
    m->src = esp->m_Blend_mode == 3 ? GE_ONE : esp_ge_fac[esp->m_Src_factor & 7];
    m->dst = esp->m_Blend_mode == 3 ? GE_ONE : esp_ge_fac[esp->m_Dst_factor & 7];
    m->zf = GE_Z_GE;
    m->at = 7;
    m->aref = esp->m_Tool_flg & 0x100000 ? 0x80 : 1;
    m->tfx = GE_T_MODA;
    m->fl = esp->m_Tool_flg & 0x200000 ? GE_ZW : 0;
    if (!ESP_PARTS_SCREEN(esp)) {
        // no fill cap: 0x15 (mist around the camera, faint and always large) and sprites with a fixed orientation (Tool_flg 1:
        // window panes, light shafts, decals). The cap made a window fade out when the player walked up to it
        m->fl |= esp->m_Id == 0x15 || (esp->m_Tool_flg & 1) ? GE_FOG : GE_FOG | GE_CAP;
    }
}

// PSP: ChannelSet's colour as the GE vertex colour, after the PS2's routine (0x1eef60): colour and alpha are halved for the GS
// (128 = 1.0), so 255 is full brightness; Tool_flg 0x80 doubles the colour, 0x20000 takes the alpha x 4; blend types 2 / 3 use
// 1/8 of the colour. The PS2 ignores 0x40 (the GameCube's lit sprites).
extern "C" u32 re4_r2off;
u32 EspGeColor(cEsp* esp, GXColor col, GeMode* m)
{
    u32 a = col.a;
    if ((esp->m_Blend_type == 2 || esp->m_Blend_type == 3) && a > 1) {
        col.r >>= 3;
        col.g >>= 3;
        col.b >>= 3;
    }
    if (esp->m_Tool_flg & 0x80) {
        m->tfx |= GE_DBL;
    } else if (esp->m_Tool_flg & 0x8000) {
        // shortcut: the PS2 marks these sprites (flames) in the frame's alpha, blurs a small copy of them and adds it back.
        // No screen copy here: only the gain on the sprite itself, x 1.5, not the halo around it.
        m->tfx |= GE_DBL;
        col.r = col.r * 3 >> 2;
        col.g = col.g * 3 >> 2;
        col.b = col.b * 3 >> 2;
    }
    if (esp->m_Tool_flg & 0x20000) {
        a = a > 63 ? 255 : a * 4;
    }
    return ge_rgba(col.r, col.g, col.b, a);
}

// PSP: the effect texture's GXTexObj for pattern ptn (its TLUT loaded for CI formats) and its work in *out (the
// texture matrix, texmtx 0x1E on the GameCube, goes onto the uvs); NULL when unregistered.
static GXTexObj* EspGeTexNoTlut(int id, int ptn, ESP_TEX_WK** out)   // EspGeTex without the TLUT load (espPrep; espEmit loads it)
{
    ESP_TEX_WK* w = &g_pEspSys->Esp_tex_tbl[id];

    if (w->Owner == EFF_NONE) {
        pLog->err(0, 0, "ESP : TexId[%x] no data", id);
        return NULL;
    }
    *out = w;
    return &w->pTex_obj_start[ptn];
}
GXTexObj* EspGeTex(int id, int ptn, ESP_TEX_WK** out)
{
    ESP_TEX_WK* w = &g_pEspSys->Esp_tex_tbl[id];

    if (w->Owner == EFF_NONE) {
        pLog->err(0, 0, "ESP : TexId[%x] no data", id);
        return NULL;
    }
    if (w->texHdr->format - 8 <= 1) {
        ge_imm_tlut(&w->tlut, 0);
    }
    *out = w;
    return &w->pTex_obj_start[ptn];
}

// PSP: the mask texture of Tool_flg 0x4000 (TEV stage 1 on the GameCube: alpha from the mask) in *tex; NULL without one
GXTexObj* EspGeMask(cEsp* esp, GXTexObj* tex, int slot)   // slot: ge_imm_tlut's, 1 beside a texture
{
    if (!(esp->m_Tool_flg & 0x4000)) {
        return NULL;
    }
    int no = esp->m_MaskTex_id;
    ESP_TEX_WK* tw = EspGetTexWk(no, 1);
    if (tw->Owner == EFF_NONE) {
        pLog->err(0, 0, "ESP : Mask_TexId[%x] no data", no);
        return NULL;
    }
    TEXDescriptor* td = TEXGet(tw->Tpl_addr, esp->m_MaskPtn_no);
    TEXHeader* th = td->textureHeader;
    if (th->format == 8 || th->format == 9) {
        GXTlutObj tlut;
        GXInitTexObjCI(tex, th->data, th->width, th->height, th->format, 0, 0, 0, 1);
        GXInitTlutObj(&tlut, td->CLUTHeader->data, td->CLUTHeader->format, td->CLUTHeader->numEntries);
        ge_imm_tlut(&tlut, slot);
    } else {
        GXInitTexObj(tex, th->data, th->width, th->height, th->format, 0, 0, 0);
        // PSP: the header's texture key for the glue (conv.py tex_stamp)
        GXInitTexObjLOD(tex, (GXTexFilter) th->minFilter, (GXTexFilter) th->magFilter, 0.0f, 0.0f, th->LODBias, 0, 0, 0);
    }
    return tex;
}

// Default Trans (draw) entry shared by the sprite effects: dispatches to the shimmer / nega variants,
// otherwise draws the sprite quad (the GameCube's g_EspCommonDisplayList: unit square, uv through the texture
// matrix) with the effect's texture, an optional mask texture and the colour from ChannelSet. PSP: GE vertices.
// PSP port: m_Mat is diag(sx, sy, 1) plus a translation in x, y; R x m_Mat in
// closed form instead of a full PSMTXConcat (r2off.txt bit 0x40: the concat).
static inline void espRotDiag(Mtx r, Mtx m)
{
    f32 a = m[0][0], b = m[1][1], tx = m[0][3], ty = m[1][3];
    for (int i = 0; i < 3; i++) {
        m[i][3] = r[i][0] * tx + r[i][1] * ty + r[i][3];
        m[i][0] = r[i][0] * a;
        m[i][1] = r[i][1] * b;
        m[i][2] = r[i][2];
    }
}

// PSP port: EspCommonTrans in two parts. espPrep: the CPU work (colour, matrix, texture lookup, GE mode / colour)
// with no GE effect; espEmit: the projection and the texture slot state, the TLUT, the GE draw. EspCommonTrans runs both per
// sprite; ExecOt's sprite runs (EspBatchAdd / EspBatchDraw) run espPrep for the whole run first, then espEmit per entry in the
// same order (the model batch's idea: each part's code stays in the I-cache). r2off bit 0x100000: per sprite (old).
struct EspRec {
    cEsp* esp;
    GXTexObj* tex;
    GXTexObj* mask;
    ESP_TEX_WK* tw;
    GXTexObj mtex;
    GeMode m;
    u32 c;
    int ok;   // 0: nothing to draw; 1: draw; 2: shimmer / negative (the whole EspCommonTrans in emit)
};
static int espAnm_id = -1;   // espAnm's last id, within one run only (texture data can change between runs)
static int espAnm(int id, cAnm** pp)   // espPrep's texture animation: the lookup EspCommonTrans's prologue makes (same id, same result)
{
    int& s_id = espAnm_id;
    static cAnm* s_p;
    if (id != s_id) {
        if (!EspGetAnmAddr(id, &s_p)) {
            s_id = -1;
            return 0;
        }
        s_id = id;
    }
    *pp = s_p;
    return 1;
}
extern u32 esp_fx_drawn;
extern "C" u32 re4_fxoff;
extern u8 esp_fx_snap;
void fxHist(u32 key, int skip);
int EspFxAllow(const cEsp* esp);
static void espPrep(cEsp* esp, EspRec* r)
{
    f32 sx;
    f32 sy;
    f32 ox;
    f32 oy;
    cAnm* s_pAnm;

    r->esp = esp;
    r->ok = 0;
    if (esp->m_Shimmer_type != 0 || (esp->m_Tool_flg & 0x2000)) {
        if (!EspFxAllow(esp)) {   // F1 per-frame sprite cap (esp.cpp)
            return;
        }
        r->ok = 2;
        return;
    }
    if (!espAnm(esp->m_Tex_id, &s_pAnm)) {
        return;
    }
    GXColor col;
    if (!esp->ChannelCol(&col)) {
        return;
    }
    if (!EspFxAllow(esp)) {   // F1 per-frame sprite cap (esp.cpp): counted after the invisible ones are out
        return;
    }
    sx = esp->m_Size_base_x * esp->m_Size_mul;
    sy = esp->m_Size_base_y * esp->m_Size_mul;
    if ((f32) s_pAnm->Cx == 0.0f) {
        ox = -0.5f;
    } else {
        ox = (f32) -s_pAnm->Cx / s_pAnm->Width;
    }
    if ((f32) s_pAnm->Cy == 0.0f) {
        oy = -0.5f;
    } else {
        oy = (f32) s_pAnm->Cy / s_pAnm->Height + -1.0f;
    }
    if (ESP_PARTS_SCREEN(esp)) {
        Mtx m;

        esp->m_Mat[2][2] = 1.0f;
        esp->m_Mat[0][0] = sx;
        esp->m_Mat[0][1] = 0.0f;
        esp->m_Mat[0][2] = 0.0f;
        esp->m_Mat[0][3] = ox * sx;
        esp->m_Mat[1][0] = 0.0f;
        esp->m_Mat[1][1] = sy;
        esp->m_Mat[1][2] = 0.0f;
        esp->m_Mat[1][3] = oy * sy;
        esp->m_Mat[2][0] = 0.0f;
        esp->m_Mat[2][1] = 0.0f;
        esp->m_Mat[2][3] = 0.0f;
        if (esp->m_Tool_flg & 2) {
            esp->m_Mat[0][0] = -sx;
            esp->m_Mat[0][3] = -(ox * sx);
            if (!(esp->m_Tool_flg & 4)) {
                esp->m_Mat[1][1] = -sy;
                esp->m_Mat[1][3] = -(oy * sy);
            }
        } else if (!(esp->m_Tool_flg & 4)) {
            esp->m_Mat[1][1] = -sy;
            esp->m_Mat[1][3] = -(oy * sy);
        }
        low_RotMatrix(m, &esp->m_Ang);
        if (re4_r2off & 0x40) {
            PSMTXConcat(m, esp->m_Mat, esp->m_Mat);
        } else {
            espRotDiag(m, esp->m_Mat);
        }
        esp->m_Mat[0][3] += esp->m_Pos.x;
        esp->m_Mat[1][3] += esp->m_Pos.y;
        esp->m_Mat[2][3] += esp->m_Pos.z;
    } else if (!(esp->m_Tool_flg & 0x80001)) {
        Mtx m;
        Vec p;
        Mtx m2;

        esp->m_Mat[2][2] = 1.0f;
        esp->m_Mat[0][0] = sx;
        esp->m_Mat[0][1] = 0.0f;
        esp->m_Mat[0][2] = 0.0f;
        esp->m_Mat[0][3] = ox * sx;
        esp->m_Mat[1][0] = 0.0f;
        esp->m_Mat[1][1] = sy;
        esp->m_Mat[1][2] = 0.0f;
        esp->m_Mat[1][3] = oy * sy;
        esp->m_Mat[2][0] = 0.0f;
        esp->m_Mat[2][1] = 0.0f;
        esp->m_Mat[2][3] = 0.0f;
        if (esp->m_Tool_flg & 2) {
            esp->m_Mat[0][0] = -sx;
            esp->m_Mat[0][3] = -(ox * sx);
            if (esp->m_Tool_flg & 4) {
                esp->m_Mat[1][1] = -sy;
                esp->m_Mat[1][3] = -(oy * sy);
            }
        } else if (esp->m_Tool_flg & 4) {
            esp->m_Mat[1][1] = -sy;
            esp->m_Mat[1][3] = -(oy * sy);
        }
        if (re4_r2off & 0x40) {
            PSMTXRotRad(m, 'z', esp->m_Ang.z);
            PSMTXConcat(m, esp->m_Mat, esp->m_Mat);
            PSMTXConcat(pG->Camera.v_mat, esp->parent->mat, m2);
            PSMTXMultVec(m2, &esp->m_Pos, &p);
        } else {
            if (esp->m_Ang.z != 0.0f) {   // Rz x m_Mat: [c sx, -s sy, 0, c tx - s ty; s sx, c sy, 0, s tx + c ty; 0 0 1 0]
                f32 sn = SINF(esp->m_Ang.z), cs = COSF(esp->m_Ang.z);
                f32 a = esp->m_Mat[0][0], b = esp->m_Mat[1][1], tx = esp->m_Mat[0][3], ty = esp->m_Mat[1][3];
                esp->m_Mat[0][0] = cs * a;
                esp->m_Mat[0][1] = -sn * b;
                esp->m_Mat[0][3] = cs * tx - sn * ty;
                esp->m_Mat[1][0] = sn * a;
                esp->m_Mat[1][1] = cs * b;
                esp->m_Mat[1][3] = sn * tx + cs * ty;
            }
            Vec w;   // camera x (parent x pos): two vector transforms instead of a matrix concat
            PSMTXMultVec(esp->parent->mat, &esp->m_Pos, &w);
            PSMTXMultVec(pG->Camera.v_mat, &w, &p);
            (void) m2;
        }
        esp->m_Mat[0][3] += p.x;
        esp->m_Mat[1][3] += p.y;
        esp->m_Mat[2][3] += p.z;
    } else {
        Mtx m;

        esp->m_Mat[0][0] = sx;
        esp->m_Mat[0][1] = 0.0f;
        esp->m_Mat[2][2] = 1.0f;
        esp->m_Mat[0][2] = 0.0f;
        esp->m_Mat[0][3] = ox * sx;
        esp->m_Mat[1][0] = 0.0f;
        esp->m_Mat[1][1] = sy;
        esp->m_Mat[1][2] = 0.0f;
        esp->m_Mat[1][3] = oy * sy;
        esp->m_Mat[2][0] = 0.0f;
        esp->m_Mat[2][1] = 0.0f;
        esp->m_Mat[2][3] = 0.0f;
        if (esp->m_Tool_flg & 2) {
            esp->m_Mat[0][0] = -sx;
            esp->m_Mat[0][3] = -(ox * sx);
            if (esp->m_Tool_flg & 4) {
                esp->m_Mat[1][1] = -sy;
                esp->m_Mat[1][3] = -(oy * sy);
            }
        } else if (esp->m_Tool_flg & 4) {
            esp->m_Mat[1][1] = -sy;
            esp->m_Mat[1][3] = -(oy * sy);
        }
        low_RotMatrix(m, &esp->m_Ang);
        if (re4_r2off & 0x40) {
            PSMTXConcat(m, esp->m_Mat, esp->m_Mat);
        } else {
            espRotDiag(m, esp->m_Mat);
        }
        if (esp->m_Tool_flg & 0x80000) {
            Mtx m3;
            PSMTXRotRad(m3, 'y', EspGetCameraPan() * (3.1415927f / 180.0f));
            PSMTXConcat(m3, esp->m_Mat, esp->m_Mat);
        }
        esp->m_Mat[0][3] += esp->m_Pos.x;
        esp->m_Mat[1][3] += esp->m_Pos.y;
        esp->m_Mat[2][3] += esp->m_Pos.z;
        PSMTXConcat(esp->parent->mat, esp->m_Mat, esp->m_Mat);
        PSMTXConcat(pG->Camera.v_mat, esp->m_Mat, esp->m_Mat);
    }
    r->tex = EspGeTexNoTlut(esp->m_Tex_id, esp->m_Ptn_no, &r->tw);
    if (r->tex == NULL) {
        return;
    }
    r->mask = EspGeMask(esp, &r->mtex);
    EspGeMode(esp, &r->m);
    r->c = EspGeColor(esp, col, &r->m);
    r->ok = 1;
}
static int espProlog(cEsp* esp)   // the projection and the texture animation slot (GE / static state), 0: no texture data
{
    static int s_proj_type;
    static int s_tex_no;
    static cAnm* s_pAnm;

    if (OtGetPrevKind() != 8) {
        if (ESP_PARTS_SCREEN(esp)) {
            Mtx44 proj;
            s_proj_type = 0;
            C_MTXOrtho(proj, 0.0f, 448.0f, 0.0f, 512.0f, 0.0f, -100.0f);
            GXSetProjection(proj, 1);
        } else {
            s_proj_type = 1;
            CameraCurrentProjection();
        }
        if (!EspGetAnmAddr(esp->m_Tex_id, &s_pAnm)) {
            pLog->err(0, 0, "ESP : TexId[%x] no data", esp->m_Tex_id);
            s_tex_no = -1;
            return 0;
        }
        s_tex_no = esp->m_Tex_id;
    } else {
        if (ESP_PARTS_SCREEN(esp)) {
            if (s_proj_type != 0) {
                Mtx44 proj;
                s_proj_type = 0;
                C_MTXOrtho(proj, 0.0f, 448.0f, 0.0f, 512.0f, 0.0f, -100.0f);
                GXSetProjection(proj, 1);
            }
        } else {
            if (s_proj_type != 1) {
                s_proj_type = 1;
                CameraCurrentProjection();
            }
        }
        if (s_tex_no != esp->m_Tex_id) {
            if (!EspGetAnmAddr(esp->m_Tex_id, &s_pAnm)) {
                pLog->err(0, 0, "ESP : TexId[%x] no data", esp->m_Tex_id);
                s_tex_no = -1;
                return 0;
            }
        }
        s_tex_no = esp->m_Tex_id;
    }
    return 1;
}
// fx2 statistics: per sprite run, how many GE state changes the sprites cause now (key = mode, texture,
// mask, TLUT differs from the last sprite) and how many they would cause if each maximal stretch of additive sprites
// (order-independent: dst factor ONE, no depth write) were grouped by key. spr_st: sprites, changes now, changes grouped,
// additive sprites (esp.cpp fxLog prints them).
u32 spr_st[4];
static u32 sst_prev, sst_seg[32];
static int sst_nseg, sst_inseg;
static void sprStatReset()
{
    sst_prev = 0;
    sst_nseg = sst_inseg = 0;
}
static void sprStat(const GeMode& m, const void* tex, int maskid, const void* tlut)
{
    const u32* mw = (const u32*) &m;
    u32 key = (mw[0] * 31 + mw[1]) * 2654435761u ^ (u32) tex * 40503u ^ (u32) maskid << 7 ^ (u32) tlut * 2246822519u;
    key |= 1;
    int add = m.op == 1 && m.dst == GE_ONE && !(m.fl & GE_ZW);
    spr_st[0]++;
    spr_st[3] += add;
    int chg = key != sst_prev;
    spr_st[1] += chg;
    sst_prev = key;
    if (!add) {
        sst_inseg = 0;
        spr_st[2] += chg;   // an order-bound sprite: as now
        return;
    }
    if (!sst_inseg) {
        sst_inseg = 1;
        sst_nseg = 0;
    }
    for (int i = 0; i < sst_nseg; i++) {
        if (sst_seg[i] == key) {
            return;
        }
    }
    if (sst_nseg < 32) {
        sst_seg[sst_nseg++] = key;
    }
    spr_st[2]++;
}
static void espEmit(EspRec* r)
{
    cEsp* esp = r->esp;
    if (r->ok == 2) {
        if (esp->m_Shimmer_type != 0) {
            EspCommonTransShimmer(esp, esp->m_Shimmer_pow, esp->m_Shimmer_type);
        } else {
            EspCommonTransNega(esp, 2);
        }
        return;
    }
    if (!espProlog(esp) || !r->ok) {
        return;
    }
    ESP_TEX_WK* tw = r->tw;
    if (tw->texHdr->format - 8 <= 1) {
        ge_imm_tlut(&tw->tlut, 0);
    }
    GXTexObj* tex = r->tex;
    GXTexObj* mask = r->mask;
    const GeMode& m = r->m;
    u32 c = r->c;
    if (esp->m_Tool_flg & 0x100000) {
        Esp1b_SpTrans(esp, &m, tex, mask, c, tw->_Mtx);
        return;
    }
    static const f32 q[4][2] = { { 0.0f, 1.0f }, { 1.0f, 1.0f }, { 1.0f, 0.0f }, { 0.0f, 0.0f } };   // x y; uv (x, 1 - y)
    GeVtx* v = ge_imm(&m, GE_QUADS, 4, tex, mask);
#ifdef RE4_ESP_QUAD_REF   // the original per-vertex transform (reference for ge_unit_quad)
    for (int i = 0; i < 4; i++) {
        f32 s0 = q[i][0], t0 = 1.0f - q[i][1];
        ge_xf(&v[i], esp->m_Mat, q[i][0], q[i][1], 0.0f);
        v[i].u = tw->_Mtx[0][0] * s0 + tw->_Mtx[0][1] * t0 + tw->_Mtx[0][2] + tw->_Mtx[0][3];
        v[i].v = tw->_Mtx[1][0] * s0 + tw->_Mtx[1][1] * t0 + tw->_Mtx[1][2] + tw->_Mtx[1][3];
        v[i].c = c;
    }
#else
    (void) q;
    if (v) {
        ge_unit_quad(v, esp->m_Mat, tw->_Mtx, c);
        esp_fx_drawn++;
        sprStat(m, tex, mask ? esp->m_MaskTex_id + 1 : 0, tw->texHdr->format - 8 <= 1 ? (const void*) &tw->tlut : 0);
        if (esp_fx_snap) {
            fxHist((esp->info.owner << 24) | (esp->info.Core_kind << 16) | (esp->m_Id << 8) | esp->m_Tex_id, 3);
        }
    }
#endif
}


void EspCommonTrans(cEsp* esp)
{
    EspRec r;
    espAnm_id = -1;
    espPrep(esp, &r);
    espEmit(&r);
}

#define ESP_BATCH 256
static EspRec esp_b[ESP_BATCH];
static int esp_bn, esp_bcur;
void EspBatchReset()
{
    esp_bn = esp_bcur = 0;
    sprStatReset();
    espAnm_id = -1;
}
class cEsp0b;
void Esp0b_Trans(cEsp0b* esp);
void Esp0b_TransWith(cEsp0b* esp, void (*draw)(cEsp*));
static void espBatchPrep(cEsp* esp);
int EspBatchAdd(void* p);
int EspBatchAdd(void* p, void (*func)(void*))   // 0: the run is full
{
    if (func == (void (*)(void*)) Esp0b_Trans && !(re4_fxoff & 0x10)) {   // fx2: the jitter sprite (its own trans) in the run
        if (esp_bn >= ESP_BATCH) {
            return 0;
        }
        if (re4_fxoff & 0x20) {
            esp_bn++;
            return 1;
        }
        Esp0b_TransWith((cEsp0b*) p, espBatchPrep);
        return 1;
    }
    return EspBatchAdd(p);
}
static void espBatchPrep(cEsp* esp)
{
    espPrep(esp, &esp_b[esp_bn++]);
}
int EspBatchAdd(void* p)   // 0: the run is full
{
    if (esp_bn >= ESP_BATCH) {
        return 0;
    }
    if (re4_fxoff & 0x20) {   // knockout (measurement): the sprite runs neither prepared nor drawn
        esp_bn++;
        return 1;
    }
    espPrep((cEsp*) p, &esp_b[esp_bn++]);
    return 1;
}
// fx2: the whole run is drawn at its first EspBatchDraw (ExecOt draws nothing else between the entries of a
// run), grouped by GE state: one ge_imm (one state / texture bind, one GE draw) per group instead of one per sprite.
// Exact: a sprite only moves past others when all of them are additive (blend dst ONE, no depth write: the sum does not
// depend on the order); every other sprite keeps its place, and consecutive equal states merge as before. Shimmer /
// negative / spline sprites (espEmit's other paths) draw in place. fxoff 0x10: per sprite (old).
static int sprPlain(const EspRec* r)
{
    return r->ok == 1 && !(r->esp->m_Tool_flg & 0x100000);
}
static int sprAdd(const EspRec* r)
{
    return r->m.op == 1 && r->m.dst == GE_ONE && !(r->m.fl & GE_ZW);
}
static int sprSame(const EspRec* a, const EspRec* b)   // the same GE state: projection, mode, texture, mask, TLUT
{
    const u32* ma = (const u32*) &a->m;
    const u32* mb = (const u32*) &b->m;
    if (ma[0] != mb[0] || ma[1] != mb[1] || a->tex != b->tex || !a->mask != !b->mask ||
        ESP_PARTS_SCREEN(a->esp) != ESP_PARTS_SCREEN(b->esp)) {
        return 0;
    }
    if (a->tw->texHdr->format - 8 <= 1 && a->tw != b->tw) {   // CI: its TLUT
        return 0;
    }
    return !a->mask || memcmp(&a->mtex, &b->mtex, sizeof(GXTexObj)) == 0;
}
// The group members are marked in esp_b itself (ok 3: in the current group, 0: drawn), no extra memory.
static void sprGroup(int i0, int n, int ng, int* proj)
{
    EspRec* r = &esp_b[i0];
    int pt = ESP_PARTS_SCREEN(r->esp) ? 0 : 1;
    if (pt != *proj) {   // the projection (espProlog: also the texture animation check espPrep made already)
        if (!espProlog(r->esp)) {
            for (int j = i0; j < n; j++) {
                if (esp_b[j].ok == 3) {
                    esp_b[j].ok = 0;
                }
            }
            return;
        }
        *proj = pt;
    }
    if (r->tw->texHdr->format - 8 <= 1) {
        ge_imm_tlut(&r->tw->tlut, 0);
    }
    GeVtx* v = ge_imm(&r->m, GE_QUADS, 4 * ng, r->tex, r->mask);
    int k = 0;
    for (int j = i0; k < ng; j++) {
        EspRec* e = &esp_b[j];
        if (e->ok != 3) {
            continue;
        }
        e->ok = 0;
        ge_unit_quad(v + 4 * k++, e->esp->m_Mat, e->tw->_Mtx, e->c);
        esp_fx_drawn++;
        if (esp_fx_snap) {
            cEsp* esp = e->esp;
            fxHist((esp->info.owner << 24) | (esp->info.Core_kind << 16) | (esp->m_Id << 8) | esp->m_Tex_id, 3);
        }
    }
    spr_st[0] += ng;
    spr_st[1]++;
}
static void sprRun()
{
    int n = esp_bn;
    int proj = -1;   // unknown: the first group sets it through espProlog (prev kind != 8 resets it)
    for (int i = 0; i < n; i++) {
        EspRec* r = &esp_b[i];
        if (!r->ok) {
            continue;   // nothing to draw, or drawn with an earlier group
        }
        if (!sprPlain(r)) {
            espEmit(r);   // shimmer / negative / spline: in place, its own state
            r->ok = 0;
            proj = -1;
            continue;
        }
        int ng = 1;
        r->ok = 3;
        if (sprAdd(r)) {   // all equal sprites of this additive stretch
            for (int j = i + 1; j < n; j++) {
                EspRec* q = &esp_b[j];
                if (!q->ok) {
                    continue;   // draws nothing, or drawn already (only additive ones are, inside this stretch)
                }
                if (!sprPlain(q) || !sprAdd(q)) {
                    break;
                }
                if (sprSame(r, q)) {
                    q->ok = 3;
                    ng++;
                }
            }
        } else {   // the following equal sprites (as the per-sprite path merged them)
            for (int j = i + 1; j < n && esp_b[j].ok == 1 && sprPlain(&esp_b[j]) && sprSame(r, &esp_b[j]); j++) {
                esp_b[j].ok = 3;
                ng++;
            }
        }
        sprGroup(i, n, ng, &proj);
    }
}
void EspBatchDraw()
{
    if (re4_fxoff & 0x60) {   // knockout (measurement): 0x20 nothing, 0x40 prepared but not drawn
        esp_bcur++;
        return;
    }
    if (!(re4_fxoff & 0x10)) {
        if (esp_bcur++ == 0) {
            sprRun();
        }
        return;
    }
    espEmit(&esp_b[esp_bcur++]);
}

// PSP: heat haze after the PS2 (EspTexSetShimmer 0x1b7db8, the point's move 0x1f2588, the grid 0x1f2ab8 / 0x1f2f40): the picture
// behind the rectangle (px, py)-(px1, py1) of the sprite is drawn back on 4 x 4 points that read it a little off:
// type 1 jitter, 2 jitter with an offset, 3 waves by row and column, 4 waves in a checkerboard, 5 / 6 a growing zoom in /
// out, 7 a growing shift. dist: the PS2's divisor (view depth, at least 1500; 2500 for sheets and screen sprites).
// s0..t1: the rectangle on the mask.
void EspHazeTrans(cEsp* esp, const GeMode* m, u32 c, GXTexObj* mask, f32 px, f32 py, f32 px1, f32 py1, f32 dist, f32 s0,
                  f32 t0, f32 s1, f32 t1)
{
    GeVtx v[16];
    f32 move[16][2];
    int type = esp->m_Shimmer_type;
    f32 pow = (esp->m_Shimmer_pow / 32.0f + 1.0f) * (esp->m_Col_a / 255.0f) * 40.0f / dist;
    f32 jitter = pow * 0.1f;
    f32 life = esp->m_Life_time;
    const s16* speed = EspHazeSpeed(esp);
    f32 wx = sinf(life * speed[1] * 0.1f * (3.1415927f / 180.0f)) * pow * 0.5f;
    f32 wy = sinf(life * speed[0] * 0.1f * (3.1415927f / 180.0f)) * pow * 0.5f;

    for (int i = 0; i < 16; i++) {
        int row = i >> 2, col = i & 3;
        f32 a = col / 3.0f, b = row / 3.0f;
        ge_xf(&v[i], esp->m_Mat, px + (px1 - px) * a, py + (py1 - py) * b, 1.0f);
        v[i].u = s0 + (s1 - s0) * a;
        v[i].v = t0 + (t1 - t0) * b;
        v[i].c = c;
        f32 dx = 0.0f, dy = 0.0f;
        switch (type) {
        case 1:
            dx = fRand1_1() * jitter;
            dy = fRand1_1() * jitter;
            break;
        case 2:
            dx = -0.5f * pow + (col & 1 ? -jitter : jitter) * fRand0_1();
            dy = -0.5f * pow;
            break;
        case 3:
            dx = row & 1 ? -wx : wx;
            dy = col & 1 ? -wy : wy;
            break;
        case 4:
            dx = (row + col) & 1 ? -wx : wx;
            dy = (row + col) & 1 ? -wy : wy;
            break;
        case 7:
            dx = speed[0] * 0.5f * jitter * life;
            dy = speed[1] * 0.5f * jitter * life;
            break;
        }
        move[i][0] = dx;
        move[i][1] = dy;
    }
    // shortcut: types 5 and 6 (zoom) stand still, no effect on the disc has them
    ge_imm_haze(m, v, move, mask);
}

// Heat shimmer sprite (see EspHazeTrans)
void EspCommonTransShimmer(cEsp* esp, int u_pow, u32 Blur_type)
{
    u32 EspGeChanCol(cEsp* esp, GXColor col);   // esp01.cpp
    cAnm* anm;
    GXColor col;
    f32 dist = 2500.0f;

    if (!esp->ChannelCol(&col)) {
        return;
    }
    if (!EspGetAnmAddr(esp->m_Tex_id, &anm)) {
        pLog->err(0, 0, "ESP : TexId[%x] no data", esp->m_Tex_id);
        return;
    }
    CameraCurrentProjection();
    if (ESP_PARTS_SCREEN(esp)) {
        Mtx44 proj;

        PSMTXIdentity(esp->m_Mat);
        low_RotMatrix(esp->m_Mat, &esp->m_Ang);
        TransMatrix(esp->m_Mat, &esp->m_Pos);
        C_MTXOrtho(proj, 0.0f, 448.0f, 0.0f, 512.0f, 0.0f, -100.0f);
        GXSetProjection(proj, 1);
    } else if (!(esp->m_Tool_flg & 0x80001)) {
        Vec p;
        Mtx m;

        PSMTXIdentity(esp->m_Mat);
        PSMTXRotRad(esp->m_Mat, 'z', esp->m_Ang.z);
        PSMTXConcat(pG->Camera.v_mat, esp->parent->mat, m);
        PSMTXMultVec(m, &esp->m_Pos, &p);
        esp->m_Mat[0][3] = p.x;
        esp->m_Mat[1][3] = p.y;
        esp->m_Mat[2][3] = p.z;
    } else {
        Mtx m;

        PSMTXIdentity(esp->m_Mat);
        low_RotMatrix(esp->m_Mat, &esp->m_Ang);
        if (esp->m_Tool_flg & 0x80000) {   // upright, turned to the camera (as in espPrep)
            PSMTXRotRad(m, 'y', EspGetCameraPan() * (3.1415927f / 180.0f));
            PSMTXConcat(m, esp->m_Mat, esp->m_Mat);
        }
        TransMatrix(esp->m_Mat, &esp->m_Pos);
        PSMTXConcat(pG->Camera.v_mat, esp->parent->mat, m);
        PSMTXConcat(m, esp->m_Mat, esp->m_Mat);
    }
    if (!ESP_PARTS_SCREEN(esp)) {
        dist = -esp->m_Mat[2][3];
        dist = dist < 1500.0f ? 1500.0f : dist;
    }
    GeMode m;
    EspGeMode(esp, &m);
    f32 sx = esp->m_Size_base_x * esp->m_Size_mul;
    f32 sy = esp->m_Size_base_y * esp->m_Size_mul;
    f32 ox = anm->Cx == 0 ? -0.5f : (f32) -anm->Cx / anm->Width;
    f32 oy = anm->Cy == 0 ? 0.5f : (f32) anm->Cy / anm->Height;
    f32 x0 = ox * sx, y0 = oy * sy;
    f32 s0, s1, t0, t1, z = 1.0f, zero = 0.0f;
    ESP_TEXCOORD_SET()
    GXTexObj mtex;
    GXTexObj* mask = EspGeMask(esp, &mtex, 0);
    if (mask == NULL && (esp->m_Tool_flg & 0x4000)) {
        return;
    }
    if (mask != NULL && (esp->m_Tool_flg & 0x20000)) {
        col.a = col.a > 63 ? 255 : col.a * 4;
    }
    EspHazeTrans(esp, &m, EspGeChanCol(esp, col), mask, x0, y0, x0 + sx, y0 - sy, dist, s0, t0, s1, t1);
}

// Frame-buffer sprite: the frame is copied into a texture and drawn on the sprite quad,
// modulated by the sprite's own texture (type: TEV colour scale 0..2).
void EspCommonTransNega(cEsp* esp, u32 type)
{
    static Mtx Matrix = {
        {0.001953125f, 0.0f, 0.0f, 0.0f},
        {0.0f, 0.0029762f, -0.167f, 0.0f},
        {0.0f, 0.0f, 1.0f, 0.0f},
    };
    u32 EspGeChanCol(cEsp* esp, GXColor col);   // esp01.cpp
    void EspGeTexGen(GeVtx* v, const f32 (*tm)[4], int proj, f32 x, f32 y, f32 z);
    Mtx44 proj;
    cAnm* anm;
    GXColor col;
    void* buf;
    f32 sx;
    f32 sy;
    f32 ox;
    f32 oy;
    f32 x0;
    f32 y0;
    f32 z;

    if (!esp->ChannelCol(&col)) {
        return;
    }
    if (!EspGetAnmAddr(esp->m_Tex_id, &anm)) {
        pLog->err(0, 0, "ESP : TexId[%x] no data", esp->m_Tex_id);
        return;
    }
    CameraCurrentProjection();
    if (ESP_PARTS_SCREEN(esp)) {
        PSMTXIdentity(esp->m_Mat);
        low_RotMatrix(esp->m_Mat, &esp->m_Ang);
        TransMatrix(esp->m_Mat, &esp->m_Pos);
        C_MTXOrtho(proj, 0.0f, 448.0f, 0.0f, 512.0f, 0.0f, -100.0f);
        GXSetProjection(proj, 1);
    } else if (!(esp->m_Tool_flg & 1)) {
        Vec p;
        Mtx m;

        PSMTXIdentity(esp->m_Mat);
        PSMTXRotRad(esp->m_Mat, 'z', esp->m_Ang.z);
        PSMTXConcat(pG->Camera.v_mat, esp->parent->mat, m);
        PSMTXMultVec(m, &esp->m_Pos, &p);
        esp->m_Mat[0][3] = p.x;
        esp->m_Mat[1][3] = p.y;
        esp->m_Mat[2][3] = p.z;
    } else {
        Mtx m;

        PSMTXIdentity(esp->m_Mat);
        low_RotMatrix(esp->m_Mat, &esp->m_Ang);
        TransMatrix(esp->m_Mat, &esp->m_Pos);
        PSMTXConcat(pG->Camera.v_mat, esp->parent->mat, m);
        PSMTXConcat(m, esp->m_Mat, esp->m_Mat);
    }
    GXTexObj tex;
    // PSP: GE state: alpha > 1, z LEQUAL without write, no fog (GXSetFog off on the GameCube)
    GeMode m;
    EspGeMode(esp, &m);
    m.aref = 1;
    m.tfx = GE_T_MOD;
    m.fl = 0;
    sx = esp->m_Size_base_x * esp->m_Size_mul;
    sy = esp->m_Size_base_y * esp->m_Size_mul;
    ox = -anm->Cx;
    oy = (f32) anm->Cy;
    z = 1.0f;
    if (ox == 0.0f) {
        ox = -anm->Width * 0.5f;
    }
    if (oy == 0.0f) {
        oy = anm->Height * 0.5f;
    }
    x0 = ox * sx / anm->Width;
    y0 = oy * sy / anm->Height;
    buf = GetDrawTmpBufAddr(3);
    if (buf == NULL) {
        pLog->warn(0, 0, "Esp0d() : not enough memory");
        return;
    }
    f32 ofs = 56.0f;
    GXSetTexCopySrc(0, (u32) ofs, (u32) Screen.width, (u32) (Screen.height - ofs));
    GXSetTexCopyDst((u32) Screen.width / 2, (u32) ((f32) ((u32) Screen.height / 2) - ofs), 6, 1);
    GXCopyTex(buf, 0);
    GXPixModeSync();
    GXInvalidateTexAll();
    GXInitTexObj(&tex, buf, (u32) Screen.width / 2, (u32) ((f32) ((u32) Screen.height / 2) - ofs), 6, 0, 0, 0);
    Mtx tm;
    int proj3d = !ESP_PARTS_SCREEN(esp);
    if (!proj3d) {
        PSMTXConcat(Matrix, esp->m_Mat, tm);
    } else {
        Mtx pm;

        C_MTXLightPerspective(pm, pG->Camera.param.Fovy, 1.3333334f, 0.5f, -0.6666667f, 0.5f, 0.5f);
        PSMTXConcat(pm, esp->m_Mat, tm);
    }
    // TODO PSP: approximated as copy x colour. The GameCube drew colour x (1 - copy x 1/2/4 (type)) with the alpha of
    // the sprite's own texture (TEV stage 2): no GE equivalent. The draw samples an EFB copy and is skipped anyway.
    u32 c = EspGeChanCol(esp, col);
    static const f32 q[4][2] = { { 0.0f, 0.0f }, { 1.0f, 0.0f }, { 1.0f, 1.0f }, { 0.0f, 1.0f } };
    GeVtx* v = ge_imm(&m, GE_QUADS, 4, &tex, 0);
    for (int i = 0; i < 4; i++, v++) {
        f32 px = x0 + sx * q[i][0];
        f32 py = y0 - sy * q[i][1];
        ge_xf(v, esp->m_Mat, px, py, z);
        EspGeTexGen(v, tm, proj3d, px, py, z);
        v->c = c;
    }
}

// Base move: only reached for an id without its own class; logs the id.
void cEsp::move()
{
    pLog->err(0, 0, "ESP : ESP_ID[%x] move() invalid", m_Id);
}

// Per-frame update shared by every effect: detaches from the parent parts after m_Release_time
// frames, moves, scales and colours the effect, and kills it (PushEsp) when m_Life_time reaches
// m_Life_max. Returns 0 when the effect died this frame.
int cEsp::CommonMove()
{
    if (parent != pEffParentWorld && m_Release_time != 0xFF && m_Release_time <= m_Life_time) {
        ApplyMatrix(parent->mat);
        parent = pEffParentWorld;
    }
    if (m_Pos_start_cnt == 0 || m_Pos_start_cnt <= m_Life_time) {
        PSVECAdd(&m_Pos, &m_Speed, &m_Pos);
        PSVECAdd(&m_Speed, &m_Speed_plus, &m_Speed);
        PSVECScale(&m_Speed, &m_Speed, m_D_speed);
    }
    if (m_Size_start_cnt == 0 || m_Size_start_cnt <= m_Life_time) {
        m_Size_mul += m_Size_plus;
        m_Size_plus *= m_D_size_plus;
        if (m_Size_mul <= 0.0f) {
            PushEsp(this);
            return 0;
        }
    }
    PSVECAdd(&m_Ang, &m_Ang_plus, &m_Ang);
    if (!ColorUpdate()) {
        return 0;
    }
    if (m_Life_max != 0 && m_Life_max <= m_Life_time) {
        PushEsp(this);
        return 0;
    }
    m_Life_time++;
    m_Radius = SQRTF(m_Size_base_x * m_Size_base_x + m_Size_base_y * m_Size_base_y) * m_Size_mul;
    return 1;
}

// Colour envelope: fades in over the first m_Col_max_cnt frames (alpha, and rgb for Blend_type 3),
// holds for m_Col_start_cnt frames, then multiplies rgba by m_Col_d_* every frame (clamped to 255)
// and kills the effect when alpha drops below 4. Returns 0 when it died.
int cEsp::ColorUpdate()
{
    if (m_Col_max_cnt < m_Life_time) {
        if (m_Col_max_cnt + m_Col_start_cnt <= m_Life_time) {
            m_Col_r *= m_Col_d_r;
            m_Col_g *= m_Col_d_g;
            m_Col_b *= m_Col_d_b;
            m_Col_a *= m_Col_d_a;
            if (m_Col_r > 255.0f) {
                m_Col_r = 255.0f;
            }
            if (m_Col_g > 255.0f) {
                m_Col_g = 255.0f;
            }
            if (m_Col_b > 255.0f) {
                m_Col_b = 255.0f;
            }
            if (m_Col_a > 255.0f) {
                m_Col_a = 255.0f;
            }
            if (m_Col_a < 4.0f) {
                PushEsp(this);
                return 0;
            }
        }
    } else if (m_Col_max_cnt != 0) {
        f32 rate = (f32) m_Life_time / (f32) m_Col_max_cnt;
        if (m_Blend_type == 3) {
            m_Col_r = (f32) m_Col_start_r * rate;
            m_Col_g = (f32) m_Col_start_g * rate;
            m_Col_b = (f32) m_Col_start_b * rate;
        }
        m_Col_a = (f32) m_Col_start_a * rate;
    }
    return 1;
}

// Base per-id parameter set-up: nothing to read (returns 1); ids with their own work override it.
int cEsp::SetFreeWork(cEspSeqTbl* pSeq, u32* pRand_seed)
{
    return 1;
}

// Advances the texture animation: m_Anm_cnt accumulates m_Anm_rate (1/32 frame units) against the
// current pattern's frame count and steps m_Ptn_no; at the end Loop 0 returns 0 (animation over,
// callers stop drawing), 1 restarts, 2 holds the last pattern. Same for the mask animation
// (m_MaskTex_id / m_MaskPtn_no) when Tool_flg 0x4000.
int cEsp::AnmMove()
{
    cAnm* anm;
    u32 time;

    if (!EspGetAnmAddr(m_Tex_id, &anm)) {
        pLog->err(0, 0, "ESP : TexId[%x] no data", m_Tex_id);
        return 0;
    }
    if (anm->Data_num == 0) {
        time = 1;
    } else {
        time = anm->Frame_cnt[anm->Frames + m_Ptn_no];
    }
    m_Anm_cnt += m_Anm_rate;
    while ((m_Anm_cnt >> 5) > (u16) time) {
        m_Ptn_no++;
        m_Anm_cnt -= time << 5;
        if (m_Ptn_no >= anm->Frames) {
            switch (anm->Loop & 3) {
            case 0:
                return 0;
            case 1:
                m_Ptn_no = 0;
                break;
            case 2:
                m_Ptn_no = anm->Frames - 1;
                break;
            }
        }
    }
    if (m_Tool_flg & 0x4000) {
        if (!EspGetAnmAddr(m_MaskTex_id, &anm)) {
            pLog->err(0, 0, "ESP : MaskTexId[%x] no data", m_Tex_id);
            return 0;
        }
        if (anm->Data_num == 0) {
            time = 1;
        } else {
            time = anm->Frame_cnt[anm->Frames + m_MaskPtn_no];
        }
        m_MaskAnm_cnt += m_Anm_rate;
        while ((m_MaskAnm_cnt >> 5) > (u16) time) {
            m_MaskPtn_no++;
            m_MaskAnm_cnt -= time << 5;
            if (m_MaskPtn_no >= anm->Frames) {
                switch (anm->Loop & 3) {
                case 0:
                    return 0;
                case 1:
                    m_MaskPtn_no = 0;
                    break;
                case 2:
                    m_MaskPtn_no = anm->Frames - 1;
                    break;
                }
            }
        }
    }
    return 1;
}

// Sets the sprite's material colour for the draw, including the light list, the final colour filter
// (EffGetFinalCol) and the distance fade between m_Del_far and m_Del_near. Returns 1 when the
// resulting alpha is non-zero.
#line 1730 "D:/Bio4/Prog/esp_sub.cpp"
int cEsp::ChannelSet()
{
    GXColor col;
    cEspSystem* sys = g_pEspSys;

    if (m_Tool_flg & 0x40) {
        GXSetTevOp(0, 0);
        GXSetTevColorIn(0, 0xF, 8, 0xA, 0xF);
        GXSetTevColorOp(0, 0, 0, 2, 1, 0);
        commonEspLightSet(sys->EspLightEnv.LightData, sys->EspLightEnv.Light_num);
    } else {
        GXSetTevOp(0, 0);
        if (m_Tool_flg & 0x80) {
            GXSetTevColorOp(0, 0, 0, 2, 1, 0);
        }
        if (m_Tool_flg & 0x20000) {
            GXSetTevAlphaOp(0, 0, 0, 2, 1, 0);
        }
        GXSetNumChans(1);
        GXSetChanCtrl(4, 0, 0, 0, 0, 0, 2);
    }
    int ret = ChannelCol(&col);
    GXSetChanMatColor(4, col);
    return ret;
}

// PSP: ChannelSet's colour without the GX state: 1 when its alpha is not zero
int cEsp::ChannelCol(GXColor* out)
{
    GXColor col;
    GXColor fin;
    Vec p;
    Vec dir;
    Vec d;

    if (m_Flg & 1) {
        col.r = (u8) (m_Col_r * m_Col_a * (1.0f / 255.0f));
        col.g = (u8) (m_Col_g * m_Col_a * (1.0f / 255.0f));
        col.b = (u8) (m_Col_b * m_Col_a * (1.0f / 255.0f));
        col.a = 0xFF;
    } else {
        col.r = (u8) m_Col_r;
        col.g = (u8) m_Col_g;
        col.b = (u8) m_Col_b;
        col.a = (u8) m_Col_a;
    }
    if (!(m_Flg & 4) && EffIsSetFinalCol()) {
        EffGetFinalCol(&fin);
        col.r = (u32) col.r * fin.r >> 8;
        col.g = (u32) col.g * fin.g >> 8;
        col.b = (u32) col.b * fin.b >> 8;
        col.a = (u32) col.a * fin.a >> 8;
    }
    if (m_Del_far != 0) {
        CAMERA* cam;
        f32 dot;

        if (parent != pEffParentWorld) {
            PSMTXMultVec(parent->mat, &m_Pos, &p);
        } else {
            p = m_Pos;
        }
        cam = &pG->Camera;
        dir.x = cam->param.Target.x - cam->param.Campos.x;
        dir.y = cam->param.Target.y - cam->param.Campos.y;
        dir.z = cam->param.Target.z - cam->param.Campos.z;
        // PSP port (PS2 ColorSet reads a ready direction): normalized once per camera; r2off bit 0x10: every sprite
        static Vec s_raw, s_dir;
        if ((re4_r2off & 0x10) || dir.x != s_raw.x || dir.y != s_raw.y || dir.z != s_raw.z) {
            s_raw = dir;
#line 1798 "D:/Bio4/Prog/esp_sub.cpp"
            VECNormalize(&dir, &dir);
            s_dir = dir;
        } else {
            dir = s_dir;
        }
        d.x = p.x - cam->param.Campos.x;
        d.y = p.y - cam->param.Campos.y;
        d.z = p.z - cam->param.Campos.z;
        dot = PSVECDotProduct(&dir, &d);
        if (dot < m_Del_far * 10.0f) {
            f32 rate = 1.0f - (m_Del_far * 10.0f - dot) / ((m_Del_far - m_Del_near) * 10.0f);
#if RE4_PSP
            // PS2 0x1ef1cc: nothing nearer than m_Del_near. The GameCube code let the alpha wrap around
            if (rate < 0.0f) {
                rate = 0.0f;
            }
#endif
            if (m_Flg & 1) {
                col.r = (u8) (col.r * rate);
                col.g = (u8) (col.g * rate);
                col.b = (u8) (col.b * rate);
            } else {
                col.a = (u8) (col.a * rate);
            }
        }
    }
    *out = col;
    return col.a != 0;
}

// Transforms position, speed and acceleration by m (world attachment); with Tool_flg bit 0 also
// rotates m_Ang by the matrix.
void cEsp::ApplyMatrix(Mtx pMat)
{
    Mtx r;

    PSMTXMultVec(pMat, &m_Pos, &m_Pos);
    PSMTXMultVecSR(pMat, &m_Speed, &m_Speed);
    PSMTXMultVecSR(pMat, &m_Speed_plus, &m_Speed_plus);
    if (m_Tool_flg & 1) {
        low_RotMatrix(r, &m_Ang);
        PSMTXConcat(pMat, r, r);
        Matrix2AxisAngle(r, &m_Ang);
    }
}

// GX state shared by the sprite draws: no culling, alpha compare, Z test without write, one TEV
// stage with texture matrix 0x1E.
void cEsp::CommonStateSet()
{
    GXSetCullMode(0);
    GXSetAlphaCompare(4, 1, 1, 4, 1);
    GXSetZMode(1, 3, 0);
    GXSetNumTevStages(1);
    GXSetTevOrder(0, 0, 0, 4);
    GXSetNumTexGens(1);
    GXSetTexCoordGen(0, 1, 4, 0x1E);
}

// Effects are pool objects: the constructor does nothing (PullEsp clears the work).
cEsp::cEsp()
{
}

// Nothing to release in the base class.
cEsp::~cEsp()
{
}

// Hook run by PushEsp for ids that own external resources (cloth, buffers); empty in the base.
void cEsp::Destruct()
{
}

// Spawns record `no` of est table (owner, id) as one esp at the origin (identity matrix, fixed seed),
// bypassing the sequence timing; only Kind 0 records are allowed. bNoSuspend == 1 marks it with
// Core_flg bit 0 (kept through pauses). Returns 1 with *out = the esp, 0 (with the dummy) on error.
int EspEstSetSelect(int owner, int id, int no, cEsp** ppEsp, int bNoSuspend)
{
    cEspSeqHead* head;
    cEspSeqTbl* rec;
    cEffectCore info;
    Mtx m;
    u8 type;

    head = EspGetEstAddr(owner, id, 0);
    if (head == 0) {
        pLog->err(0, 0, "EspEstSetSelect:[%x/0x%02x] OWNER Invalid", owner, id);
        return 0;
    }
    if ((u32) no >= head->num) {
        pLog->err(0, 0, "EspEstSetSelect() : invalid no[%d] MAX=%d", no, head->num);
        return 0;
    }
    u32 seed = 0x12345678;
    rec = &head->SeqTbl[no];
    type = rec->Kind;
    if (type != 0) {
        if (type == 1) {
            pLog->err(0, 0, "EspEstSetSelect : can't call Espgen.");
            return 0;
        }
        pLog->err(0, 0, "EspEstSetSelect : KIND[%d] is invalid.", type);
        return 0;
    }
    PSMTXIdentity(m);
    memclr_asm(&info, sizeof(info));
    if (bNoSuspend == 1) {
        info.Core_flg |= 1;
    }
    return EspSeqSet(rec, &info, &seed, 0, &m, 0, 0.0f, ppEsp, 0, 0) == 1;
}

// Creates one esp from an effect record (Id 0xFC..0xFF are effect models, made by EfmSeqSet): copies
// the record, resolves the parent, runs the id's SetFreeWork and applies the EspSeqOpt overrides.
// Returns 1 with the new esp, or 0 with the dummy esp on failure.
int EspSeqSet(cEspSeqTbl* pSeq, cEffectCore* pCore, u32* pRand_seed, cModel* pMod, Mtx* pMat, int flg, f32 f, cEsp** ppEsp,
              ESPSEQ_CONTROL* pSct, Vec* pOffset)
{
    static int bl[6][4] = {
        {1, 4, 5, 0}, {1, 4, 1, 0}, {1, 1, 1, 0}, {1, 4, 1, 0}, {1, 2, 0, 0}, {1, 4, 5, 0},   // 3, 5: as the PS2 (0x322c70)
    };
    Vec v;
    Mtx m;
    Mtx m2;
    cEsp* e;
    f32 rnd;
    int ret;
    cParts* parts;

    if ((u8) (pSeq->Id + 4) <= 3) {
        EfmSeqSet(pSeq, pCore, pRand_seed, pMod, *pMat, 0, 0.0f, pOffset);
        *ppEsp = EspGetDmyPtr();
        return 1;
    }
    if (pSeq->Id == 0x3F) {
        pLog->err(0, 0, "ESP : ESP_ID[%x] is invalid.", pSeq->Id);
        *ppEsp = EspGetDmyPtr();
        return 0;
    }
    if (pSeq->Id != 3 && pSeq->Id != 9 && pSeq->Id != 0xC && !EspChkTexId(pSeq->Tex_id)) {
        pLog->err(0, 0, "ESP : TEX_ID[%x] not initialized.", pSeq->Tex_id);
        *ppEsp = EspGetDmyPtr();
        return 0;
    }
#ifdef RE4_PSP
    if (!EspFxGate(pSeq, pCore, pRand_seed)) {   // F1 effects budget (esp.cpp): not created, as when the pool is full
        *ppEsp = EspGetDmyPtr();
        return 1;
    }
#endif
    if (PullEsp(&e, pSeq->Id) != 0) {
        EspSetCoreInfo(e, *pCore);
        e->m_Id = pSeq->Id;
        e->m_Tex_id = pSeq->Tex_id;
        e->m_Type = pSeq->Type;
        e->m_Parts_no = pSeq->Parts_no;
        if (!(pCore->Core_flg & 0x1000) && pSeq->Parent_no != 0) {
            pMod = SmdGetObjPtr(pSeq->Parent_no - 1);
            if (pMod == 0) {
                pLog->err(0, 0, "ESP : PARENT_NO[%d] Invalid.", pSeq->Parent_no);
                PushEsp(e);
                *ppEsp = EspGetDmyPtr();
                return 0;
            }
        }
        e->m_Tool_flg = pSeq->Tool_flg;
        if (e->m_Tool_flg & 8) {
            if (fRandSeed1_1(pRand_seed) > 0.0f) {
                e->m_Tool_flg |= 2;
            } else {
                e->m_Tool_flg &= ~2;
            }
        }
        if (e->m_Tool_flg & 0x10) {
            if (fRandSeed1_1(pRand_seed) > 0.0f) {
                e->m_Tool_flg |= 4;
            } else {
                e->m_Tool_flg &= ~4;
            }
        }
        e->m_Pos = pSeq->Pos;
        e->m_Pos.x += pSeq->R_pos.x * fRandSeed1_1(pRand_seed);
        e->m_Pos.y += pSeq->R_pos.y * fRandSeed1_1(pRand_seed);
        e->m_Pos.z += pSeq->R_pos.z * fRandSeed1_1(pRand_seed);
        e->m_Speed = pSeq->Speed;
        e->m_Speed.x += pSeq->R_speed.x * fRandSeed1_1(pRand_seed);
        e->m_Speed.y += pSeq->R_speed.y * fRandSeed1_1(pRand_seed);
        e->m_Speed.z += pSeq->R_speed.z * fRandSeed1_1(pRand_seed);
        if (flg) {
            v.x = 0.0f;
            v.y = f;
            v.z = 0.0f;
            RotMatrixZXY(m, &v);
            PSMTXMultVecSR(m, &e->m_Speed, &e->m_Speed);
        }
        e->m_D_speed = pSeq->D_speed;
        e->m_Speed_plus = pSeq->Speed_plus;
        e->m_Speed_plus.x += pSeq->R_speed_plus.x * fRandSeed1_1(pRand_seed);
        e->m_Speed_plus.y += pSeq->R_speed_plus.y * fRandSeed1_1(pRand_seed);
        e->m_Speed_plus.z += pSeq->R_speed_plus.z * fRandSeed1_1(pRand_seed);
        e->m_Ang = pSeq->Ang;
        e->m_Ang.x += pSeq->R_ang.x * fRandSeed1_1(pRand_seed);
        e->m_Ang.y += pSeq->R_ang.y * fRandSeed1_1(pRand_seed);
        e->m_Ang.z += pSeq->R_ang.z * fRandSeed1_1(pRand_seed);
        PSVECScale(&e->m_Ang, &e->m_Ang, DEG2RAD);
        e->m_Ang_plus = pSeq->Ang_plus;
        e->m_Ang_plus.x += pSeq->R_ang_plus.x * fRandSeed1_1(pRand_seed);
        e->m_Ang_plus.y += pSeq->R_ang_plus.y * fRandSeed1_1(pRand_seed);
        e->m_Ang_plus.z += pSeq->R_ang_plus.z * fRandSeed1_1(pRand_seed);
        PSVECScale(&e->m_Ang_plus, &e->m_Ang_plus, DEG2RAD);
        e->m_Size_base_x = pSeq->Size_base_x;
        e->m_Size_base_y = pSeq->Size_base_y;
        e->m_Size_mul = 1.0f;
        rnd = pSeq->R_size_base * fRandSeed1_1(pRand_seed);
        e->m_Size_base_x += rnd;
        e->m_Size_base_y += rnd;
        e->m_Size_plus = pSeq->Size_plus;
        e->m_D_size_plus = pSeq->D_size_plus;
        e->m_Col_start_r = pSeq->Col_start_r;
        e->m_Col_start_g = pSeq->Col_start_g;
        e->m_Col_start_b = pSeq->Col_start_b;
        e->m_Col_start_a = pSeq->Col_start_a;
        e->m_Col_r = (f32) pSeq->Col_start_r;
        e->m_Col_g = (f32) pSeq->Col_start_g;
        e->m_Col_b = (f32) pSeq->Col_start_b;
        e->m_Col_a = (f32) pSeq->Col_start_a;
        e->m_Col_d_r = pSeq->Col_d_r;
        e->m_Col_d_g = pSeq->Col_d_g;
        e->m_Col_d_b = pSeq->Col_d_b;
        e->m_Col_d_a = pSeq->Col_d_a;
        if (pSeq->Blend_type > 5) {
            pLog->err(0, 0, "ESP : BLEND_TYPE[%d] Invalid.", pSeq->Blend_type);
            PushEsp(e);
            *ppEsp = EspGetDmyPtr();
            return 0;
        }
        e->m_Blend_type = pSeq->Blend_type;
        e->m_Blend_mode = bl[pSeq->Blend_type][0];
        e->m_Src_factor = bl[pSeq->Blend_type][1];
        e->m_Dst_factor = bl[pSeq->Blend_type][2];
        e->m_Logic_op = bl[pSeq->Blend_type][3];
        if (pSeq->Blend_type == 4) {
            e->m_Flg |= 1;
        }
        e->m_Col_max_cnt = pSeq->Col_max_cnt;
        e->m_Col_start_cnt = pSeq->Col_start_cnt;
        e->m_Pos_start_cnt = pSeq->Pos_start_cnt;
        e->m_Size_start_cnt = pSeq->Size_start_cnt;
        e->m_Life_max = pSeq->Life_max;
        e->m_Life_time = pSeq->Life_time;
        e->m_Ptn_no = pSeq->Ptn_no;
        e->m_Anm_rate = pSeq->Anm_rate + 0x20;
        e->m_Anm_cnt = pSeq->Anm_cnt;
        e->m_Release_time = pSeq->Release_time;
        e->m_Shimmer_type = pSeq->Shimmer_type;
        e->m_Shimmer_pow = pSeq->Shimmer_pow;
        e->m_MaskTex_id = pSeq->MaskTex_id;
        e->m_Del_far = pSeq->Del_far * 10;
        e->m_Del_near = pSeq->Del_near * 10;
        if (e->m_Shimmer_type != 0) {
            e->m_Flg |= 4;
            // PS2 0x1f08b8: tenths of a degree per frame, type 7: -10..10
            f32 lim = e->m_Shimmer_type == 7 ? 10.0f : 360.0f;
            f32 scale = e->m_Shimmer_type == 7 ? 1.0f : 10.0f;
            f32 vx = pSeq->Vec2.x, vy = pSeq->Vec2.y;
            EspHazeSpeed(e)[0] = (s16) ((vx < -lim ? -lim : vx > lim ? lim : vx) * scale);
            EspHazeSpeed(e)[1] = (s16) ((vy < -lim ? -lim : vy > lim ? lim : vy) * scale);
        }
        switch (e->m_Parts_no) {
        case 0xFF:
            e->parent = pEffParentWorld;
            e->ApplyMatrix(*pMat);
            break;
        case 0xF8:
        case 0xF9:
        case 0xFA:
        case 0xFB:
        case 0xFC:
        case 0xFD:
            e->parent = pEffParentWorld;
            e->m_Pos.x += (*pMat)[0][3];
            e->m_Pos.y += (*pMat)[1][3];
            e->m_Pos.z += (*pMat)[2][3];
            break;
        case 0xFE:
            e->parent = pEffParentWorld;
            if (pSeq->Release_time != 0) {
                pLog->warn(0, 0, "ESP:ReleaseTime not 0 but no parent.");
            }
            break;
        default:
            if (pMod == 0) {
                pLog->err(0, 0, "ESP : PARTS_NO[%d] but Not on parts.", e->m_Parts_no);
                PushEsp(e);
                *ppEsp = EspGetDmyPtr();
                return 0;
            }
            if (e->m_Parts_no < pMod->nParts) {
                if (e->m_Tool_flg & 0x20) {
                    parts = pMod->getPartsPtr(e->m_Parts_no);
                    PSMTXIdentity(m2);
                    low_RotMatrix(m2, &pMod->ang);
                    PSMTXMultVecSR(m2, &pSeq->Pos, &v);
                    m2[0][3] = parts->mat[0][3] + v.x;
                    m2[1][3] = parts->mat[1][3] + v.y;
                    m2[2][3] = parts->mat[2][3] + v.z;
                    e->parent = pEffParentWorld;
                    e->m_Pos.x = 0.0f;
                    e->m_Pos.y = 0.0f;
                    e->m_Pos.z = 0.0f;
                    e->ApplyMatrix(m2);
                    e->m_Pos.x += pSeq->R_pos.x * fRandSeed1_1(pRand_seed);
                    e->m_Pos.y += pSeq->R_pos.y * fRandSeed1_1(pRand_seed);
                    e->m_Pos.z += pSeq->R_pos.z * fRandSeed1_1(pRand_seed);
                } else {
                    e->m_pMod = pMod;
                    e->m_Guid_pMod = pMod->guid;
                    e->parent = pMod->getPartsPtr(e->m_Parts_no);
                    if (pOffset) {
                        PSVECAdd(&e->m_Pos, pOffset, &e->m_Pos);
                    }
                }
            } else {
                pLog->err(0, 0, "ESP : PARTS_NO[%d] is invalid(MAX:%d).", e->m_Parts_no, pMod->nParts);
                PushEsp(e);
                *ppEsp = EspGetDmyPtr();
                return 0;
            }
            break;
        }
        ret = e->SetFreeWork(pSeq, pRand_seed);
        if (pSct) {
            if (pSct->OverWrite_flg & 1) {
                e->m_Speed = pSct->Speed;
                e->m_Speed.x += pSeq->R_speed.x * fRandSeed1_1(pRand_seed);
                e->m_Speed.y += pSeq->R_speed.y * fRandSeed1_1(pRand_seed);
                e->m_Speed.z += pSeq->R_speed.z * fRandSeed1_1(pRand_seed);
            }
            if (pSct->OverWrite_flg & 2) {
                e->m_Size_base_x = pSct->Size_base_x;
                e->m_Size_base_y = pSct->Size_base_y;
            }
            if (pSct->OverWrite_flg & 4) {
                e->m_Col_start_r = pSct->Col_start_r;
                e->m_Col_start_g = pSct->Col_start_g;
                e->m_Col_start_b = pSct->Col_start_b;
                e->m_Col_start_a = pSct->Col_start_a;
                e->m_Col_r = (f32) pSct->Col_start_r;
                e->m_Col_g = (f32) pSct->Col_start_g;
                e->m_Col_b = (f32) pSct->Col_start_b;
                e->m_Col_a = (f32) pSct->Col_start_a;
            }
            if (pSct->Mul_flg & 1) {
                e->m_Speed.x *= pSct->Speed.x;
                e->m_Speed.y *= pSct->Speed.y;
                e->m_Speed.z *= pSct->Speed.z;
            }
            if (pSct->Mul_flg & 2) {
                e->m_Size_base_x *= pSct->Size_base_x;
                e->m_Size_base_y *= pSct->Size_base_y;
            }
            if (pSct->Mul_flg & 4) {
                f32 c;
                c = (f32) e->m_Col_start_r * (f32) (int) pSct->Col_start_r * (1.0f / 255.0f);
                if (c > 255.0f) {
                    c = 255.0f;
                }
                if (c < 0.0f) {
                    c = 0.0f;
                }
                e->m_Col_start_r = (u8) c;
                c = (f32) e->m_Col_start_g * (f32) (int) pSct->Col_start_g * (1.0f / 255.0f);
                if (c > 255.0f) {
                    c = 255.0f;
                }
                if (c < 0.0f) {
                    c = 0.0f;
                }
                e->m_Col_start_g = (u8) c;
                c = (f32) e->m_Col_start_b * (f32) (int) pSct->Col_start_b * (1.0f / 255.0f);
                if (c > 255.0f) {
                    c = 255.0f;
                }
                if (c < 0.0f) {
                    c = 0.0f;
                }
                e->m_Col_start_b = (u8) c;
                c = (f32) e->m_Col_start_a * (f32) (int) pSct->Col_start_a * (1.0f / 255.0f);
                if (c > 255.0f) {
                    c = 255.0f;
                }
                if (c < 0.0f) {
                    c = 0.0f;
                }
                e->m_Col_start_a = (u8) c;
                e->m_Col_r = (f32) e->m_Col_start_r;
                e->m_Col_g = (f32) e->m_Col_start_g;
                e->m_Col_b = (f32) e->m_Col_start_b;
                e->m_Col_a = (f32) e->m_Col_start_a;
            }
            if (pSct->Add_flg & 1) {
                e->m_Speed.x += pSct->Speed.x;
                e->m_Speed.y += pSct->Speed.y;
                e->m_Speed.z += pSct->Speed.z;
            }
            if (pSct->Add_flg & 2) {
                e->m_Size_base_x += pSct->Size_base_x;
                e->m_Size_base_y += pSct->Size_base_y;
            }
            if (pSct->Add_flg & 4) {
                f32 c;
                c = (f32) e->m_Col_start_r + (f32) (int) pSct->Col_start_r * (1.0f / 255.0f);
                if (c > 255.0f) {
                    c = 255.0f;
                }
                if (c < 0.0f) {
                    c = 0.0f;
                }
                e->m_Col_start_r = (u8) c;
                c = (f32) e->m_Col_start_g + (f32) (int) pSct->Col_start_g * (1.0f / 255.0f);
                if (c > 255.0f) {
                    c = 255.0f;
                }
                if (c < 0.0f) {
                    c = 0.0f;
                }
                e->m_Col_start_g = (u8) c;
                c = (f32) e->m_Col_start_b + (f32) (int) pSct->Col_start_b * (1.0f / 255.0f);
                if (c > 255.0f) {
                    c = 255.0f;
                }
                if (c < 0.0f) {
                    c = 0.0f;
                }
                e->m_Col_start_b = (u8) c;
                c = (f32) e->m_Col_start_a + (f32) (int) pSct->Col_start_a * (1.0f / 255.0f);
                if (c > 255.0f) {
                    c = 255.0f;
                }
                if (c < 0.0f) {
                    c = 0.0f;
                }
                e->m_Col_start_a = (u8) c;
                e->m_Col_r = (f32) e->m_Col_start_r;
                e->m_Col_g = (f32) e->m_Col_start_g;
                e->m_Col_b = (f32) e->m_Col_start_b;
                e->m_Col_a = (f32) e->m_Col_start_a;
            }
        }
    } else {
        ret = 0;
    }
    if (ret == 0) {
        *ppEsp = EspGetDmyPtr();
        if (e->m_Be_flg & 1) {
            PushEsp(e);
        }
        return 0;
    }
    *ppEsp = e;
    return ret;
}

// Bilinear point of the quad p0 p1 p2 p3 at (u, v).
void GetPosXY(Vec* p0, Vec* p1, Vec* p2, Vec* p3, f32 u, f32 v, Vec* ret)
{
    static Vec v0;
    static Vec v1;
    static Vec v2;

    PSVECSubtract(p1, p0, &v0);
    PSVECSubtract(p2, p3, &v1);
    PSVECScale(&v0, &v0, u);
    PSVECScale(&v1, &v1, u);
    PSVECAdd(&v0, p0, &v0);
    PSVECAdd(&v1, p3, &v1);
    PSVECSubtract(&v1, &v0, &v2);
    PSVECScale(&v2, &v2, v);
    PSVECAdd(&v2, &v0, ret);
}

// esp1b work at cEsp+0xF8: the quad is subdivided div x div times.
struct Esp1bSpWork {
    u32 div;   // 0x00
    Vec p1;    // 0x04 corner offsets from the unit quad (0,1,1) (1,1,1) (1,0,1) (0,0,1)
    Vec p2;    // 0x10
    Vec p3;    // 0x1C
};

// Draws esp1b's deformed sprite: the unit quad with the three corner offsets of Esp1bSpWork,
// subdivided div x div, as textured quads with an up normal.
void Esp1b_SpTrans(cEsp* esp, const GeMode* m, GXTexObj* tex, GXTexObj* mask, u32 c, const f32 (*tm)[4])
{
    static Vec p0;
    static Vec p1;
    static Vec p2;
    static Vec p3;
    static Vec ret;
    // PSP port: cEsp1b::m_Free follows cEsp (0xF8); pad_EC[0xC] is 0xFC under gcc (div read from Vec0.x: hang / overrun, r214)
    Esp1bSpWork* w = (Esp1bSpWork*) ((u8*)esp + sizeof(cEsp));
    u32 div;
    u32 i;
    u32 j;
    f32 step;

    div = w->div;
    p0.x = 0.0f;
    p0.y = 1.0f;
    p0.z = 1.0f;
    p1.x = w->p1.x + 1.0f;
    p1.y = w->p1.y + 1.0f;
    p1.z = w->p1.z + 1.0f;
    p2.x = w->p2.x + 1.0f;
    p2.y = w->p2.y + 0.0f;
    p2.z = w->p2.z + 1.0f;
    p3.x = w->p3.x + 0.0f;
    p3.y = w->p3.y + 0.0f;
    p3.z = w->p3.z + 1.0f;
    if (div == 0 || div > 64) {
        return;
    }
    step = 1.0f / (f32) div;
    for (i = 0; i < div; i++) {   // PSP: a row of quads per call; uvs through the texture matrix (texmtx 0x1E)
        GeVtx* v = ge_imm(m, GE_QUADS, div * 4, tex, mask);
        for (j = 0; j < div; j++) {
            static const u8 k[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
            for (int n = 0; n < 4; n++, v++) {
                f32 u = (j + k[n][0]) * step, t = (i + k[n][1]) * step;
                GetPosXY(&p0, &p1, &p2, &p3, u, t, &ret);
                ge_xf(v, esp->m_Mat, ret.x, ret.y, ret.z);
                v->u = tm[0][0] * u + tm[0][1] * t + tm[0][2] + tm[0][3];
                v->v = tm[1][0] * u + tm[1][1] * t + tm[1][2] + tm[1][3];
                v->c = c;
            }
        }
    }
}

// The split object's .sdata is padded to 8 bytes.
asm(".section .sdata; .balign 8");
