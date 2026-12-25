// game/route_ck: enemy route finding on the room's RTP data, a set of linked route points with a
// precomputed next-hop table. Enemies ask it for the next position to walk to.
#include "route_ck.h"
#include "em.h"
#include "player.h"
#include "atari.h"
#include "global.h"
#include "math_sub.h"
#include "dbmodule.h"
#include "eprintf.h"
#include "db_log.h"
#ifdef RE4_PSP
#include "psp_route_batch.h"
#endif

// EMI entry as this unit draws it (embarrel.h has its own view of the same data).
struct RckEmiEntry {
    u8 type;       // 0x00  2 = route point
    u8 kind;       // 0x01  line colour: 1 blue, 2 red
    u8 pad_2[2];
    Vec pos;       // 0x04
    u8 pad_10[0x40 - 0x10];
};

struct RckEmiData {
    int n;                  // 0x00
    u8 pad_4[4];
    RckEmiEntry entry[1];   // 0x08
};

// The room's route point data.
static inline RTP* rtpData()
{
    return (RTP*)pG->Rtp;
}

// The point array of the RTP data.
static inline RTP_POINT* rtpPoint(RTP* r)
{
    return (RTP_POINT*)(r->pPoint + (u32)r);
}

// The link array (each point's links start at its offLine).
static inline RTP_LINE* rtpLink(RTP* r)
{
    return (RTP_LINE*)(r->pLine + (u32)r);
}

// Next-hop table: row = current point, column = destination (read through the Global instance).
static inline s8* rtpNextTbl()
{
    RTP* r = (RTP*)Global.Rtp;
    return (s8*)(r->pNext + (u32)r);
}


static int rckLineHitCheck(Vec* from, Vec* to, int attr, int flag);

#ifdef RE4_PSP
static const MeRouteBatch* routeBatch;
static RTP* routeBatchRoom;
static const RTP* routeLoadedRoom;
static u32 routeBatchFrame;
static bool routeBatchReady;
static u32 routeBatches, routeHits, routeLate, routePositionMisses;
extern "C" void glue_log(const char*, ...);
extern "C" int glue_sat_cache;
extern "C" int glue_scope_profile;
extern int SEck;

struct RouteNearResult {
    u32 revision;
    Vec pos;
    int flag;
    int result;
};
static RouteNearResult routeNearResults[128];
static u32 routeNearHits, routeNearMisses, routeCacheFrames;

static u32 routeCoordBits(f32 x)
{
    u32 bits;
    __builtin_memcpy(&bits, &x, sizeof bits);
    return bits;
}

void RouteCkSetLoadedRoom()
{
    routeLoadedRoom = rtpData();
    routeBatch = 0;
    for (unsigned i = 0; i < 128; ++i) routeNearResults[i].revision = 0;
}

static void addRouteQuery(MeRouteBatch* batch, const Vec& pos)
{
    if (batch->queryCount < ROUTE_BATCH_QUERIES) {
        MeRoutePoint query = {pos.x, pos.y, pos.z};
        batch->queries[batch->queryCount++] = query;
    }
}

static const unsigned char* getRouteShortlist(RTP* room, const Vec& pos)
{
    if (!routeBatch || room != routeBatchRoom || routeBatchFrame != pG->Frame_cnt ||
        room->nPoint != routeBatch->pointCount) {
        return 0;
    }
    for (unsigned i = 0; i < routeBatch->queryCount; ++i) {
        const MeRoutePoint& query = routeBatch->queries[i];
        if (pos.x != query.x || pos.y != query.y || pos.z != query.z) {
            continue;
        }
        if (!routeBatchReady && !me_route_ready(routeBatch)) {
            ++routeLate;
            return 0;
        }
        routeBatchReady = true;
        const unsigned char* result = routeBatch->result[i];
        const unsigned count = room->nPoint < ROUTE_SHORTLIST ? room->nPoint : ROUTE_SHORTLIST;
        if (result[count - 1] >= room->nPoint) {
            return 0;
        }
        ++routeHits;
        return result;
    }
    ++routePositionMisses;
    return 0;
}
#endif

// Once per frame before the enemies move: clears every live enemy's and the player's RckStat so
// the near point is looked up again.
void RouteCk()
{
#ifdef RE4_PSP
    routeBatch = 0;
    if (glue_sat_cache && ++routeCacheFrames == 120) {
        glue_log("route cache: near %u hits / %u misses, floor %u hits / %u misses\n",
                 routeNearHits, routeNearMisses, gSatFloorCacheHits, gSatFloorCacheMisses);
        routeCacheFrames = routeNearHits = routeNearMisses = gSatFloorCacheHits = gSatFloorCacheMisses = 0;
    }
    RTP* room = rtpData();
    MeRouteBatch* batch = 0;
    if (room && room == routeLoadedRoom && room->nPoint && room->nPoint <= ROUTE_BATCH_POINTS) {
        batch = me_route_begin();
    }
    if (batch) {
        batch->pointCount = room->nPoint;
        batch->queryCount = 0;
        for (unsigned i = 0; i < batch->pointCount; ++i) {
            const Vec& pos = rtpPoint(room)[i].pos;
            MeRoutePoint point = {pos.x, pos.y, pos.z};
            batch->points[i] = point;
        }
        addRouteQuery(batch, pPL->pos);
        if (pSUB) {
            addRouteQuery(batch, pSUB->pos);
        }
    }
#endif
    // cManager::create links only after construction. Destroy unlinks before the
    // deferred-delete flag makes isAlive false.
    for (cEm* em = EmMgr.getActiveWork(); em; em = EmMgr.getNext(em)) {
        if (em->isAlive()) {
            em->RckStat = 0;
#ifdef RE4_PSP
            if (batch && em->id >= 0x10 && em->id <= 0x20) {
                addRouteQuery(batch, em->pos);
            }
#endif
        }
    }
    pPL->RckStat = 0;
#ifdef RE4_PSP
    if (batch && me_route_submit(batch)) {
        routeBatch = batch;
        routeBatchRoom = room;
        routeBatchFrame = pG->Frame_cnt;
        routeBatchReady = false;
        ++routeBatches;
        if (routeBatches == 120) {
            glue_log("meroute: %u batches, %u shortlist hits, %u late, %u position misses\n",
                     routeBatches, routeHits, routeLate, routePositionMisses);
            routeBatches = routeHits = routeLate = routePositionMisses = 0;
        }
    }
#endif
}

// Where `em` should walk to reach `target`: the target itself (returns 1) when the line is clear or
// there is no route, else the next route point toward the target's nearest point (returns 0).
int RouteCkToEm(cEm* pMy, cEm* pTo, Vec* pDest, int mode)
{
    Vec a;
    Vec b;
    Vec c;
    int p;
    int t;
    int next;
    int mask;
    RTP_POINT* pts;
    RTP_POINT* pt;
    s8* tbl;
    f32 d2;

    a = pMy->pos;
    a.y += 500.0f;
    b = pTo->pos;
    b.y += 500.0f;
    mask = pMy->atari.m_flag;
    if (pMy->id == 3) {
        mode |= 4;
    }
    if (!(mode & 1)) {
        if (pG->Rtp == NULL) {
            *pDest = pTo->pos;
            return 1;
        }
        if (rckLineHitCheck(&a, &b, mask, mode) == 0) {
            PosToPos(&a, &b, &c, 0.5f);
            if (SatMgr.getFloor(&c, NULL, 600.0f, 100000.0f, 0) > c.y - 2000.0f) {
                *pDest = pTo->pos;
                return 1;
            }
        }
    }
    pMy->RckMy = pMy->RckNear = getNearInfo(pMy, 0, mask);
    pMy->RckTo = pTo->RckNear = getNearInfo(pTo, 0, mask);
    p = pMy->RckMy;
    if (p == -1) {
        *pDest = pTo->pos;
        return 1;
    }
    t = pMy->RckTo;
    if (t == -1) {
        *pDest = pTo->pos;
        return 1;
    }
    {
        RTP* r = (RTP*) Global.Rtp;
        tbl = (s8*) (r->pNext + (u32) r);
    }
    next = tbl[rtpData()->nPoint * p + t];
    if (next == -1) {
        *pDest = pTo->pos;
        return 1;
    }
    if ((mode & 1) && next == t) {
        if (fabsf(a.y - b.y) < 2000.0f) {
            if (pG->Rtp == NULL || rckLineHitCheck(&a, &b, mask, mode) == 0) {
                *pDest = pTo->pos;
                return 1;
            }
        }
    }
    mask |= 0x80;
    pts = rtpPoint(rtpData());
    pt = (RTP_POINT*)(pMy->RckMy * sizeof(RTP_POINT) + (u32)pts);
    d2 = (pMy->pos.x - pt->pos.x) * (pMy->pos.x - pt->pos.x) + (pMy->pos.z - pt->pos.z) * (pMy->pos.z - pt->pos.z);
    if (d2 < 62500.0f || (next != pMy->RckMy && rckLineHitCheck(&a, &pts[next].pos, mask, mode) == 0)) {
        pMy->RckMy = next;
    }
    *pDest = rtpPoint(rtpData())[pMy->RckMy].pos;
    return 0;
}

// Escape point for `em` fleeing `from`: the linked neighbour of its nearest route point that lies
// most directly away from `from` (within 1000 in height); the mirrored position when no RTP.
void RouteCkEscEm(cEm* pMy, cEm* pTo, Vec* pDest)
{
    RTP* rtp;
    RTP_POINT* pt;
    RTP_POINT* np;
    int mask;
    u32 i;
    f32 ang;
    f32 best;
    f32 m;

    mask = pMy->atari.m_flag;
    PSVECSubtract(&pMy->pos, &pTo->pos, pDest);
    PSVECAdd(pDest, &pMy->pos, pDest);
    pMy->RckNear = getNearInfo(pMy, 0, mask);
    if (pMy->RckNear == -1) {
        return;
    }
    rtp = rtpData();
    pt = &rtpPoint(rtp)[pMy->RckNear];
    *pDest = pt->pos;
    if (pt->nLine == 0) {
        return;
    }
    ang = GetXZAngle(&pMy->pos, &pTo->pos);
    best = 0.0f;
    for (i = 0; i < pt->nLine; i++) {
        // Block-local rtp copy (a second `rtp =` would make the entry block's rtp a global
        // pseudo) and the link entry through a pointer local (a deref'd `tbl[n]` puts the
        // index first in the lhax address; `&tbl[n]` keeps the table first).
        RTP* r = rtpData();
        RTP_LINE* lk = &rtpLink(r)[pt->offLine + i];
        np = &rtpPoint(r)[lk->connect];
        m = fabsf(Muku(&pMy->pos, &np->pos, ang, PI));
        if (m < best) {
            continue;
        }
        if (fabsf(np->pos.y - pMy->pos.y) > 1000.0f) {
            continue;
        }
        best = m;
        *pDest = np->pos;
    }
}

// RouteCkToEm toward a position: same rules; `dist` (optional) receives the height difference on a
// direct move or the remaining path length (longest edge counted from the current point).
int RouteCkToPos(cEm* pMy, Vec* pPos, Vec* pDest, int mode, f32* pMax)
{
    Vec a;
    Vec b;
    Vec c;
    int p;
    int t;
    int next;
    int mask;
    RTP_POINT* pts;
    RTP_POINT* pt;
    s8* tbl;
    f32 d2;
    f32 dmax;

    a = pMy->pos;
    a.y += 500.0f;
    b = *pPos;
    b.y += 500.0f;
    mask = pMy->atari.m_flag;
    if (pMy->id == 3) {
        mode |= 4;
    }
    if (!(mode & 1)) {
        if (pG->Rtp == NULL) {
            *pDest = *pPos;
            if (pMax != NULL) {
                *pMax = a.y - b.y;
                *pMax = fabsf(*pMax);
            }
            return 1;
        }
        if (rckLineHitCheck(&a, &b, mask, mode) == 0) {
            PosToPos(&a, &b, &c, 0.5f);
            if (SatMgr.getFloor(&c, NULL, 600.0f, 100000.0f, 0) > c.y - 2000.0f) {
                *pDest = *pPos;
                if (pMax != NULL) {
                    *pMax = a.y - b.y;
                    *pMax = fabsf(*pMax);
                }
                return 1;
            }
        }
    }
    pMy->RckMy = pMy->RckNear = getNearInfo(pMy, 0, mask);
    pMy->RckTo = getNearPoint(&b, 0, mask);
    p = pMy->RckMy;
    if (p == -1) {
        *pDest = *pPos;
        if (pMax != NULL) {
            *pMax = a.y - b.y;
            *pMax = fabsf(*pMax);
        }
        return 1;
    }
    t = pMy->RckTo;
    if (t == -1) {
        *pDest = *pPos;
        if (pMax != NULL) {
            *pMax = a.y - b.y;
            *pMax = fabsf(*pMax);
        }
        return 1;
    }
    {
        RTP* r = (RTP*) Global.Rtp;
        tbl = (s8*) (r->pNext + (u32) r);
    }
    next = tbl[rtpData()->nPoint * p + t];
    if (next == -1) {
        *pDest = *pPos;
        if (pMax != NULL) {
            *pMax = a.y - b.y;
            *pMax = fabsf(*pMax);
        }
        return 1;
    }
    if ((mode & 1) && next == t) {
        if (fabsf(a.y - b.y) < 2000.0f) {
            if (pG->Rtp == NULL || rckLineHitCheck(&a, &b, mask, mode) == 0) {
                *pDest = *pPos;
                if (pMax != NULL) {
                    *pMax = a.y - b.y;
                    *pMax = fabsf(*pMax);
                }
                return 1;
            }
        }
    }
    mask |= 0x80;
    pts = rtpPoint(rtpData());
    pt = (RTP_POINT*)(pMy->RckMy * sizeof(RTP_POINT) + (u32)pts);
    d2 = (pMy->pos.x - pt->pos.x) * (pMy->pos.x - pt->pos.x) + (pMy->pos.z - pt->pos.z) * (pMy->pos.z - pt->pos.z);
    if (d2 < 62500.0f || (next != pMy->RckMy && rckLineHitCheck(&a, &pts[next].pos, mask, mode) == 0)) {
        pMy->RckMy = next;
    }
    *pDest = rtpPoint(rtpData())[pMy->RckMy].pos;
    if (pMax != NULL) {
        RTP* r;
        int np;
        // The hop loop reuses `next` (one global pseudo, r30) and keeps the table read in the loop
        // test, so the exit test copied to the entry is the pre-loop `tbl[..]`; the struct-view rtp
        // and `np` are the fresh `pG` load and the hoisted nPoint. A `while` whose body is under
        // 30 raw insns would have the whole body up to the `break` rotated instead.
        dmax = a.y - b.y;
        dmax = fabsf(dmax);
        r = (RTP*) pG->Rtp;
        np = r->nPoint;
        next = pMy->RckMy;
        while ((next = tbl[np * next + pMy->RckTo]) != -1) {
            f32 d = fabsf(a.y - rtpPoint(r)[next].pos.y);
            if (d > dmax) {
                dmax = d;
            }
            if (next == pMy->RckTo) {
                break;
            }
        }
        *pMax = dmax;
    }
    return 0;
}

// Route step between two positions without an enemy (scenario / camera use): `to` itself (1) when
// reachable directly or unrouted, else the next route point (0).
int RouteCkPosToPos(Vec* pPos1, Vec* pPos2, Vec* pDest)
{
    Vec a;
    Vec b;
    Vec c;
    int p;
    int t;
    int next;
    RTP* rtp;
    RTP_POINT* pts;
    RTP_POINT* pt;
    f32 d2;
    s8* tbl;

    a = *pPos1;
    b = *pPos2;
    a.y += 500.0f;
    b.y += 500.0f;
    if (pG->Rtp == NULL) {
        *pDest = *pPos2;
        return 1;
    }
    if (rckLineHitCheck(&a, &b, 0, 0) == 0) {
        PosToPos(&a, &b, &c, 0.5f);
        if (SatMgr.getFloor(&c, NULL, 600.0f, 100000.0f, 0) > c.y - 2000.0f) {
            *pDest = *pPos2;
            return 1;
        }
    }
    p = getNearPoint(&a, 0, 0);
    if (p == -1) {
        *pDest = *pPos2;
        return 1;
    }
    t = getNearPoint(&b, 0, 0);
    if (t == -1) {
        *pDest = *pPos2;
        return 1;
    }
    {
        RTP* r = (RTP*) Global.Rtp;
        tbl = (s8*) (r->pNext + (u32) r);
    }
    next = tbl[rtpData()->nPoint * p + t];
    if (next == -1) {
        *pDest = *pPos2;
        return 1;
    }
    rtp = rtpData();
    {
        u32 base = (u32) rtpPoint(rtp);
        pts = (RTP_POINT*) base;
        pt = (RTP_POINT*)(p * sizeof(RTP_POINT) + base);
        d2 = (a.x - pt->pos.x) * (a.x - pt->pos.x) + (a.z - pt->pos.z) * (a.z - pt->pos.z);
        if (d2 < 62500.0f) {
            *pDest = ((RTP_POINT*)(next * sizeof(RTP_POINT) + base))->pos;
            return 0;
        }
    }
    if (rckLineHitCheck(&a, &pts[next].pos, 0, 0) == 0) {
        *pDest = rtpPoint(rtpData())[next].pos;
        return 0;
    }
    *pDest = rtpPoint(rtpData())[p].pos;
    return 0;
}

// 1 when the nearest route points of the two positions are connected by the next-hop table.
int RouteCkConnectPosCk(Vec* pPos1, Vec* pPos2)
{
    int p;
    int t;

    p = getNearPoint(pPos1, 0, 0);
    if (p == -1) {
        return 0;
    }
    t = getNearPoint(pPos2, 0, 0);
    if (t == -1) {
        return 0;
    }
    if ((rtpNextTbl()[rtpData()->nPoint * p + t]) == -1) {
        return 0;
    }
    return 1;
}

// Walking distance between two positions: the route length between their nearest points, or the
// straight XZ distance when the line is clear / no route.
f32 RouteCkPosToPosDis(Vec* pPos1, Vec* pPos2)
{
    Vec a;
    Vec b;
    Vec c;
    int p;
    int t;

    a = *pPos1;
    b = *pPos2;
    a.y += 500.0f;
    b.y += 500.0f;
    if (pG->Rtp != NULL) {
        // COMPILER-DIFF: candidate (reload_cse register table): the original keeps `mr r3,r31; mr r4,r29`
        // for the from/to arguments although r3/r4 still hold them since the entry copies; ours deletes
        // the two copies in reload_cse_regs. The volatile asm forgets the table (a label or call would too).
        asm volatile("" : : : "memory");
        if (rckLineHitCheck(pPos1, pPos2, 0, 0) == 0) {
            PosToPos(&a, &b, &c, 0.5f);
            if (SatMgr.getFloor(&c, NULL, 600.0f, 100000.0f, 0) > c.y - 2000.0f) {
                goto direct;
            }
        }
        p = getNearPoint(pPos1, 0, 0);
        if (p == -1) {
            goto direct;
        }
        t = getNearPoint(pPos2, 0, 0);
        if (t == -1) {
            goto direct;
        }
        return RouteCkGetDist(p, t);
    }
direct:
    return VEC_DISTXZ(pPos1, pPos2);
}

// The original zeroes the Vec in place with a memset libcall (`crclr cr1eq` = unprototyped
// call) whose `&p` argument is a pseudo PRE'd with the other arm's copy: a reference inline
// around a `(...)`-prototyped memset reproduces both (`p = Vec()` gives a zeroed temporary
// plus a block copy with our cc1plus).
extern "C" void* memset_v(...) asm("memset");
static inline void vecClear(Vec& v) { memset_v(&v, 0, sizeof(Vec)); }
// Position of route point `no` (zero without RTP).
void RouteCkGetPoint(int no, Vec* out)
{
    RTP* rtp = rtpData();
    Vec p;

    if (rtp != NULL) {
        p = rtpPoint(rtp)[no].pos;
    } else {
        vecClear(p);
    }
    *out = p;
}

// Number of route points, -1 without RTP.
int RouteCkGetPointNumber()
{
    RTP* rtp = rtpData();

    return rtp != NULL ? rtp->nPoint : -1;
}

// Path length from point n0 to n1 along the next-hop table (straight distance when unconnected).
f32 RouteCkGetDist(int n0, int n1)
{
    f32 d = 0.0f;
    int next;
    RTP_POINT* pt;
    RTP_POINT* np;
    s8* tbl;
    Vec tmp;

    if (n0 == n1) {
        return d;
    }
    {
        RTP* r = (RTP*) Global.Rtp;
        tbl = (s8*) (r->pNext + (u32) r);
    }
    pt = &rtpPoint(rtpData())[n0];
    do {
        next = tbl[rtpData()->nPoint * n0 + n1];
        if (next == -1) {
            PSVECSubtract(&rtpPoint(rtpData())[n0].pos, &rtpPoint(rtpData())[n1].pos, &tmp);
            return PSVECMag(&tmp);
        }
        np = &rtpPoint(rtpData())[next];
        PSVECSubtract(&pt->pos, &np->pos, &tmp);
        d += PSVECMag(&tmp);
        n0 = next;
        pt = np;
    } while (n0 != n1);
    return d;
}

// Dead-stripped by the original linker (STRIP_UNUSED); only its constant pool remains in .rodata.
static f32 route_ck_unused(f32 a)
{
    if (a < -6.2831855f) {
        a = 3.1415927f;
    }
    if (a < 0.0f) {
        a += 6.2831855f;
    }
    return a;
}

// Nearest visible route point to `pos`, -1 when none.
int RouteCkGetNearPoint(Vec* pos)
{
    return getNearPoint(pos, 0, 0);
}

// Route line test against the scroll collision (attr | 0x4000, ignoring the route-only bits
// 0x383070; flag bit1 also 8, without bit2 also 0x40000); non-zero when blocked. debug_mode 8
// draws the line.
static int rckLineHitCheck(Vec* from, Vec* to, int attr, int mode)
{
    Vec pa;
    Vec pb;
    int mask;

    pa = *from;
    pb = *to;
    if (pG->debug_mode == 8) {
        Draw_line3d(&pa, &pb, 0xFFFF0000, 0);
    }
    attr |= 0x4000;
    mask = 0x383070;
    if (mode & 2) {
        mask = 0x383078;
    }
    if (!(mode & 4)) {
        mask |= 0x40000;
    }
    return SatMgr.lineBlocked(&pa, &pb, attr, mask);
}

// The enemy's nearest route point, computed once per frame (RckStat bit0 caches RckNear).
int getNearInfo(cEm* pEm, int mode, int flag)
{
    if (pEm->RckStat & 1) {
        return pEm->RckNear;
    }
    pEm->RckStat |= 1;
    return getNearPoint(&pEm->pos, mode, flag);
}

// Nearest route point to `pos`: the ten closest are sorted; mode != 0 returns the closest, else
// the first with a clear line from 500 above pos. -1 when none.
static s8 findNearPoint(Vec* pPos, int mode, int flag)
{
    f32 dist[128];   // route point numbers are s8
    Vec p2;
    RTP* rtp;
    RTP_POINT* pt;
    int n;
    int m;
    int i;
    int j;

    rtp = rtpData();
    if (rtp == NULL) {
        return -1;
    }
    n = rtp->nPoint;
    if (n == 0) {
        return -1;
    }
    m = n;
    if (m > 10) {
        m = 10;
    }
#ifdef RE4_PSP
    if (const unsigned char* shortlist = getRouteShortlist(rtp, *pPos)) {
        if (mode != 0) {
            return shortlist[0];
        }
        pt = rtpPoint(rtp);
        p2 = *pPos;
        p2.y += 500.0f;
        for (i = 0; i < m; ++i) {
            if (rckLineHitCheck(&p2, &pt[shortlist[i]].pos, flag, 0) == 0) {
                return shortlist[i];
            }
        }
        return -1;
    }
#endif
    // PSP port: the points in order of their distance (of two equal ones the later first, as the original's sorted list of
    // ten), looked for one at a time: the first one is nearly always in clear sight
    if (n > 128) {
        n = 128;   // nPoint is a u16; a point past 127 has no s8 number anyway
    }
    pt = rtpPoint(rtp);
    for (i = 0; i < n; i++) {
        dist[i] =(pPos->x - pt[i].pos.x) * (pPos->x - pt[i].pos.x) + (pPos->y - pt[i].pos.y) * (pPos->y - pt[i].pos.y) +
                  (pPos->z - pt[i].pos.z) * (pPos->z - pt[i].pos.z);
    }
    p2 = *pPos;
    p2.y += 500.0f;
    for (i = 0; i < m; i++) {
        int near = 0;
        for (j = 1; j < n; j++) {
            if (dist[j] <= dist[near]) {
                near = j;
            }
        }
        if (mode != 0 || rckLineHitCheck(&p2, &pt[near].pos, flag, 0) == 0) {
            return near;
        }
        dist[near] = 1.0e16f;
    }
    return -1;
}

s8 getNearPoint(Vec* pos, int mode, int flag)
{
#ifdef RE4_PSP
    RTP* room = rtpData();
    if (mode == 0 && room && room == routeLoadedRoom && room->nPoint &&
        SatMgr.type == 0 && pG->debug_mode != 8 && !glue_scope_profile && glue_sat_cache) {
        const u32 hash = routeCoordBits(pos->x) * 0x9E3779B1u + routeCoordBits(pos->z) * 0x85EBCA6Bu +
                         routeCoordBits(pos->y) * 0xC2B2AE35u + (u32)flag;
        RouteNearResult& entry = routeNearResults[(hash ^ (hash >> 16)) & 127];
        const u32 revision = gSatCollisionRevision;
        if (entry.revision == revision && entry.flag == flag &&
            entry.pos.x == pos->x && entry.pos.y == pos->y && entry.pos.z == pos->z) {
            SEck = SatMgr.type;
            ++routeNearHits;
            return entry.result;
        }
        ++routeNearMisses;
        const s8 result = findNearPoint(pos, mode, flag);
        entry.revision = revision;
        entry.pos = *pos;
        entry.flag = flag;
        entry.result = result;
        return result;
    }
#endif
    return findNearPoint(pos, mode, flag);
}

// Debug: draws every route point as a marker with its index, the links (blue, white when
// two-way) and their direction arrows.
void Draw_rtp()
{
    RTP* rtp;
    RTP_POINT* pt;
    RTP_POINT* np;
    Vec v0;
    Vec v1;
    Vec v2;
    Vec v3;
    Vec v4;
    Vec sp;
    int i;
    int j;
    u32 k;
    int back;
    GLOBAL_WK* g;

    rtp = rtpData();
    if (rtp == NULL) {
        return;
    }
    if (rtp->nPoint == 0) {
        return;
    }
    pt = rtpPoint(rtp);
    for (i = 0; i < rtpData()->nPoint; i++) {
        Vec pp;
        v0 = pt->pos;
        v1 = pt->pos;
        v2 = pt->pos;
        v3 = pt->pos;
        v4 = pt->pos;
        v0.x += 100.0f;
        v1.x -= 100.0f;
        v2.y += 500.0f;
        v3.z += 100.0f;
        v4.z -= 100.0f;
        Draw_line3d(&v0, &v1, 0xFFFFFFFF, 0);
        Draw_line3d(&v0, &v2, 0xFFFFFFFF, 0);
        Draw_line3d(&v1, &v2, 0xFFFFFFFF, 0);
        Draw_line3d(&v3, &v4, 0xFFFFFFFF, 0);
        Draw_line3d(&v3, &v2, 0xFFFFFFFF, 0);
        Draw_line3d(&v4, &v2, 0xFFFFFFFF, 0);
        pp = pt->pos;
        GetScreenPos(&pp, &sp);
        if (sp.z < 1.0f) {
            eprintf2(10, 16, (u32)sp.x - 20, (u32)sp.y + 16, 4, 0, "[%02x]", i);
        }
        pt++;
    }
    // The loop test refreshes a GLOBAL_WK* local: the pG value is one pseudo through the
    // entry copy and the latch (`mr r11,r5` twice), and the body's pRoomRtp load stays.
    for (i = 0; i < ((RTP*)(g = pG)->Rtp)->nPoint; i++) {
        pt = &rtpPoint(rtpData())[i];
        for (j = 0; j < pt->nLine; j++) {
            Vec d;
            Mtx m;
            Vec e;
            Vec f;
            {
                RTP* r = rtpData();
                RTP_LINE* lk = &rtpLink(r)[pt->offLine + j];
                np = &rtpPoint(r)[lk->connect];
            }
            back = 0;
            for (k = 0; k < np->nLine; k++) {
                RTP_LINE* lk = &rtpLink(rtpData())[np->offLine + k];
                if (lk->connect == i) {
                    back = 1;
                    break;
                }
            }
            if (back) {
                Draw_line3d(&pt->pos, &np->pos, 0xFFFFFFFF, 0);
            } else {
                Draw_line3d(&pt->pos, &np->pos, 0xFF0000FF, 0);
                PSVECSubtract(&pt->pos, &np->pos, &d);
                PSVECScale(&d, &d, 0.5f);
                PSVECAdd(&np->pos, &d, &f);
                if (d.x == 0.0f && d.z == 0.0f) {
                    continue;
                }
#line 1019 "D:/Bio4/Prog/route_ck.cpp"
                VECNormalize(&d, &d);
                PSVECScale(&d, &d, 500.0f);
                PSMTXRotRad(m, 'y', 0.78539819f);
                PSMTXMultVec(m, &d, &e);
                PSVECAdd(&f, &e, &e);
                Draw_line3d(&f, &e, 0xFF0000FF, 0);
                PSMTXRotRad(m, 'y', -0.78539819f);
                PSMTXMultVec(m, &d, &e);
                PSVECAdd(&f, &e, &e);
                Draw_line3d(&f, &e, 0xFF0000FF, 0);
            }
        }
    }
}

// Debug: draws every EMI (enemy placement) entry as a marker with its index and joins the type 2
// (patrol route) entries into a closed polygon coloured by kind (1 blue, 2 red).
void Draw_eminfo()
{
    RckEmiData* emi;
    RckEmiEntry* e;
    RckEmiEntry* first;
    RckEmiEntry* prev;
    RckEmiEntry* pp;
    Vec v0;
    Vec v1;
    Vec v2;
    Vec v3;
    Vec v4;
    Vec sp;
    Vec ps;
    u32 i;
    u32 col;

    emi = (RckEmiData*)pG->pEmi;
    if (emi == NULL) {
        return;
    }
    if (emi->n == 0) {
        return;
    }
    first = NULL;
    prev = NULL;
    pp = NULL;
    for (i = 0; i < ((RckEmiData*)pG->pEmi)->n; i++) {
        e = &((RckEmiData*)pG->pEmi)->entry[i];
        v0 = e->pos;
        v1 = e->pos;
        v2 = e->pos;
        v3 = e->pos;
        v4 = e->pos;
        v0.x += 100.0f;
        v1.x -= 100.0f;
        v2.y += 500.0f;
        v3.z += 100.0f;
        v4.z -= 100.0f;
        Draw_line3d(&v0, &v1, 0xFFFFFFFF, 0);
        Draw_line3d(&v0, &v2, 0xFFFFFFFF, 0);
        Draw_line3d(&v1, &v2, 0xFFFFFFFF, 0);
        Draw_line3d(&v3, &v4, 0xFFFFFFFF, 0);
        Draw_line3d(&v3, &v2, 0xFFFFFFFF, 0);
        Draw_line3d(&v4, &v2, 0xFFFFFFFF, 0);
        ps = e->pos;
        GetScreenPos(&ps, &sp);
        if (sp.z < 1.0f) {
            eprintf2(10, 16, (u32)sp.x - 20, (u32)sp.y + 16, 4, 0, "[%02x]", i);
        }
        if (e->type == 2) {
            if (prev == NULL) {
                first = e;
            }
            pp = prev;
            prev = e;
            if (prev != NULL && pp != NULL) {
                switch (pp->kind) {
                case 0:
                default:
                    col = 0xFFFFFFFF;
                    break;
                case 1:
                    col = 0xFF0000FF;
                    break;
                case 2:
                    col = 0xFFFF0000;
                    break;
                }
                Draw_line3d(&pp->pos, &e->pos, col, 0);
            }
        }
    }
    if (first != NULL && pp != NULL && prev != NULL) {
        switch (prev->kind) {
        case 0:
        default:
            col = 0xFFFFFFFF;
            break;
        case 1:
            col = 0xFF0000FF;
            break;
        case 2:
            col = 0xFFFF0000;
            break;
        }
        Draw_line3d(&prev->pos, &first->pos, col, 0);
    }
}
