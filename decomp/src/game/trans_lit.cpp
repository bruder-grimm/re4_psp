// game/trans_lit: GX lighting set-up for the model draws. LightSetModel turns the cLight pointers
// that the light manager picks for a model (LightInfo.pLight) into GX light objects.
#include "types.h"
#include "vec.h"
#include "gx.h"
#include "global.h"
#include "light.h"
#include "model.h"
#include "em.h"
#include "db_log.h"
#include "math_sub.h"
#include "main_mem.h"
#include "player.h"
#include "pl_wep.h"
#include "../../../port/glue/gunlight.h"

void LightSetInit();
void LightSetModel(cModel* m);
void commonClothLightSet(cLight** list, int n, Vec pos, f32 size);
void commonWaterLightSet(cLight** list, int n, u32 alpha);
void commonEspLightSet(cLight** list, int n);
void lightSetConstant(cLight* l, GXLightObj* obj);
void lightSetLinear(cLight* l, GXLightObj* obj);
static void lightSetQuadratic(cLight* l, GXLightObj* obj);
void lightSetSpotlight(cLight* l, GXLightObj* obj);
void lightSetCustom(cLight* l, GXLightObj* obj);
void lightSetParallel(cLight* l, GXLightObj* obj);
void lightSetSpotQuad(cLight* l, GXLightObj* obj);
void lightSetLocalAmb(cLight* l, GXColor* amb);
void lightSetColor(GXLightObj* obj, cLight* l, cEm* em);
void lightSetAmbient(GXColor* col0);
void LightDisable();

#define MAX(a, b) ((a) > (b) ? (a) : (b))


#define LIGHT_FUNC_TABLE                                                                              \
    static void (*funcLightParam[16])(cLight*, GXLightObj*) = {                                      \
        lightSetConstant, lightSetLinear,   lightSetQuadratic, lightSetSpotlight, lightSetCustom,    \
        lightSetParallel, lightSetSpotQuad, lightSetConstant,  lightSetConstant,  lightSetConstant,  \
        lightSetConstant, lightSetConstant, lightSetConstant,  lightSetConstant,  lightSetConstant,  \
        lightSetConstant,                                                                             \
    }

static GXLightObj lightObjBlack;
Vec obj_pos;
int obj_flag;
f32 obj_size;
const GXColor colZero = {0, 0, 0, 0};

// Boot: the black light object used by LightDisable.
void LightSetInit()
{
    GXInitLightColor(&lightObjBlack, colZero);
    GXInitLightPos(&lightObjBlack, 0.0f, 0.0f, 0.0f);
    GXInitLightDir(&lightObjBlack, 0.0f, 0.0f, 1.0f);
    GXInitLightAttn(&lightObjBlack, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f);
}

// PSP native lights: the same per-type brightness / attenuation as the GX path below,
// written in world space straight into the glue (one call per model, no GX light objects, no view round trip).
struct NatLight {
    f32 pos[3], dir[3], a[3], k[3];
    u8 r, g, b, pad;
};
extern "C" int glue_nat_light(void);
extern "C" void glue_lights_native(const NatLight* l, u32 mask, const f32 v[3][4], GXColor amb, GXColor mat, int selflit);
extern "C" NatLight* glue_nat_lights(void);   // written in place (no copy of 8 lights per model)

// Brightness with the radius fade (types 0, 2, 3, 5, 6); `edge` is the fade width, `far` the value past the range.
static f32 natFade(cLight* l, const Vec* p, f32 edge, f32 far)
{
    if (!(obj_flag & 1) || l->Radius == 0.0f) {
        return l->Intensity;
    }
    f32 d = GetDistance3(&obj_pos, (Vec*) p);
    f32 range = l->Radius + obj_size;

    if (d < range - edge) {
        return l->Intensity;
    }
    return d < range ? l->Intensity * (range - d) / edge : far;
}

// GXInitLightSpot(cut, GX_SP_COS) as a0..a2.
static void natSpot(NatLight* o, f32 cut)
{
    if (cut <= 0.0f || cut > 90.0f) {
        o->a[0] = 1.0f; o->a[1] = o->a[2] = 0.0f;
        return;
    }
    static f32 lastCut = -1.0f, a0, a1;
    if (cut != lastCut) {
        lastCut = cut;
        f32 cr = cosf(cut * 3.14159265f / 180.0f);
        a0 = -cr / (1.0f - cr);
        a1 = 1.0f / (1.0f - cr);
    }
    o->a[0] = a0; o->a[1] = a1; o->a[2] = 0.0f;
}

// The model's native lights into glue_nat_lights() (world space), the light mask, ambient, material colour and the
// self-lit flag; natLightSetModel sends them, the two-pass render (trans.cpp NatModelCull) keeps them for its draw pass.
extern "C" u32 re4_r2off;
extern "C" int glue_scenelight_ambient;
extern "C" int glue_baked_off;
// PS2 rooms (ps2body.bake_cut): the cut's lights reduced offline to one per EnableMask bit, stored in the
// cLightEnv pad at 0x50 ("BKL1", 8 x 16 bytes). Non-null when the current cut carries them.
const u8* LightBakedEnv()
{
    const u8* bk = (const u8*) LightMgr.getEnvPtr() + 0x50;
    // not in the sub screen (codec, inventory): its models have their own lights (sscrnLightCreate)
    return !glue_baked_off && !StaFlagChk(pG, STA_SUB_SCRN) && bk[0] == 'B' && bk[1] == 'K' && bk[2] == 'L' && bk[3] == '1' ? bk : 0;
}

// One baked light + ambient instead of the selected lights (no light list, no per-light work).
static void natLightBaked(cModel* pMod, const u8* bk, NatLight* lo, u32* pmask, GXColor* pamb, GXColor* pmat, int* pself)
{
    cModelInfo* info = pMod->pModelInfo;
    u32 em = pMod->LightInfo.EnableMask & 0xFF;
    const u8* e = em ? bk + 4 + 16 * __builtin_ctz(em) : 0;
    if (e && !(e[9] & 0x80)) e = 0;
    memclr_asm(&lo[0], sizeof(NatLight));
    lo[0].dir[2] = lo[0].a[0] = lo[0].k[0] = 1.0f;
    if (e && (e[6] | e[7] | e[8])) {
        const s16* d = (const s16*) e;
        f32 q[3] = {d[0] * 30.5f, d[1] * 30.5f, d[2] * 30.5f};   // x 1e6 / 32767, as the type 5 Pos
        if (e[9] & 1) {
            f32 (*v)[4] = pG->Camera.v_mat;
            q[0] = -q[0];   // the PS2's mirrored camera x, as in natLightCompute case 5
            f32 r[3] = {v[0][0] * q[0] + v[1][0] * q[1] + v[2][0] * q[2], v[0][1] * q[0] + v[1][1] * q[1] + v[2][1] * q[2],
                        v[0][2] * q[0] + v[1][2] * q[1] + v[2][2] * q[2]};
            q[0] = r[0]; q[1] = r[1]; q[2] = r[2];
        }
        Vec* w = &pMod->pList->world;
        lo[0].pos[0] = w->x + q[0]; lo[0].pos[1] = w->y + q[1]; lo[0].pos[2] = w->z + q[2];
        lo[0].r = e[6]; lo[0].g = e[7]; lo[0].b = e[8];
    }
    *pmask = 1; *pmat = *(GXColor*) info->color;
    GXColor amb = {0, 0, 0, 0};
    if (e) { amb.r = e[10]; amb.g = e[11]; amb.b = e[12]; }
    if (info->model_addr->flags & 0x40000000) { *pamb = amb; *pself = 1; return; }
    cLightEnv* env = LightMgr.getEnvPtr();
    GXColor* c = (pMod->LightInfo.EnableMask & 0x10) ? &env->AmbientScr : (pMod->LightInfo.EnableMask & 8) ? &env->AmbientEsp : &env->AmbientEm;
    int r = MAX(c->r, amb.r) + (e ? e[13] : 0), g = MAX(c->g, amb.g) + (e ? e[14] : 0), b = MAX(c->b, amb.b) + (e ? e[15] : 0);
    amb.r = (u8) (r > 255 ? 255 : r); amb.g = (u8) (g > 255 ? 255 : g); amb.b = (u8) (b > 255 ? 255 : b);
    if (pMod->be_flag & 8) {
        amb.r += pMod->AddAmb_r;
        amb.g += pMod->AddAmb_g;
        amb.b += pMod->AddAmb_b;
    }
    *pamb = amb; *pself = 0;
}

int LightFlicker(const Vec* pos);   // light.cpp

// PSP port: the player's weapon in the GameCube's light. The PS2 rooms light Leon and his gun with one light, and the sides of
// the guns went dark. The GameCube's room-wide lights come from a table (port/glue/gunlight.c), the lamps and torches of the
// place stay the game's own. A set without GameCube data (relit rooms of the extra chapters, events): a grey light from the
// camera's right at 0.3 of the strongest's power, the others at 0.75: the medians of the 94 rooms with lights on both discs.
// shortcut: one rule for them, no nearer to the GameCube than chance, but no black gun; a room's own numbers where one looks wrong.
extern "C" const GunLightSet* gunlight_get(void);
extern "C" f32 re4_cs_fac[2];   // light.cpp setEnv: the PS2 colour factor
static const u32 GUN_ZONE = 50000;   // as gunlight.py ZONE
static bool natLightIsWeapon(cModel* pMod)
{
    cPlWep* wep = pPL ? pPL->Wep : 0;
    return wep && (pMod == wep->m_pWep || pMod == wep->m_pWepHand) && !StaFlagChk(pG, STA_SUB_SCRN) && !StaFlagChk(pG, STA_THERMO_GRAPH);
}

// 0 = not a weapon in the GameCube's light, else its colour scale: 1, 2 or 4
int LightWeaponScale(cModel* pMod)
{
    const GunLightSet* set = gunlight_get();
    return set && natLightIsWeapon(pMod) ? 1 << (set->scale & 3) : 0;
}

// a parallel light into a free slot; towards the light: towards the light, in the world or (camera) x right, y up, z back
static u32 natLightAdd(NatLight* lo, u32 mask, f32 x, f32 y, f32 z, bool camera, const u8* rgb, f32 power)
{
    if ((mask & 0xF) == 0xF) {
        return mask;
    }
    int n = __builtin_ctz(~mask);
    NatLight* o = &lo[n];
    Vec q = {x, y, z};
    if (camera) {
        f32 (*v)[4] = pG->Camera.v_mat;
        q.x = v[0][0] * x + v[1][0] * y + v[2][0] * z;
        q.y = v[0][1] * x + v[1][1] * y + v[2][1] * z;
        q.z = v[0][2] * x + v[1][2] * y + v[2][2] * z;
    }
    o->pos[0] = obj_pos.x + q.x * 1e5f; o->pos[1] = obj_pos.y + q.y * 1e5f; o->pos[2] = obj_pos.z + q.z * 1e5f;
    o->dir[0] = o->dir[1] = 0.0f; o->dir[2] = 1.0f;
    o->a[0] = power; o->a[1] = o->a[2] = 0.0f;
    o->k[0] = 1.0f; o->k[1] = o->k[2] = 0.0f;
    o->r = rgb[0]; o->g = rgb[1]; o->b = rgb[2];
    return mask | 1 << n;
}

// `ambient`: the room's, replaced by the GameCube's
static u32 natLightWeapon(const GunLightSet* set, NatLight* lo, u32 mask, GXColor* ambient)
{
    if (set) {
        // GX: texture x min(1, ambient + lights) x 1, 2 or 4. Its normals are stored twice as long as 1, which counts for the
        // shine's picture alone: the hardware normalises them for lights.
        // Here: texture x factor x (ambient + 2 x lights), and x 4 is x 2 drawn twice (mesh_draw.inl)
        f32 s = (set->scale ? 2.0f : 1.0f) / re4_cs_fac[0];
        u8* c = &ambient->r;
        for (int i = 0; i < 3; i++) {
            f32 a = set->ambient[i] * s;
            c[i] = a > 255.0f ? 255 : (u8) a;
        }
        for (int i = 0; i < set->n; i++) {
            const GunLight* g = &set->l[i];
            mask = natLightAdd(lo, mask, g->dir[0] / 127.0f, g->dir[1] / 127.0f, g->dir[2] / 127.0f, g->camera, g->rgb, g->power / 256.0f * 0.5f * s);
        }
        return mask;
    }
    const NatLight* best = 0;
    f32 top = 0.0f;
    for (int i = 0; i < 4; i++) {
        if (!(mask & (1 << i))) {
            continue;
        }
        NatLight* o = &lo[i];
        f32 x = o->pos[0] - obj_pos.x, y = o->pos[1] - obj_pos.y, z = o->pos[2] - obj_pos.z;
        f32 d2 = x * x + y * y + z * z, k = o->k[0] + o->k[1] * sqrtf(d2) + o->k[2] * d2;
        f32 p = k > 0.0f ? o->a[0] / k : 0.0f;
        if (o->a[1] == 0.0f && p * (o->r + o->g + o->b) > top) {   // no spots: they may point elsewhere
            top = p * (o->r + o->g + o->b);
            best = o;
        }
        o->a[0] *= 0.75f; o->a[1] *= 0.75f; o->a[2] *= 0.75f;
    }
    if (!best) {
        return mask;
    }
    u8 grey = (best->r + best->g + best->b) / 3, rgb[3] = {grey, grey, grey};
    return natLightAdd(lo, mask, 1.0f, 0.0f, 0.0f, true, rgb, 0.3f * top / (best->r + best->g + best->b));
}

static void natLightCompute(cModel* pMod, u32* pmask, GXColor* pamb, GXColor* pmat, int* pself)
{
    NatLight* lo = glue_nat_lights();
    Vec p;
    cModelInfo* info = pMod->pModelInfo;
    cModelData* data = info->model_addr;
    cLight** list = pMod->LightInfo.pLight;
    int n = (pMod->be_flag & 0x8000) ? 0 : (re4_r2off & 1) ? 8 : 4;   // PSP port: light.cpp setModel2 keeps 4 (PS2)
    u32 mask = 0;
    GXColor amb = {0, 0, 0, 0};
    GXColor mat = *(GXColor*) info->color;

    /* Opt-in quality cut: static scenery receives the room ambient only. ModelTrans skips
     * LightMgr.setModel2 for these models, so don't inspect their stale light pointers. */
    // not in the sub screen: the codec heads and the inventory models are kindid 2 too and lost their own
    // lights (sscrnLightCreate) to the scenery ambient (codec faces mean 27 vs 80 with the GX light path)
    if (pMod->kindid == 2 && !StaFlagChk(pG, STA_SUB_SCRN) && (glue_scenelight_ambient || (data->flags & 0x08000000))) {   // + PS2 baked colours (unlit)
        int selflit = !!(data->flags & 0x40000000);
        if (!selflit) {
            cLightEnv* env = LightMgr.getEnvPtr();
            GXColor* e = (pMod->LightInfo.EnableMask & 0x10) ? &env->AmbientScr :
                         (pMod->LightInfo.EnableMask & 8) ? &env->AmbientEsp : &env->AmbientEm;
            amb = *e;
            if (pMod->be_flag & 8) {
                amb.r += pMod->AddAmb_r;
                amb.g += pMod->AddAmb_g;
                amb.b += pMod->AddAmb_b;
            }
        }
        memclr_asm(&lo[0], sizeof(NatLight));
        lo[0].dir[2] = lo[0].a[0] = lo[0].k[0] = 1.0f;
        *pmask = 1; *pmat = mat; *pamb = amb;
        *pself = selflit;
        return;
    }

    // characters (kindid 0: lightSetEm still picks their lights) take the game's own lights below, not the baked
    // one: bake_cut leaves zone lights out (r202's moon, radius 48174 < ZONE_R: Leon a silhouette) and folds point lights
    // (torches) into the ambient. r2off bit 0x20000000: baked for them too (old).
    const u8* bk = LightBakedEnv();
    // every other lit model too (weapons, doors, crates): the baked light misses the lights limited to a zone, the gun
    // was black in r202, r204, r216
    if (bk && (re4_r2off & 0x20000000)) {
        natLightBaked(pMod, bk, lo, pmask, pamb, pmat, pself);
        return;
    }

    obj_pos = pMod->pList->world;
    obj_size = pMod->LightInfo.Size.x > pMod->LightInfo.Size.y ? pMod->LightInfo.Size.x : pMod->LightInfo.Size.y;
    obj_flag = pMod->LightInfo.getType() == 2 ? 0 : 1;
    bool weapon = natLightIsWeapon(pMod);
    const GunLightSet* gun = weapon ? gunlight_get() : 0;
    for (int i = 0; i < n; i++) {
        cLight* l = list[i];
        if (l == NULL) {
            continue;
        }
        if (gun && l->Type == 5 && (l->Radius == 0.0f || l->Radius >= GUN_ZONE)) {
            continue;   // the GameCube's come instead
        }
        if (l->Type == 7) {
            lightSetLocalAmb(l, &amb);
            continue;
        }
        if (l->Type > 7) {
            pLog->err(0, 0, "LIGHT() INVALIED TYPE %d", l->Type);
            memclr_asm(l, 0x154);
        }
        NatLight* o = &lo[i];
        mask |= 1 << i;
        l->getPos(&p);
        o->pos[0] = p.x; o->pos[1] = p.y; o->pos[2] = p.z;
        o->dir[0] = o->dir[1] = 0.0f; o->dir[2] = 1.0f;
        o->a[0] = 1.0f; o->a[1] = o->a[2] = 0.0f;
        o->k[0] = 1.0f; o->k[1] = o->k[2] = 0.0f;
        {   // lightSetColor
            f32 s = (f32) (int) l->DispCol.a * 0.0078125f;
            cModelState* la = &((cEm*) pMod)->State;
            if (la->IsLightIgnore() == 1 && la->IsLightIgnoreUse() == 1 && la->GetLightNo() == l->LitIndex) {
                s *= la->GetLightPow();
            }
            f32 c[3] = {(f32) l->DispCol.r * s, (f32) l->DispCol.g * s, (f32) l->DispCol.b * s};
            for (int j = 0; j < 3; j++) {
                c[j] = c[j] < 0.0f ? 0.0f : (c[j] > 255.0f ? 255.0f : c[j]);
            }
            o->r = (u8) c[0]; o->g = (u8) c[1]; o->b = (u8) c[2];
        }
        switch (l->Type) {
        default:   // 0 constant (and 7+ as the table has it)
            o->a[0] = natFade(l, &l->World, l->normal.x, 0.0f);
            break;
        case 1:
            if (l->Radius != 0.0f) {
                o->a[0] = l->Intensity * (l->Radius - GetDistance3(&obj_pos, &l->World)) / l->Radius;
            } else {
                o->a[0] = l->Intensity;
            }
            break;
        case 2:
            o->a[0] = natFade(l, &l->World, l->normal.x, 0.001f);
            o->k[2] = l->Radius != 0.0f ? (l->Intensity - 0.1f) / 0.1f / (l->Radius * l->Radius) : 0.0f;
            break;
        case 3:
        case 6: {
            Vec dir;
            f32 br = natFade(l, &p, l->cone.Edge, 0.001f);
            l->getNormal(&l->cone.Normal, &dir);
            o->dir[0] = dir.x; o->dir[1] = dir.y; o->dir[2] = dir.z;
            natSpot(o, l->cone.CutOff);
            if (l->Type == 3) {   // GXInitLightDistAttn(5000, br, GX_DA_MEDIUM)
                if (br > 0.0f && br < 1.0f) {
                    o->k[1] = 0.5f * (1.0f - br) / (br * 5000.0f);
                    o->k[2] = 0.5f * (1.0f - br) / (br * 5000.0f * 5000.0f);
                }
            } else {   // GXInitLightAttnK(1 / br, 0, k2)
                o->k[0] = 1.0f / br;
                o->k[2] = l->Radius != 0.0f ? (l->Intensity - 0.1f) / 0.1f / (l->Radius * l->Radius) / br : 0.0f;
            }
            break;
        }
        case 4: {
            Vec dir;
            LIT_TYPE04_FREE* sp = &l->spot;
            l->getNormal(&sp->Normal, &dir);
            o->dir[0] = dir.x; o->dir[1] = dir.y; o->dir[2] = dir.z;
            o->a[0] = sp->A0; o->a[1] = sp->A1; o->a[2] = sp->A2;
            o->k[0] = sp->K0; o->k[1] = sp->K1; o->k[2] = sp->K2;
            break;
        }
        case 5: {
            LIT_TYPE05_FREE* sp = &l->dir;
            Vec q;
            if (sp->Flag & 1) {   // camera-space direction: the inverse camera rotation is its transpose (no PSMTXInverse per light)
                // x mirrored. The PS2 camera's up is (0, -1, 0): its view x runs left, y down, and its type 5
                // (0x27f420) turns only y back. The PS2 data is made for that (r40b, r105, r30b: Leon lit from the other side)
                f32 (*v)[4] = pG->Camera.v_mat;
                f32 sx = -sp->Pos.x;
                q.x = v[0][0] * sx + v[1][0] * sp->Pos.y + v[2][0] * sp->Pos.z;
                q.y = v[0][1] * sx + v[1][1] * sp->Pos.y + v[2][1] * sp->Pos.z;
                q.z = v[0][2] * sx + v[1][2] * sp->Pos.y + v[2][2] * sp->Pos.z;
            } else {
                q = sp->Pos;
            }
            o->pos[0] = obj_pos.x + q.x; o->pos[1] = obj_pos.y + q.y; o->pos[2] = obj_pos.z + q.z;
            o->a[0] = natFade(l, &p, sp->Edge, 0.001f);
            break;
        }
        }
    }
    GXColor gunAmb;
    if (weapon) {
        mask = natLightWeapon(gun, lo, mask, &gunAmb);
    }
    if (mask == 0) {   // lightObjBlack in slot 0
        memclr_asm(&lo[0], sizeof(NatLight));
        lo[0].dir[2] = lo[0].a[0] = lo[0].k[0] = 1.0f;
        mask = 1;
    }
    *pmask = mask; *pmat = mat;
    if (data->flags & 0x40000000) {
        *pamb = amb; *pself = 1;
        return;
    }
    cLightEnv* env = LightMgr.getEnvPtr();
    GXColor* e = (pMod->LightInfo.EnableMask & 0x10) ? &env->AmbientScr : (pMod->LightInfo.EnableMask & 8) ? &env->AmbientEsp : &env->AmbientEm;
    if (gun) {
        e = &gunAmb;
    }
    amb.r = MAX(e->r, amb.r);
    amb.g = MAX(e->g, amb.g);
    amb.b = MAX(e->b, amb.b);
    if (pMod->be_flag & 8) {
        amb.r += pMod->AddAmb_r;
        amb.g += pMod->AddAmb_g;
        amb.b += pMod->AddAmb_b;
    }
    if (int v = LightFlicker(&obj_pos)) {
        amb.r = amb.r + v > 255 ? 255 : amb.r + v;
        amb.g = amb.g + v > 255 ? 255 : amb.g + v;
        amb.b = amb.b + v > 255 ? 255 : amb.b + v;
    }
    *pamb = amb; *pself = 0;
}

static void natLightSetModel(cModel* pMod)
{
    u32 mask;
    GXColor amb, mat;
    int self;
    natLightCompute(pMod, &mask, &amb, &mat, &self);
    glue_lights_native(glue_nat_lights(), mask, pG->Camera.v_mat, amb, mat, self);
}

// PSP two-pass render (trans.cpp): LightSetModel's work without the send. 1 = native lights computed into
// glue_nat_lights() and the outputs, 0 = the model's lights are off (LightDisable), -1 = GX light path (gxdbg A/B).
int LightModelCompute(cModel* pMod, u32* mask, GXColor* amb, GXColor* mat, int* selflit)
{
    if (pMod->LightInfo.Flag & 4) {
        return 0;
    }
    if (!glue_nat_light()) {
        return -1;
    }
    natLightCompute(pMod, mask, amb, mat, selflit);
    return 1;
}

// two-pass render: the lights of `mask` from glue_nat_lights() packed into dst (returns how many), and back + sent
int LightModelSave(void* dst, u32 mask)
{
    const NatLight* lo = glue_nat_lights();
    NatLight* o = (NatLight*) dst;
    int n = 0;
    for (int i = 0; i < 8; i++) {
        if (mask & (1u << i)) {
            o[n++] = lo[i];
        }
    }
    return n;
}

void LightModelSend(const void* src, u32 mask, GXColor amb, GXColor mat, int selflit)
{
    NatLight* lo = glue_nat_lights();
    const NatLight* s = (const NatLight*) src;
    for (int i = 0; i < 8; i++) {
        if (mask & (1u << i)) {
            lo[i] = *s++;
        }
    }
    glue_lights_native(lo, mask, pG->Camera.v_mat, amb, mat, selflit);
}

extern const int LightModelSize = sizeof(NatLight);

// Lighting for a model draw: each of the model's lights becomes a GX light by type, except type 7,
// which only raises the ambient. Self-lit models use their own colour as the ambient.
void LightSetModel(cModel* pMod)
{
    LIGHT_FUNC_TABLE;
    GXLightObj lobj[8];
    Vec p;
    GXColor mat;
    GXColor amb;
    cModelInfo* info = pMod->pModelInfo;
    cModelData* data = info->model_addr;
    cLight** list = pMod->LightInfo.pLight;
    int n = (pMod->be_flag & 0x8000) ? 0 : 8;
    u32 mask;
    int i;
    cLightEnv* env;

    if (pMod->LightInfo.Flag & 4) {
        LightDisable();
        return;
    }
    if (glue_nat_light()) {
        natLightSetModel(pMod);
        return;
    }
    obj_pos = pMod->pList->world;
    obj_size = pMod->LightInfo.Size.x > pMod->LightInfo.Size.y ? pMod->LightInfo.Size.x : pMod->LightInfo.Size.y;
    if (pMod->LightInfo.getType() == 2) {
        obj_flag = 0;
    } else {
        obj_flag = 1;
    }
    mask = 0;
    amb.a = amb.b = amb.g = amb.r = 0;
    for (i = 0; i < n; i++) {
        cLight* l = list[i];

        if (l == NULL) {
            continue;
        }
        if (l->Type == 7) {
            lightSetLocalAmb(l, &amb);
            continue;
        }
        l->getPos(&p);
        mask |= 1 << i;
        PSMTXMultVec(pG->Camera.v_mat, &p, &p);
        GXInitLightPos(&lobj[i], p.x, p.y, p.z);
        lightSetColor(&lobj[i], l, (cEm*) pMod);
        GXInitLightDir(&lobj[i], 0.0f, 0.0f, 1.0f);
        if (l->Type > 7) {
            pLog->err(0, 0, "LIGHT() INVALIED TYPE %d", l->Type);
            memclr_asm(l, 0x154);
        }
        funcLightParam[l->Type](l, &lobj[i]);
        GXLoadLightObjImm(&lobj[i], 1 << i);
    }
    if (mask == 0) {
        GXLoadLightObjImm(&lightObjBlack, 1);
        mask = 1;
    }
    GXSetNumChans(1);
    if (data->flags & 0x40000000) {
        GXSetChanCtrl(0, 1, 1, 0, mask, 2, 1);
        GXSetChanCtrl(2, 0, 1, 1, 0, 2, 2);
        mat = *(GXColor*) info->color;
        GXSetChanMatColor(4, mat);
        return;
    }
    GXSetChanCtrl(0, 1, 0, 0, mask, 2, 1);
    GXSetChanCtrl(2, 0, 0, 0, 0, 2, 2);
    if (pMod->LightInfo.EnableMask & 0x10) {
        amb.r = MAX(LightMgr.getEnvPtr()->AmbientScr.r, amb.r);
        amb.g = MAX(LightMgr.getEnvPtr()->AmbientScr.g, amb.g);
        amb.b = MAX(LightMgr.getEnvPtr()->AmbientScr.b, amb.b);
    } else if (pMod->LightInfo.EnableMask & 8) {
        amb.r = MAX(LightMgr.getEnvPtr()->AmbientEsp.r, amb.r);
        amb.g = MAX(LightMgr.getEnvPtr()->AmbientEsp.g, amb.g);
        amb.b = MAX(LightMgr.getEnvPtr()->AmbientEsp.b, amb.b);
    } else {
        amb.r = MAX(LightMgr.getEnvPtr()->AmbientEm.r, amb.r);
        amb.g = MAX(LightMgr.getEnvPtr()->AmbientEm.g, amb.g);
        amb.b = MAX(LightMgr.getEnvPtr()->AmbientEm.b, amb.b);
    }
    if (pMod->be_flag & 8) {
        amb.r += pMod->AddAmb_r;
        amb.g += pMod->AddAmb_g;
        amb.b += pMod->AddAmb_b;
    }
    lightSetAmbient(&amb);
    mat = *(GXColor*) info->color;
    GXSetChanMatColor(4, mat);
}

// Lighting for a cloth chain at `pos` (no distance fade, obj_flag 0): its lights, the scenery
// ambient, white material.
void commonClothLightSet(cLight** list, int n, Vec pos, f32 size)
{
    LIGHT_FUNC_TABLE;
    GXLightObj lobj[8];
    Vec p;
    GXColor amb;
    u32 mask;
    int i;

    obj_flag = 0;
    obj_pos = pos;
    obj_size = size;
    mask = 0;
    amb.a = amb.b = amb.g = amb.r = 0;
    for (i = 0; i < n; i++) {
        cLight* l = list[i];

        if (l == NULL) {
            continue;
        }
        if (l->Type == 7) {
            lightSetLocalAmb(l, &amb);
            continue;
        }
        l->getPos(&p);
        mask |= 1 << i;
        PSMTXMultVec(pG->Camera.v_mat, &p, &p);
        GXInitLightPos(&lobj[i], p.x, p.y, p.z);
        lightSetColor(&lobj[i], l, NULL);
        GXInitLightDir(&lobj[i], 0.0f, 0.0f, 1.0f);
        if (l->Type > 7) {
            pLog->err(0, 0, "LIGHT() INVALIED TYPE %d", l->Type);
            memclr_asm(l, 0x154);
        }
        funcLightParam[l->Type](l, &lobj[i]);
        GXLoadLightObjImm(&lobj[i], 1 << i);
    }
    if (mask == 0) {
        GXLoadLightObjImm(&lightObjBlack, 1);
        mask = 1;
    }
    GXSetNumChans(1);
    GXSetChanCtrl(0, 1, 0, 0, mask, 2, 1);
    GXSetChanCtrl(2, 0, 0, 0, 0, 2, 2);
    amb.r = MAX(LightMgr.getEnvPtr()->AmbientScr.r, amb.r);
    amb.g = MAX(LightMgr.getEnvPtr()->AmbientScr.g, amb.g);
    amb.b = MAX(LightMgr.getEnvPtr()->AmbientScr.b, amb.b);
    lightSetAmbient(&amb);
    GXColor mat = {0xFF, 0xFF, 0xFF, 0xFF};
    GXSetChanMatColor(4, mat);
    GXSetChanCtrl(2, 0, 0, 0, 0, 2, 2);
}

// Lighting for the water surface: the lights with their alpha scaled by `alpha` / 256, scenery
// ambient, white material.
void commonWaterLightSet(cLight** pLightData, int data_num, u32 pow)
{
    LIGHT_FUNC_TABLE;
    GXLightObj lobj[8];
    Vec p;
    GXColor amb;
    u32 mask;
    int i;

    obj_flag = 0;
    mask = 0;
    amb.a = amb.b = amb.g = amb.r = 0;
    for (i = 0; i < data_num; i++) {
        cLight* l = pLightData[i];
        u8 a;

        if (l == NULL) {
            continue;
        }
        if (l->Type == 7) {
            lightSetLocalAmb(l, &amb);
            continue;
        }
        l->getPos(&p);
        mask |= 1 << i;
        PSMTXMultVec(pG->Camera.v_mat, &p, &p);
        GXInitLightPos(&lobj[i], p.x, p.y, p.z);
        a = l->DispCol.a;
        l->DispCol.a = (a * pow) >> 8;
        lightSetColor(&lobj[i], l, NULL);
        l->DispCol.a = a;
        GXInitLightDir(&lobj[i], 0.0f, 0.0f, 1.0f);
        if (l->Type > 7) {
            pLog->err(0, 0, "LIGHT() INVALIED TYPE %d", l->Type);
            memclr_asm(l, 0x154);
        }
        funcLightParam[l->Type](l, &lobj[i]);
        GXLoadLightObjImm(&lobj[i], 1 << i);
    }
    if (mask == 0) {
        GXLoadLightObjImm(&lightObjBlack, 1);
        mask = 1;
    }
    GXSetNumChans(1);
    GXSetChanCtrl(0, 1, 0, 0, mask, 2, 1);
    GXSetChanCtrl(2, 0, 0, 0, 0, 2, 2);
    amb.r = MAX(LightMgr.getEnvPtr()->AmbientScr.r, amb.r);
    amb.g = MAX(LightMgr.getEnvPtr()->AmbientScr.g, amb.g);
    amb.b = MAX(LightMgr.getEnvPtr()->AmbientScr.b, amb.b);
    lightSetAmbient(&amb);
    GXColor mat = {0xFF, 0xFF, 0xFF, 0xFF};
    GXSetChanMatColor(4, mat);
    GXSetChanCtrl(2, 0, 0, 0, 0, 2, 2);
}

// Lighting for effects: the lights (positions taken directly), the effect ambient.
void commonEspLightSet(cLight** list, int n)
{
    LIGHT_FUNC_TABLE;
    GXLightObj lobj[8];
    Vec p;
    u32 mask;
    int i;

    obj_flag = 0;
    mask = 0;
    for (i = 0; i < n; i++) {
        cLight* l = list[i];

        if (l == NULL) {
            continue;
        }
        mask |= 1 << i;
        PSMTXMultVec(pG->Camera.v_mat, &l->Pos, &p);
        GXInitLightPos(&lobj[i], p.x, p.y, p.z);
        lightSetColor(&lobj[i], l, NULL);
        GXInitLightDir(&lobj[i], 0.0f, 0.0f, 1.0f);
        if (l->Type > 7) {
            pLog->err(0, 0, "cLight() INVALIED TYPE %d", l->Type);
            memclr_asm(l, 0x154);
        }
        funcLightParam[l->Type](l, &lobj[i]);
        GXLoadLightObjImm(&lobj[i], 1 << i);
    }
    if (mask == 0) {
        GXLoadLightObjImm(&lightObjBlack, 1);
        mask = 1;
    }
    GXSetNumChans(1);
    GXSetChanCtrl(0, 1, 0, 0, mask, 0, 1);
    GXSetChanCtrl(2, 0, 0, 0, 0, 2, 2);
    lightSetAmbient(&LightMgr.getEnvPtr()->AmbientEsp);
}

// Type 0: constant brightness Intensity, fading to 0 over the last normal.x units of the light's
// radius + object size (when obj_flag).
void lightSetConstant(cLight* pLi, GXLightObj* pLo)
{
    Vec p = pLi->World;
    f32 d = GetDistance3(&obj_pos, &p);
    f32 range = pLi->Radius + obj_size;
    f32 br;

    if (d < range - pLi->normal.x || !(obj_flag & 1) || pLi->Radius == 0.0f) {
        br = pLi->Intensity;
    } else if (d < range) {
        br = pLi->Intensity * (range - d) / pLi->normal.x;
    } else {
        br = 0.0f;
    }
    GXInitLightAttn(pLo, br, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f);
}

// Type 1: brightness falls linearly to 0 at the radius.
void lightSetLinear(cLight* pLi, GXLightObj* pLo)
{
    Vec p = pLi->World;
    f32 br;

    if (pLi->Radius != 0.0f) {
        f32 d = GetDistance3(&obj_pos, &p);

        br = pLi->Intensity * (pLi->Radius - d) / pLi->Radius;
    } else {
        br = pLi->Intensity;
    }
    GXInitLightAttn(pLo, br, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f);
}

// Type 2: constant brightness with a quadratic distance attenuation k2 that reaches 0.1 at the radius.
static void lightSetQuadratic(cLight* pLi, GXLightObj* pLo)
{
    Vec p = pLi->World;
    f32 k2 = 0.1f;
    f32 d = GetDistance3(&obj_pos, &p);
    f32 range = pLi->Radius + obj_size;
    f32 br;

    if (d < range - pLi->normal.x || !(obj_flag & 1) || pLi->Radius == 0.0f) {
        br = pLi->Intensity;
    } else if (d < range) {
        br = pLi->Intensity * (range - d) / pLi->normal.x;
    } else {
        br = 0.001f;
    }
    f32 zero = 0.0f;
    f32 one = 1.0f;
    if (pLi->Radius != 0.0f) {
        k2 = (pLi->Intensity - 0.1f) / 0.1f / (pLi->Radius * pLi->Radius);
    } else {
        k2 = 0.0f;
    }
    GXInitLightAttn(pLo, br, zero, zero, one, zero, k2);
}

// Type 3: spot light along the light's normal, cone angle CutOff, brightness with the radius fade
// (Edge = fade width), GX distance attenuation over 5000.
void lightSetSpotlight(cLight* pLi, GXLightObj* pLo)
{
    Vec cdir;
    Vec dir;
    Vec p;
    LIT_TYPE03_FREE* sp = &pLi->cone;
    f32 refDist = 5000.0f;
    f32 d;
    f32 range;
    f32 br;

    pLi->getPos(&p);
    pLi->getNormal(&sp->Normal, &dir);
    PSMTXMultVecSR(pG->Camera.v_mat, &dir, &cdir);
    GXInitLightDir(pLo, cdir.x, cdir.y, cdir.z);
    d = GetDistance3(&obj_pos, &p);
    range = pLi->Radius + obj_size;
    if (d < range - sp->Edge || !(obj_flag & 1) || pLi->Radius == 0.0f) {
        br = pLi->Intensity;
    } else if (d < range) {
        br = pLi->Intensity * (range - d) / sp->Edge;
    } else {
        br = 0.001f;
    }
    GXInitLightSpot(pLo, sp->CutOff, 2);
    GXInitLightDistAttn(pLo, 5000.0f, br, 2);
}

// Type 4: direction from the normal, the raw GX attenuation coefficients A0..A2 / K0..K2.
void lightSetCustom(cLight* pLi, GXLightObj* pLo)
{
    Vec cdir;
    Vec dir;
    LIT_TYPE04_FREE* sp = &pLi->spot;

    pLi->getNormal(&sp->Normal, &dir);
    PSMTXMultVecSR(pG->Camera.v_mat, &dir, &cdir);
    GXInitLightDir(pLo, cdir.x, cdir.y, cdir.z);
    GXInitLightAttn(pLo, sp->A0, sp->A1, sp->A2, sp->K0, sp->K1, sp->K2);
}

// Type 5: directional light — placed at the object + the direction (in camera space unless Flag
// bit0 says it's already local), brightness with the radius fade.
void lightSetParallel(cLight* pLi, GXLightObj* pLo)
{
    Vec p;
    LIT_TYPE05_FREE* sp = &pLi->dir;
    f32 d;
    f32 range;
    f32 br;

    if (sp->Flag & 1) {
        Mtx inv;

        PSMTXInverse(pG->Camera.v_mat, inv);
        p = sp->Pos;
        p.x = -p.x;   // as natLightCompute
        PSMTXMultVecSR(inv, &p, &p);
    } else {
        p = sp->Pos;
    }
    PSVECAdd(&obj_pos, &p, &p);
    PSMTXMultVec(pG->Camera.v_mat, &p, &p);
    GXInitLightPos(pLo, p.x, p.y, p.z);
    Vec q;
    pLi->getPos(&q);
    d = GetDistance3(&obj_pos, &q);
    range = pLi->Radius + obj_size;
    if (d < range - sp->Edge || !(obj_flag & 1) || pLi->Radius == 0.0f) {
        br = pLi->Intensity;
    } else if (d < range) {
        br = pLi->Intensity * (range - d) / sp->Edge;
    } else {
        br = 0.001f;
    }
    GXInitLightAttn(pLo, br, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f);
}

// Type 6: spot light with a quadratic distance attenuation scaled by the brightness.
void lightSetSpotQuad(cLight* pLi, GXLightObj* pLo)
{
    Vec cdir;
    Vec dir;
    Vec p;
    LIT_TYPE03_FREE* sp = &pLi->cone;
    f32 k2 = 0.1f;
    f32 d;
    f32 range;
    f32 br;

    pLi->getPos(&p);
    pLi->getNormal(&sp->Normal, &dir);
    PSMTXMultVecSR(pG->Camera.v_mat, &dir, &cdir);
    GXInitLightDir(pLo, cdir.x, cdir.y, cdir.z);
    d = GetDistance3(&obj_pos, &p);
    range = pLi->Radius + obj_size;
    if (d < range - sp->Edge || !(obj_flag & 1) || pLi->Radius == 0.0f) {
        br = pLi->Intensity;
    } else if (d < range) {
        br = pLi->Intensity * (range - d) / sp->Edge;
    } else {
        br = 0.001f;
    }
    GXInitLightSpot(pLo, sp->CutOff, 2);
    if (pLi->Radius != 0.0f) {
        k2 = (pLi->Intensity - 0.1f) / 0.1f / (pLi->Radius * pLi->Radius) / br;
    } else {
        k2 = 0.0f;
    }
    GXInitLightAttnK(pLo, 1.0f / br, 0.0f, k2);
}

// Type 7: a local ambient light — raises the ambient colour to its colour within the radius
// (faded over the last normal.x units).
void lightSetLocalAmb(cLight* pLi, GXColor* lamb)
{
    Vec p = pLi->World;
    f32 d = GetDistance3(&obj_pos, &p);
    f32 range = pLi->Radius + obj_size;
    GXColor c;

    if (d < range - pLi->normal.x || !(obj_flag & 1) || pLi->Radius == 0.0f) {
        c = pLi->DispCol;
    } else if (d < range) {
        d = (range - d) / pLi->normal.x;
        c.r = (u8) (d * (f32) (int) pLi->DispCol.r);
        c.g = (u8) (d * (f32) (int) pLi->DispCol.g);
        c.b = (u8) (d * (f32) (int) pLi->DispCol.b);
    } else {
        c.a = c.b = c.g = c.r = 0;
    }
    lamb->r = MAX(lamb->r, c.r);
    lamb->g = MAX(lamb->g, c.g);
    lamb->b = MAX(lamb->b, c.b);
}

// GX light colour = DispCol.rgb x alpha / 128 (x the enemy's light-area scale when this is the
// area's light), clamped, alpha 0x80.
void lightSetColor(GXLightObj* lobj, cLight* pLi, cEm* pMod)
{
    f32 col[3];
    GXColor c;
    f32 r = (f32) pLi->DispCol.r;
    f32 g = (f32) pLi->DispCol.g;
    f32 b = (f32) pLi->DispCol.b;
    f32 a = (f32) (int) pLi->DispCol.a;

    col[0] = r * a * 0.0078125f;
    col[1] = g * a * 0.0078125f;
    col[2] = b * a * 0.0078125f;
    if (pMod != NULL) {
        cModelState* la = &pMod->State;

        if (la->IsLightIgnore() == 1 && la->IsLightIgnoreUse() == 1 && la->GetLightNo() == pLi->LitIndex) {
            col[0] *= la->GetLightPow();
            col[1] *= la->GetLightPow();
            col[2] *= la->GetLightPow();
        }
    }
    col[0] = col[0] < 0.0f ? 0.0f : (col[0] > 255.0f ? 255.0f : col[0]);
    col[1] = col[1] < 0.0f ? 0.0f : (col[1] > 255.0f ? 255.0f : col[1]);
    col[2] = col[2] < 0.0f ? 0.0f : (col[2] > 255.0f ? 255.0f : col[2]);
    c.r = (u8) col[0];
    c.g = (u8) col[1];
    c.b = (u8) col[2];
    c.a = 0x80;
    GXInitLightColor(lobj, c);
}

// Ambient colour of both colour channels.
void lightSetAmbient(GXColor* col0)
{
    GXSetChanAmbColor(4, *col0);
}

// Unlit draw: the black light, one channel with vertex colour only, black material / ambient.
void LightDisable()
{
    GXLoadLightObjImm(&lightObjBlack, 1);
    GXSetNumChans(1);
    GXSetChanCtrl(0, 1, 0, 0, 1, 2, 1);
    GXSetChanCtrl(2, 0, 0, 0, 0, 2, 2);
    GXColor c = {0, 0, 0, 0xFF};
    GXSetChanMatColor(4, c);
    GXSetChanAmbColor(4, c);
}

