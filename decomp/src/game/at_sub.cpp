// game/at_sub.cpp: the collision primitives under atari.cpp / at_mod.cpp: plane / triangle vs
// line and swept sphere (At_poly_*), point / rect / box / sphere / capsule overlap tests, the
// polygon attribute word and its effect type, plus debug drawing of capsules and boxes.

#include "atari.h"
#include "at_sub.h"
#include "at_line.h"
#include "math_sub.h"
#include "dbmodule.h"
#include "eprintf.h"
#include "db_log.h"

Vec BoxTmp[16];

#define SQ_DIST(a, b) \
    (((a)->x - (b)->x) * ((a)->x - (b)->x) + ((a)->y - (b)->y) * ((a)->y - (b)->y) + ((a)->z - (b)->z) * ((a)->z - (b)->z))

static inline bool surfaceCross(Vec* out, Vec* from, Vec* to, f32 d0, f32 d1)
{
    if (d0 * d1 < 0.0f) {
        f32 a0 = fabsf(d0);
        f32 a1 = fabsf(d1);
        InterVectorXYZ(out, from, to, a1 / (a0 + a1));
        return true;
    }
    return false;
}

// Segment point1 -> point2 against the plane through `a` with normal `n`: 1 and the crossing
// point in *out when the ends lie on opposite sides; else *out = point2 and 0.
int At_surface_line_ck(Vec* cross, Vec* a, Vec* norm, Vec* point1, Vec* point2)
{
    f32 d0 = At_surface_point_rel(a, norm, point1);
    f32 d1 = At_surface_point_rel(a, norm, point2);
    if (surfaceCross(cross, point1, point2, d0, d1)) {
        return 1;
    }
    if (cross) {
        *cross = *point2;
    }
    return 0;
}

// 1 when the point `p` (assumed on the triangle's plane) lies inside triangle `poly`.
int At_poly_point_rel(Vec* poly, Vec* nrm, Vec* p)
{
    int next[3] = { 1, 2, 0 };
    Vec c;
    Vec b;
    Vec a;
    u32 i;

    for (i = 0; i < 3; i++) {
        PSVECSubtract(&poly[next[i]], &poly[i], &a);
        PSVECSubtract(p, &poly[i], &b);
        PSVECCrossProduct(&a, &b, &c);
        if (PSVECDotProduct(&c, nrm) < 0.0f) {
            return 0;
        }
    }
    return 1;
}

// 1 when the sphere (p, r) touches the axis-aligned box given by its min / max corners.
int At_box_sphere_ck(Vec* pBoxVec, Vec* pPos, f32 r)
{
    static int ptbl[6][3] = {
        { 0, 2, 1 }, { 4, 5, 6 }, { 2, 6, 3 }, { 0, 1, 4 }, { 1, 3, 5 }, { 2, 0, 6 },
    };
    Vec tri[3];
    Vec n;
    f32 d;
    int i;

    for (i = 0; i < 6; i++) {
        tri[0] = pBoxVec[ptbl[i][0]];
        tri[1] = pBoxVec[ptbl[i][1]];
        tri[2] = pBoxVec[ptbl[i][2]];
        Get_normal(tri, &n);
        d = PSVECDotProduct(&n, pPos) - PSVECDotProduct(&n, &tri[0]);
        if (d > r) {
            return 0;
        }
    }
    return 1;
}

// Unit normal of triangle `tri` (cross of its two edges).
void Get_normal(Vec* pv, Vec* norm)
{
    Vec a;
    Vec b;

    PSVECSubtract(&pv[2], &pv[0], &a);
    PSVECSubtract(&pv[1], &pv[0], &b);
    PSVECCrossProduct(&a, &b, norm);
    PSVECNormalize(norm, norm);
}

// Dead-stripped by the original linker (only its constant pool survives in .rodata).
static f32 At_half(f32 v)
{
    return v * 0.5f;
}

// Capsule (p0 - p1, radius r) vs axis box: samples spheres along the segment every 2r; 1 on
// any overlap.
u32 AtBoxCapsuleCk3(Vec* pBox, Vec* p0, Vec* p1, f32 r)
{
    Vec dir;
    Vec p;
    f32 len;
    u32 n;

    if (At_box_sphere_ck(pBox, p0, r)) {
        return 1;
    }
    if (At_box_sphere_ck(pBox, p1, r)) {
        return 1;
    }
    PSVECSubtract(p0, p1, &dir);
    len = RootSumSquare3(&dir);
    n = (u32) (len / (r + r)) + 2;
    len = len / (f32) n;
    if (len < 0.01f) {
        return 0;
    }
#line 301 "D:/Bio4/Prog/at_sub.cpp"
    VECNormalize(&dir, &dir);
    PSVECScale(&dir, &dir, len);
    p = *p1;
    n--;
    while (n-- != 0) {
        PSVECAdd(&p, &dir, &p);
        if (At_box_sphere_ck(pBox, &p, r)) {
            return 1;
        }
    }
    return 0;
}

// Capsule (p0 - p1, radius r) vs sphere (c, r2): sampled spheres along the segment; 1 on overlap.
u32 AtSphereCapsuleCk(Vec* c, f32 sph_r, Vec* p0, Vec* p1, f32 cap_r)
{
    Vec dir;
    Vec p;
    f32 rr;
    f32 len;
    f32 d;   // the two end-point distances through one twice-set local: not tied to the dz chain
    u32 n;

    rr = (sph_r + cap_r) * (sph_r + cap_r);
    d = SQ_DIST(c, p0);
    if (d < rr) {
        return 1;
    }
    d = SQ_DIST(c, p1);
    if (d < rr) {
        return 1;
    }
    PSVECSubtract(p0, p1, &dir);
    len = RootSumSquare3(&dir);
    n = (u32) (len / (cap_r + cap_r)) + 2;
    len = len / (f32) n;
    if (len < 0.01f) {
        return 0;
    }
#line 366 "D:/Bio4/Prog/at_sub.cpp"
    VECNormalize(&dir, &dir);
    PSVECScale(&dir, &dir, len);
    if (cap_r < 0.01f) {
        n = 2;
    }
    p = *p1;
    n--;
    while (n-- != 0) {
        PSVECAdd(&p, &dir, &p);
        if (SQ_DIST(c, &p) < rr) {
            return 1;
        }
    }
    return 0;
}

// Debug draw of a capsule: spheres at both ends and 4 side lines.
void AtCapsuleDisp(Vec* pPosTop, Vec* pPosBot, f32 r, u32 rgba)
{
    Vec dir;
    Vec p;
    f32 len;
    u32 n;

    Draw_sphere(pPosTop, r, rgba, 1, 1);
    Draw_sphere(pPosBot, r, rgba, 1, 1);
    PSVECSubtract(pPosTop, pPosBot, &dir);
    len = RootSumSquare3(&dir);
    n = (u32) (len / (r + r)) + 2;
    len = len / (f32) n;
    if (len < 0.01f) {
        return;
    }
#line 418 "D:/Bio4/Prog/at_sub.cpp"
    VECNormalize(&dir, &dir);
    PSVECScale(&dir, &dir, len);
    p = *pPosBot;
    n--;
    while (n-- != 0) {
        PSVECAdd(&p, &dir, &p);
        Draw_sphere(&p, r, rgba, 1, 1);
    }
}

// Debug draw of a box of half sizes sx / sy / sz at `pos` in matrix `m` (12 edges).
void AtCubeDisp(Mtx m, Vec* pos, f32 sx, f32 sy, f32 sz, u32 color)
{
    Mtx mat;
    Vec c;
    Vec v[8];

    PSMTXMultVec(m, pos, &c);
    PSMTXCopy(m, mat);
    TransMatrix(mat, &c);
    color >>= 8;
    v[0].x = -sx;
    v[0].y = 0.0f;
    v[0].z = sz;
    v[1].x = sx;
    v[1].y = 0.0f;
    v[1].z = sz;
    v[2].x = sx;
    v[2].y = sy;
    v[2].z = sz;
    v[3].x = -sx;
    v[3].y = sy;
    v[3].z = sz;
    v[4].x = -sx;
    v[4].y = 0.0f;
    v[4].z = -sz;
    v[5].x = sx;
    v[5].y = 0.0f;
    v[5].z = -sz;
    v[6].x = sx;
    v[6].y = sy;
    v[6].z = -sz;
    v[7].x = -sx;
    v[7].y = sy;
    v[7].z = -sz;
    PSMTXMultVec(mat, &v[0], &v[0]);
    PSMTXMultVec(mat, &v[1], &v[1]);
    PSMTXMultVec(mat, &v[2], &v[2]);
    PSMTXMultVec(mat, &v[3], &v[3]);
    PSMTXMultVec(mat, &v[4], &v[4]);
    PSMTXMultVec(mat, &v[5], &v[5]);
    PSMTXMultVec(mat, &v[6], &v[6]);
    PSMTXMultVec(mat, &v[7], &v[7]);
    Draw_line3d(&v[0], &v[1], color, 0);
    Draw_line3d(&v[1], &v[2], color, 0);
    Draw_line3d(&v[2], &v[3], color, 0);
    Draw_line3d(&v[3], &v[0], color, 0);
    Draw_line3d(&v[4], &v[5], color, 0);
    Draw_line3d(&v[5], &v[6], color, 0);
    Draw_line3d(&v[6], &v[7], color, 0);
    Draw_line3d(&v[7], &v[4], color, 0);
    Draw_line3d(&v[0], &v[4], color, 0);
    Draw_line3d(&v[1], &v[5], color, 0);
    Draw_line3d(&v[2], &v[6], color, 0);
    Draw_line3d(&v[3], &v[7], color, 0);
}

u32 At_line_reject_mask(u32 flag, u32 mask)
{
    if (SEck == 0) {
        if (flag & SAT_TYPE_PL) mask |= SAT_ATTR_PL_NOHIT;
        if (flag & SAT_TYPE_EM) mask |= SAT_ATTR_EM_NOHIT;
        if (flag & SAT_TYPE_ROUTE) mask |= SAT_ATTR_ROUTE_NOHIT;
        if (flag & SAT_TYPE_SMALL) mask |= SAT_ATTR_SMALL_NOHIT;
        mask |= (flag & SAT_TYPE_SEE) ? SAT_ATTR_SEE_NOHIT : SAT_ATTR_ONLY_SEE_HIT;
    } else {
        if (flag & SAT_TYPE_MIDDLE) mask |= EAT_ATTR_MIDDLE_NOHIT;
        if (flag & SAT_TYPE_SMALL) mask |= EAT_ATTR_SMALL_NOHIT;
    }
    return mask;
}

// Segment against one collision triangle. Returns the attribute word and crossing on a hit.
u32 At_poly_line_ck(cSat* atp, Vec* cross, SAT_POLY* poly, Vec* vert0, Vec* vert1, u32 flag, u32 mask)
{
    AtLine line;

    line.from = *vert0;
    line.to = *vert1;
    PSVECSubtract(vert1, vert0, &line.dir);
    line.reject = At_line_reject_mask(flag, mask);
    line.length = 0.0f;
    line.reach = 0.0f;
    return atLineTriangle(atp, poly, line, cross);
}

// Dead-stripped by the original linker (only its constant pool survives in .rodata).
static f32 At_line_rate(f32 a, f32 b)
{
    if (a == 0.0f) {
        return 1.0f;
    }
    return b / a;
}

static u32 sphereTriangleContact(Vec* tri, Vec* n, u32 attr, Vec* oldPos, Vec* pos, f32 r, u32 flag, f32 d0, f32 d, bool* edgeCandidate);

u32 At_poly_sphere_ck(cSat* atp, SAT_POLY* poly, Vec* pos0, Vec* pos1, f32 r, u32 flag, u32 mask)
{
    return At_poly_sphere_ck_masked(atp, poly, pos0, pos1, r, flag, At_line_reject_mask(flag, mask), 0);
}

// PSP port: load the other vertices only after the attribute and back-face tests pass.
u32 At_poly_sphere_ck_masked(cSat* atp, SAT_POLY* poly, Vec* pos0, Vec* pos1, f32 r, u32 flag, u32 reject, bool* edgeCandidate)
{
    u32 attr = Get_poly_attr(poly);
    if (attr & reject) {
        return 0;
    }
    Vec tri[3];
    tri[0] = atp->vtx[poly->v[0]];
    Vec n = atp->norm_p[poly->m_Normal];
    f32 plane = PSVECDotProduct(&n, &tri[0]);
    f32 d0 = PSVECDotProduct(&n, pos0) - plane;
    if (d0 < 0.0f) {
        return 0;
    }
    f32 d = PSVECDotProduct(&n, pos1) - plane;
    tri[1] = atp->vtx[poly->v[1]];
    tri[2] = atp->vtx[poly->v[2]];
    return sphereTriangleContact(tri, &n, attr, pos0, pos1, r, flag, d0, d, edgeCandidate);
}

// Swept sphere against a front-facing triangle. Returns the contact kind and adjusts pos.
u32 At_poly_sphere_ck2(Vec* tri, Vec* n, u32 attr, Vec* oldPos, Vec* pos, f32 r, u32 flag, u32 mask)
{
    if (attr & At_line_reject_mask(flag, mask)) {
        return 0;
    }
    f32 plane = PSVECDotProduct(n, tri);
    f32 d0 = PSVECDotProduct(n, oldPos) - plane;
    if (d0 < 0.0f) {
        return 0;
    }
    f32 d = PSVECDotProduct(n, pos) - plane;
    return sphereTriangleContact(tri, n, attr, oldPos, pos, r, flag, d0, d, 0);
}

static u32 sphereTriangleContact(Vec* tri, Vec* n, u32 attr, Vec* oldPos, Vec* pos, f32 r, u32 flag, f32 d0, f32 d, bool* edgeCandidate)
{
    Vec hp;
    Vec nn;
    u32 hit;
    u32 i;

    {
        // `hit = 99` after the fabsf (a volatile asm, so the `li` cannot move above it); the
        // rim-hit `hit = 1` of the else arm jumps into the surface-hit arm's copy (`goto hit1`),
        // the original's cross-jump survivor.
        f32 ad = fabsf(d);
        hit = 99;
        if (ad > r) {
            Vec hp2;

            if (surfaceCross(&hp, oldPos, pos, d0, d)) {
                hit = 0;
                nn = *n;
                hp2 = hp;
                if (At_poly_point_rel(tri, &nn, &hp2)) {
                hit1:
                    hit = 1;
                }
            } else {
                hit = 0;
            }
        } else {
            Vec v;
            Vec hp2;

            PSVECScale(n, &hp, d);
            PSVECSubtract(pos, &hp, &hp);
            nn = *n;
            hp2 = hp;
            if (At_poly_point_rel(tri, &nn, &hp2) == 0) {
                if (flag & SAT_EDGE_CANCEL) {
                    if (edgeCandidate) {
                        *edgeCandidate = true;
                    }
                    hit = 0;
                } else {
                    for (i = 0; i < 3; i++) {
                        f32 len;
                        f32 dot;
                        if (attr & (1 << (i + 29))) {
                            continue;
                        }
                        PSVECSubtract(&tri[(i + 1) % 3], &tri[i], &v);
                        PSVECSubtract(pos, &tri[i], &nn);
                        len = PSVECSquareMag(&v);
                        dot = PSVECDotProduct(&nn, &v);
                        if (dot < 0.01f) {
                            continue;
                        }
                        if (len < dot) {
                            continue;
                        }
                        PSVECScale(&v, &hp, dot / len);
                        PSVECAdd(&hp, &tri[i], &hp);
                        if (PSVECSquareDistance(pos, &hp) < r * r) {
                            hit = 2;
                            break;
                        }
                    }
                    if (i == 3) {
                        hit = 0;
                    }
                }
            } else {
                goto hit1;
            }
        }
    }
    switch (hit) {
    case 0:
        break;
    case 1:
        PSVECScale(n, &nn, r);
        PSVECAdd(&hp, &nn, pos);
        break;
    case 2:
        PSVECSubtract(pos, &hp, &nn);
        if (PSVECDotProduct(&nn, n) > 0.0f) {
            PSVECNormalize(&nn, &nn);
            PSVECScale(&nn, &nn, r * 0.99f);
            PSVECAdd(&hp, &nn, pos);
        }
        break;
    default:
        eprintf(80, 160, 0, 0, "HIT ERROR %d", hit);
        break;
    }
    return hit;
}

// Dead-stripped by the original linker (only its constant pool survives in .rodata).
static f32 At_zero_one(f64 a)
{
    if (a != 0.0) {
        return 1.0f;
    }
    return (f32) a;
}

// The attribute word of a polygon, read as two u16 halves (SAT_POLY::m_Status).
// PSP port: the original joins the halves in big-endian order; little-endian needs the whole word.
u32 Get_poly_attr(SAT_POLY* poly)
{
#ifdef __psp__
    return poly->m_Status;
#endif
    return (((u16*) poly)[8] << 16) | ((u16*) poly)[9];
}

// 1 when `p` is inside the XZ quadrilateral rect[0..3] (edge cross products from corners 0 and 2).
int At_rect_point_ck(Vec* rect, Vec* pnt)
{
    f32 x0 = rect[0].x;
    f32 z0 = rect[0].z;
    f32 px = pnt->x;
    f32 pz = pnt->z;
    f32 x1 = rect[1].x;
    f32 z1 = rect[1].z;
    f32 x3 = rect[3].x;
    f32 z3 = rect[3].z;
    f32 dx;
    f32 dz;
    f32 ex1;
    f32 ez1;
    f32 ex3;
    f32 ez3;

    dx = px - x0;
    dz = pz - z0;
    ex1 = x1 - x0;
    ez1 = z1 - z0;
    ex3 = x3 - x0;
    ez3 = z3 - z0;
    if (ex1 * dz > ez1 * dx || ex3 * dz < ez3 * dx) {
        return 0;
    }
    x0 = rect[2].x;
    z0 = rect[2].z;
    dx = px - x0;
    dz = pz - z0;
    ex1 = x1 - x0;
    ez1 = z1 - z0;
    ex3 = x3 - x0;
    ez3 = z3 - z0;
    if (ex1 * dz < ez1 * dx || ex3 * dz > ez3 * dx) {
        return 0;
    }
    return 1;
}

// 1 when two XZ quads overlap: a corner of either inside the other, or ra's centre inside rb.
int At_rect_rect_ck(Vec* rect0, Vec* rect1)
{
    Vec c;
    int i;

    for (i = 0; i < 4; i++) {
        if (At_rect_point_ck(rect0, &rect1[i])) {
            return 1;
        }
    }
    for (i = 0; i < 4; i++) {
        if (At_rect_point_ck(rect1, &rect0[i])) {
            return 1;
        }
    }
    c.x = 0.0f;
    c.y = 0.0f;
    c.z = 0.0f;
    for (i = 0; i < 4; i++) {
        PSVECAdd(&c, rect0, &c);
    }
    PSVECScale(&c, &c, 0.25f);
    if (At_rect_point_ck(rect1, &c)) {
        return 1;
    }
    return 0;
}

// Quadrant of a relative angle: 0 front (|ang| <= 45 degrees), 1 left, 3 right, 2 behind.
int Get_ang_dir(f32 ay)
{
    if (ay > 2.3561945f || ay < -2.3561945f) {
        return 2;
    }
    if (ay > 0.78539819f) {
        return 1;
    }
    if (ay > 0.78539819f) {
        return 1;
    } else {
        int dir = 0;
        if (ay < -0.78539819f) {
            dir = 3;
        }
        return dir;
    }
}

// Dead-stripped by the original linker (only its rectangle template and constant survive).
static int At_rect_default_ck(Vec* p)
{
    Vec rect[4] = {
        { 0.0f, 0.0f, 5000.0f }, { 5000.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, -5000.0f }, { -5000.0f, 0.0f, 0.0f },
    };
    if (p->y > 300.0f) {
        return 0;
    }
    return At_rect_point_ck(rect, p);
}

// Linear blend: out = a * t + b * (1 - t).
void InterVectorXYZ(Vec* cross, Vec* a, Vec* b, f32 rate)
{
    Vec tmp;
    f32 s = 1.0f - rate;

    PSVECScale(a, &tmp, rate);
    PSVECScale(b, cross, s);
    PSVECAdd(cross, &tmp, cross);
}

// Surface effect type 0..7 of an attribute word from its bits 0x800000 (1), 0x8000 (2) and
// 0x80 (4): indexes the room's AtEffInfo table.
int EatGetEffectType(u32 rgba)
{
    int type = 0;

    if (rgba & EAT_ATTR_EFF_BIT0) {
        type = 1;
    }
    if (rgba & EAT_ATTR_EFF_BIT1) {
        type += 2;
    }
    if (rgba & EAT_ATTR_EFF_BIT2) {
        type += 4;
    }
    return type;
}

// Signed distance of `p` from the plane through `a` with unit normal `n`.
f32 At_surface_point_rel(Vec* a, Vec* norm, Vec* point)
{
    return PSVECDotProduct(norm, point) - PSVECDotProduct(norm, a);
}
