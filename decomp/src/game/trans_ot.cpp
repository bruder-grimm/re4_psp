// game/trans_ot: the draw ordering tables (OT), depth-bucketed lists of draw callbacks that the render
// pass runs back to front (ExecOt) so translucent things sort by depth.
#include "types.h"
#include "vec.h"
#include "global.h"
#include "camera.h"
#include "view.h"
#include "geometry.h"
#include "gx.h"
#include "db_log.h"
#include "main_mem.h"
#include "trans_ot.h"
#include "trans.h"


// Table `type`. As an inline accessor the constant index stays `addi 0x88` after the symbol load
// instead of folding into `g_OtWork+0x88`.
static inline OtWork* otWork(int type)
{
    return &g_OtWork[type];
}


static int Ot_max_tbl[OT_MAX] = {
    10, 10, 10, 10, 10, 10, 10, 10, 3, 4, 3, 6, 8, 0x80, 3, 3, 5, 0x400, 10, 10, 3, 3, 1,
};

OtWork g_OtWork[OT_MAX];
OtMirrorWork g_OtMirrirWk[2];
f32 OT_MUL = 0.05f;
asm(".section .sdata; .balign 8");
int g_NowExecOtType;

// PSP port: the big tables (model 0x80, world 0x400 buckets) keep a bitmap of the buckets
// that got entries. ClearOt resets only those heads; ExecOt jumps over runs of empty heads (it walked all 1024 heads of the
// world table, 16 KB, every frame: 63 D-misses a call). r2off.txt bit 0x100: the full walk and clear.
extern "C" u32 re4_r2off;
extern "C" void nr_shadow_flush(void);
static u32 s_otbits[OT_MAX][32];
static u8 s_ot_init;
static inline void otMark(int type, u32 no)
{
    s_otbits[type][no >> 5] |= 1u << (no & 31);
}
// p as the walk would reach it: a bucket head of an empty bucket goes on to the next used bucket's head (0 past bucket 0)
static OtData* otSkip(OtWork* w, int type, OtData* p)
{
    u32 b = (u32) (p - w->list);
    if (!p || w->max < 64 || w->max > 1024 || b >= w->max || (re4_r2off & 0x100)) {
        return p;
    }
    int wi = b >> 5;
    u32 m = s_otbits[type][wi] & (0xFFFFFFFFu >> (31 - (b & 31)));   // bits 0..b of the word
    while (!m) {
        if (--wi < 0) {
            return 0;
        }
        m = s_otbits[type][wi];
    }
    return &w->list[(wi << 5) + 31 - __builtin_clz(m)];
}

// Boot: allocates each table's bucket array (Ot_max_tbl sizes) and clears them.
void InitOt()
{
    OtWork* w = g_OtWork;
    u32 i;

    for (i = 0; i < OT_MAX; i++, w++) {
        w->max = Ot_max_tbl[i];
#line 53 "D:/Bio4/Prog/trans_ot.cpp"
        w->list = (OtData*) MEM_ALLOC(w->max * sizeof(OtData), 1, 13);
        w->prev_kind = 0;
    }
    s_ot_init = 0;   // PSP port: fresh lists get the full clear
    ClearOt();
}

// Frame start: every table's buckets emptied (and the mirror works).
void ClearOt()
{
    OtWork* w = g_OtWork;
    u32 i;

    for (i = 0; i < OT_MAX; i++, w++) {
        // PSP port: only the heads that got entries
        if (w->max >= 64 && w->max <= 1024 && s_ot_init && !(re4_r2off & 0x100)) {
            w->prev_kind = 0;
            g_NowExecOtType = OT_MAX;
            for (u32 k = 0; k < (u32) (w->max + 31) >> 5; k++) {
                u32 m = s_otbits[i][k];
                while (m) {
                    u32 b = (k << 5) + __builtin_ctz(m);
                    m &= m - 1;
                    w->list[b].data = 0;
                    w->list[b].next = b ? &w->list[b - 1] : 0;
                }
            }
        } else {
            clearOtWork(w);
        }
        memclr_asm(s_otbits[i], sizeof s_otbits[i]);
    }
    s_ot_init = 1;
    CrearOtMirrorWork();
}

// Chains the buckets of one table back-to-front with no entries.
void clearOtWork(OtWork* w)
{
    OtData* p;
    OtData* q;

    w->prev_kind = 0;
    g_NowExecOtType = OT_MAX;
    p = &w->list[w->max - 1];
    do {
        q = p;
        p--;
        q->data = 0;
        q->next = p;
    } while (q > w->list);
    q->next = 0;
}

// A new entry from the frame's prim buffer; 0 when it is full.
OtData* MakeOtData(void* data)
{
    OtPrim* p = (OtPrim*) GetPrimBuff(sizeof(OtPrim));

    if ((u32) p < 0x80000000 || (u32) p > 0x82FFFFFF) {
        return 0;
    }
    p->data = data;
    return &p->ot;
}

// Adds a callback into the world table (17) at the bucket of `pos`'s camera depth x 0.05
// (bucket 0 when zlimit is 0); dropped when the depth is below `zlimit`. Returns the bucket,
// 0xFFFF when not added.
int AddOtWorldPos(void* data, void (*func)(void*), Vec* pos, u16 kind, f32 zlimit)
{
    CAMERA* cam = &pG->Camera;
    OtWork* w = otWork(17);
    OtData* p;
    OtData* q;
    Vec look;
    Vec d;
    int idx;
    u32 no;
    f32 z;

    p = MakeOtData(data);
    if (p == 0) {
        pLog->warn(2, 0, "AddOtWorldPos():PrimBuffer OVERFLOW!!");
        return 0xFFFF;
    }
    idx = 0xFFFF;
    if (zlimit == 0.0f) {
        z = 0.0f;
    } else {
        CameraGetLookVecInverse(cam, &look);
        d.x = pos->x - cam->param.Campos.x;
        d.y = pos->y - cam->param.Campos.y;
        d.z = pos->z - cam->param.Campos.z;
        z = PSVECDotProduct(&look, &d);
    }
    if (z >= zlimit) {
        no = (u16) (z * OT_MUL);
        if (no >= w->max) {
            no = w->max - 1;
        }
        q = &w->list[no];
        idx = no;
        p->data = data;
        p->func = func;
        p->next = q->next;
        p->kind = kind;
        q->next = p;
        otMark(17, no);
    }
    return idx;
}

static int insertWorldBucket(OtWork* w, OtData* p, void* data, void (*func)(void*), u16 kind, u16 no)
{
    if (!p && !(p = MakeOtData(data))) {
        pLog->warn(2, 0, "AddOtWorldPos():PrimBuffer OVERFLOW!!");
        return 0xFFFF;
    }
    OtData* q = &w->list[no];
    p->data = data;
    p->func = func;
    p->next = q->next;
    p->kind = kind;
    q->next = p;
    otMark(17, no);
    return no;
}

int AddOtWorldPrepared(void* data, void (*func)(void*), u16 kind, u16 bucket)
{
    OtWork* w = otWork(17);
    if (bucket >= w->max) {
        return 0xFFFF;
    }
    return insertWorldBucket(w, 0, data, func, kind, bucket);
}

// AddOtWorldPos for a sphere: frustum-culled by (pos, radius); the depth of the sphere's near side
// must reach `zlimit`.
int AddOtWorldPosRadius(void* data, void (*func)(void*), Vec* pos, f32 radius, u16 kind, f32 zlimit)
{
    OtWork* w = otWork(17);
    CAMERA* cam;
    OtData* p;
    Vec look;
    Vec d;
    GEOM_SPHERE sph;
    GEOM_HEXAHEDRON* h;
    u32 no;
    f32 z;

    p = 0;
    if (re4_r2off & 4) {   // PSP port r2off bit 4: the GC order (entry taken before the cull; PS2 OtSort culls first)
        p = MakeOtData(data);
        if (p == 0) {
            pLog->warn(2, 0, "AddOtWorldPos():PrimBuffer OVERFLOW!!");
            return 0xFFFF;
        }
    }
    cam = &pG->Camera;
    h = CameraViewFrustumPtr(cam);
    sph.pos = *pos;
    sph.radius = radius;
    if (!collision_sphere_hexahedron(&sph, h)) {
        return 0xFFFF;
    }
    CameraGetLookVecInverse(cam, &look);
    d.x = pos->x - cam->param.Campos.x;
    d.y = pos->y - cam->param.Campos.y;
    d.z = pos->z - cam->param.Campos.z;
    z = PSVECDotProduct(&look, &d);
    if (z + radius < zlimit) {
        if (zlimit != 0.0f) {
            return 0xFFFF;
        }
        z = zlimit;
    }
    no = (u16) (z * OT_MUL);
    if (no >= w->max) {
        no = w->max - 1;
    }
    return insertWorldBucket(w, p, data, func, kind, no);
}

// The same for the model table (13), with buckets of 100 depth units (0x80 buckets).
int AddOtModelPosRadius(void* data, void (*func)(void*), Vec* pos, f32 radius, u16 kind, f32 zlimit)
{
    OtWork* w = otWork(13);
    CAMERA* cam;
    OtData* p;
    OtData* q;
    Vec look;
    Vec d;
    GEOM_SPHERE sph;
    GEOM_HEXAHEDRON* h;
    u32 no;
    f32 z;

    p = 0;
    if (re4_r2off & 4) {   // PSP port r2off bit 4: the GC order (entry taken before the cull; PS2 OtSort culls first)
        p = MakeOtData(data);
        if (p == 0) {
            pLog->warn(2, 0, "AddOtWorldPos():PrimBuffer OVERFLOW!!");
            return 0xFFFF;
        }
    }
    cam = &pG->Camera;
    h = CameraViewFrustumPtr(cam);
    sph.pos = *pos;
    sph.radius = radius;
    if (!collision_sphere_hexahedron(&sph, h)) {
        return 0xFFFF;
    }
    CameraGetLookVecInverse(cam, &look);
    d.x = pos->x - cam->param.Campos.x;
    d.y = pos->y - cam->param.Campos.y;
    d.z = pos->z - cam->param.Campos.z;
    z = PSVECDotProduct(&look, &d);
    if (z + radius < zlimit) {
        if (zlimit != 0.0f) {
            return 0xFFFF;
        }
        z = zlimit;
    }
    no = (u16) (z * 0.01f);
    if (no >= w->max) {
        no = w->max - 1;
    }
    if (!p && !(p = MakeOtData(data))) {
        pLog->warn(2, 0, "AddOtWorldPos():PrimBuffer OVERFLOW!!");
        return 0xFFFF;
    }
    q = &w->list[no];
    p->data = data;
    p->func = func;
    p->next = q->next;
    p->kind = kind;
    q->next = p;
    otMark(13, no);
    return no;
}

// Adds a callback into table `ot` at bucket `no` (clamped), optionally frustum-culled by
// (pos, radius). Returns the bucket, 0xFFFF when culled or out of buffer.
int AddOtDirect(int ot, void* data, void (*func)(), u32 no, u16 flag, Vec* pos, f32 radius)
{
    OtWork* w;
    OtData* p;
    OtData* q;
    GEOM_SPHERE sph;
    GEOM_HEXAHEDRON* h;

    if (radius != 0.0f && pos != 0) {
        h = CameraViewFrustumPtr(&pG->Camera);
        sph.pos = *pos;
        sph.radius = radius;
        if (!collision_sphere_hexahedron(&sph, h)) {
            return 0xFFFF;
        }
    }
    w = otWork(ot);
    p = MakeOtData(data);
    if (p == 0) {
        pLog->warn(2, 0, "AddOtDirect():PrimBuffer OVERFLOW!!");
        return 0xFFFF;
    }
    if (no >= w->max) {
        no = (u16) (w->max - 1);
    }
    q = &w->list[no];
    p->data = data;
    p->func = (void (*)(void*)) func;
    p->next = q->next;
    p->kind = flag;
    q->next = p;
    otMark(ot, no);
    return no;
}

// Runs table `type` from the farthest bucket to the nearest, calling each entry's func(data)
// (g_NowExecOtType / prev_kind tell the callbacks their context); alpha compare reset afterwards.
// Returns the number of entries drawn.
extern "C" void glue_ge_mark(u32 lab);   // PSP port: port/glue/gx.c
class cModel;
void ModelRender(cModel* m);
int ModelBatchAdd(void* m);   // PSP port: trans.cpp two-pass render
class cEsp;
void EspCommonTrans(cEsp* esp);   // PSP port: esp_sub.cpp two-pass sprite runs
void EspBatchReset();
int EspBatchAdd(void* p);
int EspBatchAdd(void* p, void (*func)(void*));
void EspBatchDraw();
class cEsp0b;
void Esp0b_Trans(cEsp0b* esp);
extern "C" u32 re4_fxoff;
static inline bool espRunFunc(void (*f)(void*))   // fx2: entries an ExecOt sprite run takes (the jitter sprite too, unless fxoff 0x10)
{
    return f == (void (*)(void*)) EspCommonTrans || (f == (void (*)(void*)) Esp0b_Trans && !(re4_fxoff & 0x10));
}
extern "C" u32 re4_r2off;
void ModelBatchDraw();
void ModelBatchReset();
extern int glue_twopass;
int ExecOt(int type)
{
    OtWork* w = &g_OtWork[type];
    OtData* p;
    int count = 0;

    g_NowExecOtType = type;
    volatile u32* tag = (volatile u32*) 0x00013FFC; // PSP: cpusamp phase tag (100 + OT type), see gx.c glue_prof_mark
    u32 tag_old = *tag;
    *tag = 100 + type;
#define OTNX(x) otSkip(w, type, (x)->next)
    p = otSkip(w, type, &w->list[w->max - 1]);
    w->prev_kind = 0;
    if (p) {
        for (; p; p = OTNX(p)) {
            // PSP: two-pass render of a run of models (trans.cpp)
            if (p->data && p->func == (void (*)(void*)) ModelRender && glue_twopass) {
                OtData* q = p;
                ModelBatchReset();
                for (; q && (!q->data || q->func == (void (*)(void*)) ModelRender); q = OTNX(q)) {
                    if (q->data && !ModelBatchAdd(q->data)) {
                        break;
                    }
                }
                for (;; p = OTNX(p)) {
                    if (p->data) {
                        count++;
                        glue_ge_mark(((u32) type << 24) | ((u32) p->func & 0xFFFFFF));
                        ModelBatchDraw();
                        w->prev_kind = p->kind;
                    }
                    if (OTNX(p) == q) {
                        break;
                    }
                }
                if (!q) {
                    break;
                }
                continue;   // the step OTNX(p) is q
            }
            // PSP port: a run of sprites in two passes (esp_sub.cpp)
            if (p->data && espRunFunc(p->func) && !(re4_r2off & 0x100000)) {
                OtData* q = p;
                EspBatchReset();
                for (; q && (!q->data || espRunFunc(q->func)); q = OTNX(q)) {
                    if (q->data && !EspBatchAdd(q->data, q->func)) {
                        break;
                    }
                }
                nr_shadow_flush();   // the queued foot shadows of the models before draw before these entries
                for (;; p = OTNX(p)) {
                    if (p->data) {
                        count++;
                        glue_ge_mark(((u32) type << 24) | ((u32) p->func & 0xFFFFFF));
                        EspBatchDraw();
                        w->prev_kind = p->kind;
                    }
                    if (OTNX(p) == q) {
                        break;
                    }
                }
                if (!q) {
                    break;
                }
                continue;   // the step OTNX(p) is q
            }
            if (p->data) {
                count++;
                glue_ge_mark(((u32) type << 24) | ((u32) p->func & 0xFFFFFF));   // PSP port: gesig.txt GE timing
                if (p->func != (void (*)(void*)) ModelRender) {
                    // PSP port: the queued foot shadows of the models before (gx/foot_shadows.inl) draw before this entry
                    nr_shadow_flush();
                }
                p->func(p->data);
                w->prev_kind = p->kind;
            }
        }
    }
    nr_shadow_flush();
    GXSetAlphaCompare(7, 0, 1, 7, 0);
    g_NowExecOtType = OT_MAX;
    *tag = tag_old;
    glue_ge_mark(0xFE000000u | type);   // PSP port: draws after this list until the next one
    return count;
}

// The `kind` of the entry drawn just before the current one in the running table (0 outside ExecOt).
u16 OtGetPrevKind()
{
    if (g_NowExecOtType == OT_MAX) {
        return 0;
    }
    return g_OtWork[g_NowExecOtType].prev_kind;
}

// Clears the two mirror-pass works.
void CrearOtMirrorWork()
{
    int i;

    for (i = 0; i < 2; i++) {
        memclr_asm(&g_OtMirrirWk[i], sizeof(OtMirrorWork));
    }
}

// Dead-stripped by the original linker (STRIP_UNUSED); its message string remains.
static void SetOtMirrorWork(u32 no)
{
    if (no >= 2) {
        pLog->err(0, 0, "SetOtMirrorWork() : invalid no[%d] MAX=%d", no, 2);
    }
}

// Empties bucket `no` of table `type` (entries dropped, not drawn).
void DeleteOtData(u32 type, u32 no)
{
    OtWork* w;
    OtData* q;

    if (type >= OT_MAX) {
        pLog->err(0, 0, "DeleteOtData() : invalid ot_type[%d] MAX=%d", type, OT_MAX);
        return;
    }
    w = &g_OtWork[type];
    if (no >= w->max) {
        pLog->err(0, 0, "DeleteOtData() : invalid no[%d] MAX=%d", no, w->max);
        return;
    }
    q = &w->list[no];
    q->next = q->next->next;
}
