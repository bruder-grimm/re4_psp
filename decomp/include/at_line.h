#ifndef AT_LINE_H
#define AT_LINE_H

// PSP port: a segment against collision triangles, inline for the block walk of game/atari.cpp (1300 triangles a frame
// in the village).
#include "atari.h"
#include "math_sub.h"

struct AtLine {
    Vec from;
    Vec to;
    Vec dir;       // to - from
    u32 reject;    // a triangle with one of these attributes is ignored
    f32 length;
    f32 reach;     // no hit farther than this from `from` is wanted
};

static inline f32 atDot(const Vec& a, const Vec& b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

// (edge x dir) . (from - corner): negative on the outer side of the edge
static inline f32 atEdgeSide(const Vec& edge, const AtLine& line, f32 x, f32 y, f32 z)
{
    f32 cx = edge.y * line.dir.z - edge.z * line.dir.y;
    f32 cy = edge.z * line.dir.x - edge.x * line.dir.z;
    f32 cz = edge.x * line.dir.y - edge.y * line.dir.x;
    return cx * x + cy * y + cz * z;
}

// The attribute word and the crossing, or 0.
static inline __attribute__((always_inline)) u32 atLineTriangle(const cSat* sat, const SAT_POLY* poly, const AtLine& line, Vec* cross)
{
    const u32 attr = poly->m_Status;
    if (attr & line.reject) {
        return 0;
    }
    const Vec* vtx = sat->vtx;
    const Vec& v0 = vtx[poly->v[0]];
    const Vec& n = sat->norm_p[poly->m_Normal];
    const f32 x = line.from.x - v0.x, y = line.from.y - v0.y, z = line.from.z - v0.z;
    const f32 from = x * n.x + y * n.y + z * n.z;
    const f32 to = (line.to.x - v0.x) * n.x + (line.to.y - v0.y) * n.y + (line.to.z - v0.z) * n.z;
    if (from * to > 0.0f) {
        return 0;
    }
    // Beyond the nearest hit so far. Not for a segment almost in the triangle's plane, where the ratio is rounding noise.
    const f32 height = fabsf(from) + fabsf(to);
    if (height > line.length * 0.01f && fabsf(from) * line.length > height * line.reach) {
        return 0;
    }
    const Vec* edge = sat->edge_p;
    if (atEdgeSide(edge[poly->e[0]], line, x, y, z) < 0.0f) {
        return 0;
    }
    const Vec& v1 = vtx[poly->v[1]];
    if (atEdgeSide(edge[poly->e[1]], line, line.from.x - v1.x, line.from.y - v1.y, line.from.z - v1.z) < 0.0f) {
        return 0;
    }
    const Vec& v2 = vtx[poly->v[2]];
    if (atEdgeSide(edge[poly->e[2]], line, line.from.x - v2.x, line.from.y - v2.y, line.from.z - v2.z) < 0.0f) {
        return 0;
    }
    const f32 t = -from / atDot(line.dir, n);
    if (t >= 1.0f || t < 0.0f) {
        return 0;
    }
    const f32 plane = atDot(n, v0);
    const f32 s0 = atDot(n, line.from) - plane;
    const f32 s1 = atDot(n, line.to) - plane;
    if (s0 * s1 < 0.0f) {
        const f32 rate = fabsf(s1) / (fabsf(s0) + fabsf(s1));
        cross->x = line.from.x * rate + line.to.x * (1.0f - rate);
        cross->y = line.from.y * rate + line.to.y * (1.0f - rate);
        cross->z = line.from.z * rate + line.to.z * (1.0f - rate);
    } else {
        *cross = line.to;
    }
    return attr | SAT_ATTR_HIT;
}

#endif
