// game/foot_shadow.cpp: character foot shadows cast by the type 4 lights.

#include "light.h"
#include "atari.h"
#include "global.h"
#include "model.h"
#include "em.h"
#include "esp.h"
#include "camera.h"
#include "math_sub.h"
#include "foot_shadow.h"
#include "shadow.h"

// One shadow quad.
struct SHD_DISP {
    Vec pos;
    f32 size;
    f32 color;
};

// Attenuation of a shadow at `pos` for a light at `lpos` with squared range `range`.
static inline f32 shadowRate(Vec* pos, Vec* lpos, f32 range)
{
    f32 d = PSVECSquareDistance(pos, lpos) / range;
    return 1.0f - d * d;
}

// Draws the character's foot/body shadow blobs: for every alive type-4 light in mode 5 that reaches
// the character (radius, enable mask, optional spot cone for xD == 2), projects each joint of the
// character's FootShadowTbl along the light direction onto the floor under the character and draws
// a shadow sprite (texture 0x13) per joint plus interpolated blobs between flagged joints; alpha
// scales with the light's red component, Shd_color and the distance rate. Disp_flg 0x02000000 or
// Shd_color 0xFF disables it.
int re4_lite_no_foot_shadow = 0;   // PSP: foot shadows are back (native quads, gx/foot_shadows.inl nr_shadow_quad)

extern "C" u32 re4_meoff;   // me.c: round 2 switches
void DrawFootShadow(cModel* pMod)
{
    Vec dir;
    Vec lpos;
    Vec pos;
    cLight* l;
    int cnt;

    // RE4 Lite (PSP): no foot / body shadow blobs. Each blob is an immediate GX draw, ~80 us of CPU
    // on the PSP (dev_25: 24 a frame, plus the projection work here); CUTS.md 17.
    if (re4_lite_no_foot_shadow) {
        return;
    }
    if (__builtin_expect(re4_meoff & 0x1000, 0)) {   // measurement only (me.c meoff 0x1000, round 2): knockout ceiling of the foot shadows
        return;
    }
    if (DpfFlagChk(pG, DPF_SHADOW)) {
        return;
    }
    if (pMod->Shd_color == 0xFF) {
        return;
    }
    if (CharacterShadowOf(pMod)) {   // PSP: its shape is drawn instead (shadow.cpp)
        return;
    }
    if (StaFlagChk(pG, STA_EVENT)) {
        pos = pMod->pList->world;
        pos.y = SatMgr.getFloor(&pos, 0, 600.0f, 100000.0f, 0);
    } else {
        pos = pMod->pos;
    }

    l = LightMgr.getActiveWork();
    cnt = 0;
    while (l) {
        LIT04_MOVE_FREE* w;
        f32 rate;
        f32 range;

        if (cnt != 0) {
            l = LightMgr.getNext(l);
            if (l == 0) {
                break;
            }
        } else {
            cnt++;
        }
        w = (LIT04_MOVE_FREE*) l->work;
        if ((l->be_flag & 3) != 3) {
            continue;
        }
        if (l->Id != 4) {
            continue;
        }
        if (!(l->EnableMask & pMod->LightInfo.EnableMask)) {
            continue;
        }
        if (StaFlagChk(pG, STA_BLACKOUT)) {
            if (l->Kind & 0x80) {
                continue;
            }
        }
        if (w->Kind != 5) {
            continue;
        }
        {
            int col = l->Col.r;
            rate = (f32) col / 255.0f;
        }
        if (l->Radius == 0.0f) {
            range = 1000000000.0f;
        } else {
            range = l->Radius;
        }
        l->getPos(&lpos);
        range *= range;
        if (PSVECSquareDistance(&pos, &lpos) > range) {
            continue;
        }
        if (l->Type == 1 || l->Type == 2) {
            Vec rot;
            Vec axis = {0.0f, 1.0f, 0.0f};
            Mtx m1;
            Mtx m2;

            dir.x = 0.0f;
            dir.y = -1.0f;
            dir.z = 0.0f;
            rot.x = (f32) w->Ang_x * 6.2831855f / 360.0f;
            rot.y = (f32) w->Ang_y * 6.2831855f / 360.0f;
            rot.z = 0.0f;
            PSMTXRotRad(m1, 'x', rot.x);
            PSMTXRotAxisRad(m2, &axis, rot.y);
            PSMTXConcat(m2, m1, m1);
            PSMTXMultVecSR(m1, &dir, &dir);
        } else if (l->Type == 0) {
            PSVECSubtract(&pMod->pList->world, &lpos, &dir);
#line 152 "D:/Bio4/Prog/foot_shadow.cpp"
            VECNormalize(&dir, &dir);
        }
        if (l->Type == 2) {
            Vec tmp;
            f32 dot;
            f32 dist;
            f32 ang;
            f32 d;

            PSVECSubtract(&pMod->pList->world, &lpos, &tmp);
            dot = PSVECDotProduct(&dir, &tmp);
            PSVECScale(&dir, &tmp, dot);
            PSVECAdd(&lpos, &tmp, &tmp);
            dist = PSVECSquareDistance(&pos, &tmp);
            ang = (f32) w->Fovy;
            if (ang == 0.0f) {
                ang = 90.0f;
            }
            d = sinf(ang * (PI / 180.0f)) * dot;
            if (dist > d) {
                continue;
            }
            range *= dist / d;
        }
        {
            FootShadowTbl* tbl = (FootShadowTbl*) pMod->pFsdTbl;
            SHD_DISP prev;
            SHD_DISP info;
            GXTexObj* tex;
            u32 i;
            int prevOn;
            u32 prevCnt;

            if (EspChkTexId(0x13) == 0) {
                return;
            }
            tex = EspGetTexObj(0x13, 0);
            rate *= (f32) (255 - pMod->Shd_color) / 255.0f;
            prevOn = 0;
            prevCnt = 0;
            for (i = 0; i < tbl->nTbl; i++) {
                FOOTSHADOW_DATA* dat = &tbl->dat[i];
                cParts* p = pMod->getPartsPtr(dat->joint);
                SHD_DISP mid;
                Vec ofs;

                {
                    f32 size;

                    info.pos = p->world;
                    PSVECScale(&dir, &ofs, -(info.pos.y - pos.y) * (1.0f / dir.y));
                    PSVECAdd(&info.pos, &ofs, &info.pos);
                    info.pos.y += (f32) (s8) w->Tex_no * 10.0f + 50.0f;
                    size = dat->size;
                    info.size = size;
                    info.color = (f32) dat->color;
                    drawShadowParts(tex, &info.pos, size, info.color * rate * shadowRate(&info.pos, &lpos, range));
                }
                if (prevOn) {
                    if (prevCnt == 1) {
                        f32 size;

                        PSVECAdd(&prev.pos, &info.pos, &mid.pos);
                        PSVECScale(&mid.pos, &mid.pos, 0.5f);
                        size = (prev.size + info.size) * 0.5f;
                        mid.size = size;
                        mid.color = (prev.color + info.color) * 0.5f;
                        drawShadowParts(tex, &mid.pos, size, mid.color * rate * shadowRate(&mid.pos, &lpos, range));
                    } else if (prevCnt != 0) {
                        Vec step;
                        Vec diff;
                        f32 t;
                        f32 dt;
                        f32 s;
                        f32 size;
                        u32 k;

                        dt = 1.0f / (f32) (prevCnt + 1);
                        t = 0.0f;
                        PSVECSubtract(&info.pos, &prev.pos, &diff);
                        for (k = 0; k < prevCnt; k++) {
                            t += dt;
                            PSVECScale(&diff, &step, t);
                            s = 1.0f - t;
                            PSVECAdd(&prev.pos, &step, &mid.pos);
                            size = prev.size * s + info.size * t;
                            mid.size = size;
                            mid.color = prev.color * s + info.color * t;
                            drawShadowParts(tex, &mid.pos, size, mid.color * rate * shadowRate(&mid.pos, &lpos, range));
                        }
                    }
                }
                if (dat->flag & 1) {
                    prev = info;
                    prevOn = 1;
                    prevCnt = dat->div;
                } else {
                    prevOn = 0;
                }
            }
        }
    }
}

// Draws one flat shadow quad of half-size `size` at pos (floor height) with the given alpha.
// PSP: one native textured quad, black with the sprite's alpha x `alpha` (the GX TEV setup it replaces), gx/foot_shadows.inl nr_shadow_quad.
extern "C" void nr_shadow_quad(const void* tex, const f32 v[3][4], f32 x, f32 y, f32 z, f32 size, f32 alpha);
void drawShadowParts(GXTexObj* tex, Vec* pos, f32 size, f32 alpha)
{
    nr_shadow_quad(tex, pG->Camera.v_mat, pos->x, pos->y, pos->z, size, alpha);
}
