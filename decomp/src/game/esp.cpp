// game/esp.cpp: the effect sprite (cEsp) pool. The game loop runs every live effect through EspMove,
// and trans.cpp sorts them into the ordering tables through EspTrans.

#include "atari.h"
#include "light.h"
#include "global.h"
#include "main_mem.h"
#include "eprintf.h"
#include "math_sub.h"
#include "esp.h"
#include "espgen.h"
#include "rnd.h"
#ifdef RE4_PSP
#include "geometry.h"
#include "psp_ot_batch.h"
#include "trans_ot.h"
#endif

// number of live effects per owner id (debug display)
u16 esp_num_list[EFF_MAX];
EspTransFunc EspTransTbl[0xFF];
EspCreateFunc EspCreateTbl[0xFF];

void EspDummyTrans(cEsp* esp);
void EspFuncTblInit();
int ESP_IsActive(cEsp* esp);
int EspMove();
f32 EspGetCameraPan();
f32 EspGetCameraPan2();
int EspTrans();
int EspDispInfo();
int EspArrayAlloc(u32 n);
int EspArrayFree();
int EspArrayPush(u32 n);
int EspArrayPop();

// Default EspTransTbl entry: an effect whose id has no registered trans function is reported and
// released.
void EspDummyTrans(cEsp* pEsp)
{
    pLog->err(0, 0, "ESP_TRANS : ESP_ID[%x] invalid.", pEsp->m_Id);
    PushEsp(pEsp);
}

// Resets both per-id tables (0xFF ids) to "unregistered"; called once from the effect system init
// (eff_sys.cpp) before the esp units register themselves.
#ifdef RE4_PSP
static void fxInit();
#endif
void EspFuncTblInit()
{
    int i;

#ifdef RE4_PSP
    fxInit();   // F1: fxoff before the first effect is created (EspgenMove runs before EspMove)
#endif

    for (i = 0; i < 0xFF; i++) {
        EspTransTbl[i] = EspDummyTrans;
        EspCreateTbl[i] = NULL;
    }
}

// Registers the factory and draw function for effect id `id` (each esp??.cpp calls this at init).
void EspFuncTblSet(int id, EspCreateFunc create, EspTransFunc trans)
{
    EspCreateTbl[id] = create;
    EspTransTbl[id] = trans;
}

// 1 when `esp` is in use and should move/draw this frame. Under Status_flg[1] 0x10000000
// (event pause) only effects with Core_flg bit0 count, and an effect attached to a model only
// when that model carries be_flag 0x800 (moves during events, see emMove).
int ESP_IsActive(cEsp* pEsp)
{
    if (!(pEsp->m_Be_flg & 1)) {
        return 0;
    }
    if (StaFlagChk(pG, STA_SUSPEND)) {
        if (!(pEsp->info.Core_flg & 1)) {
            return 0;
        }
        if (pEsp->parent != pEffParentWorld) {
            cModel* m = pEsp->m_pMod;
            if (m != NULL) {
                int off = !(m->be_flag & 0x800);
                if (off) {
                    return 0;
                }
            }
        }
    }
    return 1;
}

// Dead-stripped by the original link (nothing calls it).
int cEsp::IsActive()
{
    return m_Be_flg & 1;
}

// Allocates an effect of id `id`: runs its registered create (operator new picks a free slot),
// marks it live (m_Be_flg bit0), stores the id and bumps ActiveEspNum. Returns 1 on success;
// on a bad id or a full pool *out is the dummy esp (pDmyEsp) and 0 is returned.
// PSP port: sorted index list of the live slots, so EspDelete (est.cpp, called per enemy per frame) does
// not touch every 0x150-byte slot of the pool. Kept by PullEsp / PushEsp; rebuilt when the pool pointer or size
// changes. Entries are re-checked for the live bit, so a stale entry is harmless.
#define ESP_LIVE_MAX 2048
static u16 s_esp_live[ESP_LIVE_MAX];
static int s_esp_nlive = -1;
static u8* s_esp_live_arr;
static u32 s_esp_live_n;
// Owner buckets only narrow the scan. EspDelete still checks the exact
// owner and other predicates, and takes matching slots in ascending order.
extern "C" u32 re4_r2off;
static inline bool espOwnerEnabled() { return !(re4_r2off & 0x08000000); }

enum { ESP_OWNER_BUCKETS = 32, ESP_OWNER_WORDS = ESP_LIVE_MAX / 32 };
static u32 s_esp_owner[ESP_OWNER_BUCKETS][ESP_OWNER_WORDS];
static u32 s_esp_owner_used[ESP_OWNER_BUCKETS][ESP_OWNER_WORDS / 32];

static unsigned espOwnerBucket(const void* owner)
{
    const u32 key = (u32)owner;
    return ((key >> 4) ^ (key >> 12)) & (ESP_OWNER_BUCKETS - 1);
}

static void espOwnerSet(unsigned slot, const void* owner, bool live)
{
    if (!owner) return;
    const unsigned bucket = espOwnerBucket(owner);
    const unsigned word = slot >> 5;
    const u32 bit = 1u << (slot & 31);
    const u32 wordBit = 1u << (word & 31);
    u32& slots = s_esp_owner[bucket][word];
    u32& used = s_esp_owner_used[bucket][word >> 5];
    if (live) {
        slots |= bit;
        used |= wordBit;
    } else {
        slots &= ~bit;
        if (!slots) used &= ~wordBit;
    }
}

static int esp_live_ok(cEspSystem* sys)
{
    if (sys->nEsp > ESP_LIVE_MAX || sys->EspArray == NULL) {
        return 0;
    }
    if (s_esp_nlive < 0 || s_esp_live_arr != sys->EspArray || s_esp_live_n != sys->nEsp) {
        s_esp_nlive = 0;
        s_esp_live_arr = sys->EspArray;
        s_esp_live_n = sys->nEsp;
        const bool ownerIndex = espOwnerEnabled();
        if (ownerIndex) {
            memclr_asm(s_esp_owner, sizeof s_esp_owner);
            memclr_asm(s_esp_owner_used, sizeof s_esp_owner_used);
        }
        for (u32 i = 0; i < sys->nEsp; i++) {
            cEsp* esp = (cEsp*) (sys->EspArray + i * 0x150);
            if (esp->m_Be_flg & 1) {
                s_esp_live[s_esp_nlive++] = (u16) i;
                if (ownerIndex) espOwnerSet(i, esp->info.Core_pEm, true);
            }
        }
    }
    return 1;
}
static int esp_live_find(u32 idx)   // first position whose index >= idx
{
    int lo = 0, hi = s_esp_nlive;
    while (lo < hi) {
        int mid = (lo + hi) >> 1;
        if (s_esp_live[mid] < idx) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return lo;
}
static void esp_live_set(cEsp* esp, int live)
{
    cEspSystem* sys = g_pEspSys;
    if (s_esp_nlive < 0 || s_esp_live_arr != sys->EspArray || (u8*) esp < sys->EspArray) {
        return;
    }
    u32 idx = (u32) ((u8*) esp - sys->EspArray) / 0x150;
    if (idx >= s_esp_live_n) {
        return;
    }
    if (espOwnerEnabled()) espOwnerSet(idx, esp->info.Core_pEm, live != 0);
    int k = esp_live_find(idx);
    int there = k < s_esp_nlive && s_esp_live[k] == idx;
    if (live && !there) {
        for (int j = s_esp_nlive++; j > k; j--) {
            s_esp_live[j] = s_esp_live[j - 1];
        }
        s_esp_live[k] = (u16) idx;
    } else if (!live && there) {
        s_esp_nlive--;
        for (int j = k; j < s_esp_nlive; j++) {
            s_esp_live[j] = s_esp_live[j + 1];
        }
    }
}
// Calls fn on every live slot in ascending slot order, like a full scan. fn may push the slot and create new ones
// (Destruct): the walk continues after the current slot. Returns 0 when the list is not usable (caller scans).
int EspLiveEach(int (*fn)(cEsp*, void*), void* arg)
{
    cEspSystem* sys = g_pEspSys;
    if (!esp_live_ok(sys)) {
        return 0;
    }
    int k = 0;
    while (k < s_esp_nlive) {
        u32 idx = s_esp_live[k];
        fn((cEsp*) (sys->EspArray + idx * 0x150), arg);
        while (k < s_esp_nlive && s_esp_live[k] <= idx) {
            k++;
        }
    }
    return 1;
}

void EspSetCoreInfo(cEsp* esp, const cEffectCore& info)
{
    cEspSystem* sys = g_pEspSys;
    const u32 offset = (u32)esp - (u32)sys->EspArray;
    if (espOwnerEnabled() && s_esp_nlive >= 0 && s_esp_live_arr == sys->EspArray &&
        offset < s_esp_live_n * 0x150 &&
        (esp->m_Be_flg & 1) && info.Core_pEm != esp->info.Core_pEm) {
        const unsigned slot = offset / 0x150;
        espOwnerSet(slot, esp->info.Core_pEm, false);
        espOwnerSet(slot, info.Core_pEm, true);
    }
    esp->info = info;
}

int EspLiveEachOwner(const void* owner, int (*fn)(cEsp*, void*), void* arg)
{
    if (!owner || !espOwnerEnabled()) return EspLiveEach(fn, arg);
    cEspSystem* sys = g_pEspSys;
    if (!esp_live_ok(sys)) return 0;
    const unsigned bucket = espOwnerBucket(owner);
    unsigned start = 0;
    while (start < sys->nEsp) {
        const unsigned firstWord = start >> 5;
        unsigned slot = sys->nEsp;
        for (unsigned group = firstWord >> 5; group < ESP_OWNER_WORDS / 32; ++group) {
            u32 used = s_esp_owner_used[bucket][group];
            if (group == (firstWord >> 5)) used &= ~0u << (firstWord & 31);
            while (used) {
                const unsigned word = (group << 5) + __builtin_ctz(used);
                u32 slots = s_esp_owner[bucket][word];
                if (word == firstWord) slots &= ~0u << (start & 31);
                if (slots) {
                    slot = (word << 5) + __builtin_ctz(slots);
                    break;
                }
                used &= used - 1;
            }
            if (slot < sys->nEsp) break;
        }
        if (slot >= sys->nEsp) break;
        fn((cEsp*) (sys->EspArray + slot * 0x150), arg);
        // A destructor can create sprites. Read the updated buckets on
        // the next iteration, just as the ordered live-slot walk does.
        start = slot + 1;
    }
    return 1;
}

// The next live slot index >= *i (1), or 0 at the end; without the list (live 0) every slot up to nEsp.
// EspMove / EspTrans walk the pool with it: same ascending order as the full scan, and slots created during the
// walk at a higher index are still visited (the scan touched every 0x150-byte slot twice a frame: ~0.7 ms).
extern "C" u32 re4_r2off;
static inline int esp_next_slot(cEspSystem* sys, int live, u32* i)
{
    if (!live) {
        return *i < sys->nEsp;
    }
    // PSP port (docs/profile.md P4): the walk is ascending, so the last position is the usual answer;
    // the binary search only when the list changed under it
    static int s_k;
    int k = s_k;
    if (!(k < s_esp_nlive && s_esp_live[k] >= *i && (k == 0 || s_esp_live[k - 1] < *i))) {
        k = esp_live_find(*i);
    }
    s_k = k;
    if (k >= s_esp_nlive) {
        return 0;
    }
    *i = s_esp_live[k];
    if (!(re4_r2off & 0x400)) {
        s_k = k + 1;   // the caller asks for *i + 1 next, which is at k + 1 (was k: a search per slot)
    }
    return 1;
}

int PullEsp(cEsp** ppEsp, int id)
{
    cEspSystem* sys = g_pEspSys;
    EspCreateFunc create = EspCreateTbl[id];
    cEsp* esp;
    int ret = 0;

    if (create == NULL) {
        pLog->err(0, 0, "ESP : EspID[%x] is invalid.", id);
        *ppEsp = sys->pDmyEsp;
        return 0;
    }
    esp = create();
    *ppEsp = esp;
    if (esp != sys->pDmyEsp) {
        esp->m_Be_flg |= 1;
        esp_live_set(esp, 1);
        ret = 1;
        sys->ActiveEspNum++;
        (*ppEsp)->m_Id = id;
    } else {
        pLog->warn(6, 0, "ESP : ESP work full!!");
    }
    return ret;
}

// Pool slot search from the last hit, stealing a live Tool_flg 0x40000 (low-priority) slot when none
// is free. Loop 3 is a real `for` loop for cse_around_loop, with a `do { ... } while (0)` wrapper that
// stops loop.c from moving the found block. Loops 1, 2 and 4 stay goto loops to avoid strength reduction.
void* cEsp::operator new(unsigned int size)
{
    static u32 old_hit = 0;
    cEspSystem* sys = g_pEspSys;
    u32 i;
    cEsp* esp;
    cEsp* ret;
    u32 start;
    u32 ofs;

    if (old_hit >= sys->nEsp) {
        old_hit = 0;
    }
    i = old_hit;
    start = i;
    ret = sys->pDmyEsp;
    if (i < sys->nEsp) {
        ofs = i * 0x150;
loop1:
        esp = (cEsp*) (sys->EspArray + ofs);
        if (!(esp->m_Be_flg & 1)) {
            goto found;
        }
        i++;
        ofs += 0x150;
        if (i < sys->nEsp) {
            goto loop1;
        }
    }
    i = 0;
    if (i < start) {
        ofs = 0;
loop2:
        esp = (cEsp*) (sys->EspArray + ofs);
        if (!(esp->m_Be_flg & 1)) {
            goto found;
        }
        i++;
        ofs += 0x150;
        if (i < start) {
            goto loop2;
        }
    }
    if (ret == sys->pDmyEsp) {
        for (i = start; i < sys->nEsp; i++) {
            esp = (cEsp*) (sys->EspArray + i * 0x150);
            if ((esp->m_Be_flg & 1) && (esp->m_Tool_flg & 0x40000)) {
                do { // keeps loop.c from moving this block out of the loop (see above)
                    PushEsp(esp);
                    goto found;
                } while (0);
            }
        }
        i = 0;
        if (i < start) {
            ofs = 0;
loop4:
            esp = (cEsp*) (sys->EspArray + ofs);
            if ((esp->m_Be_flg & 1) && (esp->m_Tool_flg & 0x40000)) {
found:
                memclr_asm(esp, 0x150);
                old_hit = i + 1;
                return esp;
            }
            i++;
            ofs += 0x150;
            if (i < start) {
                goto loop4;
            }
        }
    }
    return ret;
}

u32 tubo_amb = 0;

// Releases a live effect: clears m_Be_flg bits 0-1, decrements ActiveEspNum and runs Destruct().
// Pushing a slot that is not live only warns.
void PushEsp(cEsp* pEsp)
{
    if (pEsp->m_Be_flg & 1) {
        pEsp->m_Be_flg &= ~3;
        esp_live_set(pEsp, 0);
        g_pEspSys->ActiveEspNum--;
        pEsp->Destruct();
    } else {
        pLog->warn(0, 0, "PushEsp() : No alive work is pushed.");
    }
}

#ifdef RE4_PSP
static const MeOtBatch* espQueue;
static const void* espQueuePool;
static u32 espQueueFrame;
static u32 espQueueSlots[OT_BATCH_MAX];
static u32 espQueueBatches, espQueueUsed, espQueueLate;
extern "C" u32 re4_r2off;
extern "C" void glue_log(const char*, ...);
extern "C" int glue_stats;   // port/glue/glue.h

static MeOtVec otVec(const Vec& v)
{
    MeOtVec result = {v.x, v.y, v.z};
    return result;
}

static bool otSame(const MeOtVec& a, const Vec& b)
{
    return a.x == b.x && a.y == b.y && a.z == b.z;
}

static f32 espWorldZLimit(const cEsp* esp)
{
    return !(esp->m_Flg & 2) && !(esp->m_Tool_flg & 1) ? 200.0f : 0.0f;
}

static MeOtBatch* espQueueBegin()
{
    espQueue = 0;
    if (re4_r2off & 4) {
        return 0;
    }
    MeOtBatch* batch = me_ot_begin();
    if (batch) {
        batch->count = 0;
    }
    return batch;
}

static void espQueueCollect(MeOtBatch* batch, cEsp* esp, u32 index)
{
    if (batch->count >= OT_BATCH_MAX || esp->parent != pEffParentWorld || esp->m_Radius == 0.0f ||
        (esp->m_Tool_flg & (0x400000 | 0x10000 | 0x1C00)) || (esp->m_Flg & 8) ||
        (u8) (esp->m_Parts_no + 8) <= 5) {
        return;
    }
    const u32 slot = batch->count++;
    espQueueSlots[slot] = index;
    batch->sphere[slot].pos = otVec(esp->m_Pos);
    batch->sphere[slot].radius = esp->m_Radius;
    batch->sphere[slot].zlimit = espWorldZLimit(esp);
}

// Effects generators, light and damage updates can overlap before EspTrans consumes the batch.
static void espQueueSubmit(MeOtBatch* batch, cEspSystem* sys)
{
    if (!batch || !batch->count) {
        return;
    }
    CAMERA* camera = &pG->Camera;
    const GEOM_HEXAHEDRON* frustum = CameraViewFrustumPtr(camera);
    batch->origin[0] = otVec(frustum->vertex[0]);
    batch->origin[1] = otVec(frustum->vertex[6]);
    for (int i = 0; i < 6; ++i) {
        batch->normal[i] = otVec(frustum->normal[i]);
    }
    Vec look;
    CameraGetLookVecInverse(camera, &look);
    batch->look = otVec(look);
    batch->camera = otVec(camera->param.Campos);
    batch->depthScale = OT_MUL;
    batch->bucketCount = g_OtWork[17].max;
    if (me_ot_submit(batch)) {
        espQueue = batch;
        espQueuePool = sys->EspArray;
        espQueueFrame = pG->Frame_cnt;
        if (++espQueueBatches == 120) {
            glue_log("meesp: %u batches, %u buckets used, %u pending lookups\n",
                     espQueueBatches, espQueueUsed, espQueueLate);
            espQueueBatches = espQueueUsed = espQueueLate = 0;
        }
    }
}

static const MeOtBatch* espQueueForView(cEspSystem* sys, CAMERA* camera)
{
    const MeOtBatch* batch = espQueue;
    if (!batch || espQueueFrame != pG->Frame_cnt || espQueuePool != sys->EspArray ||
        (re4_r2off & 4) || batch->depthScale != OT_MUL || batch->bucketCount != g_OtWork[17].max) {
        return 0;
    }
    Vec look;
    CameraGetLookVecInverse(camera, &look);
    const GEOM_HEXAHEDRON* frustum = CameraViewFrustumPtr(camera);
    if (!otSame(batch->look, look) || !otSame(batch->camera, camera->param.Campos) ||
        !otSame(batch->origin[0], frustum->vertex[0]) || !otSame(batch->origin[1], frustum->vertex[6])) {
        return 0;
    }
    for (int i = 0; i < 6; ++i) {
        if (!otSame(batch->normal[i], frustum->normal[i])) {
            return 0;
        }
    }
    return batch;
}
#endif

#ifdef RE4_PSP
// PSP port (F1 effects budget): fxoff.txt (hex, read once from the game folder; set bit = old path).
// Counters logged every 120 EspMove frames: sprites drawn (espEmit quads), sprites cut by the cap, creations skipped.
extern "C" char glue_root[128];
extern "C" int sceIoOpen(const char* file, int flags, int mode);
extern "C" int sceIoRead(int fd, void* data, unsigned int size);
extern "C" int sceIoClose(int fd);
extern "C" u32 re4_fxoff;
extern "C" int re4_occl_effect_hidden(const f32 (*v)[4], const f32* c, f32 radius);
u32 re4_fxoff;
u32 esp_fx_drawn;   // espEmit quads this log period
static u32 fx_frames, fx_capped, fx_skipped, fx_made, fx_live;
struct FxHist {
    u32 key, made, skip, live, drawn;
};
u8 esp_fx_snap;   // the frame whose live / drawn sprites the next log lists
static FxHist fx_hist[96];
static void fxInit()
{
    static int done;
    if (done) {
        return;
    }
    done = 1;
    char pb[160], v[16] = {0};
    u32 n = 0;
    for (const char* q = glue_root; *q && n < sizeof pb - 10; q++) {
        pb[n++] = *q;
    }
    for (const char* q = "fxoff.txt"; (pb[n] = *q) != 0; q++, n++) {
    }
    int fd = sceIoOpen(pb, 1, 0);
    if (fd >= 0) {
        sceIoRead(fd, v, sizeof v - 1);
        sceIoClose(fd);
        for (const char* q = v; *q; q++) {   // hex
            int d = *q >= '0' && *q <= '9' ? *q - '0' : (*q | 0x20) >= 'a' && (*q | 0x20) <= 'f' ? (*q | 0x20) - 'a' + 10 : -1;
            if (d < 0) {
                break;
            }
            re4_fxoff = re4_fxoff << 4 | d;
        }
    }
    glue_log("esp: fxoff %08x (F1 effects budget: set bit = old path)\n", re4_fxoff);
}
void fxHist(u32 key, int skip)   // skip 2: a live sprite at the snapshot frame, 3: drawn there
{
    if (!glue_stats) {
        return;
    }
    for (u32 h = (key * 2654435761u) >> 26, n = 0; n < 96; n++, h = (h + 1) % 96) {
        FxHist& e = fx_hist[h];
        if (e.key == key || (e.made | e.skip | e.live | e.drawn) == 0) {
            e.key = key;
            if (skip == 3) {
                e.drawn++;
            } else if (skip == 2) {
                e.live++;
            } else if (skip) {
                e.skip++;
            } else {
                e.made++;
            }
            return;
        }
    }
}
// EspSeqSet's gate, before PullEsp: 0 = do not create this sprite (the caller gets the dummy esp, as when the pool is full).
// Ambient = the room's permanent SST effects (EFF_SST: smoke, dust, fire, glows placed in the map). EFF_ROOM is not
// ambient (barrel explosions, room events). Gameplay effects (player / enemy / item / room owners: hits, blood,
// muzzle flash, explosions, glints) are never cut here, and only sprite ids are thinned (never the sound, light,
// quake, filter, est-spawner or ripple ids).
//  fxoff 0x1: the cut of 2026-12-14 again: 0x05 leaves / ash, 0x14 light shaft, 0x15 camera weather particle (mist,
//             rain) and 0x47 screen-wrap overlay of ambient owners not created. Back on since 2026-12-22.
//  fxoff 0x10000: the film grain (user): id 0x08, a noise texture tiled over the screen that jumps by
//             0.1 of its size or more every frame (rooms place it: tex 0x72, 0.3 a frame). Slow ones (fog) stay.
//             Also id 0x04 with a random position every frame: the same grain in the castle and island rooms.
// fxoff 0x8: the sprites' own randomness (esp04 / 05 / 06 / 0B / 1A / 4B) from the game's global generator again.
// New: an effect-private generator, so cutting or thinning sprites never changes the global Rnd sequence that the
// enemy AI also draws from (with the global one, every effect cut changed the rapid route's fight: A/B unusable).
static u32 esp_rng = 0x2545F491;
u8 EspRnd()
{
    if (re4_fxoff & 8) {
        return Rnd();
    }
    esp_rng = esp_rng * 0x19660D + 0x3C6EF35F;
    return esp_rng >> 24;
}
f32 EspRand0_1()
{
    return re4_fxoff & 8 ? fRand0_1() : fRandSeed0_1(&esp_rng);
}
f32 EspRand1_1()
{
    return re4_fxoff & 8 ? fRand1_1() : fRandSeed1_1(&esp_rng);
}
int EspFxGate(const cEspSeqTbl* seq, const cEffectCore* core, const void* emitter)
{
    u32 key = (core->owner << 24) | (core->Core_kind << 16) | (seq->Id << 8) | seq->Tex_id;
    int skip = 0;
    switch (re4_fxoff >> 24) {   // test knob (look runs): drop one enemy group at creation
    case 1: skip = core->owner == EFF_EM10 && seq->Id == 0x00 && seq->Tex_id == 0x4C; break;
    case 2: skip = core->owner == EFF_EM10 && seq->Id == 0x10; break;
    case 3: skip = core->owner == EFF_EM10 && seq->Id == 0x00; break;
    }
    if (seq->Id == 0x08 && !(re4_fxoff & 0x10000) && (s8) seq->Parts_no >= -8 && (s8) seq->Parts_no <= -3) {
        s32 sx = (s32) seq->prm.w.xCC, sy = (s32) seq->prm.w.xD0;   // scroll, 1/1000 of the texture a frame
        if (sx >= 100 || sx <= -100 || sy >= 100 || sy <= -100) {
            skip = 1;
        }
    }
    if (seq->Id == 0x04 && !(re4_fxoff & 0x10000) && (seq->Work8[1] || seq->Work8[2])) {
        skip = 1;
    }
    if (core->owner == EFF_SST) {
        u8 id = seq->Id;
        if ((re4_fxoff & 1) && (id == 0x05 || id == 0x14 || id == 0x15 || id == 0x47)) {
            skip = 1;
        }
    }
    fxHist(key, skip);
    if (skip) {
        fx_skipped++;
    } else {
        fx_made++;
    }
    return !skip;
}
// fxoff 0x4: the per-frame sprite cap (espPrep, EspCommonTrans sprites only): at most ESP_FX_CAP sprites a frame
// (fxoff bits 8-15, if set, override the cap). Gameplay sprites (not EFF_SST) come first: ambient sprites
// get only what the gameplay sprites of the previous frame left of the cap; gameplay sprites stop at the full cap.
#define ESP_FX_CAP 160   // was 80; a cap that binds makes fires flicker, so only a safety limit
static u32 fx_cap_hi, fx_cap_lo, fx_hi_prev;
static void fxCapFrame()   // EspTrans: once per frame, before the ordering tables are drawn
{
    fx_hi_prev = fx_cap_hi;
    fx_cap_hi = fx_cap_lo = 0;
}
int EspFxAllow(const cEsp* esp)
{
    if (re4_fxoff & 4) {
        return 1;
    }
    u32 cap = (re4_fxoff >> 8) & 0xFF ? (re4_fxoff >> 8) & 0xFF : ESP_FX_CAP;
    if (esp->info.owner == EFF_SST) {
        u32 acap = (re4_fxoff >> 16) & 0xFF;   // test knob: a separate ambient cap (0 = none)
        if (fx_cap_lo + fx_hi_prev >= cap || fx_cap_lo + fx_cap_hi >= cap || (acap && fx_cap_lo >= acap)) {
            fx_capped++;
            return 0;
        }
        fx_cap_lo++;
    } else {
        if (fx_cap_lo + fx_cap_hi >= cap) {
            fx_capped++;
            return 0;
        }
        fx_cap_hi++;
    }
    return 1;
}
static void fxLog(u32 live)
{
    if (!glue_stats) {
        return;
    }
    fx_live += live;
    esp_fx_snap = ++fx_frames == 119;
    if (fx_frames < 120) {
        return;
    }
    glue_log("esp: fx per 120 frames: live %u/frame, drawn %u/frame, capped %u, made %u, skipped %u\n", fx_live / 120,
             esp_fx_drawn / 120, fx_capped, fx_made, fx_skipped);
    {
        extern u32 spr_st[4];
        glue_log("esp: sprites %u/frame, GE state changes %u/frame now, %u grouped (additive stretches by key), additive %u/frame\n",
                 spr_st[0] / 120, spr_st[1] / 120, spr_st[2] / 120, spr_st[3] / 120);
        spr_st[0] = spr_st[1] = spr_st[2] = spr_st[3] = 0;
    }
    for (int k = 0; k < 16; k++) {   // the snapshot frame's top sprites (owner kind id tex)
        int b = -1;
        for (int i = 0; i < 96; i++) {
            if ((fx_hist[i].live | fx_hist[i].drawn) && (b < 0 || fx_hist[i].drawn * 256 + fx_hist[i].live > fx_hist[b].drawn * 256 + fx_hist[b].live)) {
                b = i;
            }
        }
        if (b < 0) {
            break;
        }
        glue_log("esp:   owner %02x kind %02x id %02x tex %02x: drawn %u live %u made %u skipped %u\n", fx_hist[b].key >> 24,
                 (fx_hist[b].key >> 16) & 0xFF, (fx_hist[b].key >> 8) & 0xFF, fx_hist[b].key & 0xFF, fx_hist[b].drawn, fx_hist[b].live,
                 fx_hist[b].made, fx_hist[b].skip);
        fx_hist[b].live = fx_hist[b].drawn = 0;
    }
    memclr_asm(fx_hist, sizeof fx_hist);
    fx_frames = fx_live = esp_fx_drawn = fx_capped = fx_made = fx_skipped = 0;
}
#endif

// Per-frame update of all effects (game loop, after EspgenMove). Drops effects whose attached model
// died or was re-used (be_flag / serial mismatch); during the pause (Status_flg[1] bit1) only
// Core_flg 0x8000 effects move. Prints the live count (debug page 0xE also lists per-owner counts).
int EspMove()
{
    cEspSystem* sys = g_pEspSys;
    cEsp* esp;
    u32 cnt;
    u32 i;
    int pause;
    int color;
    int y;

    for (i = 0; i < EFF_MAX; i++) {
        esp_num_list[i] = 0;
    }
    pause = 0;
    if (StaFlagChk(pG, STA_ITEM_GET)) {
        pause = 1;
    }
    cnt = 0;
#ifdef RE4_PSP
    fxInit();
    MeOtBatch* queue = espQueueBegin();
#endif
    int live = esp_live_ok(sys);   // PSP port: the live-slot list (esp_next_slot)
    for (i = 0; esp_next_slot(sys, live, &i); i++) {
        esp = (cEsp*) (sys->EspArray + i * 0x150);
        if (!ESP_IsActive(esp)) {
            continue;
        }
        if (esp->parent != pEffParentWorld) {
            cModel* m = esp->m_pMod;
            if (m != NULL) {
                if (!m->isAlive() || m->guid != esp->m_Guid_pMod) {
                    PushEsp(esp);
                    continue;
                }
            }
        }
        if (pause) {
            if (!(esp->info.Core_flg & 0x8000)) {
                continue;
            }
        }
        esp->move();
        if (esp->m_Be_flg & 1) {
            cnt++;
#ifdef RE4_PSP
            if (esp_fx_snap) {
                fxHist((esp->info.owner << 24) | (esp->info.Core_kind << 16) | (esp->m_Id << 8) | esp->m_Tex_id, 2);
            }
#endif
#ifdef RE4_PSP
            if (queue) {
                espQueueCollect(queue, esp, i);
            }
#endif
            if (pG->debug_mode == 0xE) {
                esp_num_list[esp->info.owner]++;
            }
        }
    }
#ifdef RE4_PSP
    espQueueSubmit(queue, sys);
    fxLog(cnt);
#endif
    color = 0;
    if ((f32) cnt > (f32) sys->nEsp * 0.7f) {
        color = 0x16;
    }
    if ((f32) cnt > (f32) sys->nEsp * 0.9f) {
        color = 2;
    }
    if (DbgFlagChk(pG, DBG_EFF_NUM_DISP)) {
        eprintf(0x1B0, 0xC8, color, 0, "%d/%d", sys->ActiveEspNum, cnt);
    } else {
        eprintf(0x1D8, 0xC8, color, 0xE, "%d", cnt);
    }
    if (!DbgFlagChk(pG, DBG_TEST_MODE) && pG->debug_mode == 0xE) {
        eprintf(0x20, 0x60, 0, 0xE, "TOTAL:%d", cnt);
        // y counts printed rows; `0x70 + y * 0x10` is a strength-reduced giv whose `li 0x70` init
        // is emitted by loop.c after the hoisted `lis`/`addi`s (a plain `y = 0x70; y += 0x10`
        // schedules the li before the call).
        y = 0;
        for (i = 0; i < EFF_MAX; i++) {
            if (esp_num_list[i] != 0) {
                eprintf(0x20, 0x70 + y * 0x10, 0, 0xE, "%s:%d", owner_name_tbl[i], esp_num_list[i]);
                y++;
            }
        }
    }
    return 1;
}

// Camera yaw in degrees as computed by the last EspTrans (used by the sprite transforms).
f32 EspGetCameraPan()
{
    return g_pEspSys->CameraPan;
}

// Camera pitch in degrees as computed by the last EspTrans.
f32 EspGetCameraPan2()
{
    return g_pEspSys->CameraPan2;
}

// Draw registration, called once per frame from trans.cpp. Queues every active effect's trans
// function into the ordering tables by Parts_no, Tool_flg and Core_flg. Tool_flg 0x100 hides an
// effect in the scope / binocular view, and 0x200 hides it outside that view.
int EspTrans()
{
    cEspSystem* sys = g_pEspSys;
    Vec dir;
    Vec wpos;
    Vec* wp;
    cEsp* esp;
    EspTransFunc trans;
    CAMERA* cam;
    u32 i;
    u16 prio;
    int ot;
    f32 zlimit;

    if (sys == NULL) {
        return 0;
    }
    LightMgr.setEsp(&sys->EspLightEnv, 8);
    cam = &pG->Camera;
    dir.x = cam->param.Target.x - cam->param.Campos.x;
    dir.y = cam->param.Target.y - cam->param.Campos.y;
    dir.z = cam->param.Target.z - cam->param.Campos.z;
    if (dir.x == 0.0f && dir.y == 0.0f && dir.z == 0.0f) {
        dir.y = 1.0f;
    }
#line 584 "D:/Bio4/Prog/esp.cpp"
    VECNormalize(&dir, &dir);
    if (dir.x == 0.0f && dir.z == 0.0f) {
        sys->CameraPan = 0.0f;
    } else {
        sys->CameraPan = atan2f(dir.x, dir.z) * 57.295776f;
    }
    if (dir.y == 0.0f) {
        sys->CameraPan2 = 0.0f;
    } else {
        sys->CameraPan2 = -atan2f(dir.y, SQRTF(dir.x * dir.x + dir.z * dir.z)) * 57.295776f;
    }
#ifdef RE4_PSP
    if (re4_fxoff & 0x80) {   // knockout (measurement, fx2): no effect drawn at all, not even registered
        return 1;
    }
    fxCapFrame();
    const MeOtBatch* queue = espQueueForView(sys, cam);
    u32 query = 0;
    bool queueReady = false;
#endif
    int live = esp_live_ok(sys);   // PSP port: the live-slot list (esp_next_slot)
    for (i = 0; esp_next_slot(sys, live, &i); i++) {
        esp = (cEsp*) (sys->EspArray + i * 0x150);
        if (!ESP_IsActive(esp)) {
            continue;
        }
        // PSP port: m_Release_time (same line as m_pMod) before the model's be_flag (a model-line miss)
        if (esp->m_pMod != NULL && esp->m_Release_time == 0xFF && !(esp->m_pMod->be_flag & 2)) {
            continue;
        }
        trans = EspTransTbl[esp->m_Id];
        if (trans == NULL) {
            continue;
        }
        if (esp->info.Core_flg & 0x400) {
            if (StaFlagChk(pG, STA_THERMO_GRAPH)) {
                continue;
            }
        }
        if (StaFlagChk(pG, STA_LOOK_THROUGH)) {
            if (esp->m_Tool_flg & 0x100) {
                continue;
            }
        } else {
            if (esp->m_Tool_flg & 0x200) {
                continue;
            }
        }
        prio = 0x10;
        if (trans == EspCommonTrans && esp->m_Shimmer_type == 0 && !(esp->m_Tool_flg & 0x6000)) {
            prio = 8;
        }
        if (StaFlagChk(pG, STA_ITEM_GET)) {
            if (!(esp->info.Core_flg & 0x8000)) {
                continue;
            }
            AddOtDirect(0x14, esp, (void (*)()) trans, 0, prio, NULL, 0.0f);
            continue;
        }
        if (esp->m_Tool_flg & 0x10000) {
            StaFlagOn(pG, STA_TEX_RENDER);
            ot = 0;
            if (!(esp->info.Core_flg & 8)) {
                if (esp->info.Core_flg & 0x10) {
                    ot = 1;
                } else if (esp->info.Core_flg & 0x20) {
                    ot = 2;
                } else if (esp->info.Core_flg & 0x40) {
                    ot = 3;
                } else if (esp->info.Core_flg & 0x80) {
                    ot = 4;
                } else if (esp->info.Core_flg & 0x100) {
                    ot = 5;
                } else if (esp->info.Core_flg & 0x200) {
                    ot = 6;
                } else if (!DbgFlagChk(pG, DBG_TEST_MODE)) {
                    pLog->err(6, 0, "ESP : FLG_TEX_RENDER but no set tex_no");
                }
            }
            if ((u8) (esp->m_Parts_no + 8) <= 5) {
                switch (esp->m_Parts_no) {
                case ESP_PARTS_SCREEN:
                    AddOtDirect(ot, esp, (void (*)()) trans, 3, prio, NULL, 0.0f);
                    break;
                case ESP_PARTS_SCREEN_AFTER1:
                    AddOtDirect(ot, esp, (void (*)()) trans, 2, prio, NULL, 0.0f);
                    break;
                case ESP_PARTS_SCREEN_AFTER2:
                    AddOtDirect(ot, esp, (void (*)()) trans, 1, prio, NULL, 0.0f);
                    break;
                case ESP_PARTS_SCREEN_PRE1:
                    AddOtDirect(ot, esp, (void (*)()) trans, 5, prio, NULL, 0.0f);
                    break;
                case ESP_PARTS_SCREEN_PRE2:
                    AddOtDirect(ot, esp, (void (*)()) trans, 4, prio, NULL, 0.0f);
                    break;
                case ESP_PARTS_SCREEN_FIRST:
                    AddOtDirect(ot, esp, (void (*)()) trans, 6, prio, NULL, 0.0f);
                    break;
                default:
                    pLog->err(0, 0, "ESP : FLG_TEX_RENDER but no screen");
                    break;
                }
            } else {
                pLog->err(0, 0, "ESP : FLG_TEX_RENDER but no screen");
            }
            continue;
        }
        if (esp->m_Tool_flg & 0x1000) {
            if ((u8) (esp->m_Parts_no + 8) <= 5) {
                AddOtDirect(0x12, esp, (void (*)()) trans, 8, prio, NULL, 0.0f);
            } else {
                AddOtDirect(0x12, esp, (void (*)()) trans, 9, prio, NULL, 0.0f);
            }
            continue;
        }
        if (esp->m_Flg & 8) {
            AddOtDirect(0x12, esp, (void (*)()) trans, 6, prio, NULL, 0.0f);
            continue;
        }
        if (esp->m_Tool_flg & 0x400000) {
            if ((esp->m_Tool_flg & 0xC00) == 0xC00) {
                AddOtDirect(0xB, esp, (void (*)()) trans, 3, prio, NULL, 0.0f);
            } else {
                AddOtDirect(0x10, esp, (void (*)()) trans, 4, prio, NULL, 0.0f);
            }
            continue;
        }
        if (esp->m_Tool_flg & 0x400) {
            if (esp->m_Tool_flg & 0x800) {
                AddOtDirect(0x10, esp, (void (*)()) trans, 3, prio, NULL, 0.0f);
            } else {
                AddOtDirect(0x10, esp, (void (*)()) trans, 2, prio, NULL, 0.0f);
            }
            continue;
        }
        if (esp->m_Tool_flg & 0x800) {
            AddOtDirect(0x10, esp, (void (*)()) trans, 0, prio, NULL, 0.0f);
            continue;
        }
        if ((u8) (esp->m_Parts_no + 8) <= 5) {
            switch (esp->m_Parts_no) {
            case 0xFD:
                AddOtDirect(0x12, esp, (void (*)()) trans, 3, prio, NULL, 0.0f);
                break;
            case 0xFC:
                AddOtDirect(0x12, esp, (void (*)()) trans, 2, prio, NULL, 0.0f);
                break;
            case 0xFB:
                AddOtDirect(0x12, esp, (void (*)()) trans, 1, prio, NULL, 0.0f);
                break;
            case 0xFA:
                AddOtDirect(0x12, esp, (void (*)()) trans, 5, prio, NULL, 0.0f);
                break;
            case 0xF9:
                AddOtDirect(0x12, esp, (void (*)()) trans, 4, prio, NULL, 0.0f);
                break;
            case 0xF8:
                AddOtDirect(0x12, esp, (void (*)()) trans, 6, prio, NULL, 0.0f);
                break;
            }
            continue;
        }
        if (esp->parent != pEffParentWorld) {
            PSMTXMultVec(esp->parent->mat, &esp->m_Pos, &wpos);
        } else {
            wp = &wpos;
            *wp = esp->m_Pos;
        }
        wp = &wpos;
#ifdef RE4_PSP
        // PSP port: an effect behind the room's occluders (port/glue/occl.c) is not queued: no preparation, texture or draw.
        // These sprites test depth (EspGeMode), so they would be invisible anyway. Beams (m_Flg 2) reach past their radius.
        if (esp->m_Radius > 0.0f && !(esp->m_Flg & 2) && re4_occl_effect_hidden(cam->v_mat, &wpos.x, esp->m_Radius)) {
            continue;
        }
#endif
        zlimit = 0.0f;
        if (esp->m_Radius == zlimit) {
            AddOtWorldPos(esp, (void (*)(void*)) trans, wp, prio, 200.0f);
        } else {
            if ((esp->m_Flg & 2) == 0 && (esp->m_Tool_flg & 1) == 0) {
                zlimit = 200.0f;
            }
#ifdef RE4_PSP
            if (queue && esp->parent == pEffParentWorld) {
                while (query < queue->count && espQueueSlots[query] < i) {
                    ++query;
                }
                if (query < queue->count && espQueueSlots[query] == i &&
                    otSame(queue->sphere[query].pos, wpos) &&
                    queue->sphere[query].radius == esp->m_Radius && queue->sphere[query].zlimit == zlimit) {
                    queueReady = queueReady || me_ot_ready(queue);
                    if (queueReady) {
                        ++espQueueUsed;
                        AddOtWorldPrepared(esp, (void (*)(void*)) trans, prio, queue->bucket[query]);
                        continue;
                    }
                    ++espQueueLate;
                }
            }
#endif
            AddOtWorldPosRadius(esp, (void (*)(void*)) trans, wp, esp->m_Radius, prio, zlimit);
        }
    }
    return 1;
}

// Debug page 12 "EP" row: current / peak / total esp slot usage.
int EspDispInfo()
{
    static u32 max = 0;
    cEspSystem* sys = g_pEspSys;
    u8* p = sys->EspArray;
    u32 cnt;
    u32 i;

    if (p == NULL) {
        return 0;
    }
    cnt = 0;
    for (i = 0; i < sys->nEsp; i++) {
        if (((cEsp*) (p + i * 0x150))->m_Be_flg & 1) {
            cnt++;
        }
    }
    eprintf(0x1A0, 0x38, 0, 0xC, "%3d/%3d/%4d", cnt, max, sys->nEsp);
    if (cnt > max) {
        max = cnt;
    }
    return 1;
}

u32 esp_dmy_amb = 0;

// Allocates the esp pool with `n` slots (game.cpp room start, count from the cons table); frees
// the previous pool first. Returns 1 on success.
int EspArrayAlloc(u32 workNum)
{
    cEspSystem* sys = g_pEspSys;
    u32 size;
    u8* p;

    EspArrayFree();
    if (workNum == 0) {
        return 0;
    }
    size = workNum * 0x150;
#line 879 "D:/Bio4/Prog/esp.cpp"
    p = (u8*) MEM_ALLOC(size, 1, 0xD);
    sys->EspArray = p;
    if (p == NULL) {
        return 0;
    }
    sys->nEsp = workNum;
    memclr_asm(p, size);
    return 1;
}

// Frees the esp pool. Returns 0 when there was none.
int EspArrayFree()
{
    cEspSystem* sys = g_pEspSys;

    if (sys->EspArray == NULL) {
        return 0;
    }
    Mem_free(sys->EspArray);
    sys->EspArray = NULL;
    s_esp_nlive = -1;
    return 1;
}

// Debug tools: swaps in a Debug_alloc'd pool of `n` slots, saving the game pool. 0 if one is
// already pushed.
int EspArrayPush(u32 esp_num)
{
    cEspSystem* sys = g_pEspSys;

    if (sys->pEspBufSave != NULL) {
        return 0;
    }
    sys->pEspBufSave = sys->EspArray;
    sys->EspArray = (u8*) Debug_alloc(esp_num * 0x150, 1);
    sys->nEspBack = sys->nEsp;
    sys->nEsp = esp_num;
    s_esp_nlive = -1;
    return 1;
}

// Debug tools: restores the pool saved by EspArrayPush. 0 if none was pushed.
int EspArrayPop()
{
    cEspSystem* sys = g_pEspSys;

    if (sys->pEspBufSave == NULL) {
        return 0;
    }
    Debug_free(sys->EspArray);
    sys->EspArray = sys->pEspBufSave;
    sys->pEspBufSave = NULL;
    sys->nEsp = sys->nEspBack;
    s_esp_nlive = -1;
    return 1;
}

// Releases every live effect in the pool (room change, est.cpp).
void EspArrayClear()
{
    cEspSystem* sys = g_pEspSys;
    cEsp* esp;
    u32 i;

    for (i = 0; i < sys->nEsp; i++) {
        esp = (cEsp*) (sys->EspArray + i * 0x150);
        if (esp->m_Be_flg & 1) {
            PushEsp(esp);
        }
    }
}

// The dummy esp that PullEsp hands out when it fails; callers compare against it.
cEsp* EspGetDmyPtr()
{
    return g_pEspSys->pDmyEsp;
}

// Queues `func(esp)` in the after-render OT (0x16) so an effect can read the depth buffer (the
// HideCheck occlusion tests of esp09/esp0e/esp45). Skipped while the generator loop pre-runs.
void EspAddOtAfterRender(cEsp* esp, void (*func)(cEsp*))
{
    if (EspGenGetMoveLoop() == 0) {
        AddOtDirect(0x16, esp, (void (*)()) func, 0, 0x20, NULL, 0.0f);
    }
}
