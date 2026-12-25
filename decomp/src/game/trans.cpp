// game/trans.cpp: the model renderer. ModelTrans registers a model in the ordering tables,
// commonScreenMatSub skins its vertices into the primitive buffer, ModelRender / commonModelTrans
// set up the TEV stages of every material and submit the display lists.

#include "atari.h"
#include "motion.h"
#include "light.h"
#include "ctrl.h"
#include "global.h"
#include "model.h"
#include "em.h"
#include "obj.h"
#include "camera.h"
#include "view.h"
#include "main_sub.h"
#include "ge_imm.h"
#include "math_sub.h"
#include "db_log.h"
#include "trans_ot.h"
#include "trans.h"
#include "shadow.h"
#include "room_tex.h"
#include "tpl.h"
#include "TexRender.h"
#include "examine.h"
#include "debug.h"
#include "cloth.h"
#include "filter.h"
#include "foot_shadow.h"
#include "db_cam.h"
#include "ref_access.h"
#include "geometry.h"
#include <dolphin/os/OSCache.h>
#include <dolphin/gx/GXFifo.h>
#include <dolphin/gx/GXManage.h>
#include <dolphin/os.h>
#include "player.h"
#include "pl_npc.h"
#include "gx_sub.h"
#include "trans_lit.h"
#include "shape.h"
extern "C" int re4_bone_wb_flush(void);   // me.c: the GE skin palettes' batched writeback (round 2)

#line 1 "D:/Bio4/Prog/trans.cpp"


// esp.cpp / espgen.cpp. esp.h (and espgen.h, which includes it) is not included: it declares Specular as a
// scalar, this unit defines Specular[9].
int EspTrans();
void EspgenTrans();
// filter09.cpp defines it with no parameter; this unit passes one (vendor prototype), so it is declared locally under
// the real symbol.
void Filter09RenderI(int) asm("Filter09Render__Fv");
void SetDrawTmpBufType(int type);   // game/TmpBuf.cpp (C++)
extern "C" int glue_dbg_flags(void);  // gxdbg.txt, read once by the glue
#ifdef __psp__
extern "C" f32 glue_scenery_far;
extern "C" int re4_look_view;
extern "C" int glue_scenelight_ambient;
// PS2 baked room colours (ps2swap FLAG_PS2_BAKED in the BIN flags): drawn unlit, so no per-model light selection
static inline int sceneNoLights(cModel* m)
{
    return m->kindid == 2 && !StaFlagChk(pG, STA_SUB_SCRN) && (glue_scenelight_ambient || (m->pModelInfo->model_addr->flags & 0x08000000));   // sub screen: own lights (trans_lit.cpp)
}
#endif

// The renderer's view of pG+0x184..0x4F14: the stage counters, the skinning matrix palette, the
// texture objects of the current model and the primitive buffer write pointer.
struct GxWork {
    GxStageWork stage;      // 0x000
    Mtx mtx[0xF8];          // 0x00C
    GXTexObj texObj[0xF8];  // 0x2E8C
    u8* prim;               // 0x4D8C
};
#define GXWORK() ((GxWork*) &pG->gxStage)

// Parts (cParts) fields past cCoord: the parts chain and the inverse bind matrix.
struct cPartsWk {
    u8 pad_0[0xF4];
    cPartsWk* next;  // 0xF4
    Mtx bindMat;     // 0xF8
};

// Skinning weights: up to 3 matrices per vertex.
struct cWeightExt {
    u16 WeightId[3];  // 0x00
    u16 nWeight;      // 0x06
    u8 Weight[3];     // 0x08  percent
    u8 padding;       // 0x0B
};
struct cWeight {
    u8 WeightId[3];  // 0x00
    u8 nWeight;      // 0x03
    u8 Weight[3];    // 0x04  percent
    u8 padding;      // 0x07
};

#define PTR_INVALID(p) ((s32) (p) >= 0 || (u32) (p) > 0x82FFFFFF)
#define PTR_INVALID2(p) ((u32) (p) - 0x80000000 > 0x02FFFFFF)

// u8 -> f32 through GQR2 straight from memory: the compiler only emits psq_l from a stack slot.
#define PSQ_L_U8(p) ({ f32 f_; asm volatile("psq_l %0,0(%1),1,2" : "=f"(f_) : "b"(p) : "memory"); f_; })
// Loads straight into the named variable so the asm output shares the variable's (global) register
// (espgen42/45 too; asm stays in the unit so asmcheck.py counts it).
#define PSQ_L_U8_TO(dst, p) asm volatile("psq_l %0,0(%1),1,2" : "=f"(dst) : "b"(p) : "memory")

// Bit test as 0 / 1 (matching helper).
static inline int isBit(u32 f, u32 b)
{
    if (f & b) {
        return 1;
    }
    return 0;
}

struct IntView {
    int v;
};
#define ISET0(x) (((IntView*) &(x))->v = 0)

#define IV(x) (((IntView*) &(x))->v)

u8 min_lod;
u8 max_lod;
f32 lod_bias;
ShadowMng* g_pShdMng;
int tev_stage;
int tev_reg;
int tev_kcolor;
int tex_map;
int tex_coord;
int ind_stage;
int g_material_tex_coord;
int g_specular_tev_stage;
void* g_prev_tpl_addr;
void* g_prev_add_tpl_addr;

GXTexObj g_Get_tex_obj;
Mtx specular_mat;
// PSP port: the specular matrix (2 inverses) is only needed by specular / spec2 / global-illumination parts: the model's matrix is kept and
// updateMatrices runs when the first of those parts asks (re4SpecMat). GXSetIndTexMtx in it is a no-op on the PSP.
static Mtx re4_spec_src;
static int re4_spec_need;
void updateMatrices(Mtx m, Mtx dst, cModel* model);
static inline void re4SpecMat(void)
{
    if (re4_spec_need) {
        re4_spec_need = 0;
        updateMatrices(re4_spec_src, specular_mat, 0);
    }
}
GXTexObj Specular[9];
GXTexObj GlobalIlmTex[5];
GXTexObj IndTex[2];
GXTlutObj ThermoTlut;

u32 aniso = 0;
// Declared incomplete first: the symbol is encoded as non-small-data (lis/addi at every use)
// even though the 4-byte definition below lands in .sdata.
extern u8 gxCsScale[];
u8 gxCsScale[4] = {2, 2, 2, 2};

// The next free texture coordinate slot (tex_coord), with an overflow error past 7.
static inline int getTexCoord()
{
    int tbl[8] = {0, 1, 2, 3, 4, 5, 6, 7};
    if (tex_coord > 7) {
        pLog->err(0, 0, "TexCoord over!");
    }
    return tbl[tex_coord];
}

// The texture matrix index (GX_TEXMTX0 + 3 * tex_coord) for the current coordinate slot.
static inline u32 getTexMtx()
{
    u32 tbl[10] = {0x1E, 0x21, 0x24, 0x27, 0x2A, 0x2D, 0x30, 0x33, 0x36, 0x39};
    if (tex_coord > 9) {
        pLog->err(0, 0, "TexCoord over!");
    }
    return tbl[tex_coord];
}

// The next free texture map (tex_map), error past 7.
static inline int getTexMap()
{
    int tbl[8] = {0, 1, 2, 3, 4, 5, 6, 7};
    if (tex_map > 7) {
        pLog->err(0, 0, "TexMap over!");
    }
    return tbl[tex_map];
}

// The next free TEV constant colour register (tev_kcolor), error past 3.
static inline int getKColor()
{
    int tbl[4] = {0, 1, 2, 3};
    if (tev_kcolor > 3) {
        pLog->err(0, 0, "KColor over!");
    }
    return tbl[tev_kcolor];
}

// The TEV colour-input selector for the current constant colour (GX_TEV_KCSEL_K0..3).
static inline int getKColorSel()
{
    int tbl[4] = {0xC, 0xD, 0xE, 0xF};
    if (tev_kcolor > 3) {
        pLog->err(0, 0, "KColor over!");
    }
    return tbl[tev_kcolor];
}

// The TEV alpha-input selector for the current constant colour (GX_TEV_KASEL_K0_A..).
static inline int getKAlphaSel()
{
    int tbl[4] = {0x1C, 0x1D, 0x1E, 0x1F};
    if (tev_kcolor > 3) {
        pLog->err(0, 0, "KColor over!");
    }
    return tbl[tev_kcolor];
}

// TEV output register for stage slot `no` (GX_TEVREG0..2), error past 2.
static inline int getTevReg(int no)
{
    int tbl[3] = {1, 2, 3};
    if (no > 2) {
        pLog->err(0, 0, "TevReg over!");
    }
    return tbl[no];
}

// Range check of a TEV register slot.
static inline int checkTevReg(int no)
{
    if (no > 2) {
        pLog->err(0, 0, "TevReg over!");
    }
    return no;
}

// Allocates the next TEV register slot after tev_reg; returns its GX register.
static inline int getTevRegNext(int& no)
{
    int tbl[3] = {1, 2, 3};
    no = checkTevReg(tev_reg + 1);
    return tbl[no];
}

// The colour-input selector reading TEV register slot `no` (GX_CC_C0..C2).
static inline int getTevRegC(int no)
{
    int tbl[3] = {2, 4, 6};
    if (no > 2) {
        pLog->err(0, 0, "TevReg over!");
    }
    return tbl[no];
}

// The alpha-input selector reading TEV register slot `no` (GX_CC_A0..A2).
static inline int getTevRegA(int no)
{
    int tbl[3] = {3, 5, 7};
    if (no > 2) {
        pLog->err(0, 0, "TevReg over!");
    }
    return tbl[no];
}

// Variants reading the global directly (not overloads of the slot forms above): the original reloads
// `tev_reg` after the error call instead of keeping a copy in a callee-saved register.
static inline int getTevRegCur()
{
    int tbl[3] = {1, 2, 3};
    if (tev_reg > 2) {
        pLog->err(0, 0, "TevReg over!");
    }
    return tbl[tev_reg];
}

// The colour-input selector of the current tev_reg slot.
static inline int getTevRegCurC()
{
    int tbl[3] = {2, 4, 6};
    if (tev_reg > 2) {
        pLog->err(0, 0, "TevReg over!");
    }
    return tbl[tev_reg];
}

class cTevStage {
public:
    int no;
    int getID()
    {
        static int tbl[16] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
        if (no > 15) {
            pLog->err(0, 0, "TevStage over!");
        }
        return tbl[no];
    }
};

class cIndTexStage {
public:
    int no;
    int getID()
    {
        static int tbl[4] = {0, 1, 2, 3};
        if (no > 3) {
            pLog->err(0, 0, "IndStage over!");
        }
        return tbl[no];
    }
};

#define TEV_STAGE_ID() (((cTevStage*) &tev_stage)->getID())
#define IND_STAGE_ID() (((cIndTexStage*) &ind_stage)->getID())

void ThermoShaderSetup(cModel* m, cModelInfo* info, cPolyHeader* part);
void shaderSetup(cModel* m, cModelInfo* info, cPolyHeader* part, Mtx mv);
void TextureBlend(cPolyHeader* part, cModelInfo* info, int colIn, int alphaIn);
void TextureBlend2(cPolyHeader* part, cModelInfo* info, int colIn, int alphaIn);
void TextureBlend3(cPolyHeader* part, cModelInfo* info, int colIn, int alphaIn);
void materialSetup(cPolyHeader* part, cModelInfo* info, int colIn, int alphaIn);
static void specularSetup(cPolyHeader* part, cModelInfo* info, int flag);
void specularSetup2(cPolyHeader* part, int flag);
void GlobalIlluminationSetup(cPolyHeader* part, int nrm8);
void SetCastShadowLight(cModel* m, Vec* pos, Vec* dir, ShadowMng* mng);
void ShadowCastSetup(cPolyHeader* part, cModel* m);
void SelfShadowSetup(cPolyHeader* part, cModel* m, ShadowMng* mng);
void bumpSetup(cPolyHeader* part, cModelInfo* info);
void alphaSetup(cModel* m, cPolyHeader* part, cModelInfo* info, int thermo);
void CalcSk1_x(void* dst, void* src, u32 n);
void CalcSk1_x2(void* dst, void* src, u32 n);
int MakeWeightPaletteExt(cWeightExt* w, int n);
int MakeWeightPalette(cWeight* w, int n);
int commonScreenMatSub(cModel* m, cModelInfo* info);
extern "C" u32 glue_bone_us;
extern "C" u32 sceKernelGetSystemTimeLow(void);
extern "C" int glue_tm_on;   // proftm.txt next to the EBOOT: the TEMP timers below (each a syscall)
#define RE4_TM() (glue_tm_on ? sceKernelGetSystemTimeLow() : 0u)
static int re4TimedMatSub(cModel* m, cModelInfo* info)   // TEMP (ME study): bone matrices per frame (gx.c prof line "anim")
{
    u32 t0 = RE4_TM();
    int r = commonScreenMatSub(m, info);
    glue_bone_us += RE4_TM() - t0;
    return r;
}
// PSP port: set by commonScreenMatSub for a GE-skinned model; the palette makers then write GE BONE
// words (gx.c sk_draw copies 12 per matrix) instead of the ROMtx in the locked cache
u32* re4_bone_out;
f32 re4_bone_kt;
int re4_bone_both;
#include "psp_bone_words.h"
static inline void re4BoneWords(Mtx m, u32* out, int index)
{
    re4_pack_bone_words(m, out, index, re4_bone_kt);
}
void updateMatrices(Mtx m, Mtx dst, cModel* model);
void RefractShaderSetup(cModel* m, cModelInfo* info, cPolyHeader* part, Mtx mv);

// Binds model texture `id` to texture map `map`: from the GX work's texture objects (0..0xF7), or
// a render-to-texture manager's texture (0xF8..).
void org_LoadTexObj(u32 id, int map)
{
    GxWork* gx = GXWORK();

    if (id <= 0xF7) {
        GXLoadTexObj(&gx->texObj[id], map);
    } else {
        GXLoadTexObj(GetTexRenderMgrAddr(id - 0xF8)->GetTexObj(), map);
    }
}

// Per frame, the "transform" pass: effects, effect generators and the ctrl manager, shadows,
// cloth, filters and render textures register their draw callbacks, then every object and enemy
// (objTrans / emTrans -> ModelTrans); the primitive buffer written is flushed to memory.
void Trans()
{
    u8* primStart = (u8*) pG->prim_base;
    void (*func)(cModel*);
    cUnit* u;
    const int skip_effect_draw_registration = (glue_dbg_flags() & 0x20000000) != 0;

    if (!skip_effect_draw_registration && !DpfFlagChk(pG, DPF_ESP)) {
        EspTrans();
    }
    if (!skip_effect_draw_registration && !DpfFlagChk(pG, DPF_WATER)) {
        EspgenTrans();
    }
    if (!DpfFlagChk(pG, DPF_CTRL)) {
        CtrlMgr.trans();
    }
    ProcessTickGet(5, "EspTrans");
    ShadowTrans();
    ProcessTickGet(5, "ShadowTrans");
    ProcessTickGet(5, "MirrorTrans");
    if (!DpfFlagChk(pG, DPF_CLOTH)) {
        ClothDraw();
    }
    ProcessTickGet(5, "ClothTrans");
    if (!DpfFlagChk(pG, DPF_FILTER)) {
        FilterTrans();
    }
    if (!DpfFlagChk(pG, DPF_ESP)) {
        if (!DpfFlagChk(pG, DPF_TEX_RENDER)) {
            TransTexRenderMgr();
        }
    }
    func = objTrans;
    for (u = ObjMgr.getActiveWork(); u != 0;) {
        cUnit* cur = u;
        u = u->getNext();
        func((cModel*) cur);
    }
    func = emTrans;
    for (u = EmMgr.getActiveWork(); u != 0;) {
        cUnit* cur = u;
        u = u->getNext();
        func((cModel*) cur);
    }
    CharacterShadowTrans();
    ProcessTickGet(5, "objTrans");
    // me.c: the skin palettes' writeback (one WritebackAll covers the prims too)
    if (!re4_bone_wb_flush()) {
        DCStoreRangeNoSync(primStart, (u8*) pG->prim_base - primStart);
    }
}

// Picks the lights for an enemy model that will be drawn (LightMgr.setModel2), honouring the
// player / partner / enemy hide flags of Disp_flg.
const u8* LightBakedEnv();   // trans_lit.cpp: the cut's baked lights (PS2 rooms) make the per-model selection unneeded

extern "C" u32 re4_r2off;
void lightSetEm(cModel* m)
{
    // characters keep the per-model pick under baked lights: natLightBaked adds their point lights (torches).
    // r2off bit 0x20000000: off (baked light only, as before)
    if (LightBakedEnv() && (re4_r2off & 0x20000000)) {
        return;
    }
    if ((m->be_flag & 3) != 3) {
        return;
    }
    if (m == pPL) {
        if (DpfFlagChk(pG, DPF_PL)) {
            return;
        }
    } else if (m == pSUB) {
        if (DpfFlagChk(pG, DPF_SUBCHAR)) {
            return;
        }
    } else {
        if (DpfFlagChk(pG, DPF_EM)) {
            return;
        }
    }
    LightMgr.setModel2(m);
}

// Picks the lights for an object model that will be drawn (scenery kind 2: Disp_flg 0x08000000,
// other objects 0x10000000 hide them).
void lightSetObj(cModel* m)
{
    if (LightBakedEnv()) {
        if (re4_r2off & 0x20000000) {
            return;
        }
        // PS2 baked scenery takes the room ambient only (natLightCompute): no lights to pick
        if (m->kindid == 2 && m->pModelInfo && !StaFlagChk(pG, STA_SUB_SCRN) && (m->pModelInfo->model_addr->flags & 0x08000000)) {
            return;
        }
    }
    if ((m->be_flag & 3) != 3) {
        return;
    }
    if (m->kindid == 2) {
        if (DpfFlagChk(pG, DPF_SCR)) {
            return;
        }
    } else {
        if (DpfFlagChk(pG, DPF_OBJ)) {
            return;
        }
    }
    LightMgr.setModel2(m);
}

// Transform pass of one enemy (skipped when its Disp_flg hide bit is set).
void emTrans(cModel* m)
{
    if (m == pPL) {
        if (DpfFlagChk(pG, DPF_PL)) {
            return;
        }
    } else if (m == pSUB) {
        if (DpfFlagChk(pG, DPF_SUBCHAR)) {
            return;
        }
    } else {
        if (DpfFlagChk(pG, DPF_EM)) {
            return;
        }
    }
    ModelTrans(m);
}

// Transform pass of one object (skipped when hidden by Disp_flg).
extern "C" int re4_static_occl_dry;
extern "C" void re4_occl_note(int, const f32 (*)[4], f32, u32);
extern "C" int re4_static_occl_test(int, const f32 (*)[4], const f32*, const f32*);

static void probeStaticVisibility(cModel* model);

void objTrans(cModel* m)
{
    if (m->kindid == 2) {
        if (DpfFlagChk(pG, DPF_SCR)) {
            return;
        }
        if (re4_static_occl_dry) probeStaticVisibility(m);
    } else {
        if (DpfFlagChk(pG, DPF_OBJ)) {
            return;
        }
    }
    ModelTrans(m);
}

// Light origin of the model in world space (lightInfo.ofs in the space of parts x52 - 1).
// `p` is one function-scope local shared by every expansion (a block-scope `p` per expansion is
// local-allocated and cannot take r31).
#define LIGHT_POS(m, li, pos)                                           \
    {                                                                   \
        p = (m)->getPartsPtr((li)->PartsNo - 1);                            \
        PSMTXMultVecSR(p->mat, &(li)->Offset, &(pos));                     \
        PSVECAdd(&(pos), &p->world, &(pos));                         \
    }

// Registers a visible model in the ordering tables by ot_type, culled by the light-info sphere.
// During events only be_flag 0x800 models count. Then skins its vertices (commonScreenMat), and a
// skinning failure removes the entry again.
#ifdef __psp__
extern "C" void re4_occl_note(int room, const f32 (*v)[4], f32 proj11, u32 frame);
extern "C" u32 re4_r2off;
extern "C" int re4_occl_hidden(int room, const f32 (*v)[4], const f32* c, const f32* h);
extern "C" int re4_occl_dry;
extern "C" int re4_occl_enabled(void);
extern "C" int nr_dumping(void);
extern "C" void glue_log(const char* fmt, ...);
extern "C" int re4_occl_bone_hidden(const f32* p, f32 radius);
extern "C" int re4_occl_usable(const f32 (*v)[4]);
extern "C" u32 re4_occl_hidden_n;
extern "C" u32 re4_smalloff;
static u32 re4_pvs_frame;
static int re4_pvs_nhid;
static cModel* re4_pvs_hid[128]; // Dry-run candidates for the triangle/ID dump.
static void markOcclusionCandidate(cModel* model)
{
    if (re4_pvs_frame != pG->Frame_cnt) {
        re4_pvs_frame = pG->Frame_cnt;
        re4_pvs_nhid = 0;
    }
    if (re4_pvs_nhid < (int) (sizeof(re4_pvs_hid) / sizeof(re4_pvs_hid[0]))) {
        re4_pvs_hid[re4_pvs_nhid++] = model;
    }
}
extern "C" int nr_pvs_cur;
#endif
#ifdef __psp__
extern "C" u32 glue_pose_stale_drawn;
#endif
void ModelTrans(cModel* m)
{
    Vec pos;
    int ret = 0xFFFF;
    int ret2 = 0xFFFF;
    int ot;
    int ot2;
    cLightInfo* li;
    f32 radius;
    cParts* p;


    if (StaFlagChk(pG, STA_SUSPEND) && !(m->be_flag & 0x800)) {
        return;
    }
    if (!(m->be_flag & 2)) {
        return;
    }
    if (!(m->be_flag & 4)) {
        return;
    }
#ifdef __psp__
    // PSP port: off-screen pose skip (motion.cpp). Still off screen: not drawn (its parts are stale); on screen
    // after the camera moved: posed now.
    if (m->Motion.Mot_flag & 0x00100000) {
        if (MotionOffScreen(m)) {
            return;
        }
        MotionPoseNow(m);
    }
#endif
    li = &m->LightInfo;
    if (isBit(m->be_flag, 0x1000)) {
        radius = 999999.0f;
    } else {
        radius = SQRTF(m->LightInfo.Size.x * m->LightInfo.Size.x + m->LightInfo.Size.y * m->LightInfo.Size.y + m->LightInfo.Size.z * m->LightInfo.Size.z);
        if (m->scale.x == m->scale.y && m->scale.x == m->scale.z) {
            radius *= m->scale.x;
        } else {
            if (m->scale.x > m->scale.y) {
                if (m->scale.x > m->scale.z) {
                    radius *= m->scale.x;
                } else {
                    radius *= m->scale.z;
                }
            } else {
                if (m->scale.y > m->scale.z) {
                    radius *= m->scale.y;
                } else {
                    radius *= m->scale.z;
                }
            }
        }
    }
#ifdef __psp__
    // Render-only scenery cap (sceneryfar.txt). kindid 2 is the map/scroll scenery path;
    // gameplay objects (kindid 1), player/enemies (kindid 0), and all their updates are untouched.
    if (m->kindid == 2 && glue_scenery_far > 0.0f) {
        Vec center;
        Vec view;
        if (li->PartsNo > 0) {
            LIGHT_POS(m, li, center);
        } else {
            center = m->pos;
        }
        PSMTXMultVec(pG->Camera.v_mat, &center, &view);
        if (-view.z - radius > glue_scenery_far) {
            return;
        }
    }
#endif
#ifdef __psp__
    // PSP port (port/glue/occl.c): a character behind the room's occluders (GE depth map of the predicted
    // camera) gets no draw, skin palette or lights this frame (its logic and motion still run).
    // Objects (kindid 1: the bonfire's woodpile, held items) the same since 2026-12-22; kindid 2 is the room's scenery.
    if (m->kindid != 2 && !isBit(m->be_flag, 0x1000)) {
        Vec c;
        re4_occl_note(pG->room_id, pG->Camera.v_mat, pG->Camera.ProjMat[1][1], pG->Frame_cnt);
        if (li->PartsNo > 0) {
            LIGHT_POS(m, li, c);
        } else {
            PSVECAdd(&m->pos, &li->Offset, &c);
        }
        if (!(re4_smalloff & 0x10) && !re4_occl_enabled()) {
            goto occl_done;   // P5: occlusion off (no occl.txt): no frustum test, no bone box (the AddOt cull below still culls)
        }
        GEOM_SPHERE sph;   // off screen (the AddOt cull below drops it anyway): no bone walk, no depth-map test
        sph.pos = c;
        sph.radius = radius;
        if (!(re4_r2off & 0x200) && !collision_sphere_hexahedron(&sph, CameraViewFrustumPtr(&pG->Camera))) {
            goto occl_done;
        }
        // Seen a moment ago: not tested again for 2 to 5 frames (its bones alone are a cache miss each). It only draws longer
        static struct { const cModel* model; u32 until; } seen[64];
        const u32 slot = ((u32) m >> 4) * 2654435761u >> 26;
        if (seen[slot].model == m && seen[slot].until - pG->Frame_cnt - 1 < 5) {
            goto occl_done;
        }
        // the box: a character's bones + 200 mm (flesh, head top). Anything else: the model's own size: a crate has one bone in its middle,
        // and the 400 mm box around it flickered in a window (2026-12-22)
        f32 lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f}, h[3];
        int nb = 0;
        for (cParts* q = m->pList; q && nb < 160; q = q->pList, nb++) {
            for (int i = 0; i < 3; i++) {
                f32 t = q->mat[i][3];
                if (t < lo[i]) lo[i] = t;
                if (t > hi[i]) hi[i] = t;
            }
        }
        if (m->kindid != 0 || nb < 10) {
            nb = 0;
        }
        if (nb) {
            for (int i = 0; i < 3; i++) {
                (&c.x)[i] = (lo[i] + hi[i]) * 0.5f;
                h[i] = (hi[i] - lo[i]) * 0.5f + 200.0f;
            }
        } else {
            f32 sz = SQRTF(li->Size.x * li->Size.x + li->Size.y * li->Size.y + li->Size.z * li->Size.z);
            f32 k = sz > 1.0f ? radius / sz : 1.0f;   // the model's largest scale
            h[0] = h[2] = (li->Size.x > li->Size.z ? li->Size.x : li->Size.z) * k + 200.0f;   // cylinder (x radius) or box
            h[1] = li->Size.y * k + 200.0f;
        }
        int hidden = (nb || h[1] > 200.0f) && re4_occl_hidden(pG->room_id, pG->Camera.v_mat, &c.x, h);
        if (!hidden && nb && re4_occl_usable(pG->Camera.v_mat)) {   // the box may be seen where no part of the body is: bone by bone
            cParts* q = m->pList;
            int n = nb;
            for (; n > 0; q = q->pList, n--) {
                f32 p[3] = {q->mat[0][3], q->mat[1][3], q->mat[2][3]};
                if (!re4_occl_bone_hidden(p, 150.0f)) {
                    break;
                }
            }
            hidden = n == 0;
            re4_occl_hidden_n += hidden;
        }
        if (nr_dumping()) {
            glue_log("tchar %s kind %d bones %d c %.0f %.0f %.0f h %.0f %.0f %.0f\n", hidden ? "HIDDEN" : "drawn", m->kindid, nb, c.x, c.y, c.z, h[0], h[1], h[2]);
        }
        if (hidden) {
            if (!re4_occl_dry) {
                return;
            }
            markOcclusionCandidate(m);
        } else {
            seen[slot].model = m;
            seen[slot].until = pG->Frame_cnt + 3 + (slot + pG->Frame_cnt) % 4;
        }
    }
occl_done:
#endif
    ot = OT_MAX;
    ot2 = OT_MAX;
    switch (m->ot_type) {
    case 7:
        m->be_flag &= ~0x08000000;
        if (m->pList == 0) {
            ret2 = AddOtWorldPosRadius(m, (void (*)(void*)) ModelRender, &m->pos, radius, 1, 1.0f);
            ot2 = 0x11;
        } else {
            ot2 = 0x11;
            LIGHT_POS(m, li, pos);
            ret2 = AddOtWorldPosRadius(m, (void (*)(void*)) ModelRender, &pos, radius, 1, 1.0f);
        }
        if (ret2 != 0xFFFF) {
            ot = 0xB;
            // With parts, the first pass already computed this exact light origin for the
            // ordering-table depth; reuse it for the second pass instead of walking the
            // parts list and transforming the same offset again. The no-parts path still
            // needs the light origin here because its first pass used m->pos.
            if (m->pList == 0) {
                LIGHT_POS(m, li, pos);
            }
            ret = AddOtDirect(0xB, m, (void (*)()) ModelRender, 1, 2, &pos, radius);
        } else {
            ret = 0;
            ot = 0xB;
            ret |= 0xFFFF;
        }
        break;
    case 0:
        if (m->pList == 0) {
            ret = AddOtModelPosRadius(m, (void (*)(void*)) ModelRender, &m->pos, radius, 1, 1.0f);
            ot = 0xD;
        } else {
            cParts* p = m->getPartsPtr(0);
            ot = 0xD;
            ret = AddOtModelPosRadius(m, (void (*)(void*)) ModelRender, &p->world, radius, 1, 1.0f);
        }
        break;
    case 1:
        if (m->pList == 0) {
            ret = AddOtWorldPosRadius(m, (void (*)(void*)) ModelRender, &m->pos, radius, 1, 1.0f);
            ot = 0x11;
        } else {
            ot = 0x11;
            LIGHT_POS(m, li, pos);
            ret = AddOtWorldPosRadius(m, (void (*)(void*)) ModelRender, &pos, radius, 1, 1.0f);
        }
        break;
    case 2:
        ot = 0xB;
        LIGHT_POS(m, li, pos);
        ret = AddOtDirect(0xB, m, (void (*)()) ModelRender, 4, 2, &pos, radius);
        break;
    case 3:
        ot = 0xB;
        LIGHT_POS(m, li, pos);
        ret = AddOtDirect(0xB, m, (void (*)()) ModelRender, 2, 2, &pos, radius);
        break;
    case 4:
        ot = 0xB;
        LIGHT_POS(m, li, pos);
        ret = AddOtDirect(0xB, m, (void (*)()) ModelRender, 1, 2, &pos, radius);
        break;
    case 5:
        ot = 0x10;
        LIGHT_POS(m, li, pos);
        ret = AddOtDirect(0x10, m, (void (*)()) ModelRender, 0, 2, &pos, radius);
        break;
    case 6:
        if (m->pList == 0) {
            ret = AddOtDirect(0x14, m, (void (*)()) ModelRender, 1, 1, NULL, 0.0f);
            ot = 0x14;
        } else {
            m->getPartsPtr(0);
            ot = 0x14;
            ret = AddOtDirect(0x14, m, (void (*)()) ModelRender, 1, 1, NULL, 0.0f);
        }
        break;
    default:
        pLog->err(0, 0, "ModelTrans() : OT_TYPE[%d] invalid.", m->ot_type);
        ret = 0;
        ret |= 0xFFFF;
        break;
    }
    if (ot == OT_MAX) {
        pLog->err(0, 0, "ModelTrans() : OT_TYPE not init.");
        ret = 0;
        ret |= 0xFFFF;
    }
#ifdef __psp__
    if (ret != 0xFFFF && (m->Motion.Mot_flag & 0x00100000)) {
        ++glue_pose_stale_drawn;   // drawn with an off-screen-skipped pose (motion.cpp); should stay 0
    }
#endif
    if (ret != 0xFFFF) {
        if (commonScreenMat(m) == 0) {
            DeleteOtData(ot, (u16) ret);
            if (m->ot_type == 7) {
                DeleteOtData(ot2, (u16) ret2);
            }
        }
        if (m->kindid == 0) {
            lightSetEm(m);
        } else if (sceneNoLights(m)) {
            /* sceneambient.txt: static scenery uses room ambient without selecting per-model lights */
        } else {
            lightSetObj(m);
        }
    } else {
        if (DbgFlagChk(pG, DBG_LIGHT_TOOL)) {
            if (m->kindid == 0) {
                lightSetEm(m);
            } else if (sceneNoLights(m)) {
                /* debug-light path obeys the same scenery lighting mode */
            } else {
                lightSetObj(m);
            }
        }
    }
}

// The characters commonScreenMat has built this frame (CharacterShadowTrans builds the others it needs).
static cModel* screenMatDone[64];
static u32 screenMatFrame;
static int screenMatNum;
int re4ScreenMatDone(cModel* m)
{
    for (int i = 0; screenMatFrame == pG->Frame_cnt && i < screenMatNum; i++) {
        if (screenMatDone[i] == m) {
            return 1;
        }
    }
    return 0;
}

// Builds this frame's vertex buffers for a model (and its shadow model info). 0 when the model is
// off / hidden or a buffer could not be had.
int commonScreenMat(cModel* m)
{
    int off = !(m->be_flag & 1);

    if (off) {
        return 0;
    }
    if (!(m->be_flag & 2)) {
        return 0;
    }
    if (!(m->be_flag & 4)) {
        return 0;
    }
    if (re4TimedMatSub(m, m->pModelInfo) == 0) {
        return 0;
    }
    if (m->pShadowModelInfo != 0) {
        if (re4TimedMatSub(m, m->pShadowModelInfo) == 0) {
            return 0;
        }
    }
    if (m->kindid == 0) {
        if (screenMatFrame != pG->Frame_cnt) {
            screenMatFrame = pG->Frame_cnt;
            screenMatNum = 0;
        }
        if (screenMatNum < 64) {
            screenMatDone[screenMatNum++] = m;
        }
    }
    return 1;
}

#define UV_WRAP_HI(x)                       \
    {                                       \
        f32 a_ = (x);                       \
        if (a_ > 2.0f) {                    \
            f32 b_;                         \
            do {                            \
                b_ = a_ - 2.0f;             \
                a_ = b_;                    \
            } while (b_ > 2.0f);            \
            (x) = b_;                       \
        }                                   \
    }
#define UV_WRAP_LO(x)                       \
    {                                       \
        f32 a_ = (x);                       \
        if (a_ < 0.0f) {                    \
            f32 b_;                         \
            do {                            \
                b_ = a_ + 2.0f;             \
                a_ = b_;                    \
            } while (b_ < 0.0f);            \
            (x) = b_;                       \
        }                                   \
    }

// For every model info of the list: advances the texture animation / UV scroll, allocates the
// position (and normal) buffers from the prim buffer (unskinned single-part models draw from the
// original vertices), builds the weight palette from the parts matrices, applies the shape morphs
// (be_flag bit1) and skins the vertices (paired-single). 0 on an invalid pointer / full buffer.
int commonScreenMatSub(cModel* m, cModelInfo* info)
{
    calcWeightMat(m);
    for (; info != 0; info = info->pList) {
        cModelData* d = info->model_addr;
        ModelTexInfo* t = MODEL_TEX(info);
        void* src;
        void* nsrc;
        void* buf;
        u32 nVtx;
        u32 n;
        u32 size;
        u32 asize;

        if (info->flagsDC & 2) {
            t->frame++;
            if (t->frame >= t->anim[1]) {
                t->frame = 0;
            }
        }
        if (!SpfFlagChk(pG, SPF_ESP) && (t->flags & 1)) {
            f32 u = t->u + t->su;
            f32 v = t->v + t->sv;
            t->u = u;
            t->v = v;
            if (u > 2.0f) {
                do {
                    u -= 2.0f;
                } while (u > 2.0f);
                t->u = u;
            }
            UV_WRAP_HI(t->v);
            UV_WRAP_LO(t->u);
            UV_WRAP_LO(t->v);
        }
        if (PTR_INVALID(d)) {
            pLog->err(0, 0, "commonScreenMatSub() : pHeader ptr err.");
            return 0;
        }
        if (d->weight_palette_num <= 1 && d->weight_ext_num <= 0xFF && !(info->be_flag & 2) && d->nParts == 1) {
            continue;
        }
        if (m->be_flag & 0x4000) {
            continue;
        }
        size = d->nVtx * 6;
        asize = size + 31;
        asize = asize >> 5 << 5;
        // The original keeps `size` live past the `+ 31` at one of the three alloc sites, so
        // `size` and `asize` conflict and `size` does not inherit asize's r3 preference
        // (mulli r9 / addi r3 instead of a chained r3). The source form that did this is
        // unknown; the empty asm reproduces the liveness without emitting code.
        asm("" : : "r"(size));
        buf = GetPrimBuff(asize);
        if (PTR_INVALID2(buf)) {
            pLog->warn(0, 0, "commonScreenMatSub() : VTX prim alloc failed.");
            return 0;
        }
        info->pPosBuf[pG->DblBufIdx] = buf;
        if (d->flags & 0x20000000) {
            size = d->nNrm * 3;
            asize = size + 31;
            asize = asize >> 5 << 5;
        } else {
            size = d->nNrm * 6;
            asize = size + 31;
            asize = asize >> 5 << 5;
        }
        buf = GetPrimBuff(asize);
        if (PTR_INVALID2(buf)) {
            pLog->warn(0, 0, "commonScreenMatSub() : Nor prim alloc failed.");
            return 0;
        }
        info->pNrmBuf[pG->DblBufIdx] = buf;
        if (d->weight_ext_num > 0xFF) {
            MakeWeightPaletteExt((cWeightExt*) d->pWeight, d->weight_ext_num);
        } else {
            MakeWeightPalette((cWeight*) d->pWeight, d->weight_palette_num);
        }
        setupGQR6(((d->shift << 24) | (d->shift << 8)) | 0x00070007);
        src = d->vtxOrig;
        if (info->be_flag & 2) {
            int i;
            src = info->pPosBuf[pG->DblBufIdx];
            for (i = 0; i < 5; i++) {
                if (i == 0) {
                    ResetShape(info, src);
                }
                if (info->shape[i].data) {
                    CalculateShape_new(info, info->shape[i].rate, info->shape[i].data, (u8*) src);
                }
            }
        }
        nVtx = d->nVtx;
        if (PTR_INVALID(info->pPosBuf[pG->DblBufIdx]) || PTR_INVALID(src)) {
            pLog->err(0, 0, "ComnScreenMatSub() PTR ERR");
            return 0;
        }
        CalcSk1_x(info->pPosBuf[pG->DblBufIdx], src, nVtx);
        DCStoreRangeNoSync(info->pPosBuf[pG->DblBufIdx], d->nVtx * 6);
        setupGQR6(0x32073207);
        nsrc = d->nrmOrig;
        n = d->nNrm;
        if (d->flags & 0x20000000) {
            void* dst = info->pNrmBuf[pG->DblBufIdx];
            setupGQR6(0x20062006);
            CalcSk1_x2(dst, nsrc, n);
        } else {
            CalcSk1_x(info->pNrmBuf[pG->DblBufIdx], nsrc, n);
        }
        DCStoreRangeNoSync(info->pNrmBuf[pG->DblBufIdx], d->nNrm * 6);
    }
    return 1;
}

// Per parts: world matrix x bind matrix into the parts' weight matrix (the skinning palette base).
extern "C" u32 re4_meoff;   // me.c: round 2 switches
void calcWeightMat(cModel* m)
{
    Mtx inv;
    Mtx tmp;
    u32 i = 0;
    cPartsWk* p;

    if (__builtin_expect(re4_meoff & 0x100, 0)) {   // knockout (meoff 0x100, measurement only): no skin palette math
        return;
    }

    PSMTXInverse(m->pList->mat, inv);
    for (p = (cPartsWk*) m->pList; p != 0; p = p->next) {
        PSMTXConcat(inv, ((cModel*) p)->mat, tmp);
        if (i > 0xF7) {
            pLog->err(0, 0, "commonScreenMatSub() SMAT OVERFLOW %d", i);
            break;
        }
        PSMTXConcat(tmp, p->bindMat, pG->mtxPalette[i]);
        i++;
    }
}

// Builds the blended skinning matrices for the extended weight table (u8 percentages, more than
// 255 palette entries). Returns the count.
int MakeWeightPaletteExt(cWeightExt* w0, int n)
{
    if (__builtin_expect(re4_meoff & 0x100, 0)) {   // knockout (meoff 0x100, measurement only): no blend; valid GE words (zeros hung the GE, dev_meoff_1_k1)
        static Mtx id = { { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1, 0 } };
        for (int i = 0; re4_bone_out && i < n; i++) {
            re4BoneWords(id, re4_bone_out + i * 16, i);
        }
        return n;
    }
    GxWork* gx = GXWORK();
    int cnt = 0;
    int i;
    u32 wa = (u32) w0;
#define w ((cWeightExt*) wa)

    for (i = 0; i < n; i++, wa += sizeof(cWeightExt)) {
        Mtx m;
        f32 total;
        int j;

        memclr_asm(m, sizeof(Mtx));
        total = 0.0f;
        for (j = 0; j < w->nWeight; j++) {
            f32 rate;
            f32* s;
            PSQ_L_U8_TO(rate, &w->Weight[j]);
            rate *= 0.01f;
            if (j == w->nWeight - 1) {
                rate = 1.0f - total;
            }
            total += rate;
            s = (f32*) gx->mtx[w->WeightId[j]];
            m[0][0] += *s++ * rate;
            m[0][1] += *s++ * rate;
            m[0][2] += *s++ * rate;
            m[0][3] += *s++ * rate;
            m[1][0] += *s++ * rate;
            m[1][1] += *s++ * rate;
            m[1][2] += *s++ * rate;
            m[1][3] += *s++ * rate;
            m[2][0] += *s++ * rate;
            m[2][1] += *s++ * rate;
            m[2][2] += *s++ * rate;
            m[2][3] += *s++ * rate;
            cnt++;
        }
        // PSP port: GE BONE words (float24, translation x 2^shift / 32768) straight into the glue's palette
        if (re4_bone_out) {
            re4BoneWords(m, re4_bone_out + i * 16, i);
        }
        if (!re4_bone_out || re4_bone_both) {
            PSMTXReorder(m, (f32(*)[3]) (0xE0000000 + i * 0x30));
        }
    }
#undef w
    return cnt;
}

// Builds the blended skinning matrices for the weight table (sum of parts matrices x weights, the
// last weight takes the remainder). Returns the count.
int MakeWeightPalette(cWeight* w0, int n)
{
    if (__builtin_expect(re4_meoff & 0x100, 0)) {   // knockout (meoff 0x100, measurement only): no blend; valid GE words (zeros hung the GE, dev_meoff_1_k1)
        static Mtx id = { { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1, 0 } };
        for (int i = 0; re4_bone_out && i < n; i++) {
            re4BoneWords(id, re4_bone_out + i * 16, i);
        }
        return n;
    }
    GxWork* gx = GXWORK();
    int cnt;
    int i;
    u32 wa = (u32) w0;
#define w ((cWeight*) wa)

    if (PTR_INVALID(w0)) {
        pLog->err(0, 0, "MakeWeightPalette() PTR ERR");
        return 0;
    }
    cnt = 0;
    for (i = 0; i < n; i++, wa += sizeof(cWeight)) {
#ifdef __psp__
        // PSP port: most entries have one weight, their blend is the parts matrix itself
        if (w->nWeight == 1 && re4_bone_out && !re4_bone_both) {
            re4BoneWords(gx->mtx[w->WeightId[0]], re4_bone_out + i * 16, i);
            cnt++;
            continue;
        }
#endif
        Mtx m __attribute__((aligned(16)));
        f32 total;
        int j;

#ifdef __psp__
        // PSP port: the blend on the VFPU (3 row loads, scale, accumulate per weight); the scalar loop
        // spilled the 12 sums to the stack per weight (~1.8 ms/frame in the village). Same order of operations.
        __asm__ volatile("vzero.q C200\n" "vzero.q C210\n" "vzero.q C220\n");
        total = 0.0f;
        for (j = 0; j < w->nWeight; j++) {
            f32 rate;
            PSQ_L_U8_TO(rate, &w->Weight[j]);
            rate *= 0.01f;
            if (j == w->nWeight - 1) {
                rate = 1.0f - total;
            }
            total += rate;
            const f32* s = (const f32*) gx->mtx[w->WeightId[j]];
            __asm__ volatile(
                "mtv %1, S300\n"
                "ulv.q C100, 0(%0)\n" "ulv.q C110, 16(%0)\n" "ulv.q C120, 32(%0)\n"
                "vscl.q C100, C100, S300\n" "vscl.q C110, C110, S300\n" "vscl.q C120, C120, S300\n"
                "vadd.q C200, C200, C100\n" "vadd.q C210, C210, C110\n" "vadd.q C220, C220, C120\n"
                :: "r"(s), "r"(rate) : "memory");
            cnt++;
        }
        __asm__ volatile("sv.q C200, 0(%0)\n" "sv.q C210, 16(%0)\n" "sv.q C220, 32(%0)\n" :: "r"(m) : "memory");
#else
        memclr_asm(m, sizeof(Mtx));
        total = 0.0f;
        for (j = 0; j < w->nWeight; j++) {
            f32 rate;
            f32* s;
            PSQ_L_U8_TO(rate, &w->Weight[j]);
            rate *= 0.01f;
            if (j == w->nWeight - 1) {
                rate = 1.0f - total;
            }
            total += rate;
            s = (f32*) gx->mtx[w->WeightId[j]];
            m[0][0] += *s++ * rate;
            m[0][1] += *s++ * rate;
            m[0][2] += *s++ * rate;
            m[0][3] += *s++ * rate;
            m[1][0] += *s++ * rate;
            m[1][1] += *s++ * rate;
            m[1][2] += *s++ * rate;
            m[1][3] += *s++ * rate;
            m[2][0] += *s++ * rate;
            m[2][1] += *s++ * rate;
            m[2][2] += *s++ * rate;
            m[2][3] += *s++ * rate;
            cnt++;
        }
#endif
        // PSP port: GE BONE words (float24, translation x 2^shift / 32768) straight into the glue's palette
        if (re4_bone_out) {
            re4BoneWords(m, re4_bone_out + i * 16, i);
        }
        if (!re4_bone_out || re4_bone_both) {
            PSMTXReorder(m, (f32(*)[3]) (0xE0000000 + i * 0x30));
        }
    }
#undef w
    return cnt;
}

// Per frame, the draw pass: runs the ordering tables in order (render textures, shadow setup,
// far sub screen, scroll, sub screen, models, shadow draw, near sub screen, effects, world, VU1
// effects, screen, cockpit, id models, messages, after-render, debug, then 0x13..0x15), the
// filter 09 post-process and the draw-sync callback. Skipped output while System_flg 0x800.
void Render()
{
    CAMERA save;
    GXColor fogCol;
    GXColor c;

    g_prev_tpl_addr = (void*) -1;
    g_prev_add_tpl_addr = (void*) -1;
    re4_bone_wb_flush();   // PSP port: palettes made outside objTrans (me.c) reach RAM before the GE reads them
    GXSetCurrentGXThread();
    re4_look_view = StaFlagChk(pG, STA_BINOCULAR);
    if (SysFlagChk(pG, SYS_SCISSOR_ON)) {
        StaFlagOn(pG, STA_SCISSOR);
        SetScissorState();
    }
    LightMgr.setFog();
    ExecOt(0);
    SetDrawTmpBufType(0);
    ExecOt(OT_TYPE_TEX_RENDER1);
    SetDrawTmpBufType(0);
    ExecOt(OT_TYPE_SHADOW_SETUP);
    SetDrawTmpBufType(0);
    ExecOt(OT_TYPE_SUBSCRN_FAR);
    SetDrawTmpBufType(0);
    ExecOt(OT_TYPE_SCROLL);
    SetDrawTmpBufType(0);
    ExecOt(OT_TYPE_SUBSCRN);
    SetDrawTmpBufType(0);
    ExecOt(OT_TYPE_MODEL);
    SetDrawTmpBufType(0);
    ExecOt(OT_TYPE_SHADOW_DRAW);
    SetDrawTmpBufType(0);
    bio4_AddBgColor();
    if (DbgFlagChk(pG, DBG_GROUND_DISP)) {
        drawGround(0);
    }
    ExecOt(OT_TYPE_SUBSCRN_NEAR);
    ClearZbuf();
    ExecOt(OT_TYPE_EFFECT);
    ExecOt(OT_TYPE_WORLD);
    ExecOt(OT_TYPE_EFFECT_VU1);
    ExecOt(OT_TYPE_SCREEN);
    ExecOt(OT_TYPE_COCKPIT);
    ExecOt(OT_TYPE_ID_MODEL);
    ExecOt(OT_TYPE_MESSAGE);
    ExecOt(OT_TYPE_AFTER_RENDER);
    ExecOt(OT_TYPE_DEBUG);   // the world: models and effects by depth (trans_ot.cpp AddOtWorldPos)
    bio4_NearHaze();
    ExecOt(OT_TYPE_MAX);
    StaFlagOff(pG, STA_SCISSOR);
    SetScissorState();
    ExecOt(0x13);
    save = pG->Camera;
    pG->Camera = itemCamera;
    ExecOt(0x14);
    pG->Camera = save;
    c.r = c.g = c.b = c.a = 0;
    GXSetFog(0, 0.0f, 0.0f, ZNEAR, ZFAR, c);
    ExecOt(0x15);
    if (Filter09GetbUse() == 1) {
        Filter09RenderI(0);
    }
    GXSetDrawSync(0xADEB);
    GXSetDrawSyncCallback(Render_DrawSyncCallback);
    SysFlagOff(pG, SYS_RENDER_END);
}

static const GXColor col64 = {0x40, 0x40, 0x40, 0x40};

// OT callback for a model: z mode by z_mode (0 test+write, 1 test only, 2 off), the alpha-omit
// compare, then commonModelTrans with the camera view; invisible models (invisible_factor 0) skip.
extern "C" u32 glue_tm[8], glue_tmr[16];
extern "C" void glue_model_begin(int zmode, int aupd);
extern "C" void glue_model_end(int aupd);
static int NatModelRender(cModel* m);   // PSP native renderer (port/glue/gx/model_renderer.inl), below
void ModelRender(cModel* m)
{
    // PSP: models are drawn only by the native renderer (port/glue/gx/model_renderer.inl); what it does not cover is not drawn.
    u32 tm0 = RE4_TM();
    glue_tm[4]++;
    if (m->invisible_factor * m->invisible_factor2 == 0.0f) {
        return;
    }
    NatModelRender(m);
    glue_tm[0] += RE4_TM() - tm0;
}

// PSP native renderer (port/glue/gx/model_renderer.inl): every model info is drawn by nr_draw from prebuilt per-part GE
// fragments (rigid) or per-part texture fragments + GE bone CALLs (skinned, the palette commonScreenMatSub wrote):
// per info the matrices, the material colour, blend and cull; no shaderSetup, no GX vertex setup.
extern "C" int nr_enabled(void);
extern "C" void nr_reject(u32 why);
extern "C" int nr_dyn(const void* d, const void* tpl, const void* atpl, const void* pos, const void* nrm, int nrm8);
extern "C" void nr_set_texchg(const u8* tbl, u32 n);
extern "C" void* nr_prepare(const void*, const void*, const void*, int);
extern "C" int nr_cull_prepared(const f32 (*)[4], void*, int);
extern "C" int nr_ready(const void* d, const void* tpl, const void* atpl, int skin);
extern "C" int nr_cull(const f32 mv[3][4], const void* d, const void* tpl, const void* atpl, int skin);
extern "C" void nr_show_target(int no);
// PSP port: the render target a model shows in place of its textures (water), -1: none. The PS2 looks through the table per part
// (TexBlend, 0x25ca40); every table with a target names all parts (0xF7).
static inline int targetNo(const cModelInfo* info)
{
    const u8* tbl = (const u8*) info->texBlendTbl;
    return (info->flagsDC & 4) && tbl[0] && tbl[4] == 0xF7 && tbl[5] >= 0xF8 ? tbl[5] - 0xF8 : -1;
}
extern "C" int nr_draw(const f32 v[3][4], const f32 pm[3][4], const f32 mv[3][4], const void* d, const void* tpl, const void* atpl, u32 color, int scale, const void* pal);
extern "C" void nr_model_state(int zmode, int cull, int blend);   // port/glue/gx.c: z, cull, blend straight on the GE
extern "C" void nr_model_blend(int blend);
extern "C" f32 re4_cs_fac[2];   // the cut's PS2 colour factors, TevScaleGroup 0 / 1 (light.cpp setEnv)
extern "C" void nr_model_done(void);
extern "C" int nr_weapon_light;   // port/glue/gx/mesh_draw.inl
int LightWeaponScale(cModel* pMod);   // trans_lit.cpp
extern "C" void nr_refraction_mix(int opacity);
extern "C" int nr_refraction(int pow);   // port/glue/gx/refraction.inl
// PSP: water that refracts on the GameCube (shaderSetup: RefractShaderSetup): the background, bent, before the water's own draw.
// Returns the opacity the water itself has over it (0..255)
static u32 refractBackground(cModel* m, cModelInfo* info, const Mtx pm, const Mtx mv, int cull, const void* pal)
{
    if (m->Shader_type != 2 || m->Refract_ratio == 0xFF || (info->be_flag & 4) || pal || StaFlagChk(pG, STA_THERMO_GRAPH)
        || StaFlagChk(pG, STA_PROC_SHD_TEX) || !nr_refraction(m->Refract_pow)) {
        return 0xFF;
    }
    nr_model_state(1, cull, 0);
    nr_draw(pG->Camera.v_mat, pm, mv, info->model_addr, info->tpl_addr, info->pAddTpl, 0xFFFFFFFF, 4, 0);
    nr_refraction(0);
    nr_model_state(m->z_mode, cull, -1);
    return m->Refract_ratio;
}
extern "C" u32 nr_specular_color;   // port/glue/gx/specular.inl: cModelInfo color2 when set
extern "C" const f32 (*nr_specular_mat)[4];   // the matrix the GameCube looks the highlights up with (updateMatrices)
static int NatModelRender(cModel* m)
{
    nr_enabled();   // the per-120-frame log
    CameraCurrentProjection();
    int g = m->TevScaleGroup;
    int scale = (int) ((g == 0 || g == 1 ? re4_cs_fac[g] : g == 5 ? 1.0f : g == 6 ? 2.0f : 0.5f) * 4.0f);   // PS2 calc_src_col
    nr_weapon_light = LightWeaponScale(m);
    // PSP: GE state, no GX setters
    int cull = DbgFlagChk(pG, DBG_BACK_CLIP) ? 1 : m->CullMode == 0 ? 1 : m->CullMode == 1 ? 2 : 0;
    nr_model_state(m->z_mode, cull, -1);
    int drawn = 0, lit = 0, sk;
    nr_set_texchg(m->pTexChg ? m->pTexChg->tbl : 0, m->pTexChg ? m->pTexChg->num : 0);
    nr_pvs_cur = 0;
    if (re4_occl_dry && re4_pvs_frame == pG->Frame_cnt) {
        for (int i = 0; i < re4_pvs_nhid; i++) {
            if (re4_pvs_hid[i] == m) {
                nr_pvs_cur = m->kindid == 2 ? 2 : 1;
            }
        }
    }   // costume texture swaps (cTexChg::move)
    for (cModelInfo* info = m->pModelInfo; info != 0; info = info->pList) {
        if (PTR_INVALID(info)) { nr_reject(6); break; }
        if (!(info->be_flag & 8)) {
            continue;
        }
        if (m->ot_type == 7 && !StaFlagChk(pG, STA_PROC_SHD_TEX) && ((m->be_flag & 0x08000000) ? !(info->be_flag & 0x40) : (info->be_flag & 0x40) != 0)) {
            continue;   // as commonModelTrans: ot_type 7 draws one set of infos
        }
        cModelData* d = info->model_addr;
        if (PTR_INVALID(d) || d->nTex > 0xF7) { nr_reject(6); continue; }
        sk = !((m->be_flag & 0x4000) || (d->weight_palette_num <= 1 && d->weight_ext_num <= 0xFF && !(info->be_flag & 2) && d->nParts == 1));
        const u32* pal = sk ? (const u32*) info->pNrmBuf[pG->DblBufIdx] : 0;
        int dyn = 0;
        if (sk && (PTR_INVALID(pal) || pal[0] != 0x4E494B53)) {   // skinned on the CPU (shape / face-morph models): no GE palette
            void* pb = info->pPosBuf[pG->DblBufIdx];
            if (PTR_INVALID(pb) || PTR_INVALID(info->pNrmBuf[pG->DblBufIdx])) { nr_reject(7); continue; }
            dyn = 1;   // drawn rigid from the game's CPU-skinned buffers (nr_dyn)
        }
        if (dyn && !(nr_ready(d, info->tpl_addr, info->pAddTpl, 0) && nr_dyn(d, info->tpl_addr, info->pAddTpl, info->pPosBuf[pG->DblBufIdx], info->pNrmBuf[pG->DblBufIdx], (d->flags & 0x20000000) != 0))) { nr_reject(8); continue; }
        if (!dyn && !nr_ready(d, info->tpl_addr, info->pAddTpl, sk)) { nr_reject(10); continue; }
        Mtx pm, mv;
        if (m->be_flag & 0x4000) {
            PSMTXConcat(m->mat, info->mat, pm);
        } else if (!sk) {
            PSMTXConcat(m->getPartsPtr(d->pHead->partsNo)->mat, info->mat, pm);
        } else {
            PSMTXConcat(m->pList->mat, info->mat, pm);
        }
        PSMTXConcat(pG->Camera.v_mat, pm, mv);
        if (nr_cull(mv, d, info->tpl_addr, info->pAddTpl, dyn ? 0 : sk) <= 0) {
            continue;
        }
        if (!lit) {
            LightSetModel(m);   // only once something is visible (~4 % CPU); constant-colour models are lit too
            lit = 1;
        }
        GXColor c = (info->be_flag & 0x20) ? *(GXColor*) info->color : *(GXColor*) m->pModelInfo->color;
        u32 rgba = c.r | (u32) c.g << 8 | (u32) c.b << 16 | (u32) c.a << 24;
        u32 mix = refractBackground(m, info, pm, mv, cull, sk ? pal : 0);
        nr_model_blend(info->blend_mode <= 5 ? info->blend_mode : 0);   // PSP: 5 = multiply (shadow decals)
        if (mix != 0xFF) nr_refraction_mix(mix);
        nr_show_target(targetNo(info));
        nr_specular_mat = m->mat;
        nr_specular_color = info->color2[3] ? 0xFF000000 | info->color2[0] | info->color2[1] << 8 | info->color2[2] << 16 : 0;
        drawn += nr_draw(pG->Camera.v_mat, pm, mv, d, info->tpl_addr, info->pAddTpl, rgba, scale, dyn ? 0 : pal);
        nr_show_target(-1);
        }
    glue_model_end(1);
    nr_model_done();
    if (!StaFlagChk(pG, STA_PROC_SHD_TEX)) {
        if (m->pFsdTbl != 0 && (m->be_flag & 0x10)) {
            DrawFootShadow(m);   // as commonModelTrans: the character's foot shadow blobs after the model
        }
    }
    if (!StaFlagChk(pG, STA_PROC_SHD_TEX) && m->ot_type == 7) {
        m->be_flag |= 0x08000000;   // as commonModelTrans: the model's second draw (ot 0xB) takes the infos flagged 0x40 (Leon's hair cards)
    }
    return drawn;
}

// Two-pass render: ExecOt hands a run of consecutive ModelRender entries to
// ModelBatchAdd (pass A: per model the infos' nr_ready / matrices / nr_cull and the model's lights, kept in small records),
// then ModelBatchDraw per entry in the same order (pass D: blend, lights sent, nr_draw). The per-model code no longer fits
// the 16 KB I-cache as one loop; split in two, each pass runs a smaller working set ~150 times. Same draws, same order.
// Models that cannot be split are drawn whole in pass D by NatModelRender: CPU-skinned infos (nr_dyn writes the mesh's
// vertices), ot_type 7 (be_flag 0x08000000 changes per draw), the GX light path (gxdbg A/B).
extern int LightModelCompute(cModel* pMod, u32* mask, GXColor* amb, GXColor* mat, int* selflit);
extern int LightModelSave(void* dst, u32 mask);
extern void LightModelSend(const void* src, u32 mask, GXColor amb, GXColor mat, int selflit);
extern const int LightModelSize;
void LightDisable();
extern "C" int glue_nat_light(void);
extern "C" void* nr_cull_take(f32* depth);
extern "C" void nr_cull_put(void* mesh, f32 depth);
extern "C" int nr_far_level(const f32 v[3][4], const f32 pm[3][4], const f32 mv[3][4], void* mesh, f32* depth);
extern "C" void nr_draw_run_model(const f32 v[3][4], const f32 pm[3][4], const f32 mv[3][4], void* mesh, u32 color, int cull, int level, f32 depth, int lit, u32 lights);
extern "C" u32 nr_scenery_lights(const void* mesh, const f32 pm[3][4]);
extern "C" int nr_run_ready(const void* mesh);
extern "C" int nr_shadow_reaches(const void* mesh, const f32 w[3][4]);
extern "C" int nr_near_shadow;
#define NB_M 256   // nb_ord and late hold their numbers in a u8
#define NB_I 512
#define NB_LB (384 * 64)   // 118 lit models of 4 lights: r209 has more than the 78 that fit in 16 KB
// Pass A already calculates both matrices for prepared-mesh culling. Keep them
// with the culled record so pass D does not repeat the same two matrix concats.
struct __attribute__((aligned(16))) NbInfo { cModelInfo* info; void* mesh; f32 depth; u8 sk, shadow; u16 lights; Mtx pm; Mtx mv; };   // shadow: a character's shadow may reach it; lights: the scenery lights that do
struct NbMod { cModel* m; u16 i0, ni; u32 l0; u32 mask; GXColor amb, mat; s8 lit; u8 mode, self, run; };   // mode 0 split, 1 skip, 2 whole, 3 distant scenery (self: its level); run: nr_draw_run_model draws it, 1 baked scenery, 2 with lights
static NbInfo nb_i[NB_I];
static NbMod nb_m[NB_M];
static u8 nb_l[NB_LB] __attribute__((aligned(16)));
static int nb_nm, nb_ni, nb_cur;
static u32 nb_nl, nb_nlr;   // nb_nlr: light bytes reserved for the models whose lights nb_lights_all computes
int glue_twopass = 1;   // 0: ExecOt calls ModelRender per entry (tp0.txt, gx.c)

static int nb_proj;   // pass D: the run's projection is on (pass A set it; only a whole-model draw changes it). r2off 0x80000: per model (old)
void ModelBatchReset() { nb_nm = nb_ni = nb_cur = 0; nb_nl = nb_nlr = 0; nb_proj = 0; }

static inline int nb_sk(cModel* m, cModelInfo* info, cModelData* d)
{
    return !((m->be_flag & 0x4000) || (d->weight_palette_num <= 1 && d->weight_ext_num <= 0xFF && !(info->be_flag & 2) && d->nParts == 1));
}
static inline void nb_mats(cModel* m, cModelInfo* info, cModelData* d, int sk, Mtx pm, Mtx mv)
{
    const f32 (*parent)[4];
    if (m->be_flag & 0x4000) {
        parent = m->mat;
    } else if (!sk) {
        parent = m->getPartsPtr(d->pHead->partsNo)->mat;
    } else {
        parent = m->pList->mat;
    }
#ifdef __psp__
    // Keep the parent × info result in the VFPU across the view concat.
    __asm__ volatile(
        "ulv.q C000, 0(%0)\n" "ulv.q C010, 16(%0)\n" "ulv.q C020, 32(%0)\n" "vidt.q C030\n"
        "ulv.q C100, 0(%1)\n" "ulv.q C110, 16(%1)\n" "ulv.q C120, 32(%1)\n" "vidt.q C130\n"
        "vmmul.q M200, M100, M000\n"
        :: "r"(parent), "r"(info->mat) : "memory");
    if (pm) {
        __asm__ volatile("sv.q C200, 0(%0)\n" "sv.q C210, 16(%0)\n" "sv.q C220, 32(%0)\n"
                         :: "r"(pm) : "memory");
    }
    __asm__ volatile(
        "ulv.q C000, 0(%1)\n" "ulv.q C010, 16(%1)\n" "ulv.q C020, 32(%1)\n" "vidt.q C030\n"
        "vidt.q C230\n" "vmmul.q M100, M200, M000\n"
        "sv.q C100, 0(%0)\n" "sv.q C110, 16(%0)\n" "sv.q C120, 32(%0)\n"
        :: "r"(mv), "r"(pG->Camera.v_mat) : "memory");
#else
    Mtx model;
    if (!pm) pm = model;
    PSMTXConcat(parent, info->mat, pm);
    PSMTXConcat(pG->Camera.v_mat, pm, mv);
#endif
}

static void probeStaticVisibility(cModel* model)
{
    cModelInfo* info = model->pModelInfo;
    if ((model->be_flag & 7) != 7 || !info || info->pList || info->pShape ||
        (info->be_flag & 2) || !(info->be_flag & 8) || info->blend_mode == 1 || info->blend_mode == 2) return;
    cModelData* data = info->model_addr;
    if (PTR_INVALID(data) || nb_sk(model, info, data)) return;
    const f32 (*parent)[4] = model->mat;
    if (!(model->be_flag & 0x4000)) {
        if (PTR_INVALID(data->pHead) || data->pHead->partsNo >= model->nParts) return;
        cParts* part = model->getPartsPtr(data->pHead->partsNo);
        if (PTR_INVALID(part)) return;
        parent = part->mat;
    }

    // Transform the same local box and matrix used by the rigid draw.
    Mtx world;
    PSMTXConcat(parent, info->mat, world);
    Vec center;
    PSMTXMultVec(world, &info->bound.offset, &center);
    f32 half[3];
    for (int i = 0; i < 3; ++i) {
        half[i] = fabsf(world[i][0]) * info->bound.size.x +
                  fabsf(world[i][1]) * info->bound.size.y +
                  fabsf(world[i][2]) * info->bound.size.z;
    }
    re4_occl_note(pG->room_id, pG->Camera.v_mat, pG->Camera.ProjMat[1][1], pG->Frame_cnt);
    if (re4_static_occl_test(pG->room_id, pG->Camera.v_mat, &center.x, half)) {
        markOcclusionCandidate(model);
    }
}

// The light records a model can need: stored colours take one, the others the game's 4 (natLightCompute). At 8 each the
// buffer was full after 44 models and nb_order sorted the run in two halves: r504's leaves before the sky, with white rims.
static inline u32 nb_light_room(const cModel* m)
{
    int baked = m->kindid == 2 && !StaFlagChk(pG, STA_SUB_SCRN) && !PTR_INVALID(m->pModelInfo) && !PTR_INVALID(m->pModelInfo->model_addr)
                && (m->pModelInfo->model_addr->flags & 0x08000000);
    return (baked ? 1 : (re4_r2off & 1) ? 8 : 4) * LightModelSize;
}

// pass A for one model: 0 = the batch is full (nothing done, draw the batch and start a new one), 1 = queued
int ModelBatchAdd(void* pm_)
{
    cModel* m = (cModel*) pm_;
    if (nb_nm >= NB_M) {
        return 0;
    }
    u32 tm0 = RE4_TM();
    NbMod* r = &nb_m[nb_nm];
    r->m = m; r->i0 = (u16) nb_ni; r->ni = 0; r->lit = -2; r->mode = 0; r->run = 0;
    glue_tm[4]++;
    if (m->invisible_factor * m->invisible_factor2 == 0.0f) {
        r->mode = 1;
        nb_nm++;
        return 1;
    }
    int cnt = 0;
    if (m->ot_type == 7 || !glue_nat_light()) {
        r->mode = 2;
    } else {
        for (cModelInfo* info = m->pModelInfo; info != 0 && !PTR_INVALID(info); info = info->pList) {   // what pass A will touch, side-effect free
            if (!(info->be_flag & 8)) {
                continue;
            }
            cModelData* d = info->model_addr;
            if (PTR_INVALID(d) || d->nTex > 0xF7) {
                continue;
            }
            cnt++;
            if (nb_sk(m, info, d)) {
                const u32* pal = (const u32*) info->pNrmBuf[pG->DblBufIdx];
                if (PTR_INVALID(pal) || pal[0] != 0x4E494B53) {
                    r->mode = 2;   // CPU-skinned: nr_dyn
                    break;
                }
            }
        }
    }
    if (r->mode == 0 && (nb_ni + cnt > NB_I || nb_nl + nb_nlr + nb_light_room(m) > NB_LB)) {
        if (nb_nm) {
            return 0;
        }
        r->mode = 2;   // a model alone bigger than the records
    }
    nb_nm++;
    if (r->mode) {
        glue_tm[0] += RE4_TM() - tm0;
        return 1;
    }
    nr_enabled();
    // Pass A keeps one projection for the consecutive model batch.
    if (!nb_ni) CameraCurrentProjection();
    nr_set_texchg(m->pTexChg ? m->pTexChg->tbl : 0, m->pTexChg ? m->pTexChg->num : 0);
    for (cModelInfo* info = m->pModelInfo; info != 0; info = info->pList) {
        if (PTR_INVALID(info)) { nr_reject(6); break; }
        if (!(info->be_flag & 8)) {
            continue;
        }
        cModelData* d = info->model_addr;
        if (PTR_INVALID(d) || d->nTex > 0xF7) { nr_reject(6); continue; }
        int sk = nb_sk(m, info, d);
        void* mesh = nr_prepare(d, info->tpl_addr, info->pAddTpl, sk);
        if (!mesh) { nr_reject(10); continue; }
        NbInfo* q = &nb_i[nb_ni];
        q->info = info; q->sk = (u8) sk;
        nb_mats(m, info, d, sk, q->pm, q->mv);
        // PSP: distant opaque room scenery, one call (gx/mesh_draw.inl)
        int plain = !sk && info == m->pModelInfo && !info->pList && info->blend_mode == 0 && m->z_mode == 0 && !m->pTexChg && !m->pFsdTbl && !(info->flagsDC & 4);
        if (plain && m->kindid == 2) {
            int level = nr_far_level(pG->Camera.v_mat, q->pm, q->mv, mesh, &q->depth);
            if (level < 0) {
                r->mode = 1;
                break;
            }
            if (level) {
                q->mesh = mesh;
                r->mode = 3;
                r->self = (u8) level;
                nb_ni++;
                break;
            }
        }
        if (nr_cull_prepared(q->mv, mesh, sk) <= 0) {
            continue;
        }
        q->mesh = nr_cull_take(&q->depth);
        nb_ni++;
        r->ni++;
        if (plain && info->color[3] == 0xFF && targetNo(info) < 0 && m->Shader_type != 2 && !LightWeaponScale(m) && (r->run = (u8) nr_run_ready(q->mesh)) == 1) {
            break;
        }
        if (r->lit == -2 && !(re4_r2off & 0x8000)) {   // the lights later, all models in one loop (nb_lights_all)
            r->lit = -3;
            nb_nlr += nb_light_room(m);
        }
        if (r->lit == -2) {
            int self = 0;
            r->lit = (s8) LightModelCompute(m, &r->mask, &r->amb, &r->mat, &self);
            r->self = (u8) self;
            if (r->lit == 1) {
                r->l0 = nb_nl;
                nb_nl += LightModelSave(nb_l + nb_nl, r->mask) * LightModelSize;
            }
        }
    }
    glue_tm[0] += RE4_TM() - tm0;
    return 1;
}

// tpv.txt (glue_twopass 2): just before the draw, pass A's walk again as the one-pass render does it there; the visible infos, meshes,
// depths and lights must equal the records (log "tpv: mismatch")
extern "C" void glue_log(const char* f, ...);
static __attribute__((noinline, cold)) void nb_verify(NbMod* r)
{
    static u32 nchk, nbad;
    cModel* m = r->m;
    int k = 0, bad = 0;
    u8 tmp[8 * 64];
    CameraCurrentProjection();
    nr_set_texchg(m->pTexChg ? m->pTexChg->tbl : 0, m->pTexChg ? m->pTexChg->num : 0);
    for (cModelInfo* info = m->pModelInfo; info != 0 && !PTR_INVALID(info); info = info->pList) {
        if (!(info->be_flag & 8)) {
            continue;
        }
        cModelData* d = info->model_addr;
        if (PTR_INVALID(d) || d->nTex > 0xF7) {
            continue;
        }
        int sk = nb_sk(m, info, d);
        if (!nr_ready(d, info->tpl_addr, info->pAddTpl, sk)) {
            continue;
        }
        Mtx mv __attribute__((aligned(16)));
        nb_mats(m, info, d, sk, 0, mv);
        if (nr_cull(mv, d, info->tpl_addr, info->pAddTpl, sk) <= 0) {
            continue;
        }
        f32 dep;
        void* mesh = nr_cull_take(&dep);
        NbInfo* q = &nb_i[r->i0 + k];
        if (k >= r->ni || q->info != info || q->mesh != mesh || q->depth != dep || q->sk != sk) {
            bad |= 1;
        }
        if (k == 0) {
            u32 mask = 0; GXColor amb = {0}, mat = {0}; int self = 0;
            int lit = LightModelCompute(m, &mask, &amb, &mat, &self);
            if (lit != r->lit || (lit == 1 && (mask != r->mask || *(u32*) &amb != *(u32*) &r->amb || *(u32*) &mat != *(u32*) &r->mat || self != r->self
                                               || memcmp(tmp, nb_l + r->l0, LightModelSave(tmp, mask) * LightModelSize)))) {
                bad |= 2;
            }
        }
        k++;
    }
    if (k != r->ni) {
        bad |= 4;
    }
    nchk++;
    if (bad) {
        nbad++;
        if (nbad < 40) glue_log("tpv: mismatch %d model %p frame %u: infos %d vs %d\n", bad, m, pG->Frame_cnt, k, r->ni);
    }
    if ((nchk & 4095) == 0) glue_log("tpv: %u models checked, %u mismatches\n", nchk, nbad);
}

// The lights of the batch's models, before the first draw: LightModelCompute (natLightCompute, ~2.5 KB) for every
// model in one loop instead of between each model's info culling in pass A, so its code stays in the I-cache. Same results:
// pass A changes no light state, and this runs before pass D's first draw. r2off bit 0x8000: computed in pass A (old).
static void nb_lights_all()
{
    if (__builtin_expect(re4_meoff & 0x2000, 0)) {   // measurement only (meoff 0x2000): the light selection twice, results dropped
        for (int i = 0; i < nb_nm; i++) {
            if (nb_m[i].lit != -3) continue;
            u32 mask; GXColor amb, mat; int self = 0;
            if (LightModelCompute(nb_m[i].m, &mask, &amb, &mat, &self) == 1) LightModelSave(nb_l + nb_nl, mask);
        }
    }
    for (int i = 0; i < nb_nm; i++) {
        NbMod* r = &nb_m[i];
        if (r->lit != -3) {
            continue;
        }
        int self = 0;
        r->lit = (s8) LightModelCompute(r->m, &r->mask, &r->amb, &r->mat, &self);
        r->self = (u8) self;
        if (r->lit == 1) {
            r->l0 = nb_nl;
            nb_nl += LightModelSave(nb_l + nb_nl, r->mask) * LightModelSize;
        }
    }
}

// The draw order of the batch: solid models first, then those with cut-out parts (leaves, fences, hair) or a fading colour.
// Their soft edges blend and write depth: what is drawn behind them later leaves a rim of the sky around them (white edges
// in r105, r106). The late ones go from the back to the front: the backdrops first (the camera is inside their box: nearest
// corner behind it, the largest box first), then by distance. Nothing moves across a model that blends or writes no depth.
extern "C" int nr_mesh_cut(const void* mesh);
extern "C" int glue_order_off;   // orderoff.txt: ExecOt's order (A/B)
// Scenery with both kinds of parts is drawn twice, its solid parts with the solid models: a floor or wall can lie behind
// another model's wire however near its box begins (r221: the wire door came before the floor of the hall, white rims).
extern "C" int nr_part_phase;    // port/glue/gx/model_renderer.inl
static u16 nb_ord[2 * NB_M];     // model | part phase << 8
static int nb_nord;
static int nb_class(const NbMod* r)   // 0 solid, 1 cut-out, 2 stays in its place, 3 cut-out with solid parts
{
    const cModel* m = r->m;
    if (r->mode == 1) return 0;
    if (r->mode == 2) return 2;
    int sky = m->z_mode == 3;   // nothing lies behind it: as good as solid
    if (m->z_mode != 0 && !sky) return 2;
    int late = m->pFsdTbl != 0;   // its foot shadow lies on the ground, which comes first
    int solid = 0, cut = 0, clear = 0;
    for (int k = 0; k < (r->mode == 3 ? 1 : r->ni); k++) {
        const NbInfo* q = &nb_i[r->i0 + k];
        int b = q->info->blend_mode;
        if (b != 0 && b != 3 && b != 4) return 2;
        int c = nr_mesh_cut(q->mesh);
        cut |= c;
        solid |= c != 2;
        clear |= ((q->info->be_flag & 0x20) ? q->info : m->pModelInfo)->color[3] != 0xFF;
        late |= c || clear;
    }
    return sky || !late ? 0 : m->kindid == 2 && r->mode == 0 && cut && solid && !clear ? 3 : 1;
}
static f32 nb_back(const NbMod* r)
{
    // water first, as on the PS2 (r221): a grating drawn before it keeps the dry ground in its soft edges
    if (targetNo(nb_i[r->i0].info) >= 0) return 1e9f;
    f32 d = nb_i[r->i0].depth;
    return d < 0.0f ? 1e6f - d : d;
}
static void nb_order()
{
    u8 late[NB_M], split[NB_M / 8] = {0};
#define NB_LATE(j) (u16) (late[j] | (split[late[j] >> 3] >> (late[j] & 7) & 1) << 9)
    f32 key[NB_M];
    int n = 0, nlate = 0;
    for (int i = 0; i < nb_nm; i++) {
        int c = glue_order_off ? 2 : nb_class(&nb_m[i]);
        if (c & 1) {
            f32 d = nb_back(&nb_m[i]);
            key[i] = d;
            if (c == 3) {
                nb_ord[n++] = (u16) (i | 0x100);
                split[i >> 3] |= 1 << (i & 7);
            }
            int j = nlate++;
            for (; j > 0 && key[late[j - 1]] < d; j--) late[j] = late[j - 1];
            late[j] = (u8) i;
            continue;
        }
        if (c == 2) {
            for (int j = 0; j < nlate; j++) nb_ord[n++] = NB_LATE(j);
            nlate = 0;
        }
        nb_ord[n++] = (u16) i;
    }
    for (int j = 0; j < nlate; j++) nb_ord[n++] = NB_LATE(j);
    nb_nord = n;
#undef NB_LATE
}

static void nb_draw(int e);
// pass D: the next queued model, in nb_order's order; the last call draws what is left (more draws than models)
void ModelBatchDraw()
{
    if (nb_cur == 0) {
        nb_lights_all();
        for (int i = 0; i < nb_nm; i++) {
            const NbMod* r = &nb_m[i];
            for (int k = 0; k < (r->mode == 3 ? 1 : r->mode ? 0 : r->ni); k++) {
                NbInfo* q = &nb_i[r->i0 + k];
                q->shadow = !q->sk && nr_shadow_reaches(q->mesh, q->pm);
                q->lights = r->run == 1 ? (u16) nr_scenery_lights(q->mesh, q->pm) : 0;
            }
        }
        nb_order();
    }
    int last = nb_cur + 1 >= nb_nm;
    do {
        int e = nb_ord[nb_cur++];
        nr_part_phase = e >> 8;
        nb_draw(e & 0xFF);
    } while (last && nb_cur < nb_nord);
    nr_part_phase = 0;
}
static inline int nb_scale(const cModel* m)   // PS2 calc_src_col, x 4
{
    int g = m->TevScaleGroup;
    return (int) ((g == 0 || g == 1 ? re4_cs_fac[g] : g == 5 ? 1.0f : g == 6 ? 2.0f : 0.5f) * 4.0f);
}
static void nb_draw(int e)
{
    NbMod* r = &nb_m[e];
    cModel* m = r->m;
    if (r->mode == 1) {
        return;
    }
    u32 tm0 = RE4_TM();
    if (r->mode == 3 || r->run) {   // in a run (ModelBatchAdd)
        NbInfo* q = &nb_i[r->i0];
        if (!nb_proj) {
            CameraCurrentProjection();
            nb_proj = 1;
        }
        int lit = 0;
        if (r->run == 2) {
            if (r->lit == 1) {
                LightModelSend(nb_l + r->l0, r->mask, r->amb, r->mat, r->self);
            } else {
                LightDisable();
            }
            lit = nb_scale(m);
        }
        nr_near_shadow = q->shadow;
        nr_draw_run_model(pG->Camera.v_mat, q->pm, q->mv, q->mesh, q->info->colorWord,
                          DbgFlagChk(pG, DBG_BACK_CLIP) ? 1 : m->CullMode == 0 ? 1 : m->CullMode == 1 ? 2 : 0, r->run ? 0 : r->self, q->depth, lit, r->run == 1 ? q->lights : 0);
        nr_near_shadow = 1;
        if (lit) {
            glue_model_end(1);
        }
        glue_tm[0] += RE4_TM() - tm0;
        return;
    }
    if (r->mode == 2) {
        NatModelRender(m);
        nb_proj = 0;
        glue_tm[0] += RE4_TM() - tm0;
        return;
    }
    if (__builtin_expect(glue_twopass == 2, 0)) {
        nb_verify(r);
        nb_proj = 0;
    }
    if (!nb_proj || (re4_r2off & 0x80000)) {
        CameraCurrentProjection();
        nb_proj = 1;
    }
    int scale = nb_scale(m);
    nr_weapon_light = LightWeaponScale(m);
    int cull = DbgFlagChk(pG, DBG_BACK_CLIP) ? 1 : m->CullMode == 0 ? 1 : m->CullMode == 1 ? 2 : 0;
    nr_set_texchg(m->pTexChg ? m->pTexChg->tbl : 0, m->pTexChg ? m->pTexChg->num : 0);
    nr_pvs_cur = 0;
    if (re4_occl_dry && re4_pvs_frame == pG->Frame_cnt) {
        for (int i = 0; i < re4_pvs_nhid; i++) {
            if (re4_pvs_hid[i] == m) {
                nr_pvs_cur = m->kindid == 2 ? 2 : 1;
            }
        }
    }
    nr_model_state(m->z_mode, cull, -1);   // PSP: GE state, no GX setters
    for (int k = 0; k < r->ni; k++) {
        NbInfo* q = &nb_i[r->i0 + k];
        cModelInfo* info = q->info;
        cModelData* d = info->model_addr;
        if (k == 0) {
            if (r->lit == 1) {
                LightModelSend(nb_l + r->l0, r->mask, r->amb, r->mat, r->self);
            } else {
                LightDisable();
            }
        }
        GXColor c = (info->be_flag & 0x20) ? *(GXColor*) info->color : *(GXColor*) m->pModelInfo->color;
        u32 rgba = c.r | (u32) c.g << 8 | (u32) c.b << 16 | (u32) c.a << 24;
        nr_cull_put(q->mesh, q->depth);
        nr_near_shadow = q->shadow;
        const u32* pal = q->sk ? (const u32*) info->pNrmBuf[pG->DblBufIdx] : 0;
        u32 mix = refractBackground(m, info, q->pm, q->mv, cull, pal);
        nr_model_blend(info->blend_mode <= 5 ? info->blend_mode : 0);   // PSP: 5 = multiply (shadow decals)
        if (mix != 0xFF) nr_refraction_mix(mix);
        nr_show_target(targetNo(info));
        nr_specular_mat = m->mat;
        nr_specular_color = info->color2[3] ? 0xFF000000 | info->color2[0] | info->color2[1] << 8 | info->color2[2] << 16 : 0;
        nr_draw(pG->Camera.v_mat, q->pm, q->mv, d, info->tpl_addr, info->pAddTpl, rgba, scale, pal);
        nr_show_target(-1);
    }
    nr_near_shadow = 1;
    glue_model_end(1);
    nr_model_done();
    if (!StaFlagChk(pG, STA_PROC_SHD_TEX)) {
        if (m->pFsdTbl != 0 && (m->be_flag & 0x10)) {
            DrawFootShadow(m);
        }
    }
    glue_tm[0] += RE4_TM() - tm0;
}

void commonModelTrans(cModel* m, cModelInfo* info, Mtx viewMat, int flag)
{
    // PSP: no GX model path; models are drawn by the native renderer (ModelRender -> NatModelRender)
    (void) m; (void) info; (void) viewMat; (void) flag;
}

// Applies the model's texture replacements (texture object `from` -> `to` pairs).
void cTexChg::move(GXTexObj* texObj)
{
    int i;
    u8* p = tbl;

    for (i = 0; i < num; i++) {
        texObj[p[0]] = texObj[p[1]];
        p += 2;
    }
}

// Thermal-scope view (Status_flg[1] 0x04000000, the rifle's infrared scope): the part is drawn
// with the thermo palette instead of its material.
void ThermoShaderSetup(cModel* m, cModelInfo* info, cPolyHeader* part)
{
    int st;
    int map;

    ISET0(tev_stage);
    ISET0(tev_reg);
    ISET0(tev_kcolor);
    ISET0(tex_map);
    ISET0(tex_coord);
    ISET0(ind_stage);
    GXSetAlphaCompare(4, 0, 1, 4, 0xFF);
    GXSetBlendMode(1, 4, 5, 0);
    st = TEV_STAGE_ID();
    map = getTexMap();
    GXSetTevOrder(st, getTexCoord(), map, 4);
    GXSetTevColorIn(st, 0xF, 0xF, 0xF, 0xA);
    GXSetTevColorOp(st, 0, 0, 0, 1, 0);
    GXSetTevAlphaIn(st, 7, 7, 7, 5);
    GXSetTevAlphaOp(st, 0, 0, 0, 1, 0);
    tev_stage++;
    tex_map++;
    tex_coord++;
    if (part->flag & 4) {
        alphaSetup(m, part, info, 1);
    }
    GXSetNumTevStages(tev_stage);
    GXSetNumTexGens(tex_coord);
    GXSetNumIndStages(ind_stage);
}

// TEV setup of one part: thermo or refraction shaders take over entirely; else the self-shadow
// or cast-shadow stages, the material (texture, blends), specular / bump (part flags), global
// illumination (be_flag 0x01000000), the alpha texture (part flags 4), and the colour scale of
// the model's TevScaleGroup (gxCsScale).
void shaderSetup(cModel* m, cModelInfo* info, cPolyHeader* part, Mtx mv)
{
    int selfDone;
    int st;
    int scale;

    if (StaFlagChk(pG, STA_THERMO_GRAPH)) {
        ThermoShaderSetup(m, info, part);
        return;
    }
    if ((m->Shader_type == 1 || m->Shader_type == 2) && m->Refract_ratio != 0xFF && !(info->be_flag & 4)) {
        RefractShaderSetup(m, info, part, mv);
        return;
    }
    ISET0(tev_stage);
    ISET0(tev_reg);
    ISET0(tev_kcolor);
    ISET0(tex_map);
    ISET0(tex_coord);
    ISET0(ind_stage);
    selfDone = 0;
    if (StaFlagChk(pG, STA_SELF_SHADOW) && isSelfUse) {
        u32 i;
        for (i = 0; i < g_SelfShdNum; i++) {
            if (GetSelfShadowMng(i)->pModel[0] == m) {
                if (selfDone == 1) {
                    pLog->err(0, 0, "SelfShadowLight overlap!!");
                    break;
                }
                selfDone = 1;
                SelfShadowSetup(part, m, GetSelfShadowMng(i));
                materialSetup(part, info, 0, 0);
            }
        }
    }
    if (selfDone == 0) {
        int colIn;
        int alphaIn;
        if (g_pShdMng != 0) {
            ShadowCastSetup(part, m);
            colIn = 0;
            alphaIn = 0;
        } else {
            colIn = 0xA;
            alphaIn = 5;
        }
        materialSetup(part, info, colIn, alphaIn);
    }
    if (part->flag & 0x80) {
        specularSetup2(part, 0);
    } else {
        specularSetup(part, info, 0);
        bumpSetup(part, info);
    }
    if (m->be_flag & 0x01000000) {
        GlobalIlluminationSetup(part, isBit(info->model_addr->flags, 0x20000000));
    }
    if (part->flag & 4) {
        alphaSetup(m, part, info, 0);
    }
    st = TEV_STAGE_ID();
    GXSetTevOrder(st, 0xFF, 0xFF, 4);
    GXSetTevColorIn(st, 0xF, 0xF, 0xF, 0);
    switch (m->TevScaleGroup) {
    case 0:
    case 1:
        switch (gxCsScale[m->TevScaleGroup]) {
        case 0:
            scale = 0;
            break;
        case 1:
            scale = 1;
            break;
        case 2:
            scale = 2;
            break;
        default:
            scale = 0;
            pLog->err(0, 0, "ShaderSetup() TEV_SCALE ERROR %d", gxCsScale[m->TevScaleGroup]);
            break;
        }
        break;
    case 4:
        scale = 0;
        break;
    case 5:
        scale = 1;
        break;
    case 6:
        scale = 2;
        break;
    default:
        scale = 0;
        pLog->err(0, 0, "ShaderSetup() TEV_SCALE ERROR %d", m->TevScaleGroup);
        break;
    }
    GXSetTevColorOp(st, 0, 0, scale, 1, 0);
    GXSetTevAlphaIn(st, 7, 7, 7, 0);
    GXSetTevAlphaOp(st, 0, 0, 0, 1, 0);
    GXSetNumTevStages(++tev_stage);
    GXSetNumTexGens(IRef(tex_coord));
    GXSetNumIndStages(IRef(ind_stage));
}

// Load the blend table's texture for `part` (tbl: [0] count, [4 + 2i] part texture id or 0xF7, [5 + 2i] texture id).
static inline void loadBlendTex(cPolyHeader* part, u8* tbl, int map)
{
    int i;
    for (i = 0; i < tbl[0]; i++) {
        u8* e = &tbl[5] + i * 2;
        if (part->material_tex == e[-1] || e[-1] == 0xF7) {
            org_LoadTexObj(e[0], map);
        }
    }
}

// Material blend type 0 (blendType 0): the blend-table textures (matched to the part's texture)
// layered over the base stage with the info's blendRatio as constant-colour weight.
void TextureBlend(cPolyHeader* part, cModelInfo* info, int colIn, int alphaIn)
{
    int st;
    ModelTexInfo* t;
    int map;
    int coord;
    u32 mtx;
    u8* tbl;
    int i;

    st = TEV_STAGE_ID();
    map = getTexMap();
    coord = getTexCoord();
    t = MODEL_TEX(info);
    mtx = getTexMtx();
    {
        u8* btbl = (u8*) t->blendTbl;
        if (t->blendRatio == 0xFF) {
            loadBlendTex(part, btbl, map);
        }
    }
    GXSetTevOrder(st, coord, map, 4);
    GXSetTevColorIn(st, 0xF, 8, colIn, 0xF);
    GXSetTevColorOp(st, 0, 0, 0, 1, 0);
    GXSetTevAlphaIn(st, 7, 7, 7, alphaIn);
    GXSetTevAlphaOp(st, 0, 0, 0, 1, 0);
    tev_stage++;
    tex_map++;
    tex_coord++;
    if (t->blendRatio == 0 || t->blendRatio == 0xFF) {
        return;
    }
    st = TEV_STAGE_ID();
    map = getTexMap();
    coord = getTexCoord();
    tbl = (u8*) t->blendTbl;
    for (i = 0; i < tbl[0]; i++) {
        int ofs = i * 2;
        u8* e = tbl + 4;
        u8 id = e[ofs];
        if (part->material_tex == id || id == 0xF7) {
            int reg;
            GXColor k;
            GXColor kc;
            e = tbl + 5;
            org_LoadTexObj(e[ofs], map);
            if (t->flags & 1) {
                GXSetTexCoordGen2(coord, 1, 4, mtx, 0, 0x7D);
            } else {
                GXSetTexCoordGen2(coord, 1, 4, 0x3C, 0, 0x7D);
            }
            reg = getTevRegCur();
            GXSetTevOrder(st, coord, map, 4);
            GXSetTevColorIn(st, 0xF, 8, colIn, 0xF);
            GXSetTevColorOp(st, 0, 0, 0, 1, reg);
            GXSetTevAlphaIn(st, 7, 7, 7, alphaIn);
            GXSetTevAlphaOp(st, 0, 0, 0, 1, reg);
            tev_stage++;
            tex_map++;
            tex_coord++;
            st = TEV_STAGE_ID();
            map = getTexMap();
            coord = getTexCoord();
            k.a = k.b = k.g = k.r = (u8) t->blendRatio;
            kc = k;
            GXSetTevKColor(getKColor(), kc);
            GXSetTevKColorSel(st, getKColorSel());
            GXSetTevKAlphaSel(st, getKAlphaSel());
            tev_kcolor++;
            GXSetTevOrder(st, 0xFF, 0xFF, 4);
            GXSetTevColorIn(st, 0, getTevRegCurC(), 0xE, 0xF);
            GXSetTevColorOp(st, 0, 0, 0, 1, 0);
            GXSetTevAlphaIn(st, 0, getTevRegCur(), 6, 7);
            GXSetTevAlphaOp(st, 0, 0, 0, 1, 0);
            tev_stage++;
            tev_reg++;
        }
    }
}

// Material blend type 1: the blend-table texture layered over the base with the blendRatio
// weight; the alpha comes from the second texture (probably: differs from type 0 in the alpha path).
void TextureBlend2(cPolyHeader* part, cModelInfo* info, int colIn, int alphaIn)
{
    int st;
    ModelTexInfo* t;
    int map;
    int coord;
    u32 mtx;
    u8* tbl;
    int i;

    st = TEV_STAGE_ID();
    map = getTexMap();
    coord = getTexCoord();
    t = MODEL_TEX(info);
    mtx = getTexMtx();
    {
        u8* btbl = (u8*) t->blendTbl;
        if (t->blendRatio == 0xFF) {
            loadBlendTex(part, btbl, map);
        }
    }
    GXSetTevOrder(st, coord, map, 4);
    GXSetTevColorIn(st, 0xF, 8, colIn, 0xF);
    GXSetTevColorOp(st, 0, 0, 0, 1, 0);
    GXSetTevAlphaIn(st, 7, 4, alphaIn, 7);
    GXSetTevAlphaOp(st, 0, 0, 0, 1, 0);
    tev_stage++;
    tex_map++;
    tex_coord++;
    if (t->blendRatio == 0 || t->blendRatio == 0xFF) {
        return;
    }
    st = TEV_STAGE_ID();
    map = getTexMap();
    coord = getTexCoord();
    tbl = (u8*) t->blendTbl;
    for (i = 0; i < tbl[0]; i++) {
        int ofs = i * 2;
        u8* e = tbl + 4;
        u8 id = e[ofs];
        if (part->material_tex == id || id == 0xF7) {
            int reg;
            GXColor k;
            GXColor kc;
            e = tbl + 5;
            org_LoadTexObj(e[ofs], map);
            if (t->flags & 1) {
                GXSetTexCoordGen2(coord, 1, 4, mtx, 0, 0x7D);
            } else {
                GXSetTexCoordGen2(coord, 1, 4, 0x3C, 0, 0x7D);
            }
            reg = getTevRegCur();
            GXSetTevOrder(st, coord, map, 4);
            GXSetTevColorIn(st, 0xF, 8, colIn, 0xF);
            GXSetTevColorOp(st, 0, 0, 0, 1, reg);
            GXSetTevAlphaIn(st, 7, 7, 7, 4);
            GXSetTevAlphaOp(st, 0, 0, 0, 1, reg);
            tev_stage++;
            tex_map++;
            tex_coord++;
            st = TEV_STAGE_ID();
            map = getTexMap();
            coord = getTexCoord();
            k.a = k.b = k.g = k.r = (u8) t->blendRatio;
            kc = k;
            GXSetTevKColor(getKColor(), kc);
            GXSetTevKColorSel(st, getKColorSel());
            GXSetTevKAlphaSel(st, getKAlphaSel());
            tev_kcolor++;
            GXSetTevOrder(st, 0xFF, 0xFF, 4);
            GXSetTevColorIn(st, 0, getTevRegCurC(), 0xE, 0xF);
            GXSetTevColorOp(st, 0, 0, 0, 1, 0);
            GXSetTevAlphaIn(st, 7, 7, 7, 0);
            GXSetTevAlphaOp(st, 0, 0, 0, 1, 0);
            tev_stage++;
            tev_reg++;
        }
    }
}

// Material blend type 2: the blend-table texture over the base (blendRatio 0 = no second
// texture) with the alpha kept from the input (`use_alp`).
void TextureBlend3(cPolyHeader* part, cModelInfo* info, int colIn, int alphaIn)
{
    static int use_alp = 1;
    ModelTexInfo* t;
    int st;
    int map;
    int coord;
    u32 mtx;
    u8* tbl;
    int i;

    st = TEV_STAGE_ID();
    map = getTexMap();
    coord = getTexCoord();
    t = MODEL_TEX(info);
    mtx = getTexMtx();
    GXSetTevOrder(st, coord, map, 4);
    GXSetTevColorIn(st, 0xF, 8, colIn, 0xF);
    GXSetTevColorOp(st, 0, 0, 0, 1, 0);
    GXSetTevAlphaIn(st, 7, 7, 7, alphaIn);
    GXSetTevAlphaOp(st, 0, 0, 0, 1, 0);
    tev_stage++;
    tex_map++;
    tex_coord++;
    if (t->blendRatio == 0) {
        return;
    }
    st = TEV_STAGE_ID();
    map = getTexMap();
    coord = getTexCoord();
    tbl = (u8*) t->blendTbl;
    for (i = 0; i < tbl[0]; i++) {
        int ofs = i * 2;
        u8* e = tbl + 4;
        u8 id = e[ofs];
        if (part->material_tex == id || id == 0xF7) {
            u8 texId;
            u8* e2 = tbl + 5;
            texId = e2[ofs];
            org_LoadTexObj(texId, map);
            if (t->flags & 1) {
                GXSetTexCoordGen2(coord, 1, 4, mtx, 0, 0x7D);
            } else {
                GXSetTexCoordGen2(coord, 1, 4, 0x3C, 0, 0x7D);
            }
            if (use_alp) {
                int reg;
                int reg2;
                GXColor k;
                GXColor kc;
                reg = getTevRegCur();
                GXSetTevOrder(st, coord, map, 4);
                GXSetTevColorIn(st, 0xF, 8, colIn, 0xF);
                GXSetTevColorOp(st, 0, 0, 0, 1, reg);
                GXSetTevAlphaIn(st, 7, 7, 7, 5);
                GXSetTevAlphaOp(st, 0, 0, 0, 1, reg);
                tev_stage++;
                tex_map++;
                tex_coord++;
                st = TEV_STAGE_ID();
                map = getTexMap();
                coord = getTexCoord();
                org_LoadTexObj(texId, map);
                if (t->flags & 1) {
                    GXSetTexCoordGen2(coord, 1, 4, mtx, 0, 0x7D);
                } else {
                    GXSetTexCoordGen2(coord, 1, 4, 0x3C, 0, 0x7D);
                }
                k.a = k.b = k.g = k.r = (u8) t->blendRatio;
                kc = k;
                GXSetTevKColor(getKColor(), kc);
                GXSetTevKColorSel(st, getKColorSel());
                GXSetTevKAlphaSel(st, getKAlphaSel());
                tev_kcolor++;
                reg = getTevRegNext(reg2);
                GXSetTevOrder(st, coord, map, 0xFF);
                if (t->blendRatio > 0xFF) {
                    GXSetTevColorIn(st, 0xF, 0xC, 9, 0xE);
                    GXSetTevColorOp(st, 0, 0, 0, 1, reg);
                    GXSetTevAlphaIn(st, 6, 6, 7, 4);
                    GXSetTevAlphaOp(st, 0, 0, 0, 1, reg);
                } else {
                    GXSetTevColorIn(st, 0xF, 0xE, 9, 0xF);
                    GXSetTevColorOp(st, 0, 0, 0, 1, reg);
                    GXSetTevAlphaIn(st, 7, 6, 4, 7);
                    GXSetTevAlphaOp(st, 0, 0, 0, 1, reg);
                }
                tev_stage++;
                tex_map++;
                tex_coord++;
                st = TEV_STAGE_ID();
                GXSetTevOrder(st, 0xFF, 0xFF, 4);
                GXSetTevColorIn(st, 0, getTevRegCurC(), getTevRegA(reg2), 0xF);
                GXSetTevColorOp(st, 0, 0, 0, 1, 0);
                GXSetTevAlphaIn(st, 0, alphaIn, getTevReg(reg2), 7);
                GXSetTevAlphaOp(st, 0, 0, 0, 1, 0);
                tev_stage++;
                tev_reg += 2;
            } else {
                int reg = getTevRegCur();
                GXSetTevOrder(st, coord, map, 4);
                GXSetTevColorIn(st, 0xF, 8, colIn, 0xF);
                GXSetTevColorOp(st, 0, 0, 0, 1, reg);
                GXSetTevAlphaIn(st, 7, 7, 7, alphaIn);
                GXSetTevAlphaOp(st, 0, 0, 0, 1, reg);
                tev_stage++;
                tex_map++;
                tex_coord++;
                st = TEV_STAGE_ID();
                map = getTexMap();
                coord = getTexCoord();
                org_LoadTexObj(texId, map);
                if (t->flags & 1) {
                    GXSetTexCoordGen2(coord, 1, 4, mtx, 0, 0x7D);
                } else {
                    GXSetTexCoordGen2(coord, 1, 4, 0x3C, 0, 0x7D);
                }
                GXSetTevOrder(st, coord, map, 0xFF);
                GXSetTevColorIn(st, 0, getTevRegCurC(), 9, 0xF);
                GXSetTevColorOp(st, 0, 0, 0, 1, 0);
                GXSetTevAlphaIn(st, 0, getTevRegCur(), 4, 7);
                GXSetTevAlphaOp(st, 0, 0, 0, 1, 0);
                tev_stage++;
                tex_map++;
                tex_coord++;
                tev_reg++;
            }
        }
    }
}

// Base material stage: the part's texture (animated frame when the info animates), texgen by UV
// or by the UV-scroll matrix, then one of the blend types when the info blends (flags bit2),
// producing the colour from `colIn` / `alphaIn`.
void materialSetup(cPolyHeader* part, cModelInfo* info, int colIn, int alphaIn)
{
    int st;
    ModelTexInfo* t;
    int map;
    int coord;
    u8 texId;

    st = TEV_STAGE_ID();
    map = getTexMap();
    coord = getTexCoord();
    g_material_tex_coord = coord;
    t = MODEL_TEX(info);
    texId = part->material_tex;
    if ((t->flags & 2) && t->anim != 0) {
        u8* tbl = t->anim + 4;
        texId = tbl[t->frame];
    }
    org_LoadTexObj(texId, map);
    if (t->flags & 1) {
        u32 mtx = getTexMtx();
        Mtx m;
        PSMTXIdentity(m);
        m[0][2] = t->u;
        m[1][2] = t->v;
        GXLoadTexMtxImm(m, mtx, 1);
        GXSetTexCoordGen2(coord, 1, 4, mtx, 0, 0x7D);
    } else {
        GXSetTexCoordGen2(coord, 1, 4, 0x3C, 0, 0x7D);
    }
    if (t->flags & 4) {
        switch (t->blendType) {
        case 0:
            TextureBlend(part, info, colIn, alphaIn);
            break;
        case 1:
            TextureBlend2(part, info, colIn, alphaIn);
            break;
        case 2:
            TextureBlend3(part, info, colIn, alphaIn);
            break;
        default:
            pLog->err(0, 0, "Model BlendType invalid.[%x]", t->blendType);
            break;
        }
        return;
    }
    GXSetTevOrder(st, coord, map, 4);
    GXSetTevColorIn(st, 0xF, 8, colIn, 0xF);
    GXSetTevColorOp(st, 0, 0, 0, 1, 0);
    GXSetTevAlphaIn(st, 7, 7, 7, alphaIn);
    GXSetTevAlphaOp(st, 0, 0, 0, 1, 0);
    tev_stage++;
    tex_map++;
    tex_coord++;
}

// Specular / environment stage (part flags 0x13): the specular texture selected by the part,
// normal-based texgen, colour from the part's spec colour or the info colour2.
static void specularSetup(cPolyHeader* part, cModelInfo* info, int flag)
{
    GXColor col;
    GXColor kc;
    Mtx tmp;
    f32 scale;
    int st;
    int map;
    int coord;
    u32 mtx;
    u8 type;

    if ((part->flag & 0x13) == 0) {
        return;
    }
    if (info->color2[3] == 0) {
        col.r = part->specular_r;
        col.g = part->specular_g;
        col.b = part->specular_b;
        col.a = 0xFF;
    } else {
        col.r = info->color2[0];
        col.g = info->color2[1];
        col.b = info->color2[2];
        col.a = 0xFF;
    }
    scale = (f32) (int) part->specular_decay * 0.01f;
    if (scale == 0.0f) {
        scale = 0.5f;
    }
    if (isBit(info->model_addr->flags, 0x20000000) == 1) {
        scale *= 0.5f;
    }
    {
        Mtx s;
        Mtx t;
        PSMTXScale(s, scale, -scale, 0.0f);
        PSMTXTrans(t, 0.5f, 0.5f, 1.0f);
        re4SpecMat();
        PSMTXConcat(s, specular_mat, tmp);
        PSMTXConcat(t, tmp, tmp);
    }
    type = part->specular_type;
    st = TEV_STAGE_ID();
    map = getTexMap();
    g_specular_tev_stage = st;
    if (!(part->flag & 0x10)) {
        u32 idx = part->specular_tex;
        if (idx == 0xFF) {
            idx = 0;
        }
        GXLoadTexObj(&Specular[idx], map);
    } else {
        org_LoadTexObj(part->specTexOrg, map);
    }
    coord = getTexCoord();
    mtx = getTexMtx();
    GXLoadTexMtxImm(tmp, mtx, 0);
    GXSetTexCoordGen2(coord, 0, 1, mtx, 0, 0x7D);
    GXSetTevOrder(st, coord, map, 4);
    switch (type) {
    case 0: {
        int reg = getTevRegCur();
        GXSetTevColorIn(st, 0xF, 8, 0xA, 0xF);
        if (flag) {
            GXSetTevColorOp(st, 0, 0, 2, 1, reg);
        } else {
            GXSetTevColorOp(st, 0, 0, 0, 1, reg);
        }
        GXSetTevAlphaIn(st, 7, 7, 7, 0);
        GXSetTevAlphaOp(st, 0, 0, 0, 1, 0);
        tev_stage++;
        tex_map++;
        st = TEV_STAGE_ID();
        GXSetTevKColorSel(st, getKColorSel());
        kc = col;
        GXSetTevKColor(getKColor(), kc);
        tev_kcolor++;
        GXSetTevOrder(st, 0xFF, 0xFF, 4);
        GXSetTevColorIn(st, 0xF, 0xE, getTevRegCurC(), 0);
        GXSetTevColorOp(st, 0, 0, 0, 1, 0);
        GXSetTevAlphaIn(st, 7, 7, 7, 0);
        GXSetTevAlphaOp(st, 0, 0, 0, 1, 0);
        tev_stage++;
        tev_reg++;
        break;
    }
    case 1:
        GXSetTevColorIn(st, 0xF, 9, 0, 0);
        GXSetTevColorOp(st, 0, 0, 0, 1, 0);
        GXSetTevAlphaIn(st, 7, 7, 7, 0);
        GXSetTevAlphaOp(st, 0, 0, 0, 1, 0);
        tev_stage++;
        tex_map++;
        break;
    }
    tex_coord++;
}

// Bump-mapped specular variant (part flags 0x80): indirect stage with the bump texture
// perturbing the specular lookup.
void specularSetup2(cPolyHeader* part, int flag)
{
    static f32 bp_mx = 0.0f;
    static f32 bp_my = 0.0f;
    static f32 mul_x = 1.0f;
    static f32 mul_y = -1.0f;
    static f32 pow = -0.02f;
    int st;

    do {
        if (!(part->flag & 3)) {
            return;
        }
    } while (0);
    st = TEV_STAGE_ID();
    {
        int map = getTexMap();
        org_LoadTexObj(part->bump_tex, map);
        int coord = getTexCoord();
        GXSetTexCoordGen2(coord, 1, 4, 0x3C, 0, 0x7D);
        GXSetTevOrder(st, coord, map, 4);
        GXSetTevColorIn(st, 0xF, 8, 0xC, 0xF);
        GXSetTevColorOp(st, 0, 0, 0, 1, getTevRegCur());
        GXSetTevAlphaIn(st, 7, 7, 7, 0);
        GXSetTevAlphaOp(st, 0, 0, 0, 1, 0);
        tev_stage++;
        tex_map++;
        tex_coord++;
    }
    st = TEV_STAGE_ID();
    {
        int coord = getTexCoord();
        u32 mtx = getTexMtx();
        int map = getTexMap();
        Mtx tmp;
        org_LoadTexObj(part->bump_tex, map);
        PSMTXIdentity(tmp);
        tmp[0][2] = bp_mx;
        tmp[1][2] = bp_my;
        GXLoadTexMtxImm(tmp, mtx, 1);
        GXSetTexCoordGen2(coord, 1, 4, mtx, 0, 0x7D);
        GXSetTevOrder(st, coord, map, 4);
        tex_map++;
        tex_coord++;
        __GXSetIndirectMask(0);
        {
            f32 mx = pow * mul_x;
            f32 my = pow * mul_y;
            f32 ang = 0.0f;
            f32 indMtx[2][3];
            indMtx[0][0] = -my * sinf(ang);
            indMtx[0][1] = mx * cosf(ang);
            indMtx[0][2] = ang;
            indMtx[1][0] = my * cosf(ang);
            indMtx[1][1] = mx * sinf(ang);
            indMtx[1][2] = ang;
            GXSetIndTexMtx(2, indMtx, 1);
            int map = getTexMap();
            int coord = getTexCoord();
            GXLoadTexObj(&IndTex[0], map);
            u32 mtx = getTexMtx();
            Mtx s;
            Mtx t;
            PSMTXScale(s, 0.5f, -0.5f, 0.0f);
            PSMTXTrans(t, 0.5f, 0.5f, 1.0f);
            re4SpecMat();
            PSMTXConcat(s, specular_mat, tmp);
            PSMTXConcat(t, tmp, tmp);
            GXLoadTexMtxImm(tmp, mtx, 0);
            GXSetTexCoordGen2(coord, 0, 1, mtx, 0, 0x7D);
            int ind = IND_STAGE_ID();
            GXSetIndTexOrder(ind, coord, map);
            GXSetIndTexCoordScale(ind, 0, 0);
            GXSetTevIndWarp(st, ind, 1, 0, 2);
            ind_stage++;
            tex_map++;
            tex_coord++;
        }
        GXSetTevColorIn(st, 0xF, getTevRegCurC(), 0xC, 8);
        GXSetTevColorOp(st, 1, 1, 0, 1, getTevRegCur());
        GXSetTevAlphaIn(st, 7, 7, 7, 0);
        GXSetTevAlphaOp(st, 0, 0, 0, 1, 0);
        tev_stage++;
    }
    st = TEV_STAGE_ID();
    GXSetTevOrder(st, 0xFF, 0xFF, 4);
    GXSetTevColorIn(st, 0xF, 0, getTevRegCurC(), 0xF);
    GXSetTevColorOp(st, 0, 0, 1, 1, 0);
    GXSetTevAlphaIn(st, 7, 7, 7, 0);
    GXSetTevAlphaOp(st, 0, 0, 0, 1, 0);
    tev_stage++;
    tev_reg++;
}

// Adds the global illumination texture stage (normal-based lookup; scale 0.25 for 8-bit normals);
// off with Disp_flg 0x00080000.
void GlobalIlluminationSetup(cPolyHeader* part, int nrm8)
{
    Mtx tmp;
    int st;
    int map;
    int coord;
    u32 mtx;

    if (DpfFlagChk(pG, DPF_GLB_ILM)) {
        return;
    }
    {
        Mtx s;
        Mtx t;
        f32 scale = 0.5f;
        if (nrm8 == 1) {
            scale = 0.25f;
        }
        PSMTXScale(s, scale, -scale, 0.0f);
        PSMTXTrans(t, 0.5f, 0.5f, 1.0f);
        re4SpecMat();
        PSMTXConcat(s, specular_mat, tmp);
        PSMTXConcat(t, tmp, tmp);
    }
    st = TEV_STAGE_ID();
    map = getTexMap();
    GXLoadTexObj(&GlobalIlmTex[0], map);
    coord = getTexCoord();
    mtx = getTexMtx();
    GXLoadTexMtxImm(tmp, mtx, 0);
    GXSetTexCoordGen2(coord, 0, 1, mtx, 0, 0x7D);
    GXSetTevOrder(st, coord, map, 4);
    GXSetTevColorIn(st, 0xF, 8, 0, 0xF);
    GXSetTevColorOp(st, 0, 0, 1, 1, 0);
    GXSetTevAlphaIn(st, 7, 7, 7, 0);
    GXSetTevAlphaOp(st, 0, 0, 0, 1, 0);
    tev_stage++;
    tex_map++;
    tex_coord++;
}

// The GX light used by the shadow-cast pass: at the shadow light's position / direction, with the
// cast colours (cast_col1..3) as material / ambient.
void SetCastShadowLight(cModel* m, Vec* pos, Vec* dir, ShadowMng* mng)
{
    static u8 cast_col1 = 0xC0;
    static GXColor cast_col2 = {0xFF, 0xFF, 0xFF, 0xFF};
    static GXColor cast_col3 = {0, 0, 0, 0xFF};
    GXLightObj lobj;
    Vec p;
    Vec d;
    GXColor c;
    GXColor k = {0xFF, 0, 0, 0};
    u32 n;
    u32 mask;

    k.a = k.b = k.g = 0xFF;
    PSMTXMultVec(pG->Camera.v_mat, pos, &p);
    GXInitLightPos(&lobj, p.x, p.y, p.z);
    PSMTXMultVecSR(pG->Camera.v_mat, dir, &d);
    GXInitLightDir(&lobj, d.x, d.y, d.z);
    GXInitLightSpot(&lobj, 89.0f, 4);
    GXInitLightDistAttn(&lobj, 0.0f, 0.0f, 0);
    if (m != 0) {
        cModelState* la = &m->State;
        if (la->IsLightIgnore() == 1 && la->IsLightIgnoreUse() == 1 && la->GetLightNo() == mng->pLight->LitIndex) {
            k.r = k.r * (u8) la->GetLightPow();
            k.g = k.g * (u8) la->GetLightPow();
            k.b = k.b * (u8) la->GetLightPow();
        }
    }
    c = k;
    GXInitLightColor(&lobj, c);
    n = m->LightInfo.getLightNum();
    if (n > 7) {
        pLog->err(4, 0, "CastLight: light num over!!");
        return;
    }
    mask = 1 << n;
    GXLoadLightObjImm(&lobj, mask);
    GXSetNumChans(2);
    GXSetChanCtrl(1, 1, 0, 0, mask, 2, 1);
    GXSetChanCtrl(3, 0, 0, 0, 0, 2, 2);
    c = cast_col2;
    GXSetChanMatColor(5, c);
    c = cast_col3;
    GXSetChanAmbColor(5, c);
}

// Adds the stage that projects the shadow light's texture (g_pShdMng texMat x the parts matrix)
// onto the part, modulating the colour.
void ShadowCastSetup(cPolyHeader* part, cModel* m)
{
    GXTexObj* tex;
    GXTlutObj* tlut;
    GXColor k;
    GXColor kc;
    ShadowMng* mng = g_pShdMng;
    LIT04_MOVE_FREE* w;
    int coord;
    u32 mtx;
    int map;
    int st;

    coord = getTexCoord();
    mtx = getTexMtx();
    map = getTexMap();
    st = TEV_STAGE_ID();
    // Declared after the table-copying getters: the frame slot for tm is the merged, freed
    // getTexCoord/getTexMtx table slots at 0x8 (tm shares the base register with them).
    Mtx tm;
    PSMTXConcat(mng->texMat, m->pList->mat, tm);
    GXLoadTexMtxImm(tm, mtx, 0);
    GXSetTexCoordGen2(coord, 0, 0, mtx, 0, 0x7D);
    w = (LIT04_MOVE_FREE*) mng->pLight->work;
    if (RoomGetTexObj(w->Tex_no, 0, &tex)) {
        GXLoadTexObj(tex, map);
        if (RoomGetTlutObj(w->Tex_no, &tlut)) {
            GXLoadTlut(tlut, 0);
        }
    }
    if (w->Kind == 3 || w->Kind == 4) {
        SetCastShadowLight(m, &mng->lightPos, &mng->dir, mng);
    }
    k.r = mng->pLight->Col.r;
    k.g = mng->pLight->Col.g;
    k.b = mng->pLight->Col.b;
    k.a = mng->pLight->Col.a;
    kc = k;
    GXSetTevKColor(getKColor(), kc);
    switch (w->Kind) {
    case 1:
        GXSetTevKColorSel(st, getKColorSel());
        GXSetTevKAlphaSel(st, getKAlphaSel());
        tev_kcolor++;
        // Each arm carries the stage's tail through `tev_stage++` so the arm does not end in a
        // call (flow's post-call nop would stop jump2 cross-jumping the shared `li r7; bl`).
        if (w->Flag & 4) {
            GXSetTevOrder(st, coord, map, 0xFF);
            GXSetTevColorIn(st, 0xE, 0xF, 8, 0xF);
            GXSetTevColorOp(st, 0, 0, 0, 1, 0);
            GXSetTevAlphaIn(st, 7, 7, 7, 7);
            GXSetTevAlphaOp(st, 0, 0, 0, 1, 0);
            tev_stage++;
        } else {
            GXSetTevOrder(st, coord, map, 0xFF);
            GXSetTevColorIn(st, 0xF, 8, 0xE, 0xF);
            GXSetTevColorOp(st, 0, 0, 0, 1, 0);
            GXSetTevAlphaIn(st, 7, 7, 7, 7);
            GXSetTevAlphaOp(st, 0, 0, 0, 1, 0);
            tev_stage++;
        }
        st = TEV_STAGE_ID();
        GXSetTevOrder(st, 0xFF, 0xFF, 4);
        GXSetTevColorIn(st, 0xA, 0xF, 0, 0xF);
        GXSetTevColorOp(st, 0, 0, 0, 1, 0);
        GXSetTevAlphaIn(st, 7, 7, 7, 5);
        GXSetTevAlphaOp(st, 0, 0, 0, 1, 0);
        break;
    case 2:
        GXSetTevKColorSel(st, getKColorSel());
        GXSetTevKAlphaSel(st, getKAlphaSel());
        tev_kcolor++;
        if (w->Flag & 4) {
            GXSetTevOrder(st, coord, map, 4);
            GXSetTevColorIn(st, 0xE, 0xF, 8, 0xA);
            GXSetTevColorOp(st, 0, 0, 0, 1, 0);
            GXSetTevAlphaIn(st, 7, 7, 7, 5);
            GXSetTevAlphaOp(st, 0, 0, 0, 1, 0);
        } else {
            GXSetTevOrder(st, coord, map, 4);
            GXSetTevColorIn(st, 0xF, 8, 0xE, 0xA);
            GXSetTevColorOp(st, 0, 0, 0, 1, 0);
            GXSetTevAlphaIn(st, 7, 7, 7, 5);
            GXSetTevAlphaOp(st, 0, 0, 0, 1, 0);
        }
        break;
    case 3:
        GXSetTevOrder(st, coord, map, 5);
        GXSetTevColorIn(st, 0xF, 8, 0xA, 0xF);
        GXSetTevColorOp(st, 0, 0, 0, 1, 0);
        GXSetTevAlphaIn(st, 7, 7, 7, 5);
        GXSetTevAlphaOp(st, 0, 0, 0, 1, 0);
        tev_stage++;
        st = TEV_STAGE_ID();
        GXSetTevKColorSel(st, getKColorSel());
        GXSetTevKAlphaSel(st, getKAlphaSel());
        tev_kcolor++;
        if (w->Flag & 4) {
            GXSetTevOrder(st, 0xFF, 0xFF, 4);
            GXSetTevColorIn(st, 0xE, 0xF, 0, 0xF);
            GXSetTevColorOp(st, 0, 0, 0, 1, 0);
            GXSetTevAlphaIn(st, 7, 7, 7, 7);
            GXSetTevAlphaOp(st, 0, 0, 0, 1, 0);
            tev_stage++;
        } else {
            GXSetTevOrder(st, 0xFF, 0xFF, 4);
            GXSetTevColorIn(st, 0xF, 0, 0xE, 0xF);
            GXSetTevColorOp(st, 0, 0, 0, 1, 0);
            GXSetTevAlphaIn(st, 7, 7, 7, 7);
            GXSetTevAlphaOp(st, 0, 0, 0, 1, 0);
            tev_stage++;
        }
        st = TEV_STAGE_ID();
        GXSetTevOrder(st, 0xFF, 0xFF, 4);
        GXSetTevColorIn(st, 0xA, 0xF, 0, 0xF);
        GXSetTevColorOp(st, 0, 0, 0, 1, 0);
        GXSetTevAlphaIn(st, 7, 7, 7, 5);
        GXSetTevAlphaOp(st, 0, 0, 0, 1, 0);
        break;
    case 4:
        if (w->Flag & 4) {
            GXSetTevOrder(st, coord, map, 5);
            GXSetTevColorIn(st, 0xA, 0xF, 8, 0xF);
            GXSetTevColorOp(st, 0, 0, 0, 1, 0);
            GXSetTevAlphaIn(st, 7, 7, 7, 5);
            GXSetTevAlphaOp(st, 0, 0, 0, 1, 0);
            tev_stage++;
            st = TEV_STAGE_ID();
            GXSetTevKColorSel(st, getKColorSel());
            GXSetTevKAlphaSel(st, getKAlphaSel());
            tev_kcolor++;
            GXSetTevOrder(st, 0xFF, 0xFF, 4);
            GXSetTevColorIn(st, 0xF, 0, 0xE, 0xA);
            GXSetTevColorOp(st, 0, 0, 0, 1, 0);
            GXSetTevAlphaIn(st, 7, 7, 7, 5);
            GXSetTevAlphaOp(st, 0, 0, 0, 1, 0);
        } else {
            GXSetTevOrder(st, coord, map, 5);
            GXSetTevColorIn(st, 0xF, 8, 0xA, 0xF);
            GXSetTevColorOp(st, 0, 0, 0, 1, 0);
            GXSetTevAlphaIn(st, 7, 7, 7, 5);
            GXSetTevAlphaOp(st, 0, 0, 0, 1, 0);
            tev_stage++;
            st = TEV_STAGE_ID();
            GXSetTevKColorSel(st, getKColorSel());
            GXSetTevKAlphaSel(st, getKAlphaSel());
            tev_kcolor++;
            GXSetTevOrder(st, 0xFF, 0xFF, 4);
            GXSetTevColorIn(st, 0xF, 0, 0xE, 0xA);
            GXSetTevColorOp(st, 0, 0, 0, 1, 0);
            GXSetTevAlphaIn(st, 7, 7, 7, 5);
            GXSetTevAlphaOp(st, 0, 0, 0, 1, 0);
        }
        break;
    }
    tev_stage++;
    tex_coord++;
    tex_map++;
}

// Self-shadow stage: the model's own depth shadow map compared through an indirect texture (the
// IndTex ramp) so parts in their own shadow darken.
void SelfShadowSetup(cPolyHeader* part, cModel* m, ShadowMng* mng)
{
    static int shd_tex_no = 0;
    static f32 shd_z = -1.001f;
    int coord;
    u32 mtx;
    int map;
    int st;
    LIT04_MOVE_FREE* w;
    u32 i;

    coord = getTexCoord();
    mtx = getTexMtx();
    map = getTexMap();
    st = TEV_STAGE_ID();
    GXLoadTexObj(&IndTex[shd_tex_no], map);
    // Declared after the table-copying getters: tm and up take the merged, freed table slots at
    // 0x8/0x38, sm and trans follow at 0x50/0x80, the second round of tables lands at 0xb0/0xd0.
    Mtx tm;
    Vec up = {0.0f, 1.0f, 0.0f};
    Mtx sm;
    Mtx trans;
    sm[0][0] = 0.0f;
    sm[0][1] = 0.0f;
    sm[0][2] = 0.0f;
    sm[0][3] = 0.0f;
    sm[1][0] = 0.0f;
    sm[1][1] = 0.0f;
    sm[1][3] = 0.0f;
    sm[2][0] = 0.0f;
    sm[2][1] = 0.0f;
    sm[2][2] = 0.0f;
    sm[2][3] = 0.0f;
    sm[1][2] = shd_tex_scale_x;
    PSMTXIdentity(trans);
    trans[2][3] = shd_ofs + PSVECDistance(&mng->lightPos, &mng->target);
    C_MTXLookAt(tm, &mng->lightPos, &up, &mng->target);
    PSMTXConcat(tm, mng->pModel[0]->pList->mat, tm);
    PSMTXConcat(trans, tm, tm);
    PSMTXConcat(sm, tm, tm);
    GXLoadTexMtxImm(tm, mtx, 1);
    GXSetTexCoordGen2(coord, 1, 0, mtx, 0, 0x7D);
    GXSetTevOrder(st, coord, map, 4);
    GXSetTevColorIn(st, 0xF, 0xC, 9, 0xF);
    GXSetTevColorOp(st, 0, 0, 0, 1, 0);
    GXSetTevAlphaIn(st, 7, 7, 7, 5);
    GXSetTevAlphaOp(st, 0, 0, 0, 1, 0);
    tev_stage++;
    tex_coord++;
    tex_map++;
    st = TEV_STAGE_ID();
    coord = getTexCoord();
    mtx = getTexMtx();
    map = getTexMap();
    PSMTXConcat(mng->texMat, m->pList->mat, tm);
    GXLoadTexMtxImm(tm, mtx, 0);
    GXSetTexCoordGen2(coord, 0, 0, mtx, 0, 0x7D);
    GXLoadTexObj(&mng->texObj, map);
    GXSetTevOrder(st, coord, map, 0xFF);
    GXSetTevColorIn(st, 0xC, 0xF, 9, 0);
    GXSetTevColorOp(st, 0, 0, 0, 1, 0);
    GXSetTevAlphaIn(st, 7, 7, 7, 0);
    GXSetTevAlphaOp(st, 0, 0, 0, 1, 0);
    // Reference-setter stores are neither MEM_SCALAR_P nor MEM_IN_STRUCT_P, so the in-struct load
    // of mng->pLight below cannot be scheduled above them (plain `x++` stores are scalar and let it).
    (tev_stage = tev_stage + 1);
    tex_coord = tex_coord + 1;
    tex_map = tex_map + 1;
    w = (LIT04_MOVE_FREE*) mng->pLight->work;
    for (i = 0; i < w->SelfShadowLevel; i++) {
        st = TEV_STAGE_ID();
        GXSetTevOrder(st, 0xFF, 0xFF, 0xFF);
        GXSetTevColorIn(st, 0xF, 0, 0, 0xF);
        GXSetTevColorOp(st, 0, 0, 0, 1, 0);
        GXSetTevAlphaIn(st, 7, 7, 7, 0);
        GXSetTevAlphaOp(st, 0, 0, 0, 1, 0);
        tev_stage++;
    }
    st = TEV_STAGE_ID();
    GXSetTevOrder(st, 0xFF, 0xFF, 4);
    GXSetTevColorIn(st, 0xF, 0xA, 0, 0xF);
    GXSetTevColorOp(st, 0, 0, 0, 1, 0);
    GXSetTevAlphaIn(st, 7, 7, 7, 0);
    GXSetTevAlphaOp(st, 0, 0, 0, 1, 0);
    tev_stage++;
}

// Bump stage (part flags bit0): the part's bump texture (or the blend table's) as an indirect
// texture perturbing the base lookup.
void bumpSetup(cPolyHeader* part, cModelInfo* info)
{
    int off = !(part->flag & 1);
    ModelTexInfo* t;
    int map;
    int coord;
    int ind;
    u8 texId;

    if (off) {
        return;
    }
    t = MODEL_TEX(info);
    __GXSetIndirectMask(0);
    texId = part->bump_tex;
    map = getTexMap();
    if (info->flagsDC & 4) {
        u8* tbl = t->blendTbl;
        int i;
        for (i = 0; i < tbl[0]; i++) {
            u8* e = &tbl[5] + i * 2;
            if (part->bump_tex == e[-1] || e[-1] == 0xF7) {
                texId = e[0];
            }
        }
    }
    org_LoadTexObj(texId, map);
    coord = getTexCoord();
    GXSetTexCoordGen2(coord, 1, 4, 0x3C, 0, 0x7D);
    ind = IND_STAGE_ID();
    GXSetIndTexOrder(ind, coord, map);
    GXSetIndTexCoordScale(ind, 0, 0);
    GXSetTevIndBumpXYZ(g_specular_tev_stage, ind, 1);
    tex_map++;
    tex_coord++;
    ind_stage++;
}

// Alpha texture stage (part flags 4): alpha compare against the part's alphaRef (or the model's
// alpha_omit), the alpha texture multiplied into the output alpha.
void alphaSetup(cModel* m, cPolyHeader* part, cModelInfo* info, int thermo)
{
    int map;
    int st;
    int coord;
    u8 ref;

    GXSetZCompLoc(0);
    ref = m->alpha_omit;
    if (ref == 0xFF) {
        GXSetAlphaCompare(4, part->alpha_omit, 1, 4, 0xFF);
    } else {
        GXSetAlphaCompare(4, ref, 1, 4, 0xFF);
    }
    map = getTexMap();
    org_LoadTexObj(part->alpha_tex, map);
    st = TEV_STAGE_ID();
    if ((info->flagsDC & 8) || thermo) {
        coord = getTexCoord();
        GXSetTexCoordGen2(coord, 1, 4, 0x3C, 0, 0x7D);
        tex_coord++;
    } else {
        coord = g_material_tex_coord;
    }
    GXSetTevOrder(st, coord, map, 4);
    GXSetTevColorIn(st, 0xF, 0xF, 0xF, 0);
    GXSetTevColorOp(st, 0, 0, 0, 1, 0);
    GXSetTevAlphaIn(st, 7, 4, 0, 7);
    GXSetTevAlphaOp(st, 0, 0, 0, 1, 0);
    tev_stage++;
    tex_map++;
}

// Frame start: flips the double-buffered primitive / vertex buffer (vtx_buf_no) and resets the
// allocation pointer.
void SetPrimBuffPtr()
{
    GxWork* gx = GXWORK();

    if (pG->prim_cnt == 0) {
        return;
    }
    pG->DblBufIdx = pG->DblBufIdx ^ 1;
    gx->prim = (u8*) pG->prim_cnt + pG->nPrim * pG->DblBufIdx;
}

// Allocates `size` bytes (32-byte aligned) from this frame's primitive buffer; 0 when exhausted.
void* GetPrimBuff(int size)
{
    GxWork* gx = GXWORK();
    u8* base = (u8*) pG->prim_cnt;
    u8* limit;
    u8* p;
    u8* next;

    if (PTR_INVALID(base)) {
        pLog->err(0, 0, "GetPrimBuff() PTR ERR %08X", base);
        return 0;
    }
    limit = base + pG->nPrim * (pG->DblBufIdx + 1);
    size = (size + 0x1F) / 32 * 32;
    p = gx->prim;
    next = p + size;
    if (limit < next) {
        pLog->err(0, 0, "GetPrimBuff() : OVERFLOW");
        return 0;
    }
    gx->prim = next;
    return p;
}

// Resets the TEV / indirect / texgen state and the allocation counters (tev_stage, tev_reg,
// tex_coord, tex_map, tev_kcolor) between models.
void shaderReset()
{
    if (IND_STAGE_ID() != 0) {
        GXSetNumIndStages(0);
        GXSetTevDirect(0);
        GXSetTevDirect(1);
        GXSetTevDirect(2);
        GXSetTevDirect(3);
        GXSetTevDirect(4);
        GXSetTevDirect(5);
        GXSetTevDirect(6);
        GXSetTevDirect(7);
        GXSetTevDirect(8);
        GXSetTevDirect(9);
        GXSetTevDirect(10);
        GXSetTevDirect(11);
        GXSetTevDirect(12);
        GXSetTevDirect(13);
        GXSetTevDirect(14);
        GXSetTevDirect(15);
    }
    GXSetChanCtrl(0, 0, 0, 0, 0, 0, 2);
    GXSetChanCtrl(1, 0, 0, 0, 0, 0, 2);
    GXSetAlphaCompare(7, 0, 1, 7, 0);
}

// Dead-stripped in the DOL (STRIP_UNUSED): only its constant pool (0.0, 448.0, 1.0 and the signed
// int -> float double) remains in .rodata between GetPrimBuff and updateMatrices.
static void primBuffDebugDisp(int n)
{
    f32 zero = 0.0f;
    f32 h = 448.0f;
    f32 one = 1.0f;
    GXSetViewport(0.0f, 0.0f, h, one, (f32) n, one);
}

// Skin `n` vertices (s16 x/y/z + s16 matrix index, 8 bytes) from src into dst (s16 x/y/z, 6 bytes)
// with the matrix palette in locked cache (0xE0000000, ROMtx 0x30 each). GQR6 holds the fixed point scale.
void CalcSk1_x(void* dst, void* src, u32 n)
{
    asm volatile(
        "lha 9, 6(4)\n"
        "subi 3, 3, 6\n"
        "li 0, 0\n"
        "subi 4, 4, 8\n"
        "mulli 9, 9, 0x30\n"
        "addis 9, 9, 0xE000\n"
        "mtctr 5\n"
        "1:\n"
        "psq_l 0, 0(9), 0, 0\n"
        "psq_l 1, 8(9), 1, 0\n"
        "psq_l 2, 0xc(9), 0, 0\n"
        "psq_l 3, 0x14(9), 1, 0\n"
        "psq_l 4, 0x18(9), 0, 0\n"
        "psq_l 5, 0x20(9), 1, 0\n"
        "psq_l 6, 0x24(9), 0, 0\n"
        "psq_l 7, 0x2c(9), 1, 0\n"
        "psq_lu 8, 8(4), 0, 6\n"
        "psq_l 9, 4(4), 1, 6\n"
        "ps_madds0 12, 0, 8, 6\n"
        "ps_madds0 13, 1, 8, 7\n"
        "ps_madds1 12, 2, 8, 12\n"
        "ps_madds1 13, 3, 8, 13\n"
        "ps_madds0 12, 4, 9, 12\n"
        "ps_madds0 13, 5, 9, 13\n"
        "psq_stu 12, 6(3), 0, 6\n"
        "psq_st 13, 4(3), 1, 6\n"
        "lha 9, 0xe(4)\n"
        "mulli 9, 9, 0x30\n"
        "addis 9, 9, 0xE000\n"
        "bdnz 1b\n");
}

// Same for s8 normals (s8 x/y/z + u8 matrix index, 4 bytes) into s8 x/y/z (3 bytes).
void CalcSk1_x2(void* dst, void* src, u32 n)
{
    asm volatile(
        "lbz 9, 3(4)\n"
        "subi 3, 3, 3\n"
        "li 0, 0\n"
        "subi 4, 4, 4\n"
        "mulli 9, 9, 0x30\n"
        "addis 9, 9, 0xE000\n"
        "mtctr 5\n"
        "1:\n"
        "psq_l 0, 0(9), 0, 0\n"
        "psq_l 1, 8(9), 1, 0\n"
        "psq_l 2, 0xc(9), 0, 0\n"
        "psq_l 3, 0x14(9), 1, 0\n"
        "psq_l 4, 0x18(9), 0, 0\n"
        "psq_l 5, 0x20(9), 1, 0\n"
        "psq_l 6, 0x24(9), 0, 0\n"
        "psq_l 7, 0x2c(9), 1, 0\n"
        "psq_lu 8, 4(4), 0, 6\n"
        "psq_l 9, 2(4), 1, 6\n"
        "ps_madds0 12, 0, 8, 6\n"
        "ps_madds0 13, 1, 8, 7\n"
        "ps_madds1 12, 2, 8, 12\n"
        "ps_madds1 13, 3, 8, 13\n"
        "ps_madds0 12, 4, 9, 12\n"
        "ps_madds0 13, 5, 9, 13\n"
        "psq_stu 12, 3(3), 0, 6\n"
        "psq_st 13, 2(3), 1, 6\n"
        "lbz 9, 7(4)\n"
        "mulli 9, 9, 0x30\n"
        "addis 9, 9, 0xE000\n"
        "bdnz 1b\n");
}

// Sets GQR6 (the paired-single quantisation register the skinning loads use).
void setupGQR6(u32 v)
{
    asm volatile("mtspr 918, %0" : : "r"(v));
}

// Relocate a TPL whose texture headers also carry a CLUT (thermo palette).
void CalcTplAddrC8(TEXPalette* tpl)
{
    u32 i;

    if (tpl == 0) {
        return;
    }
    if ((s32) tpl->descriptorArray < 0) {
        return;
    }
    tpl->descriptorArray = (TEXDescriptor*) ((u32) tpl->descriptorArray + (u32) tpl);
    for (i = 0; i < tpl->numDescriptors; i++) {
        TEXDescriptor* td = &tpl->descriptorArray[i];
        td->textureHeader = (TEXHeader*) ((u32) tpl + (u32) td->textureHeader);
        td->textureHeader->data = (void*) ((u32) tpl + (u32) td->textureHeader->data);
        if (td->CLUTHeader != 0) {
            td->CLUTHeader = (CLUTHeader*) ((u32) tpl + (u32) td->CLUTHeader);
            td->CLUTHeader->data = (void*) ((u32) tpl + (u32) td->CLUTHeader->data);
        }
    }
}

// Boot (CoreDataRead): the specular environment textures, the two indirect ramp textures and the
// thermal palette from the core archive.
void SpecularInit(TEXPalette* spec, TEXPalette* ind, TEXPalette* ind2, TEXPalette* thermo)
{
    u32 i;
    u32 ns;
    u32 n;
    u32 n2;
    TEXDescriptor* td;
    TEXHeader* h;
    CLUTHeader* cl;

    calcTplAddr(spec);
    ns = spec->numDescriptors;
    for (i = 0; i < ns; i++) {
        td = TEXGet(spec, i);
        h = td->textureHeader;
        GXInitTexObj(&Specular[i], h->data, h->width, h->height, h->format, h->wrapS, h->wrapT, 0);
        // PSP: the header's texture key for the glue (conv.py tex_stamp)
        GXInitTexObjLOD(&Specular[i], (GXTexFilter) h->minFilter, (GXTexFilter) h->magFilter, 0.0f, 0.0f, h->LODBias, 0, 0, 0);
    }
    calcTplAddr(ind);
    n = ind->numDescriptors;
    for (i = 0; i < n; i++) {
        td = TEXGet(ind, i);
        h = td->textureHeader;
        GXInitTexObj(&IndTex[i], h->data, h->width, h->height, h->format, 0, 0, 0);
        // PSP: the header's texture key for the glue (conv.py tex_stamp)
        GXInitTexObjLOD(&IndTex[i], (GXTexFilter) h->minFilter, (GXTexFilter) h->magFilter, 0.0f, 0.0f, h->LODBias, 0, 0, 0);
    }
    calcTplAddr(ind2);
    n2 = ind2->numDescriptors;
    for (i = 0; i < n2; i++) {
        td = TEXGet(ind2, i);
        h = td->textureHeader;
        GXInitTexObj(&IndTex[n + i], h->data, h->width, h->height, h->format, 0, 0, 0);
        // PSP: the header's texture key for the glue (conv.py tex_stamp)
        GXInitTexObjLOD(&IndTex[n + i], (GXTexFilter) h->minFilter, (GXTexFilter) h->magFilter, 0.0f, 0.0f, h->LODBias, 0, 0, 0);
    }
    CalcTplAddrC8(thermo);
    td = TEXGet(thermo, 0);
    cl = td->CLUTHeader;
    GXInitTlutObj(&ThermoTlut, cl->data, cl->format, cl->numEntries);
}

// Boot: the global illumination textures from the core archive.
void GlobalIlmTexInit(TEXPalette* tpl)
{
    u32 i;
    u32 n;

    calcTplAddr(tpl);
    n = tpl->numDescriptors;
    for (i = 0; i < n; i++) {
        TEXDescriptor* td = TEXGet(tpl, i);
        TEXHeader* h = td->textureHeader;
        GXInitTexObj(&GlobalIlmTex[i], h->data, h->width, h->height, h->format, h->wrapS, h->wrapT, 0);
        // PSP: the header's texture key for the glue (conv.py tex_stamp)
        GXInitTexObjLOD(&GlobalIlmTex[i], (GXTexFilter) h->minFilter, (GXTexFilter) h->magFilter, 0.0f, 0.0f, h->LODBias, 0, 0, 0);
    }
}

// Refraction: model-view matrix and its inverse transpose loaded as the position / normal
// matrices, `dst` = the texture matrix mapping normals to the screen.
void updateMatrices(Mtx m, Mtx dst, cModel* model)
{
    Mtx mv;
    Mtx t;
    Mtx r;
    Mtx inv;
    f32 ind[2][3];
    Mtx inv2;

    PSMTXConcat(pG->Camera.v_mat, m, mv);
    PSMTXInverse(mv, inv);
    PSMTXTranspose(inv, t);
    PSMTXInverse(mv, inv2);
    PSMTXTranspose(inv2, dst);
    PSMTXScale(inv, 0.4f, 0.4f, 0.4f);
    PSMTXConcat(inv, t, r);
    ind[0][0] = r[0][0];
    ind[0][1] = r[0][1];
    ind[0][2] = r[0][2];
    ind[1][0] = r[1][0];
    ind[1][1] = -r[1][1];
    ind[1][2] = r[1][2];
    GXSetIndTexMtx(1, ind, 0);
}

// Refraction shader (Shader_type 1 / 2, Refract_ratio): the captured screen (render texture)
// looked up through an indirect texture built from the normals, mixed by the refract ratio.
void RefractShaderSetup(cModel* m, cModelInfo* info, cPolyHeader* part, Mtx mv)
{
    static f32 mul_x = 1.0f;
    static f32 mul_y = 1.0f;
    GXColor k;
    int st;
    int map;
    int coord;
    u32 mtx;
    u8 kv;
    s8 kvs;
    int scale;

    ISET0(tev_stage);
    ISET0(tev_reg);
    ISET0(tev_kcolor);
    ISET0(tex_map);
    ISET0(tex_coord);
    ISET0(ind_stage);
    st = TEV_STAGE_ID();
    map = getTexMap();
    coord = getTexCoord();
    GXLoadTexObj(&g_Get_tex_obj, map);
    {
        Mtx m2;
        Mtx proj;
        mtx = getTexMtx();
        C_MTXLightPerspective(proj, pG->Camera.param.Fovy, 1.33333333f, 0.5f, -0.66666667f, 0.5f, 0.5f);
        PSMTXConcat(proj, mv, m2);
        GXLoadTexMtxImm(m2, mtx, 0);
    }
    GXSetTexCoordGen2(coord, 0, 0, mtx, 0, 0x7D);
    GXSetTevOrder(st, coord, map, 4);
    kv = 0xFF;
    switch (gxCsScale[m->TevScaleGroup]) {
    case 0:
        break;
    case 1:
        kv = 0x80;
        break;
    case 2:
        kv = 0x40;
        break;
    }
    kvs = kv;
    k.a = kv;
    k.r = k.g = k.b = kvs;
    GXSetTevKColor(getKColor(), k);
    GXSetTevKColorSel(st, getKColorSel());
    GXSetTevKAlphaSel(st, getKAlphaSel());
    tev_kcolor++;
    if (m->Refract_ratio == 0) {
        GXSetTevColorIn(st, 0xF, 8, 0xE, 0xF);
        GXSetTevColorOp(st, 0, 0, 0, 1, 0);
        GXSetTevAlphaIn(st, 7, 7, 7, 5);
        GXSetTevAlphaOp(st, 0, 0, 0, 1, 0);
    } else {
        int reg = getTevRegCur();
        GXSetTevColorIn(st, 0xF, 8, 0xE, 0xF);
        GXSetTevColorOp(st, 0, 0, 0, 1, reg);
        GXSetTevAlphaIn(st, 7, 7, 7, 5);
        GXSetTevAlphaOp(st, 0, 0, 0, 1, reg);
        tev_reg++;
    }
    tex_map++;
    tex_coord++;
    if (m->Shader_type == 1) {
        f32 indMtx[2][3];
        f32 s;
        int map;
        int coord;
        __GXSetIndirectMask(0);
        s = (f32) m->Refract_pow * 0.001953125f;
        indMtx[0][0] = 0.0f;
        indMtx[0][1] = s * mul_x;
        indMtx[0][2] = 0.0f;
        indMtx[1][0] = s * mul_y;
        indMtx[1][1] = 0.0f;
        indMtx[1][2] = 0.0f;
        GXSetIndTexMtx(2, indMtx, 1);
        map = getTexMap();
        coord = getTexCoord();
        GXLoadTexObj(&IndTex[0], map);
        GXSetTexCoordGen2(coord, 1, 1, 0x3C, 0, 0x7D);
        {
            int ind = IND_STAGE_ID();
            GXSetIndTexOrder(ind, coord, map);
            GXSetIndTexCoordScale(ind, 0, 0);
            GXSetTevIndWarp(st, ind, 1, 0, 2);
        }
        tex_map++;
        tex_coord++;
        tev_stage++;
        ind_stage++;
    } else {
        f32 indMtx[2][3];
        f32 s;
        int map;
        int coord;
        ModelTexInfo* t = MODEL_TEX(info);
        __GXSetIndirectMask(0);
        s = (f32) m->Refract_pow * 0.001953125f;
        indMtx[0][0] = 0.0f;
        indMtx[1][0] = s;
        indMtx[0][2] = -s;
        indMtx[0][1] = s;
        indMtx[1][1] = 0.0f;
        indMtx[1][2] = s * 1.35f;
        GXSetIndTexMtx(2, indMtx, 1);
        map = getTexMap();
        coord = getTexCoord();
        if (info->flagsDC & 4) {
            loadBlendTex(part, t->blendTbl, map);
        } else {
            org_LoadTexObj(part->material_tex, map);
        }
        GXSetTexCoordGen2(coord, 1, 4, 0x3C, 0, 0x7D);
        {
            int ind = IND_STAGE_ID();
            GXSetIndTexOrder(ind, coord, map);
            GXSetIndTexCoordScale(ind, 0, 0);
            GXSetTevIndWarp(st, ind, 1, 0, 2);
        }
        tex_map++;
        tex_coord++;
        tev_stage++;
        ind_stage++;
    }
    if (m->Refract_ratio == 0) {
        specularSetup(part, info, 0);
        bumpSetup(part, info);
    } else {
        if (g_pShdMng != 0) {
            ShadowCastSetup(part, m);
            materialSetup(part, info, 0, 0);
        } else {
            materialSetup(part, info, 0xA, 5);
        }
        if (m->be_flag & 0x01000000) {
            GlobalIlluminationSetup(part, isBit(info->model_addr->flags, 0x20000000));
        }
        GXColor k;
        int st;
        st = TEV_STAGE_ID();
        k.a = k.b = k.g = k.r = m->Refract_ratio;
        GXSetTevKColor(getKColor(), k);
        GXSetTevKColorSel(st, getKColorSel());
        GXSetTevKAlphaSel(st, getKAlphaSel());
        tev_kcolor++;
        GXSetTevOrder(st, 0xFF, 0xFF, 4);
        GXSetTevColorIn(st, 2, 0, 0xE, 0xF);
        GXSetTevColorOp(st, 0, 0, 0, 1, 0);
        GXSetTevAlphaIn(st, 7, 7, 7, 0);
        GXSetTevAlphaOp(st, 0, 0, 0, 1, 0);
        tev_stage++;
        specularSetup(part, info, 0);
        bumpSetup(part, info);
        if (part->flag & 4) {
            alphaSetup(m, part, info, 0);
        }
    }
    {
        int st;
        st = TEV_STAGE_ID();
        GXSetTevOrder(st, 0xFF, 0xFF, 4);
        GXSetTevColorIn(st, 0xF, 0xF, 0xF, 0);
        switch (m->TevScaleGroup) {
        case 0:
        case 1:
            switch (gxCsScale[m->TevScaleGroup]) {
            case 0:
                scale = 0;
                break;
            case 1:
                scale = 1;
                break;
            case 2:
                scale = 2;
                break;
            default:
                scale = 0;
                pLog->err(0, 0, "ShaderSetup() TEV_SCALE ERROR %d", gxCsScale[m->TevScaleGroup]);
                break;
            }
            break;
        case 4:
            scale = 0;
            break;
        case 5:
            scale = 1;
            break;
        case 6:
            scale = 2;
            break;
        default:
            scale = 0;
            pLog->err(0, 0, "ShaderSetup() TEV_SCALE ERROR %d", m->TevScaleGroup);
            break;
        }
        GXSetTevColorOp(st, 0, 0, scale, 1, 0);
        GXSetTevAlphaIn(st, 7, 7, 7, 0);
        GXSetTevAlphaOp(st, 0, 0, 0, 1, 0);
        GXSetNumTevStages(++tev_stage);
        GXSetNumTexGens(tex_coord);
        GXSetNumIndStages(ind_stage);
    }
}

// Copy the frame buffer below the top 56 lines at half size into g_Get_tex_obj (refraction source).
void GetEfbTex(cModel* m)
{
    void* buf = GetDrawTmpBufAddr(5);
    f32 ofs;

    if (buf == 0) {
        pLog->warn(0, 0, "RefractShaderSetup() : not enough memory");
        return;
    }
    ofs = 56.0f;
    GXSetTexCopySrc(0, (u32) ofs, (u32) Screen.width, (u32) (Screen.height - ofs));
    GXSetTexCopyDst((u32) Screen.width >> 1, (u16) ((f32) ((u32) Screen.height >> 1) - ofs), 6, 1);
    GXCopyTex(buf, 0);
    GXPixModeSync();
    GXInvalidateTexAll();
    GXInitTexObj(&g_Get_tex_obj, buf, (u32) Screen.width >> 1, (u16) ((f32) ((u32) Screen.height >> 1) - ofs), 6, 0, 0, 0);
}

// Clear the Z buffer to TEST_Z with a full-screen quad.
void ClearZbuf()
{
    // PSP: a GE-native full-screen depth fill (port/glue/ge_imm.h); the GX state it leaves behind is kept for later draws.
    static f32 TEST_Z = -0.99999f;
    static const GeMode m = { GE_NOBLEND, GE_Z_ALWAYS, GE_NOAT, GE_T_MODA, GE_ZW | GE_NT | GE_NOCOL };
    Mtx44 proj;
    Mtx pos;

    GXSetColorUpdate(0);
    GXSetAlphaUpdate(0);
    GXSetCullMode(0);
    GXSetZMode(1, 7, 1);
    C_MTXOrtho(proj, 0.0f, 448.0f, 0.0f, 512.0f, 0.0f, 1.0f);
    GXSetProjection(proj, 1);
    PSMTXIdentity(pos);
    GXLoadPosMtxImm(pos, 0);
    GXSetCurrentMtx(0);
    GXSetBlendMode(1, 4, 1, 0);
    ge_imm_fill(&m, 0, TEST_Z);
    GXSetColorUpdate(1);
    GXSetAlphaUpdate(0);
}
