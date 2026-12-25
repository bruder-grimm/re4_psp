// game/atari.cpp: the scenario collision ("atari") system. SatMgr holds the cSat pieces that push
// characters out of the scenery, and EatMgr the set that bullets, thrown objects and effects hit.

#include "atari.h"
#include "at_line.h"
#include "atariInfo.h"
#include "global.h"
#include "model.h"
#include "em.h"
#include "math_sub.h"
#include "dbmodule.h"
#include "main.h"
#include "gx.h"
#ifdef RE4_PSP
#include "player.h"
#include "psp_sat_batch.h"
#endif
#include <string.h>
#include <dolphin/base/PPCArch.h>

#line 30 "D:/Bio4/Prog/atari.cpp"

// at_sub attribute filter bypass mode (cSatMgr::seCk of the manager running the check)
int SEck;
#ifdef RE4_PSP
u32 gSatCollisionRevision = 1;
u32 gSatFloorCacheHits, gSatFloorCacheMisses;
extern "C" int glue_sat_cache;
extern "C" int glue_scope_profile;

// Route queries and floor rays observe live SAT pieces, including doors.
static inline void satCollisionChanged()
{
    if (glue_sat_cache) ++gSatCollisionRevision;
}

static inline void satPieceChanged(const cSat* piece)
{
    // Effect collision lives in EatMgr. It can move without invalidating
    // scenario floor and visibility queries.
    if (glue_sat_cache && (u32)piece - (u32)SatMgr.pArray < SatMgr.nArray * SatMgr.size) {
        satCollisionChanged();
    }
}
#endif
struct SEckView {
    int v;
};

// game/game.cpp collision profiling counters (debug page 0x14); uninitialised there, so not in game.h (a header
// extern reorders game.cpp's .bss)
extern u32 g_at2_total;
extern u32 g_at2_cnt[];
extern u32 g_at2_cyc[];
extern u32 g_at2_total_cyc;

// pointer to game memory (0x80000000 .. 0x82FFFFFF)

// polygons already tested during one check (one bit per polygon index)
u8 polyBit[0x400];
// the piece the last hitCheck2 hit (hitCheck transforms the normal with its matrix)
static cSat* pBypassAt;

static int atck(Vec* vec0, Vec* vec1, Vec* offset, cModel* m, Mtx rotation);
struct SatSphereSweep;
static int blkPolySphereCk(cSat* sat, cSatBlock* blk, SatSphereSweep& sweep, int flag, Vec* nrm, u32 reject, bool* edgeCandidate);
static int blkPolySphereCkCore(cSat* sat, cSatBlock* blk, Vec* pos0, Vec* pos1, f32 r, int flag, Vec* nrm, u32 reject, bool* edgeCandidate);
static int satLineCk(cSat* sat, const Vec& from, const Vec& to, int flag, int mask, Vec* hit, Vec** normal, bool stopAtHit);
void polyBitSet(u32 no);
int polyBitCk(u32 no);
cSatFile* createSat(Vec* v, f32 h, u32 attr);
cSatFile* createBoxSat(Vec* v, f32 h, u32 attr);
static cSatFile* createFloorSat(Vec* v, f32 h, u32 attr);
void at_pos_calc(cModel* m, Vec* vec);

// Model-vs-scenario collision for a character (its cAtariInfo, m_flag 0x100 = collision on):
// the rectangle form (m_flag bit1: 12 edge probes, checkRect) or the sphere form for the info
// and every extra info chained on m_pList (scrAtCheckSphere: walls then floor). 1 when the
// model was pushed.
int cSatMgr::check(cModel* pMod, int mask)
{
    cAtariInfo* info = &((cEm*) pMod)->atari;
    int ret = 0;

    if (!(info->m_flag & 0x100)) {
        return 0;
    }
    if (info->m_flag & 2) {
        ret = checkRect(pMod);
    } else {
        while (info->m_pList) {
            info = info->m_pList;
            if (scrAtCheckSphere(pMod, info, mask) != 0.0f) {
                ret = 1;
            }
        }
        if (scrAtCheckSphere(pMod, &((cEm*) pMod)->atari, mask) != 0.0f) {
            ret = 1;
        }
    }
    return ret;
}

// Rectangle collision: 12 horizontal probes from the model centre / its long axis to the box
// corners (m_radius x m_radius2) against the walls at pos.y + 300; each hit pushes the model
// back along the surface normal. 1 when any probe moved it.
int cSatMgr::checkRect(cModel* pMod)
{
    cAtariInfo* info = &((cEm*) pMod)->atari;
    Vec a;
    Vec b;
    int ret;
    Mtx rotation;
    low_RotMatrix(rotation, &pMod->ang);

    a.x = 0.0f;
    a.y = 0.0f;
    a.z = info->m_radius2 * 0.9f;
    b.x = info->m_radius;
    b.y = 0.0f;
    b.z = info->m_radius2 * 0.9f;
    ret = atck(&a, &b, &info->m_offset, pMod, rotation);
    a.x = 0.0f;
    a.y = 0.0f;
    a.z = 0.0f;
    b.x = info->m_radius;
    b.y = 0.0f;
    b.z = 0.0f;
    ret |= atck(&a, &b, &info->m_offset, pMod, rotation);
    a.x = 0.0f;
    a.y = 0.0f;
    a.z = -info->m_radius2 * 0.9f;
    b.x = info->m_radius;
    b.y = 0.0f;
    b.z = -info->m_radius2 * 0.9f;
    ret |= atck(&a, &b, &info->m_offset, pMod, rotation);
    a.x = 0.0f;
    a.y = 0.0f;
    a.z = info->m_radius2 * 0.9f;
    b.x = -info->m_radius;
    b.y = 0.0f;
    b.z = info->m_radius2 * 0.9f;
    ret |= atck(&a, &b, &info->m_offset, pMod, rotation);
    a.x = 0.0f;
    a.y = 0.0f;
    a.z = 0.0f;
    b.x = -info->m_radius;
    b.y = 0.0f;
    b.z = 0.0f;
    ret |= atck(&a, &b, &info->m_offset, pMod, rotation);
    a.x = 0.0f;
    a.y = 0.0f;
    a.z = -info->m_radius2 * 0.9f;
    b.x = -info->m_radius;
    b.y = 0.0f;
    b.z = -info->m_radius2 * 0.9f;
    ret |= atck(&a, &b, &info->m_offset, pMod, rotation);
    a.x = info->m_radius * 0.9f;
    a.y = 0.0f;
    a.z = 0.0f;
    b.x = info->m_radius * 0.9f;
    b.y = 0.0f;
    b.z = info->m_radius2;
    ret |= atck(&a, &b, &info->m_offset, pMod, rotation);
    a.x = 0.0f;
    a.y = 0.0f;
    a.z = 0.0f;
    b.x = 0.0f;
    b.y = 0.0f;
    b.z = info->m_radius2;
    ret |= atck(&a, &b, &info->m_offset, pMod, rotation);
    a.x = -info->m_radius * 0.9f;
    a.y = 0.0f;
    a.z = 0.0f;
    b.x = -info->m_radius * 0.9f;
    b.y = 0.0f;
    b.z = info->m_radius2;
    ret |= atck(&a, &b, &info->m_offset, pMod, rotation);
    a.x = info->m_radius * 0.9f;
    a.y = 0.0f;
    a.z = 0.0f;
    b.x = info->m_radius * 0.9f;
    b.y = 0.0f;
    b.z = -info->m_radius2;
    ret |= atck(&a, &b, &info->m_offset, pMod, rotation);
    a.x = 0.0f;
    a.y = 0.0f;
    a.z = 0.0f;
    b.x = 0.0f;
    b.y = 0.0f;
    b.z = -info->m_radius2;
    ret |= atck(&a, &b, &info->m_offset, pMod, rotation);
    a.x = -info->m_radius * 0.9f;
    a.y = 0.0f;
    a.z = 0.0f;
    b.x = -info->m_radius * 0.9f;
    b.y = 0.0f;
    b.z = -info->m_radius2;
    ret |= atck(&a, &b, &info->m_offset, pMod, rotation);
    return ret;
}

// Airborne variant of check(): sphere collision without the floor snap (scrAtCheckSphereAir) for
// the info and its chained infos.
int cSatMgr::checkAir(cModel* pMod, int mask)
{
    cAtariInfo* info = &((cEm*) pMod)->atari;
    int ret = 0;

    if (info->m_flag & 0x100) {
        while (info->m_pList) {
            info = info->m_pList;
            if (scrAtCheckSphereAir(pMod, info, mask) != 0.0f) {
                ret = 1;
            }
        }
        if (scrAtCheckSphereAir(pMod, &((cEm*) pMod)->atari, mask) != 0.0f) {
            ret = 1;
        }
    }
    return ret;
}

// Segment a-b (model local, offset by the info position) against the scenario; the model is
// pushed back to the hit point. Returns 1 when it moved by a metre or more.
static int atck(Vec* vec0, Vec* vec1, Vec* offset, cModel* pMod, Mtx rotation)
{
    Vec v0;
    Vec v1;
    Vec hit;
    Vec nrm;
    Vec old;

    PSVECAdd(vec0, offset, &v0);
    PSVECAdd(vec1, offset, &v1);
    PSMTXMultVec(rotation, &v0, &v0);
    PSMTXMultVec(rotation, &v1, &v1);
    PSVECAdd(&v0, &pMod->pos, &v0);
    PSVECAdd(&v1, &pMod->pos, &v1);
    v0.y = v1.y = pMod->pos.y + 300.0f;
    if (SatMgr.hitCheck(&v0, &v1, &hit, &nrm, 0, 0)) {
        old = pMod->pos;
        PSVECSubtract(&hit, &v1, &v1);
        PSVECAdd(&pMod->pos, &v1, &pMod->pos);
        PSVECAdd(&pMod->pos, &nrm, &pMod->pos);
        if (fabsf(pMod->pos.x - old.x) >= 1.0f || fabsf(pMod->pos.z - old.z) >= 1.0f) {
            return 1;
        }
    }
    return 0;
}

// Sphere of the collision info against the scenario (walls, then the floor). Returns the
// distance the model was pushed.
f32 cSatMgr::scrAtCheckSphere(cModel* pMod, cAtariInfo* pAt, int mask)
{
    Vec pos;
    Vec oldPos;
    Vec newPos;
    Vec up;
    f32 mag;
    f32 floor;
    cModel* link;
    u32 c;

    pAt->getSpeedVector(pMod, &oldPos, &pos);
    pMod->Wall_norm.x = 0.0f;
    pMod->Wall_norm.y = 0.0f;
    pMod->Wall_norm.z = 0.0f;
    newPos = pos;
    wallAdjust(&pMod->Wall_norm, &oldPos, &newPos, pAt->m_radius, pAt->m_flag, mask);
    PSVECSubtract(&newPos, &pos, &pos);
    mag = PSVECMag(&pos);
    at_pos_calc(pMod, &pos);
    if (!(pAt->m_flag & 4)) {
        floor = getFloor(&pMod->pos, &pMod->pFloor_norm, 600.0f, 100000.0f, mask);
        if (fabsf(floor - pMod->pos.y) < 1000.0f) {
            pMod->pos.y = floor;
        } else if (pG->shooting_mode == 0) {
            f32 x = (f32) ((int) pMod->pos.x / 100) * 100.0f;
            f32 y = (f32) ((int) pMod->pos.y / 100) * 100.0f;
            f32 z = (f32) ((int) pMod->pos.z / 100) * 100.0f;
            if (floor == -100000.0f) {
                pLog->warn(6, 1, "FLOOR LOST %.0f %.0f %.0f", x, y, z);
            } else {
                pLog->warn(4, 2, "FLOOR ERR %.0f %.0f %.0f", x, y, z);
            }
            up = pMod->pos;
            up.y += 50000.0f;
            c = pG->Frame_cnt & 0x3F;
            c <<= 2;
            if (pG->debug_mode != 0) {
                Draw_line3d(&pMod->pos, &up, 0xFFFF0000 | (c << 8) | c, 0);
            }
        }
    }
    link = pAt->m_pMod;
    if (link) {
        at_pos_calc(link, &pos);
        if (!(((cEm*) link)->atari.m_flag & 4)) {
            floor = getFloor(&link->pos, &link->pFloor_norm, 600.0f, 100000.0f, mask);
            if (fabsf(floor - link->pos.y) < 1000.0f) {
                link->pos.y = floor;
            }
        }
    }
    if (DbgFlagChk(pG, DBG_SCA_VIEW)) {
        Draw_sphere(&newPos, pAt->m_radius, 0xA0A0A0A0, 1, 1);
    }
    return mag;
}

// Same for a model in the air: walls only, the height is kept.
f32 cSatMgr::scrAtCheckSphereAir(cModel* pMod, cAtariInfo* pAt, int mask)
{
    Vec pos;
    Vec oldPos;
    Vec newPos;
    Vec mpos;
    f32 mag = 0.0f;
    f32 y;
    cModel* link;

    if (!(pAt->m_flag & 0x100)) {
        return 0.0f;
    }
    {
        mpos = pMod->pos;
        pAt->getSpeedVector(pMod, &oldPos, &pos);
        pMod->Wall_norm.x = 0.0f;
        pMod->Wall_norm.y = 0.0f;
        pMod->Wall_norm.z = 0.0f;
        newPos = pos;
        wallAdjust(&pMod->Wall_norm, &oldPos, &newPos, pAt->m_radius, ((cEm*) pMod)->atari.m_flag, mask);
        PSVECSubtract(&newPos, &pos, &pos);
        mag = PSVECMag(&pos);
        at_pos_calc(pMod, &pos);
        y = pMod->pos.y;
        PSVECAdd(&pMod->pos, &pos, &pMod->pos);
        pMod->pos.y = y;
        link = pAt->m_pMod;
        if (link) {
            PSVECSubtract(&pMod->pos, &mpos, &mpos);
            PSVECAdd(&link->pos, &mpos, &link->pos);
        }
        if (DbgFlagChk(pG, DBG_SCA_VIEW)) {
            Draw_sphere(&newPos, pAt->m_radius, 0xA0A0A0A0, 1, 1);
        }
    }
    return mag;
}

// Sphere moving from oldPos to pos against the walls (flag bit0: the segment too); pos is
// pushed out, nrm receives the wall normal.
void cSatMgr::wallAdjust(Vec* pNorm, Vec* pos_old, Vec* pos_new, f32 radius, int flag, int mask)
{
    Vec hit;
    Vec tmp;
    Vec n;
    Vec d;
    Vec p0;

    if (flag & 1) {
        if (hitCheck(pos_old, pos_new, &hit, &n, flag, mask)) {
            PSVECScale(&n, &tmp, radius);
            PSVECAdd(&hit, &tmp, pos_new);
            if (pNorm) {
                *pNorm = n;
            }
        }
    }
    PSVECSubtract(pos_new, pos_old, &d);
    p0 = *pos_old;
    PSVECAdd(pos_old, &d, pos_new);
    bool edgeCandidate = false;
    const int faceHit = sweepSphere(&p0, pos_new, radius, flag | SAT_CK_WALL | SAT_EDGE_CANCEL,
                                    pNorm, mask, &edgeCandidate);
    // Without a face hit the endpoint is unchanged. The second pass can only
    // find a contact if the first encountered a polygon that could hit an edge.
    if (faceHit || edgeCandidate) {
        polySphereCk(&p0, pos_new, radius, flag | SAT_CK_WALL, pNorm, mask);
    }
    if (flag & 1) {
        if (hitCheck(pos_old, pos_new, &hit, &n, flag, mask)) {
            PSVECScale(&n, &tmp, radius);
            PSVECAdd(&hit, &tmp, pos_new);
            if (pNorm) {
                *pNorm = n;
            }
        }
    }
}

// Moves a sphere of radius `r` from oldPos to pos through the scenario: with flag bit0 a line
// hit is resolved first (pos pushed r along the normal), then the swept-sphere polygon check
// (polySphereCk) and a final line hit. The last contact normal is returned in *nrm (zero when
// nothing was hit). Used by rolling / thrown objects.
void cSatMgr::adjust(Vec* pNorm, Vec* pos_old, Vec* pos_new, f32 radius, int flag, int mask)
{
    Vec hit;
    Vec tmp;
    Vec n;
    Vec d;
    Vec p0;

    if (flag & 1) {
        if (hitCheck(pos_old, pos_new, &hit, &n, flag, mask)) {
            PSVECScale(&n, &tmp, radius);
            PSVECAdd(&hit, &tmp, pos_new);
            if (pNorm) {
                *pNorm = n;
            }
        }
    }
    PSVECSubtract(pos_new, pos_old, &d);
    p0 = *pos_old;
    PSVECAdd(pos_old, &d, pos_new);
    polySphereCk(&p0, pos_new, radius, flag, pNorm, mask);
    if (flag & 1) {
        if (hitCheck(pos_old, pos_new, &hit, &n, flag, mask)) {
            PSVECScale(&n, &tmp, radius);
            PSVECAdd(&hit, &tmp, pos_new);
            if (pNorm) {
                *pNorm = n;
            }
        }
    }
}

#ifdef RE4_PSP
struct SatFloorResult {
    u32 revision;
    Vec top;
    f32 bottomY;
    int mask;
    f32 height;
    Vec* normal;
};
static SatFloorResult satFloorResults[128];

static u32 satCoordBits(f32 x)
{
    u32 bits;
    __builtin_memcpy(&bits, &x, sizeof bits);
    return bits;
}
#endif

// Floor height under `pos`: casts from pos.y + up to pos.y - down against floor polygons
// (0x40) and returns the hit y with the hit polygon's normal pointer in *ppNorm; -100000 when nothing is below
// (0 when Debug_flg[1] 0x10000000 disables scenery).
f32 cSatMgr::getFloor(Vec* pos, Vec** ppNorm, f32 above_limit, f32 below_limit, int mask)
{
    Vec top;
    Vec bottom;
    Vec hit;

    if (DbgFlagChk(pG, DBG_FLAT_FLOOR)) {
        return 0.0f;
    }
    top.x = pos->x;
    top.y = pos->y + above_limit;
    top.z = pos->z;
    bottom.x = pos->x;
    bottom.y = pos->y - below_limit;
    bottom.z = pos->z;
#ifdef RE4_PSP
    if (this == &SatMgr && type == 0 && !glue_scope_profile && glue_sat_cache) {
        const u32 hash = satCoordBits(top.x) * 0x9E3779B1u + satCoordBits(top.z) * 0x85EBCA6Bu +
                         satCoordBits(top.y) * 0xC2B2AE35u + satCoordBits(bottom.y) + (u32)mask;
        SatFloorResult& entry = satFloorResults[(hash ^ (hash >> 16)) & 127];
        const u32 revision = gSatCollisionRevision;
        if (entry.revision == revision && entry.top.x == top.x && entry.top.y == top.y &&
            entry.top.z == top.z && entry.bottomY == bottom.y && entry.mask == mask) {
            SEck = type;
            if (entry.normal && ppNorm) *ppNorm = entry.normal;
            ++gSatFloorCacheHits;
            return entry.height;
        }
        ++gSatFloorCacheMisses;
        Vec* normal = 0;
        const int found = hitCheck2(&top, &bottom, &hit, &normal, 0x40, mask);
        if (found && ppNorm) *ppNorm = normal;
        entry.revision = revision;
        // hitCheck2 may mutate bottom, so cache the original lower limit.
        entry.top = top;
        entry.bottomY = pos->y - below_limit;
        entry.mask = mask;
        entry.height = found ? hit.y : -100000.0f;
        entry.normal = normal;
        return entry.height;
    }
#endif
    if (hitCheck2(&top, &bottom, &hit, ppNorm, 0x40, mask) == 0) {
        return -100000.0f;
    }
    return hit.y;
}

// cManager log hook: warnings through pLog.
void cSatMgr::log(const char* pStr, ...)
{
    va_list ap;

    va_start(ap, pStr);
    pLog->vwarn(0, 0, pStr, ap);
}

// Marks polygon `no` as already tested in this query (polyBit, 0x2000 polygons).
void polyBitSet(u32 pno)
{
    polyBit[pno >> 3] |= 1 << (pno & 7);
}

// Non-zero when polygon `no` was already tested in this query.
int polyBitCk(u32 pno)
{
    return polyBit[pno >> 3] & (1 << (pno & 7));
}

// XZ segment a-b against segment c-d.
static inline int lineCross(Vec* a, Vec* b, Vec* c, Vec* d)
{
    f32 denom = (b->x - a->x) * (d->z - c->z) - (b->z - a->z) * (d->x - c->x);
    f32 ax;
    f32 az;
    f32 t;
    f32 s;

    if (denom == 0.0f) {
        return 0;
    }
    ax = a->x - c->x;
    az = a->z - c->z;
    t = az * (d->x - c->x) - ax * (d->z - c->z);
    if (t < 0.0f) {
        if (denom >= 0.0f) {
            return 0;
        }
        if (t < denom) {
            return 0;
        }
    } else {
        if (denom < 0.0f) {
            return 0;
        }
        if (t > denom) {
            return 0;
        }
    }
    s = az * (b->x - a->x) - ax * (b->z - a->z);
    if (s < 0.0f) {
        if (denom >= 0.0f) {
            return 0;
        }
        if (s < denom) {
            return 0;
        }
    } else {
        if (denom < 0.0f) {
            return 0;
        }
        if (s > denom) {
            return 0;
        }
    }
    return 1;
}

// Sphere of radius r sweeping from a to b against the block's XZ box (expanded by r).
// The height levels of a piece that a moving sphere can touch
static const f32 SAT_LEVEL_SLACK = 50.0f;
static inline void satSweepLevels(const cSat* sat, const Vec* from, const Vec* to, f32 radius, u32* low, u32* high)
{
    const bool up = from->y < to->y;
    *low = sat->heightLevel((up ? from->y : to->y) - radius - SAT_LEVEL_SLACK);
    *high = sat->heightLevel((up ? to->y : from->y) + radius + SAT_LEVEL_SLACK);
}

struct SatSphereSweep {
    Vec* from;
    Vec* to;
    f32 radius;
    f32 minX, maxX, minZ, maxZ;

    void refresh()
    {
        const f32 cx = (from->x + to->x) * 0.5f;
        const f32 cz = (from->z + to->z) * 0.5f;
        const f32 hx = fabsf(from->x - to->x) * 0.5f + radius;
        const f32 hz = fabsf(from->z - to->z) * 0.5f + radius;
        minX = cx - hx;
        maxX = cx + hx;
        minZ = cz - hz;
        maxZ = cz + hz;
    }
};

#ifdef RE4_PSP
static cSat* staticSatRoom;
static const MeSatBatch* satCandidates;
static cSatBlock* satFlatBlock[SAT_BATCH_NODES];
static unsigned satFlatCount;
static int satBuiltRoom, satGeometryDirty;
static bool satCandidatesReady;
static int satLastRegion = -1;
static u32 satBatches, satCovered, satFallback, satEscaped, satFrames;
extern "C" void glue_log(const char*, ...);

void SatSetStaticRoom(cSat* room)
{
    satCollisionChanged();
    staticSatRoom = room;
    satCandidates = 0;
    satFlatCount = 0;
    satBuiltRoom = satGeometryDirty = 0;
    satCandidatesReady = false;
    satLastRegion = -1;
}

// Keep the original depth-first order. end is where the recursive walk resumes
// if a block misses, including all of that block's children.
static bool satFlatten(MeSatBatch* batch, cSatBlock* block, unsigned depth)
{
    if (depth == 32) return false;
    for (; block; block = block->m_pList) {
        if (satFlatCount == SAT_BATCH_NODES) return false;
        const unsigned i = satFlatCount++;
        satFlatBlock[i] = block;
        MeSatNode& node = batch->node[i];
        node.bounds.minX = block->min.x - block->m_Size.x;
        node.bounds.maxX = block->min.x + block->m_Size.x;
        node.bounds.minZ = block->min.z - block->m_Size.z;
        node.bounds.maxZ = block->min.z + block->m_Size.z;
        if ((block->m_Flag & 1) && !satFlatten(batch, (cSatBlock*) block->idx, depth + 1)) return false;
        node.end = satFlatCount;
    }
    return true;
}

static void satAddRegion(MeSatBounds* regions, unsigned& count, const Vec& pos)
{
    if (count == SAT_BATCH_REGIONS) return;
    Vec local;
    PSMTXMultVec(staticSatRoom->imat, &pos, &local);
    if (!(fabsf(local.x) < 10000000.0f && fabsf(local.z) < 10000000.0f)) return;
    const f32 cx = (int)(local.x * (1.0f / 2048.0f)) * 2048.0f;
    const f32 cz = (int)(local.z * (1.0f / 2048.0f)) * 2048.0f;
    MeSatBounds region = {cx - 3072.0f, cx + 3072.0f, cz - 3072.0f, cz + 3072.0f};
    for (unsigned i = 0; i < count; ++i) {
        if (regions[i].minX == region.minX && regions[i].minZ == region.minZ) return;
    }
    regions[count++] = region;
}

void SatPrepareCandidates()
{
    if (!staticSatRoom || !staticSatRoom->isAlive() || !pPL) return;
    MeSatBatch* batch = me_sat_begin();
    if (!batch) return;
    if (!satBuiltRoom) {
        satBuiltRoom = 1;
        if (!satFlatten(batch, staticSatRoom->block_p, 0)) satFlatCount = 0;
        batch->nodeCount = satFlatCount;
        satGeometryDirty = 1;
    }
    if (!satFlatCount) return;

    if (++satFrames == 120) {
        glue_log("mesat: %u batches, %u sweeps covered, %u fallback, %u left region\n",
                 satBatches, satCovered, satFallback, satEscaped);
        satFrames = satBatches = satCovered = satFallback = satEscaped = 0;
    }
    // Refresh prediction periodically. Every actual sweep independently
    // checks containment, so a fast mover can always take the regular walk.
    if (satCandidates && (pG->Frame_cnt & 7)) return;

    MeSatBounds regions[SAT_BATCH_REGIONS];
    unsigned count = 0;
    satAddRegion(regions, count, pPL->pos);
    if (pSUB) satAddRegion(regions, count, pSUB->pos);
    if (!SpfFlagChk(pG, SPF_EM)) {
        for (cEm* em = EmMgr.getActiveWork(); em && count < SAT_BATCH_REGIONS; em = EmMgr.getNext(em)) {
            if (em->isAlive() && em->id >= 0x10 && em->id <= 0x20 && (em->atari.m_flag & 0x100)) {
                satAddRegion(regions, count, em->pos);
            }
        }
    }

    bool changed = !satCandidates || count != batch->regionCount;
    for (unsigned i = 0; i < count && !changed; ++i) {
        changed = regions[i].minX != batch->region[i].minX || regions[i].minZ != batch->region[i].minZ;
    }
    if (!changed) return;
    // The main CPU no longer consults an older table once its input is replaced.
    satCandidates = 0;
    satCandidatesReady = false;
    satLastRegion = -1;
    batch->regionCount = count;
    for (unsigned i = 0; i < count; ++i) batch->region[i] = regions[i];
    if (me_sat_submit(batch, satGeometryDirty)) {
        satCandidates = batch;
        satGeometryDirty = 0;
        ++satBatches;
    }
}

static bool satContains(const MeSatBounds& b, const SatSphereSweep& sweep)
{
    return sweep.minX >= b.minX && sweep.maxX <= b.maxX &&
           sweep.minZ >= b.minZ && sweep.maxZ <= b.maxZ;
}

static int satSweepRegion(const SatSphereSweep& sweep)
{
    if (!satCandidates) return -1;
    if (!satCandidatesReady) {
        if (!me_sat_ready(satCandidates)) return -1;
        satCandidatesReady = true;
    }
    if (satLastRegion >= 0 && satContains(satCandidates->region[satLastRegion], sweep)) return satLastRegion;
    for (unsigned i = 0; i < satCandidates->regionCount; ++i) {
        if (satContains(satCandidates->region[i], sweep)) {
            satLastRegion = i;
            return i;
        }
    }
    return -1;
}
#endif

static int sphereBlockOverlap(const cSatBlock& block, const SatSphereSweep& sweep)
{
    Vec* pos0 = sweep.from;
    Vec* pos1 = sweep.to;
    const f32 radius = sweep.radius;
    const Vec& min = block.min;
    const Vec& m_Size = block.m_Size;
    Vec c0;
    Vec c1;
    f32 x0 = min.x;
    f32 z0 = min.z;
    f32 x1;
    f32 z1;

    if (x0 + m_Size.x < sweep.minX) {
        return 0;
    }
    if (x0 - m_Size.x > sweep.maxX) {
        return 0;
    }
    if (z0 + m_Size.z < sweep.minZ) {
        return 0;
    }
    if (z0 - m_Size.z > sweep.maxZ) {
        return 0;
    }
    if (!(pos0->x < x0 - radius || pos0->x > x0 + m_Size.x + radius || pos0->z < z0 - radius || pos0->z > z0 + m_Size.z + radius)) {
        return 1;
    }
    if (!(pos1->x < x0 - radius || pos1->x > x0 + m_Size.x + radius || pos1->z < z0 - radius || pos1->z > z0 + m_Size.z + radius)) {
        return 1;
    }
    x1 = x0 + m_Size.x + radius;
    z1 = z0 + m_Size.z + radius;
    c0.x = x0;
    c0.y = 0.0f;
    c0.z = z0;
    c1.x = x1;
    c1.y = 0.0f;
    c1.z = z0;
    if (lineCross(pos0, pos1, &c0, &c1)) {
        return 1;
    }
    c0.z = c1.z = z1;
    if (lineCross(pos0, pos1, &c0, &c1)) {
        return 1;
    }
    c0.z = z0;
    c1.x = x0;
    if (lineCross(pos0, pos1, &c0, &c1)) {
        return 1;
    }
    c1.x = c0.x = x1;
    if (lineCross(pos0, pos1, &c0, &c1)) {
        return 1;
    }
    return 0;
}

int cSatBlock::hitCheckSphere(Vec* pos0, Vec* pos1, f32 radius)
{
    SatSphereSweep sweep = {pos0, pos1, radius};
    sweep.refresh();
    return sphereBlockOverlap(*this, sweep);
}

// The room scenario collision manager (SatMgr): a pool of cSat pieces.
cSatMgr::cSatMgr() : cManager<cSat>(sizeof(cSat), 2)
{
    setName("cSatMgr");
}

// The effect collision manager (EatMgr): the pieces bullets, thrown objects and effects test.
cEatMgr::cEatMgr()
{
    setName("cEatMgr");
}

// Clears the 8 surface effect tables (AtEffInfo per attribute type): every effect pair set to
// "none" (0xD2), all types off.
void cEatMgr::initEffInfo()
{
    int i;

    for (i = 0; i < 8; i++) {
        memclr_asm(&effInfo[i], sizeof(AtEffInfo));
        effInfo[i].eff0[0] = 0xD2;
        effInfo[i].eff13[0] = 0xD2;
        effInfo[i].eff16[0] = 0xD2;
        effInfo[i].eff17[0] = 0xD2;
        effInfo[i].effGun[0] = 0xD2;
        effInfo[i].eff5[0] = 0xD2;
        effInfo[i].eff6[0] = 0xD2;
        effInfo[i].eff0D[0] = 0xD2;
        useFlag[i] = 0;
    }
}

// Register the effect ids of one type; pairs left at the (0xD2, 1) default are not copied.
void cEatMgr::registEffInfo(int type, AtEffInfo* pEi)
{
    useFlag[type] = 1;
    effInfo[type].flag = pEi->flag;
    if (pEi->eff0[0] != 0xD2 || pEi->eff0[1] == 1) {
        effInfo[type].eff0[0] = pEi->eff0[0];
        effInfo[type].eff0[1] = pEi->eff0[1];
    }
    if (pEi->eff13[0] != 0xD2 || pEi->eff0[1] == 1) {
        effInfo[type].eff13[0] = pEi->eff13[0];
        effInfo[type].eff13[1] = pEi->eff13[1];
    }
    if (pEi->eff16[0] != 0xD2 || pEi->eff0[1] == 1) {
        effInfo[type].eff16[0] = pEi->eff16[0];
        effInfo[type].eff16[1] = pEi->eff16[1];
    }
    if (pEi->eff17[0] != 0xD2 || pEi->eff0[1] == 1) {
        effInfo[type].eff17[0] = pEi->eff17[0];
        effInfo[type].eff17[1] = pEi->eff17[1];
    }
    if (pEi->effGun[0] != 0xD2 || pEi->eff0[1] == 1) {
        effInfo[type].effGun[0] = pEi->effGun[0];
        effInfo[type].effGun[1] = pEi->effGun[1];
    }
    if (pEi->eff5[0] != 0xD2 || pEi->eff0[1] == 1) {
        effInfo[type].eff5[0] = pEi->eff5[0];
        effInfo[type].eff5[1] = pEi->eff5[1];
    }
    if (pEi->eff6[0] != 0xD2 || pEi->eff0[1] == 1) {
        effInfo[type].eff6[0] = pEi->eff6[0];
        effInfo[type].eff6[1] = pEi->eff6[1];
    }
    if (pEi->eff0D[0] != 0xD2 || pEi->eff0[1] == 1) {
        effInfo[type].eff0D[0] = pEi->eff0D[0];
        effInfo[type].eff0D[1] = pEi->eff0D[1];
    }
}

// The surface effect table of attribute type `type` (bullet hit sparks, footsteps, splashes);
// NULL when the room registered none.
AtEffInfo* cEatMgr::getEffInfo(int type)
{
    if (useFlag[type] != 0) {
        return &effInfo[type];
    }
    return 0;
}

// cManager log hook: warnings through pLog.
void cEatMgr::log(const char* pStr, ...)
{
    va_list ap;

    va_start(ap, pStr);
    pLog->vwarn(0, 0, pStr, ap);
}

// Creates a collision piece from SAT file data (a multi-SAT header selects entry `type`) placed
// at pos / rot; NULL when the pool is full.
cSat* cSatMgr::create(void* data, int flag, Vec* pos, Vec* rot, u8 type)
{
    cSat* sat = cManager<cSat>::create();
    cSatHeader* hdr = (cSatHeader*) data;

    if (!VALID_PTR(sat)) {
        return 0;
    }
    sat->x5C = 0;
    if (hdr->m_Version != 0xFF && (hdr->m_Version & 0x80)) {
        data = hdr->getSat(type);
    }
    sat->init((cSatFile*) data, pos ? pos : (Vec*) &vecZero, rot ? rot : (Vec*) &vecZero);
    return sat;
}

// Creates a collision piece from a quad: a floor slab (flag 0x200), a closed box of height h
// (flag 0x100) or open side walls (else), all with attribute `attr`; the built file is freed
// with the piece (m_Flag bit1).
cSat* cSatMgr::create(Vec* pPos, Vec* pAng, Vec* pVec, f32 height, u32 attr, u32 flag)
{
    cSatFile* f;
    cSat* sat;

    if (flag & 0x200) {
        f = createFloorSat(pVec, height, attr);
    } else if (flag & 0x100) {
        f = createBoxSat(pVec, height, attr);
    } else {
        f = createSat(pVec, height, attr);
    }
    if (f == 0) {
        return 0;
    }
    sat = create(f, flag, pPos, pAng, 0);
    if (sat) {
        sat->m_Flag.on(cSat::FLAG_MEM);
    } else {
        Mem_free(f);
    }
    return sat;
}

static inline bool sphereLeafHasPolygons(const cSatBlock& block, int flag)
{
    const bool floors = block.m_nFloor || block.m_nSlope;
    const bool walls = block.m_nWall != 0;
    return flag & SAT_CK_FLOOR ? floors : flag & SAT_CK_WALL ? walls : floors || walls;
}

#ifdef RE4_PSP
static int sweepStaticCandidates(cSat* sat, SatSphereSweep& sweep, int region, int flag,
                                 Vec* normal, u32 reject, bool* edgeCandidate)
{
    const unsigned short* next = satCandidates->next[region];
    const MeSatBounds& bounds = satCandidates->region[region];
    const MeSatNode* nodes = satCandidates->node;
    int hit = 0;
    for (unsigned i = 0; i < satFlatCount;) {
        if (next) {
            i = next[i];
            if (i >= satFlatCount) break;
        }
        cSatBlock* block = satFlatBlock[i];
        const bool hasChildren = block->m_Flag & 1;
        if ((!hasChildren && !sphereLeafHasPolygons(*block, flag)) || !sphereBlockOverlap(*block, sweep)) {
            i = nodes[i].end;
            continue;
        }
        if (!hasChildren &&
            blkPolySphereCkCore(sat, block, sweep.from, sweep.to, sweep.radius, flag, normal, reject, edgeCandidate)) {
            hit = 1;
            sweep.refresh();
            // The search is still at the original position in preorder. Stop
            // skipping prefiltered nodes if a push escapes the covered region.
            if (next && !satContains(bounds, sweep)) {
                next = 0;
                ++satEscaped;
            }
        }
        ++i;
    }
    return hit;
}
#endif

// Sphere of radius r moving from oldPos to pos against every active piece; pos is pushed out
// of the polygons, nrm (when given) receives the last hit normal. Returns 1 on a hit.
int cSatMgr::polySphereCk(Vec* pos0, Vec* pos1, f32 radius, int flag, Vec* pNorm, int mask)
{
    return sweepSphere(pos0, pos1, radius, flag, pNorm, mask, 0);
}

int cSatMgr::sweepSphere(Vec* pos0, Vec* pos1, f32 radius, int flag, Vec* pNorm, int mask, bool* edgeCandidate)
{
    int ret;
    u32 idx = 0;
    u32 i;

    if (pG->debug_mode == 0x14) {
        Vec d;
        PSVECSubtract(pos0, pos1, &d);
        idx = (u32) (PSVECMag(&d) / 1000.0f);
        if (idx > 0x14) {
            idx = 0x13;
        }
        g_at2_total++;
        g_at2_cnt[idx]++;
        PPCMtpmc1(0);
        PPCMtpmc2(0);
        PPCMtpmc3(0);
        PPCMtpmc4(0);
        PPCMtmmcr1(0x78000000);
        PPCMtmmcr0(0x42);
    }
    const u32 reject = At_line_reject_mask(flag, mask);
    ret = 0;
    for (i = 0; i < nArray; i++) {
        cSat* sat = fastAt(i);
        if (sat->isAlive()) {
            Vec lo;
            Vec lp;
            cSatBlock* blk = sat->block_p;
            PSMTXMultVec(sat->imat, pos0, &lo);
            PSMTXMultVec(sat->imat, pos1, &lp);
            // PSP port: sweep box misses the piece's box -> no polygon can be hit (2x radius + 10 mm slack)
            if (!sat->boxMayHit(&lo, &lp, radius * 2.0f + 10.0f)) {
                continue;
            }
            memclr_asm(polyBit, (sat->polygon_num + 7) / 8);
            SatSphereSweep sweep = {&lo, &lp, radius};
            sweep.refresh();
            int hit;
#ifdef RE4_PSP
            const int region = sat == staticSatRoom ? satSweepRegion(sweep) : -1;
            if (region >= 0) {
                ++satCovered;
                hit = sweepStaticCandidates(sat, sweep, region, flag, pNorm, reject, edgeCandidate);
            } else
#endif
            {
#ifdef RE4_PSP
                if (sat == staticSatRoom && satCandidates) ++satFallback;
#endif
                hit = blkPolySphereCk(sat, blk, sweep, flag, pNorm, reject, edgeCandidate);
            }
            if (hit) {
                PSMTXMultVec(sat->mat, &lp, pos1);
                if (pNorm) {
                    PSMTXMultVecSR(sat->mat, pNorm, pNorm);
                }
                ret = 1;
            }
        }
    }
    if (pG->debug_mode == 0x14) {
        PPCMtmmcr0(0);
        PPCMtmmcr1(0);
        g_at2_cyc[idx] += PPCMfpmc1() / 1000;
        g_at2_total_cyc += PPCMfpmc1() / 1000;
    }
    return ret;
}

// Swept sphere through the block chain: recurses into child blocks (m_Flag bit0) whose box the
// sweep overlaps, tests the polygons of leaf blocks; pos1 is pushed out of every hit polygon.
// 1 when anything was hit.
static int blkPolySphereCk(cSat* pAt, cSatBlock* pBlock, SatSphereSweep& sweep, int flag, Vec* pNorm, u32 reject, bool* edgeCandidate)
{
    int ret = 0;
    for (; pBlock; pBlock = pBlock->m_pList) {
        const bool hasChildren = pBlock->m_Flag & 1;
        if (!hasChildren && !sphereLeafHasPolygons(*pBlock, flag)) {
            continue;
        }
        if (!sphereBlockOverlap(*pBlock, sweep)) {
            continue;
        }
        if (hasChildren) {
            ret |= blkPolySphereCk(pAt, (cSatBlock*) pBlock->idx, sweep, flag, pNorm, reject, edgeCandidate);
        } else if (blkPolySphereCkCore(pAt, pBlock, sweep.from, sweep.to, sweep.radius, flag, pNorm, reject, edgeCandidate)) {
            // A polygon may push the endpoint into a later block, including a sibling
            // of an ancestor. Update the shared projection before continuing the walk.
            sweep.refresh();
            ret = 1;
        }
    }
    return ret;
}

// Sphere test of one block's polygons: floors + slopes (flag 0x40), walls (flag 0x80) or all;
// every polygon is tested once per query (polyBit); a hit adjusts pos1 and returns the polygon's
// normal; Debug_flg[0] 0x08000000 highlights hit polygons.
static int blkPolySphereCkCore(cSat* pAt, cSatBlock* pBlock, Vec* pos0, Vec* pos1, f32 radius, int flag, Vec* pNorm, u32 reject, bool* edgeCandidate)
{
    int ret = 0;
    int start;
    int end;
    int i;
    u16* idx;

    if (flag & SAT_CK_FLOOR) {
        start = 0;
        end = pBlock->m_nFloor + pBlock->m_nSlope;
    } else if (flag & SAT_CK_WALL) {
        start = pBlock->m_nFloor + pBlock->m_nSlope;
        end = start + pBlock->m_nWall;
    } else {
        start = 0;
        end = pBlock->m_nFloor + pBlock->m_nSlope + pBlock->m_nWall;
    }
    u32 low, high;
    satSweepLevels(pAt, pos0, pos1, radius, &low, &high);
    idx = &pBlock->idx[start];
    for (i = start; i < end; i++, idx++) {
        u32 no = *idx;
        u8& tested = polyBit[no >> 3];
        u8 bit = 1u << (no & 7);
        if (tested & bit) {
            continue;
        }
        tested |= bit;
        const u32 levels = pAt->poly_p[no].levels;
        if ((levels & 0xFF) > high || levels >> 8 < low) {
            continue;
        }
        if (At_poly_sphere_ck_masked(pAt, &pAt->poly_p[no], pos0, pos1, radius, flag, reject, edgeCandidate)) {
            ret = 1;
            satSweepLevels(pAt, pos0, pos1, radius, &low, &high);
            if (pNorm) {
                *pNorm = pAt->norm_p[pAt->poly_p[no].m_Normal];
            }
            if (DbgFlagChk(pG, DBG_SAT_DISP)) {
                pAt->disp(no, 0x40FF0000, 1);
            }
        }
    }
    return ret;
}

// Line pos0 -> pos1 against every live piece: the nearest hit in *hit, its world normal in
// *nrm; returns the hit polygon's attribute word (0 = no hit). flag selects floors / walls,
// `mask` attribute bits to ignore.
int cSatMgr::hitCheck(Vec* pos0, Vec* pos1, Vec* pCross, Vec* pNorm, int flag, int mask)
{
    Vec* pn;
    int ret;

    ret = hitCheck2(pos0, pos1, pCross, &pn, flag, mask);
    if (pNorm && ret) {
        PSMTXMultVecSR(pBypassAt->mat, pn, pNorm);
    }
    return ret;
}

// Segment a-b against every active piece. The nearest hit goes to hit (world) and `ppNorm`
// receives the address of the hit polygon's normal in the piece's space; b is moved onto the
// piece's grid (mat * inv * b). Returns the attribute word of the hit polygon or 0.
int cSatMgr::hitCheck2(Vec* pos0, Vec* pos1, Vec* pCross, Vec** ppNorm, int flag, int mask)
{
    Vec cur;
    Vec la;
    Vec lb;
    Vec lcur;
    Vec* pn;
    int ret = 0;
    u32 i;

    // stored through a struct view: keeps the `cur = *b` loads below the store like the original
    ((SEckView*) &SEck)->v = type;
    cur = *pos1;
    for (i = 0; i < nArray; i++) {
        cSat* sat = fastAt(i);
        if (sat->isAlive()) {
            int r;
            PSMTXMultVec(sat->imat, pos0, &la);
            PSMTXMultVec(sat->imat, pos1, &lb);
            // PSP port: a hit lies on segment la-lb inside a polygon, so inside the piece's box (10 mm slack)
            if (!sat->boxMayHit(&la, &lb, 10.0f)) {
                continue;
            }
            memclr_asm(polyBit, (sat->polygon_num >> 3) + 1);
            // Before the first hit, cur is still the input endpoint.
            if (!ret) {
                lcur = lb;
            } else {
                PSMTXMultVec(sat->imat, &cur, &lcur);
            }
            r = satLineCk(sat, la, lb, flag, mask, &lcur, &pn, false);
            if (r) {
                PSMTXMultVec(sat->mat, &lb, pos1);
                ret = r;
                PSMTXMultVec(sat->mat, &lcur, &cur);
                pBypassAt = sat;
            }
        }
    }
    if (pCross) {
        *pCross = cur;
    }
    if (ret && ppNorm) {
        *ppNorm = pn;
    }
    return ret;
}

bool cSatMgr::lineBlocked(Vec* from, Vec* to, int flag, int mask)
{
    SEck = type;
    for (u32 i = 0; i < nArray; ++i) {
        cSat* sat = fastAt(i);
        if (!sat->isAlive()) {
            continue;
        }
        Vec localFrom;
        Vec localTo;
        PSMTXMultVec(sat->imat, from, &localFrom);
        PSMTXMultVec(sat->imat, to, &localTo);
        if (!sat->boxMayHit(&localFrom, &localTo, 10.0f)) {
            continue;
        }
        memclr_asm(polyBit, (sat->polygon_num >> 3) + 1);
        // Up to the first accepted hit, the full query's incumbent is localTo.
        Vec hit = localTo;
        if (satLineCk(sat, localFrom, localTo, flag, mask, &hit, 0, true)) {
            return true;
        }
    }
    return false;
}

// One segment query in a piece's space.
struct SatLine : AtLine {
    cSat* sat;
    f32 midX, midZ;      // the segment's centre, half its extent and the absolute value of that
    f32 halfX, halfZ;
    f32 absX, absZ;
    u32 low, high;       // the height levels it passes
    f32 best;            // squared distance of `hit`
    Vec* hit;            // the nearest hit so far; at first the end of the range that counts
    Vec* normal;
    int flag;
    bool stopAtHit;

    void setBest(f32 squared)
    {
        best = squared;
        reach = sqrtf(squared) * 1.001f + 10.0f;
    }
};

// The segment against a block's box in XZ.
static inline bool satLineMeetsBlock(const SatLine& line, const cSatBlock* block)
{
    const f32 sizeX = block->m_Size.x, sizeZ = block->m_Size.z;
    const f32 x = line.midX - block->min.x - sizeX * 0.5f;
    if (fabsf(x) > line.absX + sizeX * 0.5f) {
        return false;
    }
    const f32 z = line.midZ - block->min.z - sizeZ * 0.5f;
    if (fabsf(z) > line.absZ + sizeZ * 0.5f) {
        return false;
    }
    return !(fabsf(x * line.halfZ - z * line.halfX) > (sizeX * line.absZ + sizeZ * line.absX) * 0.5f);
}

// The triangles of one leaf (floors or walls as the query's flag says), each once per query. The attribute word of the
// last one that was nearer than all before, or 0.
static inline int satLineLeaf(SatLine& line, const cSatBlock* block)
{
    cSat* sat = line.sat;
    const int floors = block->m_nFloor + block->m_nSlope;
    const u16* no = block->idx;
    const u16* end = no + floors + block->m_nWall;
    int ret = 0;

    if (line.flag & SAT_CK_FLOOR) {
        end = no + floors;
    } else if (line.flag & SAT_CK_WALL) {
        no += floors;
    }
    for (; no < end; no++) {
        const u32 bit = 1 << (*no & 7);
        u8& tested = polyBit[*no >> 3];
        if (tested & bit) {
            continue;
        }
        tested |= bit;
        const SAT_POLY* poly = &sat->poly_p[*no];
        // Four of five triangles in a tower are on another floor
        if ((poly->levels & 0xFF) > line.high || poly->levels >> 8 < line.low) {
            continue;
        }
        Vec h;
        const u32 attr = atLineTriangle(sat, poly, line, &h);
        if (attr) {
            const f32 x = h.x - line.from.x, y = h.y - line.from.y, z = h.z - line.from.z;
            const f32 distance = x * x + y * y + z * z;
            if (distance < line.best) {
                ret = attr;
                if (line.stopAtHit) {
                    return ret;
                }
                *line.hit = h;
                line.normal = &sat->norm_p[poly->m_Normal];
                line.setBest(distance);
            }
        }
    }
    return ret;
}

static int satLineWalk(SatLine& line, const cSatBlock* block)
{
    int ret = 0;
    for (; block; block = block->m_pList) {
        if (!satLineMeetsBlock(line, block)) {
            continue;
        }
        const int result = block->m_Flag & 1 ? satLineWalk(line, (const cSatBlock*) block->idx) : satLineLeaf(line, block);
        if (result) {
            if (line.stopAtHit) {
                return result;
            }
            ret = result;
        }
    }
    return ret;
}

// Segment against one piece, in its space. *hit is the end of the range that counts and becomes the nearest hit.
static int satLineCk(cSat* sat, const Vec& from, const Vec& to, int flag, int mask, Vec* hit, Vec** normal, bool stopAtHit)
{
    SatLine line;

    line.sat = sat;
    line.from = from;
    line.to = to;
    line.dir.x = to.x - from.x;
    line.dir.y = to.y - from.y;
    line.dir.z = to.z - from.z;
    line.length = sqrtf(line.dir.x * line.dir.x + line.dir.y * line.dir.y + line.dir.z * line.dir.z);
    line.reject = At_line_reject_mask(flag, mask);
    line.midX = (from.x + to.x) * 0.5f;
    line.midZ = (from.z + to.z) * 0.5f;
    line.halfX = from.x - line.midX;
    line.halfZ = from.z - line.midZ;
    line.absX = fabsf(line.halfX);
    line.absZ = fabsf(line.halfZ);
    line.low = sat->heightLevel((from.y < to.y ? from.y : to.y) - SAT_LEVEL_SLACK);
    line.high = sat->heightLevel((from.y < to.y ? to.y : from.y) + SAT_LEVEL_SLACK);
    line.hit = hit;
    line.flag = flag;
    line.stopAtHit = stopAtHit;
    line.setBest((hit->x - from.x) * (hit->x - from.x) + (hit->y - from.y) * (hit->y - from.y) +
                 (hit->z - from.z) * (hit->z - from.z));
    const int ret = satLineWalk(line, sat->block_p);
    if (ret && normal) {
        *normal = line.normal;
    }
    return ret;
}

// Releases a piece (freeing a file built by create(poly)); an invalid pointer is an error.
void cSatMgr::destroy(cSat* p)
{
#ifdef RE4_PSP
    if (p && p == staticSatRoom) SatSetStaticRoom(0);
#endif
    if (!VALID_PTR(p)) {
        pLog->err(0, 0, "cSatMgr::destroy() PTR ERR 0x%08x", p);
        return;
    }
#ifdef RE4_PSP
    if (this == &SatMgr) satCollisionChanged();
#endif
    if (p->m_Flag.check(cSat::FLAG_MEM)) {
        Mem_free(p->pFile);
    }
    cManager<cSat>::destroy(p);
}

// cManager hook: constructs a fresh cSat in the pool slot.
int cSatMgr::construct(cSat* pSat, u32 id)
{
    // the alive flag before, the active flag after the constructor: keeps the vptr store last
    pSat->be_flag = 1;
    new (pSat) cSat();
    pSat->m_Flag.reset();
    return 1;
}

// Debug draw: flag low nibble selects the polygon group, bits 24-31 an attribute bit to highlight.
void cSatMgr::disp(int mode)
{
    u32 i;
    u32 sel;

    GXSetLineWidth(6, 0);
    sel = (mode >> 8) & 0xFF0000;
    for (i = 0; i < nArray; i++) {
        cSat* sat = fastAt(i);
        int s;
        int e;
        int j;
        if (!VALID_PTR(sat)) {
            continue;
        }
        if (!sat->isAlive()) {
            continue;
        }
        s = 0;
        e = 0;
        switch ((u32) mode & 0xF) {
        case 0:
            s = 0;
            e = sat->polygon_num;
            break;
        case 1:
            s = 0;
            e = sat->floor_num;
            break;
        case 2:
            s = sat->floor_num;
            e = s + sat->slope_num;
            break;
        case 3:
            s = sat->polygon_num - sat->wall_num;
            e = sat->polygon_num;
            break;
        }
        for (j = s; j < e; j++) {
            SAT_POLY* poly = (SAT_POLY*) (j * sizeof(SAT_POLY) + (u32) sat->poly_p);
            u32 attr = poly->m_Status & 0xFFFFFF;
            u32 color;
            int z;
            if (attr != 0) {
                color = attr | 0x40000000;
                if (sel != 0) {
                    color = 0;
                    if (attr & (1 << sel)) {
                        color = 0x80808080;
                    }
                }
                z = 1;
            } else {
                color = 0xA0A0A0A0;
                if (sel == 0) {
                    color = 0xFFFFFFFF;
                }
                z = 0;
            }
            sat->disp(j, color, z);
        }
    }
}

// Binds the piece to SAT file `f` (table pointers via operator=), places it and links the block
// tree; m_Flag bit2 (active) set.
void cSat::init(cSatFile* pSf, Vec* pos, Vec* ang)
{
    if (!VALID_PTR(pSf)) {
        pLog->err(0, 0, "cSat::init() PTR ERR %08X", pSf);
        return;
    }
    if (!pSf->dataCheck()) {
        pLog->err(0, 0, "ATARI DATA ERROR 0x%08x", pSf);
    }
    m_Flag.reset();
    m_Flag.set(FLAG_ENABLE);
    *this = pSf;
    setCoord(pos, ang);
    blockInit(block_p);
}

void cSat::setEnable()
{
#ifdef RE4_PSP
    if (!isEnable()) satPieceChanged(this);
#endif
    m_Flag.on(FLAG_ENABLE);
}

void cSat::setDisable()
{
#ifdef RE4_PSP
    if (isEnable()) satPieceChanged(this);
#endif
    m_Flag.off(FLAG_ENABLE);
}

// Places the piece: mat from rot / pos and its inverse for world -> local queries.
void cSat::setCoord(Vec* pos, Vec* ang)
{
    RotMatrix(mat, ang);
    TransMatrix(mat, pos);
    PSMTXInverse(mat, imat);
#ifdef RE4_PSP
    if (isEnable()) satPieceChanged(this);
#endif
}

// Places the piece with a full matrix (and its inverse).
void cSat::setMatrix(Mtx mat0)
{
    memcpy(mat, mat0, sizeof(Mtx));
    PSMTXInverse(mat, imat);
#ifdef RE4_PSP
    if (isEnable()) satPieceChanged(this);
#endif
}

cSat& cSat::operator=(cSatFile* f)
{
    Vec* v;
#ifdef RE4_PSP
    satPieceChanged(this);
#endif

    vertex_num = f->m_nVertex;
    polygon_num = f->m_nPolygon;
    normal_num = f->m_nNormal;
    edge_num = f->m_nEdge;
    floor_num = f->m_nFloor;
    slope_num = f->m_nSlope;
    wall_num = f->m_nWall;
    bb_num = f->m_nBlock;
    v = f->getVertexPtr();
    pFile = f;
    x5C = 0;
    vtx = v;
    norm_p = v + vertex_num;
    edge_p = norm_p + normal_num;
    poly_p = (SAT_POLY*) (edge_p + edge_num);
    block_p = (cSatBlock*) (poly_p + polygon_num);
    bmin[0] = bmin[1] = bmin[2] = 1e30f;
    bmax[0] = bmax[1] = bmax[2] = -1e30f;
    for (u32 i = 0; i < vertex_num; i++) {
        const f32* p = &vtx[i].x;
        for (int k = 0; k < 3; k++) {
            if (p[k] < bmin[k]) bmin[k] = p[k];
            if (p[k] > bmax[k]) bmax[k] = p[k];
        }
    }
    levelScale = 255.0f / (bmax[1] - bmin[1] + 1.0f);
    for (u32 i = 0; i < polygon_num; i++) {
        const u16* no = poly_p[i].v;
        const f32 a = vtx[no[0]].y, b = vtx[no[1]].y, c = vtx[no[2]].y;
        const f32 low = a < b ? a : b, high = a < b ? b : a;
        poly_p[i].levels = heightLevel(low < c ? low : c) | heightLevel(high > c ? high : c) << 8;
    }
    return *this;
}

// Turn the relative block links of the file into pointers (once).
void cSat::blockInit(cSatBlock* pBlock)
{
    if (!VALID_PTR(pBlock)) {
        pLog->err(0, 0, "cSat::blockInit() INVALID PTR 0x%08x", pBlock);
        return;
    }
    if (VALID_PTR(pBlock->m_pList)) {
        return;
    }
    do {
        if (pBlock->m_Flag & 1) {
            blockInit((cSatBlock*) pBlock->idx);
        }
        {
            u32 ofs = (u32) pBlock->m_pList;
            if (ofs != 0) {
                cSatBlock* p = (cSatBlock*) ((u8*) pBlock + ofs);
                if (p != 0 && !VALID_PTR(p)) {
                    pLog->err(0, 0, "cSat::blockInit() INVALID PTR 0x%08x ( %08x )", p, ofs);
                    return;
                }
                pBlock->m_pList = p;
            }
        }
        pBlock = pBlock->m_pList;
    } while (pBlock);
}

// Debug draw of polygon `no`: outline (zupd bits 0-1 == 0, edges flagged in e[0] bits 13-15
// in grey) or filled (== 1), plus the face normal (white when it faces the camera).
void cSat::disp(int poly_num, u32 col, int mode)
{
    Vec p[3];
    Mtx m;
    Vec n;
    Vec w;
    SAT_POLY* pt = poly_p;
    Vec* vt = vtx;
    u16 i;

    PSMTXConcat(pG->Camera.v_mat, mat, m);
    for (i = 0; i < 3; i++) {
        SAT_POLY* pl = (SAT_POLY*) (poly_num * sizeof(SAT_POLY) + (u32) pt);
        Vec* v = (Vec*) (*(u16*) (i * 2 + (u32) pl) * sizeof(Vec) + (u32) vt);
        p[i].x = v->x;
        p[i].y = v->y;
        p[i].z = v->z;
    }
    switch (mode & 3) {
    case 0: {
        SAT_POLY* pl = (SAT_POLY*) (poly_num * sizeof(SAT_POLY) + (u32) pt);
        Draw_line3d_local(&p[0], &p[1], m, (pl->e[0] & 0x2000) ? 0x80808080 : col, 0);
        Draw_line3d_local(&p[1], &p[2], m, (pl->e[0] & 0x4000) ? 0x80808080 : col, 0);
        Draw_line3d_local(&p[0], &p[2], m, (pl->e[0] & 0x8000) ? 0x80808080 : col, 0);
        break;
    }
    case 1:
        Draw_poly_local(p, m, col, 1);
        break;
    }
    PSVECAdd(&p[0], &p[1], &p[0]);
    col = 0xFF;
    PSVECAdd(&p[0], &p[2], &p[0]);
    PSVECScale(&p[0], &p[0], 1.0f / 3.0f);
    {
        SAT_POLY* pl = (SAT_POLY*) (poly_num * sizeof(SAT_POLY) + (u32) poly_p);
        n.x = norm_p[pl->m_Normal].x;
        n.y = norm_p[pl->m_Normal].y;
        n.z = norm_p[pl->m_Normal].z;
    }
    PSVECScale(&n, &p[1], 100.0f);
    PSVECAdd(&p[0], &p[1], &p[1]);
    PSMTXMultVec(mat, &p[0], &w);
    PSVECSubtract(&w, &pG->Camera.param.Campos, &w);
    PSMTXMultVecSR(mat, &n, &n);
    if (PSVECDotProduct(&n, &w) > 0.0f) {
        col = 0xFFFFFFFF;
    }
    Draw_line3d_local(&p[0], &p[1], m, col, 0);
}

// The vertex table right after the file header.
Vec* cSatFile::getVertexPtr()
{
    return (Vec*) (this + 1);
}

// Sanity check: at most 0x1FFF polygons (the polyBit table size).
int cSatFile::dataCheck()
{
    return m_nPolygon <= 0x1FFF;
}

// SAT `no` of a multi-SAT archive (offset table after the header).
cSatFile* cSatHeader::getSat(int no)
{
    u32* tbl = ofs;

    return (cSatFile*) ((u8*) this + *(u32*) (no * 4 + (u32) tbl));
}

// The three builders below with precomputed normals were dead-stripped by the linker; their
// tables, strings and constant pools stayed in .rodata.
static cSatFile* createSat2(cSat* sat, Vec* v, u32 attr, f32 h)
{
    static const SAT_POLY poly0[8] = {
        { { 5, 4, 1 }, 0, { 0, 1, 2 } },
        { { 4, 0, 1 }, 0, { 3, 4, 5 } },
        { { 6, 7, 3 }, 1, { 6, 7, 8 } },
        { { 3, 2, 6 }, 1, { 9, 10, 11 } },
        { { 7, 5, 1 }, 2, { 12, 13, 14 } },
        { { 1, 3, 7 }, 2, { 15, 16, 17 } },
        { { 4, 6, 2 }, 3, { 18, 19, 20 } },
        { { 2, 0, 4 }, 3, { 21, 22, 23 } },
    };
    static const Vec norm0[6] = {
        { 0.0f, 0.0f, 1.0f }, { 0.0f, 0.0f, -1.0f }, { -1.0f, 0.0f, 0.0f },
        { 1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f },  { 0.0f, -1.0f, 0.0f },
    };
    cSatFile* f;
    Vec* vtx;
    Vec* nrm;
    u32 i;

    if (!VALID_PTR(sat)) {
        pLog->err(0, 0, "createSat() INVALID PTR %08X", sat);
        return 0;
    }
    f = (cSatFile*) MEM_ALLOC(0x298, 1, 13);
    if (h == 0.0f) {
        return 0;
    }
    vtx = (Vec*) (f + 1);
    nrm = &vtx[8];
    for (i = 0; i < 6; i++) {
        nrm[i].x = norm0[i].x * 1.1f;
        nrm[i].y = norm0[i].y * 0.1f;
        nrm[i].z = norm0[i].z * 2.2f;
    }
    memcpy(&nrm[6], poly0, sizeof(poly0));
    return f;
}

// Dead-stripped variant of createBoxSat with precomputed (scaled) normals; only its tables
// survive in .rodata.
static cSatFile* createBoxSat2(cSat* sat, Vec* v, u32 attr, f32 h)
{
    static const SAT_POLY poly0[12] = {
        { { 1, 0, 2 }, 4, { 0, 1, 2 } },
        { { 3, 1, 2 }, 4, { 3, 4, 5 } },
        { { 5, 4, 1 }, 0, { 6, 7, 8 } },
        { { 4, 0, 1 }, 0, { 9, 10, 11 } },
        { { 6, 7, 3 }, 1, { 12, 13, 14 } },
        { { 3, 2, 6 }, 1, { 15, 16, 17 } },
        { { 7, 5, 1 }, 2, { 18, 19, 20 } },
        { { 1, 3, 7 }, 2, { 21, 22, 23 } },
        { { 4, 6, 2 }, 3, { 24, 25, 26 } },
        { { 2, 0, 4 }, 3, { 27, 28, 29 } },
        { { 4, 5, 6 }, 5, { 30, 31, 32 } },
        { { 7, 6, 5 }, 5, { 33, 34, 35 } },
    };
    static const Vec norm0[6] = {
        { 0.0f, 0.0f, 1.0f }, { 0.0f, 0.0f, -1.0f }, { -1.0f, 0.0f, 0.0f },
        { 1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f },  { 0.0f, -1.0f, 0.0f },
    };
    cSatFile* f;
    Vec* vtx;
    Vec* nrm;
    u32 i;

    if (!VALID_PTR(sat)) {
        pLog->err(0, 0, "createSat() INVALID PTR %08X", sat);
        return 0;
    }
    f = (cSatFile*) MEM_ALLOC(0x398, 1, 13);
    if (h == 0.0f) {
        return 0;
    }
    vtx = (Vec*) (f + 1);
    nrm = &vtx[8];
    for (i = 0; i < 6; i++) {
        nrm[i].x = norm0[i].x * 1.1f;
        nrm[i].y = norm0[i].y * 0.1f;
        nrm[i].z = norm0[i].z * 2.2f;
    }
    memcpy(&nrm[6], poly0, sizeof(poly0));
    return f;
}

// Dead-stripped variant of createFloorSat; only its tables survive.
static cSatFile* createFloorSat2(cSat* sat, Vec* v, u32 attr, f32 h)
{
    static const SAT_POLY poly0[2] = {
        { { 1, 0, 2 }, 0, { 0, 1, 2 } },
        { { 3, 1, 2 }, 0, { 3, 4, 5 } },
    };
    static const Vec norm0[1] = {
        { 0.0f, 1.0f, 0.0f },
    };
    static int floor_check = 0;
    cSatFile* f;
    Vec* vtx;
    Vec* nrm;
    u32 i;

    if (!VALID_PTR(sat)) {
        pLog->err(0, 0, "createSat() INVALID PTR %08X", sat);
        return 0;
    }
    f = (cSatFile*) MEM_ALLOC(0xE8, 1, 13);
    if (h == 0.0f || floor_check) {
        return 0;
    }
    vtx = (Vec*) (f + 1);
    nrm = &vtx[4];
    for (i = 0; i < 1; i++) {
        nrm[i].x = norm0[i].x * 1.1f;
        nrm[i].y = norm0[i].y * 0.1f;
        nrm[i].z = norm0[i].z * 2.2f;
    }
    memcpy(&nrm[1], poly0, sizeof(poly0));
    return f;
}

// Wall piece over the 4-corner polygon v (closed side box of height h, no top/bottom).
cSatFile* createSat(Vec* v, f32 h, u32 attr)
{
    static const SAT_POLY poly0[8] = {
        { { 5, 2, 1 }, 0, { 0, 1, 2 } },
        { { 2, 5, 6 }, 0, { 3, 4, 5 } },
        { { 3, 4, 0 }, 1, { 6, 7, 8 } },
        { { 3, 7, 4 }, 1, { 9, 10, 11 } },
        { { 0, 4, 1 }, 2, { 12, 13, 14 } },
        { { 1, 4, 5 }, 2, { 15, 16, 17 } },
        { { 2, 7, 3 }, 3, { 18, 19, 20 } },
        { { 2, 6, 7 }, 3, { 21, 22, 23 } },
    };
    cSatFile* f;
    Vec* vtx;
    Vec* nrm;
    Vec* e;
    SAT_POLY* poly;
    cSatBlock* blk;
    const SAT_POLY* p;
    u32 i;

#line 2621 "D:/Bio4/Prog/atari.cpp"
    f = (cSatFile*) MEM_ALLOC(0x298, 1, 13);
    if (!VALID_PTR(f)) {
        pLog->err(0, 0, "createSat() memory alloc failed.");
        return 0;
    }
    f->m_Version = 0xFF;
    f->m_nVertex = 8;
    f->m_nNormal = 4;
    f->m_nEdge = 24;
    f->m_nPolygon = 8;
    f->m_nFloor = 0;
    f->m_nSlope = 0;
    f->m_nWall = 8;
    f->m_nBlock = 1;
    vtx = (Vec*) (f + 1);
    vtx[0] = v[0];
    vtx[1] = v[1];
    vtx[2] = v[2];
    vtx[3] = v[3];
    vtx[4] = v[0];
    vtx[4].y += h;
    vtx[5] = v[1];
    vtx[5].y += h;
    vtx[6] = v[2];
    vtx[6].y += h;
    vtx[7] = v[3];
    vtx[7].y += h;
    nrm = &vtx[8];
    for (i = 0; i < 4; i++) {
        Vec d0;
        Vec d1;
        Vec* v0;
        p = &poly0[i * 2];
        v0 = &vtx[p->v[0]];
        PSVECSubtract(&vtx[p->v[1]], v0, &d0);
        PSVECSubtract(&vtx[p->v[2]], v0, &d1);
        PSVECCrossProduct(&d0, &d1, &nrm[i]);
#line 2661 "D:/Bio4/Prog/atari.cpp"
        VECNormalize(&nrm[i], &nrm[i]);
    }
    e = &nrm[4];
    for (i = 0; i < 8; i++) {
        Vec* v1 = (Vec*) (poly0[i].v[1] * sizeof(Vec) + (u32) vtx);
        Vec* v0 = (Vec*) (poly0[i].v[0] * sizeof(Vec) + (u32) vtx);
        Vec* v2 = (Vec*) (poly0[i].v[2] * sizeof(Vec) + (u32) vtx);
        e->x = v1->x - v0->x;
        e->y = v1->y - v0->y;
        e->z = v1->z - v0->z;
        e++;
        e->x = v2->x - v1->x;
        e->y = v2->y - v1->y;
        e->z = v2->z - v1->z;
        e++;
        e->x = v0->x - v2->x;
        e->y = v0->y - v2->y;
        e->z = v0->z - v2->z;
        e++;
    }
    poly = (SAT_POLY*) e;
    memcpy(poly, poly0, sizeof(poly0));
    for (i = 0; i < 8; i++) {
        poly[i].m_Status = attr;
    }
    blk = (cSatBlock*) (poly + 8);
    blk->min = vtx[0];
    blk->m_Size = vtx[0];
    for (i = 1; i < 4; i++) {
        if (vtx[i].x < blk->min.x) {
            blk->min.x = vtx[i].x - 10.0f;
        }
        if (vtx[i].z < blk->min.z) {
            blk->min.z = vtx[i].z - 10.0f;
        }
        if (vtx[i].x > blk->m_Size.x) {
            blk->m_Size.x = vtx[i].x + 10.0f;
        }
        if (vtx[i].z > blk->m_Size.z) {
            blk->m_Size.z = vtx[i].z + 10.0f;
        }
    }
    blk->m_Size.x -= blk->min.x;
    blk->m_Size.z -= blk->min.z;
    blk->m_nFloor = 0;
    blk->m_nSlope = 0;
    blk->m_nWall = 8;
    blk->m_Flag = 0;
    blk->m_pList = 0;
    for (i = 0; i < 8; i++) {
        blk->idx[i] = i;
    }
    return f;
}

// Closed box piece over the 4-corner polygon v (height h): floor, walls and ceiling groups.
cSatFile* createBoxSat(Vec* v, f32 h, u32 attr)
{
    static const SAT_POLY poly0[12] = {
        { { 4, 6, 5 }, 0, { 0, 1, 2 } },
        { { 6, 4, 7 }, 0, { 3, 4, 5 } },
        { { 0, 1, 2 }, 1, { 6, 7, 8 } },
        { { 0, 2, 3 }, 1, { 9, 10, 11 } },
        { { 5, 2, 1 }, 2, { 12, 13, 14 } },
        { { 2, 5, 6 }, 2, { 15, 16, 17 } },
        { { 3, 4, 0 }, 3, { 18, 19, 20 } },
        { { 3, 7, 4 }, 3, { 21, 22, 23 } },
        { { 0, 4, 1 }, 4, { 24, 25, 26 } },
        { { 1, 4, 5 }, 4, { 27, 28, 29 } },
        { { 2, 7, 3 }, 5, { 30, 31, 32 } },
        { { 2, 6, 7 }, 5, { 33, 34, 35 } },
    };
    cSatFile* f;
    Vec* vtx;
    Vec* nrm;
    Vec* e;
    SAT_POLY* poly;
    cSatBlock* blk;
    const SAT_POLY* p;
    u32 i;

#line 2757 "D:/Bio4/Prog/atari.cpp"
    f = (cSatFile*) MEM_ALLOC(0x398, 1, 13);
    if (!VALID_PTR(f)) {
        pLog->err(0, 0, "createSat() memory alloc failed.");
        return 0;
    }
    f->m_Version = 0xFF;
    f->m_nVertex = 8;
    f->m_nNormal = 6;
    f->m_nEdge = 36;
    f->m_nPolygon = 12;
    f->m_nFloor = 0;
    f->m_nSlope = 4;
    f->m_nWall = 8;
    f->m_nBlock = 1;
    vtx = (Vec*) (f + 1);
    vtx[0] = v[0];
    vtx[1] = v[1];
    vtx[2] = v[2];
    vtx[3] = v[3];
    vtx[4] = v[0];
    vtx[4].y += h;
    vtx[5] = v[1];
    vtx[5].y += h;
    vtx[6] = v[2];
    vtx[6].y += h;
    vtx[7] = v[3];
    vtx[7].y += h;
    nrm = &vtx[8];
    for (i = 0; i < 6; i++) {
        Vec d0;
        Vec d1;
        Vec* v0;
        p = &poly0[i * 2];
        v0 = &vtx[p->v[0]];
        PSVECSubtract(&vtx[p->v[1]], v0, &d0);
        PSVECSubtract(&vtx[p->v[2]], v0, &d1);
        PSVECCrossProduct(&d0, &d1, &nrm[i]);
#line 2797 "D:/Bio4/Prog/atari.cpp"
        VECNormalize(&nrm[i], &nrm[i]);
    }
    e = &nrm[6];
    for (i = 0; i < 12; i++) {
        Vec* v1 = (Vec*) (poly0[i].v[1] * sizeof(Vec) + (u32) vtx);
        Vec* v0 = (Vec*) (poly0[i].v[0] * sizeof(Vec) + (u32) vtx);
        Vec* v2 = (Vec*) (poly0[i].v[2] * sizeof(Vec) + (u32) vtx);
        e->x = v1->x - v0->x;
        e->y = v1->y - v0->y;
        e->z = v1->z - v0->z;
        e++;
        e->x = v2->x - v1->x;
        e->y = v2->y - v1->y;
        e->z = v2->z - v1->z;
        e++;
        e->x = v0->x - v2->x;
        e->y = v0->y - v2->y;
        e->z = v0->z - v2->z;
        e++;
    }
    poly = (SAT_POLY*) e;
    memcpy(poly, poly0, sizeof(poly0));
    for (i = 0; i < 12; i++) {
        poly[i].m_Status = attr;
    }
    blk = (cSatBlock*) (poly + 12);
    blk->min = vtx[0];
    blk->m_Size = vtx[0];
    for (i = 1; i < 4; i++) {
        if (vtx[i].x < blk->min.x) {
            blk->min.x = vtx[i].x - 10.0f;
        }
        if (vtx[i].z < blk->min.z) {
            blk->min.z = vtx[i].z - 10.0f;
        }
        if (vtx[i].x > blk->m_Size.x) {
            blk->m_Size.x = vtx[i].x + 10.0f;
        }
        if (vtx[i].z > blk->m_Size.z) {
            blk->m_Size.z = vtx[i].z + 10.0f;
        }
    }
    blk->m_Size.x -= blk->min.x;
    blk->m_Size.z -= blk->min.z;
    blk->m_nFloor = 0;
    blk->m_nSlope = 4;
    blk->m_nWall = 8;
    blk->m_Flag = 0;
    blk->m_pList = 0;
    for (i = 0; i < 12; i++) {
        blk->idx[i] = i;
    }
    return f;
}

// Floor piece: the 4-corner polygon v as two triangles.
static cSatFile* createFloorSat(Vec* v, f32 h, u32 attr)
{
    static const SAT_POLY poly0[2] = {
        { { 0, 2, 1 }, 0, { 0, 1, 2 } },
        { { 2, 0, 3 }, 0, { 3, 4, 5 } },
    };
    cSatFile* f;
    Vec* vtx;
    Vec* nrm;
    Vec* e;
    SAT_POLY* poly;
    cSatBlock* blk;
    const SAT_POLY* p;
    u32 i;

#line 2873 "D:/Bio4/Prog/atari.cpp"
    f = (cSatFile*) MEM_ALLOC(0xE8, 1, 13);
    if (!VALID_PTR(f)) {
        pLog->err(0, 0, "createSat() memory alloc failed.");
        return 0;
    }
    f->m_Version = 0xFF;
    f->m_nVertex = 4;
    f->m_nNormal = 1;
    f->m_nEdge = 6;
    f->m_nPolygon = 2;
    f->m_nFloor = 2;
    f->m_nSlope = 0;
    f->m_nWall = 0;
    f->m_nBlock = 1;
    vtx = (Vec*) (f + 1);
    vtx[0] = v[0];
    vtx[1] = v[1];
    vtx[2] = v[2];
    vtx[3] = v[3];
    nrm = &vtx[4];
    for (i = 0; i < 1; i++) {
        Vec d0;
        Vec d1;
        Vec* v0;
        p = &poly0[i * 2];
        v0 = &vtx[p->v[0]];
        PSVECSubtract(&vtx[p->v[1]], v0, &d0);
        PSVECSubtract(&vtx[p->v[2]], v0, &d1);
        PSVECCrossProduct(&d0, &d1, &nrm[i]);
#line 2910 "D:/Bio4/Prog/atari.cpp"
        VECNormalize(&nrm[i], &nrm[i]);
    }
    e = &nrm[1];
    for (i = 0; i < 2; i++) {
        Vec* v1 = (Vec*) (poly0[i].v[1] * sizeof(Vec) + (u32) vtx);
        Vec* v0 = (Vec*) (poly0[i].v[0] * sizeof(Vec) + (u32) vtx);
        Vec* v2 = (Vec*) (poly0[i].v[2] * sizeof(Vec) + (u32) vtx);
        e->x = v1->x - v0->x;
        e->y = v1->y - v0->y;
        e->z = v1->z - v0->z;
        e++;
        e->x = v2->x - v1->x;
        e->y = v2->y - v1->y;
        e->z = v2->z - v1->z;
        e++;
        e->x = v0->x - v2->x;
        e->y = v0->y - v2->y;
        e->z = v0->z - v2->z;
        e++;
    }
    poly = (SAT_POLY*) e;
    memcpy(poly, poly0, sizeof(poly0));
    for (i = 0; i < 2; i++) {
        poly[i].m_Status = attr;
    }
    blk = (cSatBlock*) (poly + 2);
    blk->min = vtx[0];
    blk->m_Size = vtx[0];
    for (i = 1; i < 4; i++) {
        if (vtx[i].x < blk->min.x) {
            blk->min.x = vtx[i].x - 10.0f;
        }
        if (vtx[i].z < blk->min.z) {
            blk->min.z = vtx[i].z - 10.0f;
        }
        if (vtx[i].x > blk->m_Size.x) {
            blk->m_Size.x = vtx[i].x + 10.0f;
        }
        if (vtx[i].z > blk->m_Size.z) {
            blk->m_Size.z = vtx[i].z + 10.0f;
        }
    }
    blk->m_Size.x -= blk->min.x;
    blk->m_Size.z -= blk->min.z;
    blk->m_nFloor = 2;
    blk->m_nSlope = 0;
    blk->m_nWall = 0;
    blk->m_Flag = 0;
    blk->m_pList = 0;
    for (i = 0; i < 2; i++) {
        blk->idx[i] = i;
    }
    return f;
}

// Move the model (and its parts' world matrices) by d after a collision push.
void at_pos_calc(cModel* pMod, Vec* vec)
{
    cParts* c = pMod->pList;

    if (PSVECMag(vec) != 0.0f) {
        PSVECAdd(&pMod->pos, vec, &pMod->pos);
        while (c) {
            PSVECAdd(&c->world, vec, &c->world);
            c->mat[0][3] += vec->x;
            c->mat[1][3] += vec->y;
            c->mat[2][3] += vec->z;
            c = c->pList;
        }
        pMod->mat[0][3] = pMod->pos.x;
        pMod->mat[1][3] = pMod->pos.y;
        pMod->mat[2][3] = pMod->pos.z;
        ((cEm*) pMod)->Motion.Pos_world = pMod->pos;
    } else {
        pMod->mat[0][3] = pMod->pos.x;
        pMod->mat[1][3] = pMod->pos.y;
        pMod->mat[2][3] = pMod->pos.z;
    }
}

cSatMgr SatMgr;
cEatMgr EatMgr;
