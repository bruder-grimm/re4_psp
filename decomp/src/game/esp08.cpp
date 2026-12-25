// game/esp08.cpp: effect id 0x08, a scrolling tiled texture sprite (water flow, fog sheets, energy
// fields). Esp08_TransShimmer draws the same tiling as a heat shimmer for EspCommonTransShimmer.

#include "atari.h"
#include "light.h"
#include "gx.h"
#include "global.h"
#include "math_sub.h"
#include "esp.h"
#include "main_sub.h"
#include "tpl.h"
#include "espgen.h"
#include "view.h"
#include "ge_imm.h"

// Scrolling-texture sprite (Esp08_Trans) and the heat-shimmer variant (Esp08_TransShimmer).
typedef struct tagESP08_WK {
    f32 Div_x;     // 0x00 texture repeat along s (>= 1)
    f32 Div_y;     // 0x04 texture repeat along t
    f32 Spd_x;      // 0x08 scroll speed
    f32 Spd_y;      // 0x0C
    f32 Scr_x;      // 0x10 scroll offset (kept in 0..1)
    f32 Scr_y;      // 0x14
    u8 Mask_type;   // 0x18 0/1
    u8 pad_19[3];
    f32 Base_alpha;     // 0x1C initial alpha (esp->colA)
    u8 Room_del_frame; // 0x20 frames the alpha fades in (0: none)
    u8 Room_del_cnt;    // 0x21
} ESP08_WK;

class cEsp08 : public cEsp {
public:
    ESP08_WK m_Free;  // 0xF8

    virtual void move();
    virtual int SetFreeWork(cEspSeqTbl* gen, u32* seed);
};

cEsp* Esp08_Create();
void Esp08_Trans(cEsp08* esp);
void Esp08_TransShimmer(cEsp08* esp, int type);


#define ESP_PARTS_SCREEN(esp) ((s8) (esp)->m_Parts_no >= -8 && (s8) (esp)->m_Parts_no <= -3)

void EspGeMode(cEsp* esp, GeMode* m);
u32 EspGeColor(cEsp* esp, GXColor col, GeMode* m);
GXTexObj* EspGeMask(cEsp* esp, GXTexObj* tex, int slot = 1);
GXTexObj* EspGeStd(cEsp* esp, GeMode* m, ESP_TEX_WK** tw, u32* c);   // esp01.cpp
void EspHazeTrans(cEsp* esp, const GeMode* m, u32 c, GXTexObj* mask, f32 px, f32 py, f32 px1, f32 py1, f32 dist, f32 s0,
                  f32 t0, f32 s1, f32 t1);   // esp_sub.cpp
u32 EspGeChanCol(cEsp* esp, GXColor col);
void EspGeTexGen(GeVtx* v, const f32 (*tm)[4], int proj, f32 x, f32 y, f32 z);

// PSP: one tile of the scrolling texture quad as GE vertices in the sprite matrix mtx; uv: gen 0 the tile's (s, t)
// through the texture matrix tm (texmtx 0x1E), gen 1 / 2 the position through tm (affine / projective: the shimmer's
// screen copy).
static void Esp08Quad(const GeMode* m, GXTexObj* tex, GXTexObj* mask, u32 c, const f32 (*mtx)[4], const f32 (*tm)[4], int gen,
                      f32 x, f32 y, f32 x1, f32 y1, f32 z, f32 s0, f32 t0, f32 s1, f32 t1)
{
    static const u8 k[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
    GeVtx* v = ge_imm(m, GE_QUADS, 4, tex, mask);

    for (int n = 0; n < 4; n++, v++) {
        f32 px = k[n][0] ? x1 : x;
        f32 py = k[n][1] ? y1 : y;
        ge_xf(v, mtx, px, py, z);
        if (gen) {
            EspGeTexGen(v, tm, gen - 1, px, py, z);
        } else {
            EspGeTexGen(v, tm, 0, k[n][0] ? s1 : s0, k[n][1] ? t1 : t0, 1.0f);
        }
        v->c = c;
    }
}

// PSP: the whole grid as one sheet with a repeating texture (the tiles below put the same picture together from Div_x x Div_y
// quads: 730 for the lake's water, most of them off screen). 0: the texture cannot repeat (mask, part of a picture, size).
static int Esp08Sheet(const GeMode* m, const GXTexObj* tex, const GXTexObj* mask, u32 c, const f32 (*mtx)[4], const f32 (*tm)[4],
                      const ESP08_WK* w, f32 x0, f32 y0, f32 sx, f32 sy, f32 z, f32 s0, f32 t0, f32 s1, f32 t1)
{
    static const u8 k[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };

    if (mask != NULL || fabsf(tm[0][0]) != 1.0f || fabsf(tm[1][1]) != 1.0f) {
        return 0;
    }
    GeVtx q[4];
    for (int n = 0; n < 4; n++) {
        f32 s = s0 + (s1 - s0) * (k[n][0] * w->Div_x - w->Scr_x);
        f32 t = t0 + (t1 - t0) * (k[n][1] * w->Div_y - w->Scr_y);
        ge_xf(&q[n], mtx, x0 + k[n][0] * sx, y0 - k[n][1] * sy, z);
        EspGeTexGen(&q[n], tm, 0, s, t, 1.0f);
        q[n].c = c;
    }
    return ge_imm_sheet(m, q, tex);
}

// One tile of the scrolling texture quad (position, normal, texture coordinate). PSP: GE vertices (gm, gtex, gmask,
// gc, gtm, ggen of the caller).
#define ESP08_QUAD(px, py, px1, py1, ps0, pt0, ps1, pt1)                                          \
    Esp08Quad(&gm, gtex, gmask, gc, esp->m_Mat, gtm, ggen, px, py, px1, py1, z, ps0, pt0, ps1, pt1);

// Same tile with the mask texture coordinates (maskType 1: the mask is stretched over the
// whole sprite, so every tile gets its own part of it). PSP: the GE mask shares the tile's uvs (TODO: the stretched
// mask coordinates pu / pv are lost).
#define ESP08_QUAD2(px, py, px1, py1, ps0, pt0, ps1, pt1, pu0, pv0, pu1, pv1)                     \
    ESP08_QUAD(px, py, px1, py1, ps0, pt0, ps1, pt1)

// The sprite is covered with rateX x rateY copies of the texture, scrolled by (ofsX, ofsY):
// the tile that wraps in both directions first, then the wrapping column, the wrapping row and
// the full grid, each tile a separate quad (the last column/row is cut at the sprite edge).
// In the mask (ind) arms du/dv are assigned BEFORE u0/v0: where du is the plain reciprocal
// `1.0f / w->Div_x`, the original's u0 multiply reuses du's register (`fmadds f20,f0,f30,f13`),
// i.e. the reciprocal was computed for du first and cse folded u0's copy of it into du.
// First tile: the original's non-mask quad stores the copies (x, y, ss1, st1) and the mask quad
// the originals (x0, y0, s1, t1). Ours links each copy to its original in cse1 (the copy is
// promoted to canonical: its last use is beyond the ebb and later than the original's), gcse
// copy-propagates it back and cse2 canonicalises again, so one register serves both quads;
// the codeless asm after each copy makes it opaque (COMPILER-DIFF: first-tile copy canon).
// The mask arm's du/dv divides sit in a `do { } while (0)`: as plain statements the scheduler's
// non-pipelined divider (fdivs blockage 17) delays the `cu + du` / `cv + dv` adds past the
// second y0 store, so reload inherits the first y0 reload; the original has the adds right
// after GXBegin and reloads y0 twice, as if the divides sat in another block. The loop notes
// give exactly that: NOTE_INSN_LOOP_END ends the cse1 ebb and is a haifa scheduling barrier
// for the insn that follows (COMPILER-DIFF: candidate (first-tile divider blockage)).
// The `=m` keep-alive after the mask quad keeps y and st1 live through it (global-alloc order
// y after the double loop's 0x4330 magic, st1 after y1: f24/f21 as the original) without
// touching ss1/x. See "DOL esp08/esp18 final closer" in docs/research/.
#define ESP08_TILES()                                                                             \
    ds = s1 - s0;                                                                                 \
    dt = t1 - t0;                                                                                 \
    remX = 1.0f - (w->Div_x - (f32) (u32) w->Div_x);                                              \
    remY = 1.0f - (w->Div_y - (f32) (u32) w->Div_y);                                              \
    numX = (u32) w->Div_x + 1;                                                                    \
    numY = (u32) w->Div_y + 1;                                                                    \
    if (remX == 1.0f) {                                                                           \
        remX = 0.0f;                                                                              \
        numX--;                                                                                   \
    }                                                                                             \
    if (remY == 1.0f) {                                                                           \
        remY = 0.0f;                                                                              \
        numY--;                                                                                   \
    }                                                                                             \
    tileH = -sy / w->Div_y;                                                                       \
    tileW = sx / w->Div_x;                                                                        \
    if (w->Scr_x != 0.0f) {                                                                        \
        if (w->Scr_y != 0.0f) {                                                                    \
            x = x0; asm("" : "+f"(x)); /* COMPILER-DIFF: candidate (first-tile copy canon) */  \
            y = y0; asm("" : "+f"(y));                                                            \
            y1 = y + tileH * w->Scr_y;                                                             \
            x1 = x + tileW * w->Scr_x;                                                             \
            st0 = t0 + dt * (1.0f - w->Scr_y);                                                     \
            ss0 = s0 + ds * (1.0f - w->Scr_x);                                                     \
            st1 = t1; asm("" : "+f"(st1));                                                        \
            ss1 = s1; asm("" : "+f"(ss1));                                                        \
            if (!ind) {                                                                           \
                ESP08_QUAD(x, y, x1, y1, ss0, st0, ss1, st1)                                      \
            } else {                                                                              \
                f32 cu = 0.0f;                                                                    \
                f32 cv = 0.0f;                                                                    \
                do { /* COMPILER-DIFF: candidate (first-tile divider blockage): the loop notes */ \
                    du = w->Scr_x / w->Div_x; /* end the cse1 ebb and are a haifa barrier, so   */ \
                    dv = w->Scr_y / w->Div_y; /* the divides are scheduled as in another block  */ \
                } while (0);                                                                      \
                ESP08_QUAD2(x0, y0, x1, y1, ss0, st0, s1, t1, cu, cv, cu + du, cv + dv)           \
                asm("" : "=m"(inv[0][0]) : "f"(y), "f"(st1)); /* COMPILER-DIFF: candidate (keep-alive, global-alloc order) */ \
            }                                                                                     \
        }                                                                                         \
        y = y0 + tileH * w->Scr_y;                                                                 \
        for (i = 0; i < numY; i++) {                                                              \
            if (i == numY - 1) {                                                                  \
                y1 = y0 - sy;                                                                     \
                st1 = t1 - dt * (remY + w->Scr_y);                                                 \
            } else {                                                                              \
                st1 = t1;                                                                         \
                y1 = y + tileH;                                                                   \
            }                                                                                     \
            x1 = x0 + tileW * w->Scr_x;                                                            \
            ss0 = s0 + ds * (1.0f - w->Scr_x);                                                     \
            if (ind) {                                                                            \
                if (i == numY - 1) {                                                              \
                    du = w->Scr_x / w->Div_x;                                                      \
                    dv = (1.0f - w->Scr_y) / w->Div_y;                                             \
                    u0 = 0.0f;                                                                    \
                    v0 = (f32) i * (1.0f / w->Div_y) + w->Scr_y / w->Div_y;                        \
                } else {                                                                          \
                    du = w->Scr_x / w->Div_x;                                                      \
                    dv = 1.0f / w->Div_y;                                                         \
                    u0 = 0.0f;                                                                    \
                    v0 = (f32) i * (1.0f / w->Div_y) + w->Scr_y / w->Div_y;                        \
                }                                                                                 \
            }                                                                                     \
            if (!ind) {                                                                           \
                ESP08_QUAD(x0, y, x1, y1, ss0, t0, s1, st1)                                       \
            } else {                                                                              \
                ESP08_QUAD2(x0, y, x1, y1, ss0, t0, s1, st1, u0, v0, u0 + du, v0 + dv)            \
            }                                                                                     \
            y = y1;                                                                               \
        }                                                                                         \
    }                                                                                             \
    if (w->Scr_y != 0.0f) {                                                                        \
        x = x0 + tileW * w->Scr_x;                                                                 \
        st0 = t0 + dt * (1.0f - w->Scr_y);                                                         \
        y1 = y0 + tileH * w->Scr_y;                                                                \
        for (j = 0; j < numX; j++) {                                                              \
            if (j == numX - 1) {                                                                  \
                x1 = x0 + sx;                                                                     \
                ss1 = s1 - ds * (remX + w->Scr_x);                                                 \
            } else {                                                                              \
                ss1 = s1;                                                                         \
                x1 = x + tileW;                                                                   \
            }                                                                                     \
            if (ind) {                                                                            \
                if (j == numX - 1) {                                                              \
                    du = (1.0f - w->Scr_x) / w->Div_x;                                             \
                    dv = w->Scr_y / w->Div_y;                                                      \
                    u0 = (f32) j * (1.0f / w->Div_x) + w->Scr_x / w->Div_x;                        \
                    v0 = 0.0f;                                                                    \
                } else {                                                                          \
                    du = 1.0f / w->Div_x;                                                         \
                    dv = w->Scr_y / w->Div_y;                                                      \
                    u0 = (f32) j * (1.0f / w->Div_x) + w->Scr_x / w->Div_x;                        \
                    v0 = 0.0f;                                                                    \
                }                                                                                 \
            }                                                                                     \
            if (!ind) {                                                                           \
                ESP08_QUAD(x, y0, x1, y1, s0, st0, ss1, t1)                                       \
            } else {                                                                              \
                ESP08_QUAD2(x, y0, x1, y1, s0, st0, ss1, t1, u0, v0, u0 + du, v0 + dv)            \
            }                                                                                     \
            x = x1;                                                                               \
        }                                                                                         \
    }                                                                                             \
    y = y0 + tileH * w->Scr_y;                                                                     \
    for (i = 0; i < numY; i++) {                                                                  \
        if (i == numY - 1) {                                                                      \
            y1 = y0 - sy;                                                                         \
            st1 = t1 - dt * (remY + w->Scr_y);                                                     \
        } else {                                                                                  \
            st1 = t1;                                                                             \
            y1 = y + tileH;                                                                       \
        }                                                                                         \
        x = x0 + tileW * w->Scr_x;                                                                 \
        for (j = 0; j < numX; j++) {                                                              \
            if (j == numX - 1) {                                                                  \
                x1 = x0 + sx;                                                                     \
                ss1 = s1 - ds * (remX + w->Scr_x);                                                 \
            } else {                                                                              \
                ss1 = s1;                                                                         \
                x1 = x + tileW;                                                                   \
            }                                                                                     \
            if (ind) {                                                                            \
                if (i == numY - 1) {                                                              \
                    if (j == numX - 1) {                                                          \
                        du = (1.0f - w->Scr_x) / w->Div_x;                                         \
                        dv = (1.0f - w->Scr_y) / w->Div_y;                                         \
                        u0 = (f32) j * (1.0f / w->Div_x) + w->Scr_x / w->Div_x;                    \
                        v0 = (f32) i * (1.0f / w->Div_y) + w->Scr_y / w->Div_y;                    \
                    } else {                                                                      \
                        du = 1.0f / w->Div_x;                                                     \
                        dv = (1.0f - w->Scr_y) / w->Div_y;                                         \
                        u0 = (f32) j * (1.0f / w->Div_x) + w->Scr_x / w->Div_x;                    \
                        v0 = (f32) i * (1.0f / w->Div_y) + w->Scr_y / w->Div_y;                    \
                    }                                                                             \
                } else {                                                                          \
                    if (j == numX - 1) {                                                          \
                        /* u0, dv, v0, du: local-alloc ranks the ofsX/rateX quotient above the   \
                           rateX load here (f9/f8) only in this statement order */                \
                        u0 = (f32) j * (1.0f / w->Div_x) + w->Scr_x / w->Div_x;                    \
                        dv = 1.0f / w->Div_y;                                                     \
                        v0 = (f32) i * (1.0f / w->Div_y) + w->Scr_y / w->Div_y;                    \
                        du = (1.0f - w->Scr_x) / w->Div_x;                                         \
                    } else {                                                                      \
                        du = 1.0f / w->Div_x;                                                     \
                        dv = 1.0f / w->Div_y;                                                     \
                        u0 = (f32) j * (1.0f / w->Div_x) + w->Scr_x / w->Div_x;                    \
                        v0 = (f32) i * (1.0f / w->Div_y) + w->Scr_y / w->Div_y;                    \
                    }                                                                             \
                }                                                                                 \
            }                                                                                     \
            if (!ind) {                                                                           \
                ESP08_QUAD(x, y, x1, y1, s0, t0, ss1, st1)                                        \
            } else {                                                                              \
                ESP08_QUAD2(x, y, x1, y1, s0, t0, ss1, st1, u0, v0, u0 + du, v0 + dv)             \
            }                                                                                     \
            x = x1;                                                                               \
        }                                                                                         \
        y = y1;                                                                                   \
    }

// Texture coordinate corners for the sprite orientation (screen sprites are drawn upside down).
// Both orientation tests share one condition and the corners are built from a `zero` variable so
// cse cannot fold `zero + z` and the target's adds stay.
#define ESP08_FLIP_T(esp)                                                                         \
    ((ESP_PARTS_SCREEN(esp) && !((esp)->m_Tool_flg & 4)) || (!ESP_PARTS_SCREEN(esp) && ((esp)->m_Tool_flg & 4)))
#define ESP08_TEXCOORD_SET()                                                                      \
    if (esp->m_Tool_flg & 2) {                                                                         \
        if (ESP08_FLIP_T(esp)) {                                                                  \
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
        if (ESP08_FLIP_T(esp)) {                                                                  \
            s0 = zero;                                                                            \
            t0 = s0 + z;                                                                          \
            t1 = s0;                                                                              \
            s1 = t0;                                                                              \
        } else {                                                                                  \
            s0 = zero;                                                                            \
            s1 = s0 + z;                                                                          \
            t0 = s0;                                                                              \
            t1 = s1;                                                                              \
        }                                                                                         \
    }

// Mask texture (flags bit14), maskType 1 stretching it over the sprite through the tile coordinates (ind). PSP: the
// GE mask texture in *gmask (alpha from the mask); dst alpha writes (Tool_flg 0x8000 / 0x800000) are not kept.
#define ESP08_MASK_SET()                                                                          \
    if (esp->m_Tool_flg & 0x4000) {                                                                    \
        if (w->Mask_type == 1) {                                                                   \
            ind = 1;                                                                              \
        }                                                                                         \
        if (EspGetTexWk(esp->m_MaskTex_id, 0) != NULL) {                                          \
            gmask = EspGeMask(esp, &mtex);                                                        \
        }                                                                                         \
    }

// EspCreateTbl[0x08] factory.
cEsp* Esp08_Create()
{
    return new cEsp08;
}

// Base update / animation, advances the scroll offsets (wrapped to 0..1) and, with Room_del_frame,
// fades the alpha toward 0 over that many frames while Status_flg[1] 0x02000000 (indoor area) is
// set and back when it clears.
void cEsp08::move()
{
    ESP08_WK* w = &m_Free;

    if (w->Room_del_frame != 0) {
        m_Col_a = w->Base_alpha;
    }
    if (CommonMove()) {
        if (!AnmMove()) {
            PushEsp(this);
            return;
        }
        w->Scr_x += w->Spd_x;
        w->Scr_y += w->Spd_y;
        while (w->Scr_x > 1.0f) {
            w->Scr_x -= 1.0f;
        }
        while (w->Scr_y > 1.0f) {
            w->Scr_y -= 1.0f;
        }
        while (w->Scr_x < 0.0f) {
            w->Scr_x += 1.0f;
        }
        while (w->Scr_y < 0.0f) {
            w->Scr_y += 1.0f;
        }
        if (w->Room_del_frame != 0) {
            if (StaFlagChk(pG, STA_CAMERA_IN_ROOM)) {
                w->Room_del_cnt++;
            } else {
                if (w->Room_del_cnt == 0) {
                    return;
                }
                w->Room_del_cnt--;
            }
            if (w->Room_del_cnt == 0) {
                return;
            }
            if (w->Room_del_cnt >= w->Room_del_frame) {
                w->Room_del_cnt = w->Room_del_frame;
            }
            m_Col_a = w->Base_alpha * (1.0f - (f32) w->Room_del_cnt / (f32) (int) w->Room_del_frame);
        }
    }
}

// EspTransTbl[0x08]: sprite matrix (screen ortho / camera-facing / rotated), texture (+ optional
// mask on stage 1), then the ESP08_TILES grid: the wrapping corner tile, the wrapping column and
// row, and the full grid of Div_x x Div_y quads with the scroll offset applied to the texture
// coordinates.
void Esp08_Trans(cEsp08* esp)
{
    ESP08_WK* w = &esp->m_Free;
    Mtx44 proj;
    Mtx inv;
    cAnm* anm;
    f32 y0;
    f32 sx;
    f32 sy;
    f32 tileW;
    f32 tileH;
    f32 ds;
    f32 dt;
    f32 remX;
    f32 remY;
    f32 ox;
    f32 oy;
    f32 x0;
    f32 z;
    f32 zero;
    f32 s0;
    f32 s1;
    f32 t0;
    f32 t1;
    f32 x;
    f32 y;
    f32 x1;
    f32 y1;
    f32 ss0;
    f32 st0;
    f32 ss1;
    f32 st1;
    f32 u0;
    f32 v0;
    f32 du;
    f32 dv;
    u32 numX;
    u32 numY;
    u32 i;
    u32 j;
    int ind = 0;

    if (esp->m_Shimmer_type != 0) {
        Esp08_TransShimmer(esp, esp->m_Shimmer_pow);
        return;
    }
    if (!EspGetAnmAddr(esp->m_Tex_id, &anm)) {
        pLog->err(0, 0, "ESP : TexId[%x] no data", esp->m_Tex_id);
        return;
    }
    CameraCurrentProjection();
    if (ESP_PARTS_SCREEN(esp)) {
        PSMTXIdentity(esp->m_Mat);
        RotMatrix(esp->m_Mat, &esp->m_Ang);
        TransMatrix(esp->m_Mat, &esp->m_Pos);
        C_MTXOrtho(proj, 0.0f, 448.0f, 0.0f, 512.0f, 0.0f, -100.0f);
        GXSetProjection(proj, 1);
    } else if (!(esp->m_Tool_flg & 1)) {
        Vec p;
        Mtx m;

        PSMTXIdentity(esp->m_Mat);
        PSMTXRotRad(esp->m_Mat, 'z', esp->m_Ang.z);
        if (esp->m_Tool_flg & 0x80000) {
            PSMTXRotRad(m, 'x', EspGetCameraPan2() * (3.1415927f / 180.0f));
            PSMTXConcat(m, esp->m_Mat, esp->m_Mat);
        }
        PSMTXConcat(pG->Camera.v_mat, esp->parent->mat, m);
        PSMTXMultVec(m, &esp->m_Pos, &p);
        esp->m_Mat[0][3] = p.x;
        esp->m_Mat[1][3] = p.y;
        esp->m_Mat[2][3] = p.z;
    } else {
        Mtx m;

        PSMTXIdentity(esp->m_Mat);
        RotMatrix(esp->m_Mat, &esp->m_Ang);
        TransMatrix(esp->m_Mat, &esp->m_Pos);
        PSMTXConcat(pG->Camera.v_mat, esp->parent->mat, m);
        PSMTXConcat(m, esp->m_Mat, esp->m_Mat);
    }
    GeMode gm;
    ESP_TEX_WK* tw;
    u32 gc;
    GXTexObj* gtex = EspGeStd(esp, &gm, &tw, &gc);
    GXTexObj mtex;
    GXTexObj* gmask = NULL;
    const int ggen = 0;
    if (gtex == NULL) {
        return;
    }
    gm.fl &= ~GE_CAP;   // sheets (water, fog, energy fields), not particles: no fill cap
    const f32 (*gtm)[4] = tw->_Mtx;
    ESP08_MASK_SET()
    sx = esp->m_Size_base_x * esp->m_Size_mul;
    sy = esp->m_Size_base_y * esp->m_Size_mul;
    ox = -anm->Cx;
    oy = (f32) anm->Cy;
    z = 1.0f;
    zero = 0.0f;
    if (ox == 0.0f) {
        ox = -anm->Width * 0.5f;
    }
    if (oy == 0.0f) {
        oy = anm->Height * 0.5f;
    }
    x0 = ox * sx / anm->Width;
    y0 = oy * sy / anm->Height;
    ESP08_TEXCOORD_SET()
    if (!ESP_PARTS_SCREEN(esp) && Esp08Sheet(&gm, gtex, gmask, gc, esp->m_Mat, gtm, w, x0, y0, sx, sy, z, s0, t0, s1, t1)) {
        return;
    }
    ESP08_TILES()
}

// Heat-shimmer variant (esp_sub.cpp EspHazeTrans), tiled like Esp08_Trans; the mask lies over the whole sheet.
void Esp08_TransShimmer(cEsp08* esp, int u_pow)
{
    ESP08_WK* w = &esp->m_Free;
    Mtx44 proj;
    Mtx inv;
    cAnm* anm;
    f32 y0;
    f32 sx;
    f32 sy;
    f32 tileW;
    f32 tileH;
    f32 ds;
    f32 dt;
    f32 remX;
    f32 remY;
    f32 ox;
    f32 oy;
    f32 x0;
    f32 z;
    f32 zero;
    f32 s0;
    f32 s1;
    f32 t0;
    f32 t1;
    f32 x;
    f32 y;
    f32 x1;
    f32 y1;
    f32 ss0;
    f32 st0;
    f32 ss1;
    f32 st1;
    f32 u0;
    f32 v0;
    f32 du;
    f32 dv;
    f32 ofs;
    u32 numX;
    u32 numY;
    u32 i;
    u32 j;
    int ind = 0;

    if (!EspGetAnmAddr(esp->m_Tex_id, &anm)) {
        pLog->err(0, 0, "ESP : TexId[%x] no data", esp->m_Tex_id);
        return;
    }
    CameraCurrentProjection();
    if (ESP_PARTS_SCREEN(esp)) {
        PSMTXIdentity(esp->m_Mat);
        RotMatrix(esp->m_Mat, &esp->m_Ang);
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
        RotMatrix(esp->m_Mat, &esp->m_Ang);
        TransMatrix(esp->m_Mat, &esp->m_Pos);
        PSMTXConcat(pG->Camera.v_mat, esp->parent->mat, m);
        PSMTXConcat(m, esp->m_Mat, esp->m_Mat);
    }
    GXColor col;
    GeMode gm;
    GXTexObj mtex;
    GXTexObj* gmask = NULL;
    esp->ChannelCol(&col);
    EspGeMode(esp, &gm);
    gm.aref = 1;
    gm.fl = 0;
    u32 gc = EspGeChanCol(esp, col);
    sx = esp->m_Size_base_x * esp->m_Size_mul;
    sy = esp->m_Size_base_y * esp->m_Size_mul;
    ox = -anm->Cx;
    oy = (f32) anm->Cy;
    z = 1.0f;
    zero = 0.0f;
    if (ox == 0.0f) {
        ox = -anm->Width * 0.5f;
    }
    if (oy == 0.0f) {
        oy = anm->Height * 0.5f;
    }
    x0 = ox * sx / anm->Width;
    y0 = oy * sy / anm->Height;
    ESP08_TEXCOORD_SET()
    int ggen = 0;
    GXTexObj* gtex = NULL;
    const f32 (*gtm)[4] = NULL;
    if (esp->m_Tool_flg & 0x4000) {
        gmask = EspGeMask(esp, &mtex, 0);
        if (gmask == NULL) {
            return;
        }
    }
    ds = s1 - s0;
    dt = t1 - t0;
#undef ESP08_QUAD
#define ESP08_QUAD(px, py, px1, py1, ps0, pt0, ps1, pt1)                                          \
    EspHazeTrans(esp, &gm, gc, gmask, px, py, px1, py1, 2500.0f, s0 + ds * ((px) - x0) / sx,       \
                 t0 + dt * (y0 - (py)) / sy, s0 + ds * ((px1) - x0) / sx, t0 + dt * (y0 - (py1)) / sy);
    ESP08_TILES()
}

// Repeat counts from Work8[0..1] (min 1), scroll speeds from prm 0xCC / 0xD0, indoor fade frames
// Work8[3], mask type Work8[2] (0/1, else fails); remembers the initial alpha.
int cEsp08::SetFreeWork(cEspSeqTbl* pSeq, u32* pRand_seed)
{
    ESP08_WK* w = &m_Free;
    u32 type;

    w->Div_x = (f32) (int) pSeq->Work8[0] * 0.1f + 1.0f;
    w->Div_y = (f32) (int) pSeq->Work8[1] * 0.1f + 1.0f;
    if (w->Div_x < 1.0f) {
        w->Div_x = 1.0f;
    }
    if (w->Div_y < 1.0f) {
        w->Div_y = 1.0f;
    }
    w->Spd_x = (f32) (s32) pSeq->prm.w.xCC * 0.001f;
    w->Spd_y = (f32) (s32) pSeq->prm.w.xD0 * 0.001f;
    w->Scr_x = 0.0f;
    w->Scr_y = 0.0f;
    w->Room_del_frame = pSeq->Work8[3];
    w->Base_alpha = m_Col_a;
    w->Mask_type = pSeq->Work8[2];
    type = w->Mask_type;
    if (type > 1) {
        pLog->err(0, 0, "ESP08 : MaskType[%x] invalid", type);
        return 0;
    }
    return 1;
}

// The split object's .sdata is 8-aligned and 0x10 bytes (prm1..prm3 + 4 pad).
asm(".section .sdata; .balign 8");
