/* ge_imm.h: GE-native immediate draws for game code (2D, HUD, text, filters, effects).
 * The caller gets n GE vertices (GeVtx, GU_TEXTURE_32BITF | GU_COLOR_8888 | GU_VERTEX_32BITF) in the vertex pool and
 * fills them: positions in view space of the current projection (GXSetProjection; VIEW = MODEL = identity, so the
 * caller transforms with its own matrix: ge_xf), colour = the final vertex colour (texture x colour on the GE), uv in
 * texture units (0..1). The GE state of a site is a constant GeMode in GE terms. Draws with the same mode and texture
 * are batched until another draw, a GX call or the frame end. */
#ifndef GE_IMM_H
#define GE_IMM_H
#ifdef __cplusplus
extern "C" {
#endif
#ifndef GE_IMM_NO_VTX
typedef struct {
    float u, v;
    unsigned c;
    float x, y, z;
} GeVtx;
#endif
typedef struct {
    unsigned char op, src, dst, zf, at, aref, tfx, fl;
} GeMode;

/* primitives: the GE's (pspgu.h GU_*) plus quads (4 vertices each, in GX order) */
enum { GE_POINTS, GE_LINES, GE_LINE_STRIP, GE_TRIS, GE_STRIP, GE_FAN, GE_SPRITES, GE_QUADS };
/* blend: op+1 (0 = off), GE factors (GU_SRC_COLOR..GU_FIX), GE_ONE / GE_ZERO = GU_FIX with 0xFFFFFF / 0 */
enum { GE_F_SC, GE_F_ISC, GE_F_SA, GE_F_ISA, GE_F_DA, GE_F_IDA, GE_ONE = 11, GE_ZERO = 12 };
#define GE_NOBLEND 0, 0, 0
#define GE_ALPHA 1, GE_F_SA, GE_F_ISA /* GX (1, SRCALPHA, INVSRCALPHA) */
#define GE_ADDA 1, GE_F_SA, GE_ONE    /* GX (1, SRCALPHA, ONE) */
#define GE_ADD 1, GE_ONE, GE_ONE      /* GX (1, ONE, ONE) */
#define GE_MULD 1, GE_F_SC, GE_ONE    /* GX (1, DSTCLR, ONE): dst x src + dst */
#define GE_MUL 1, GE_F_SC, GE_ZERO    /* GX (1, DSTCLR, ZERO): dst x src */
#define GE_SUB 3, GE_ONE, GE_ONE      /* GX blend type 3: dst - src */
/* depth (GE functions; the GE's depth range is reversed: GX LEQUAL = GE_GEQ, GX LESS = GE_GT); 0 = no test */
enum { GE_Z_NEVER = 1, GE_Z_ALWAYS, GE_Z_EQ, GE_Z_NE, GE_Z_LT, GE_Z_LE, GE_Z_GT, GE_Z_GE };
#define GE_NOZ 0
/* alpha test: GE function + 1 and reference; GE_NOAT = off */
#define GE_AT_GT(r) 7, (r) /* GX alpha compare (GREATER r) */
#define GE_NOAT 0, 0
/* texture function: GE TFX | tcc << 3 | colour doubling << 4 */
enum { GE_T_MOD = 0, GE_T_DECAL, GE_T_BLEND, GE_T_REPLACE, GE_T_ADD, GE_TCC = 8, GE_DBL = 16 };
#define GE_T_MODA (GE_T_MOD | GE_TCC) /* texture x vertex colour, RGBA */
/* flags */
enum { GE_ZW = 1, GE_FOG = 2, GE_CULL = 4, GE_NOCOL = 8, GE_NT = 16, GE_CAP = 32, GE_AW = 64 };
/* GE_AW: alpha written too (GXSetAlphaUpdate(1) / GXSetDstAlpha); GE_NOCOL: colour masked. GE_NT: untextured. GE_FOG:
 * the room's fog (3D draws). GE_CAP: blended 3D particles over a quarter of the screen fade (fill rate). */

/* n vertices to fill (never NULL: a dropped draw gets scratch memory). tex / mask: GXTexObj (GXInitTexObj*), or 0. */
GeVtx *ge_imm(const GeMode *m, int prim, int n, const void *tex, const void *mask);
/* a line strip (2..64 points, untextured) as wide as GXSetLineWidth(width) made it: sixths of an EFB pixel */
void ge_imm_line_strip(const GeMode *m, int n, const GeVtx *p, int width);
/* heat haze (haze.inl): the picture so far drawn back on a grid of 4 x 4 points (view space, row by row; uv on the
 * mask), each reading it move x the screen's size away; mask: alpha, or 0 */
void ge_imm_haze(const GeMode *m, const GeVtx grid[16], const float move[16][2], const void *mask);
/* a flat sheet much larger than the screen (water, fog): corners q[0..3] in view space with uv; uv past 0..1 repeats
 * the texture. Cut to the visible screen and into depth steps here: the GE drops triangles that reach far off screen.
 * 0: not drawn, the texture cannot repeat (size not a power of two). */
int ge_imm_sheet(const GeMode *m, const GeVtx *q, const void *tex);
void ge_imm_flush(void);
/* GXLoadTlut for a CI texture of the next ge_imm (slot 0 colour, 1 mask): flushes the batch only when it changes */
void ge_imm_tlut(const void *tlut, int slot);
/* a full-screen untextured quad, colour c (ge_rgba) at view depth z, in the current orthographic projection; before any
 * other draw of the frame it goes into the frame's clear when the result is the same */
void ge_imm_fill(const GeMode *m, unsigned c, float z);

static inline unsigned ge_rgba(unsigned r, unsigned g, unsigned b, unsigned a)
{
    return a << 24 | b << 16 | g << 8 | r;
}
/* GameCube Mtx (3x4) x position */
static inline void ge_xf(GeVtx *v, const float (*m)[4], float x, float y, float z)
{
    v->x = m[0][0] * x + m[0][1] * y + m[0][2] * z + m[0][3];
    v->y = m[1][0] * x + m[1][1] * y + m[1][2] * z + m[1][3];
    v->z = m[2][0] * x + m[2][1] * y + m[2][2] * z + m[2][3];
}
/* Unit quad (0,1) (1,1) (1,0) (0,0) through m, uv = um x (x, 1 - y): corners by adds of m's columns, no multiplies
 * (EspCommonTrans: the scalar 4 x ge_xf was its hottest loop). Same values up to float rounding. */
static inline void ge_unit_quad(GeVtx *v, const float (*m)[4], const float (*um)[4], unsigned c)
{
    const float tx = m[0][3], ty = m[1][3], tz = m[2][3];
    const float ax = tx + m[0][0], ay = ty + m[1][0], az = tz + m[2][0]; /* (1,0) */
    const float u0 = um[0][2] + um[0][3], w0 = um[1][2] + um[1][3];      /* uv at s 0, t 0 */
    v[3].x = tx;
    v[3].y = ty;
    v[3].z = tz;
    v[2].x = ax;
    v[2].y = ay;
    v[2].z = az;
    v[1].x = ax + m[0][1];
    v[1].y = ay + m[1][1];
    v[1].z = az + m[2][1];
    v[0].x = tx + m[0][1];
    v[0].y = ty + m[1][1];
    v[0].z = tz + m[2][1];
    v[0].u = u0;
    v[0].v = w0; /* s 0, t 0 */
    v[1].u = u0 + um[0][0];
    v[1].v = w0 + um[1][0]; /* s 1, t 0 */
    v[2].u = u0 + um[0][0] + um[0][1];
    v[2].v = w0 + um[1][0] + um[1][1]; /* s 1, t 1 */
    v[3].u = u0 + um[0][1];
    v[3].v = w0 + um[1][1]; /* s 0, t 1 */
    v[0].c = v[1].c = v[2].c = v[3].c = c;
}
static inline void ge_v(GeVtx *v, float x, float y, float z, float u, float t, unsigned c)
{
    v->x = x;
    v->y = y;
    v->z = z;
    v->u = u;
    v->v = t;
    v->c = c;
}
#ifdef __cplusplus
}
#endif
#endif
