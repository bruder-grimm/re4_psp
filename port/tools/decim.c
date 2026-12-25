/* decim.c: gemodel._decimate (tol=None, loose=False, free=False, sym=False, turn=None) in C, called through ctypes
 * (gemodel._decimate_c). Same algorithm, same order of operations: positions and texcoords are integers, so the integer
 * parts (normals, flip test, uv Gram terms) are exact like Python's ints, float parts are the same double operations
 * (build with -ffp-contract=off). Python's (cost, p, q) heap order is a total order, so the collapse sequence is the same. */
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* FNV-1a (gemodel.fnv) */
uint32_t fnv(const uint8_t *p, long n, uint32_t h)
{
    while (n-- > 0) h = (h ^ *p++) * 0x01000193u;
    return h;
}

typedef __int128 i128;
typedef struct { int *a; int n, cap; } IVec;

static void iv_push(IVec *v, int x)
{
    if (v->n == v->cap) {
        v->cap = v->cap ? v->cap * 2 : 4;
        v->a = realloc(v->a, v->cap * sizeof(int));
    }
    v->a[v->n++] = x;
}
static int iv_has(const IVec *v, int x)
{
    for (int i = 0; i < v->n; i++)
        if (v->a[i] == x) return 1;
    return 0;
}
static void iv_del(IVec *v, int x)
{
    for (int i = 0; i < v->n; i++)
        if (v->a[i] == x) { v->a[i] = v->a[--v->n]; return; }
}
static void iv_add(IVec *v, int x) { if (!iv_has(v, x)) iv_push(v, x); }

/* ---- the model ---- */
static int nt, nv, np_;
static int *T;            /* 3 * nt, current triangles; dead: tdead */
static char *tdead;
static const int *OT;     /* original (merged) triangles */
static const int *P;      /* 3 * nv integer positions */
static const int *pid, *bone;
static const double *UV;  /* 2 * nv or NULL */
static double uvtol, hmax;
static IVec *vt;          /* vertex -> live triangles */
static int *gstart, *gv;  /* position -> its vertices (CSR) */
static int *ppos;         /* 3 * np_ */
static char *locked, *dead, *bnkey;
static IVec *bn;          /* position -> open-edge neighbours */
static double *Q;         /* 10 * np_ */
static IVec *rep;         /* hmax: position -> original surface points */
static double *PTS; static int npts;
static int *stamp; static int gen;
static int *tstamp; static int tgen;
static int *pstamp; static int pgen;

/* ---- heap of (cost, p, q), Python tuple order ---- */
typedef struct { double c; int p, q; } HE;
static HE *heap; static long hn, hcap;
static int he_lt(const HE *x, const HE *y)
{
    if (x->c != y->c) return x->c < y->c;
    if (x->p != y->p) return x->p < y->p;
    return x->q < y->q;
}
static void hpush(double c, int p, int q)
{
    if (hn == hcap) { hcap = hcap ? hcap * 2 : 1024; heap = realloc(heap, hcap * sizeof(HE)); }
    long i = hn++;
    HE e = { c, p, q };
    while (i > 0) {
        long u = (i - 1) / 2;
        if (!he_lt(&e, &heap[u])) break;
        heap[i] = heap[u]; i = u;
    }
    heap[i] = e;
}
static HE hpop(void)
{
    HE top = heap[0], e = heap[--hn];
    long i = 0;
    for (;;) {
        long l = 2 * i + 1, r = l + 1, m = i;
        const HE *best = &e;
        if (l < hn && he_lt(&heap[l], best)) { m = l; best = &heap[l]; }
        if (r < hn && he_lt(&heap[r], best)) { m = r; }
        if (m == i) break;
        heap[i] = heap[m]; i = m;
    }
    if (hn) heap[i] = e;
    return top;
}

/* ---- exact helpers ---- */
static void normal_i(const int *a, const int *b, const int *c, int64_t n[3])
{
    int64_t ux = b[0] - a[0], uy = b[1] - a[1], uz = b[2] - a[2];
    int64_t vx = c[0] - a[0], vy = c[1] - a[1], vz = c[2] - a[2];
    n[0] = uy * vz - uz * vy; n[1] = uz * vx - ux * vz; n[2] = ux * vy - uy * vx;
}
static int bitlen(unsigned __int128 x)
{
    uint64_t hi = (uint64_t)(x >> 64), lo = (uint64_t)x;
    return hi ? 128 - __builtin_clzll(hi) : lo ? 64 - __builtin_clzll(lo) : 0;
}
/* Python int / int: the correctly rounded quotient */
static double cr_div(i128 num, i128 den)
{
    int neg = (num < 0) != (den < 0);
    unsigned __int128 a = num < 0 ? -(unsigned __int128)num : (unsigned __int128)num;
    unsigned __int128 b = den < 0 ? -(unsigned __int128)den : (unsigned __int128)den;
    if (a == 0) return neg ? -0.0 : 0.0;
    if (a < ((unsigned __int128)1 << 53) && b < ((unsigned __int128)1 << 53)) {
        double r = (double)(uint64_t)a / (double)(uint64_t)b;
        return neg ? -r : r;
    }
    unsigned __int128 q = a / b, r = a % b;
    int e = 0;
    while (bitlen(q) < 56) { q = q * 2 + (r * 2 >= b); r = r * 2 >= b ? r * 2 - b : r * 2; e--; }
    q = q * 2 + (r != 0); e--;                     /* sticky bit below the rounding position */
    double d = ldexp((double)q, e);
    return neg ? -d : d;
}
static double i2d(i128 x) { return (double)x; }

/* ---- Python's helpers ---- */
static int uv_ok(int t, int v)
{
    const int *o = &OT[3 * t];
    int a = o[0], b = o[1], c = o[2];
    const int *A = &P[3 * a], *B = &P[3 * b], *C = &P[3 * c], *Pv = &P[3 * v];
    int64_t e1[3], e2[3], d[3];
    for (int k = 0; k < 3; k++) { e1[k] = B[k] - A[k]; e2[k] = C[k] - A[k]; d[k] = Pv[k] - A[k]; }
    i128 g11 = (i128)e1[0] * e1[0] + (i128)e1[1] * e1[1] + (i128)e1[2] * e1[2];
    i128 g12 = (i128)e1[0] * e2[0] + (i128)e1[1] * e2[1] + (i128)e1[2] * e2[2];
    i128 g22 = (i128)e2[0] * e2[0] + (i128)e2[1] * e2[1] + (i128)e2[2] * e2[2];
    i128 det = g11 * g22 - g12 * g12, gg = g11 * g22;
    double thr = 1e-9 * (gg > 0 ? i2d(gg) : 1e-30);
    if (det <= (i128)floor(thr)) return 1;
    i128 r1 = (i128)d[0] * e1[0] + (i128)d[1] * e1[1] + (i128)d[2] * e1[2];
    i128 r2 = (i128)d[0] * e2[0] + (i128)d[1] * e2[1] + (i128)d[2] * e2[2];
    double s_ = cr_div(g22 * r1 - g12 * r2, det), t_ = cr_div(g11 * r2 - g12 * r1, det);
    for (int k = 0; k < 2; k++) {
        double ua = UV[2 * a + k], ub = UV[2 * b + k], uc = UV[2 * c + k], uv_ = UV[2 * v + k];
        if (!(fabs(ua + s_ * (ub - ua) + t_ * (uc - ua) - uv_) <= uvtol)) return 0;
    }
    return 1;
}
static double qcost(const double *q, int pv)
{
    double x = ppos[3 * pv], y = ppos[3 * pv + 1], z = ppos[3 * pv + 2];
    return (q[0] * x * x + 2 * q[1] * x * y + 2 * q[2] * x * z + 2 * q[3] * x + q[4] * y * y + 2 * q[5] * y * z +
            2 * q[6] * y + q[7] * z * z + 2 * q[8] * z + q[9]);
}
static double cost(int pu, int pv) { return qcost(&Q[10 * pu], pv); }

static void pnbrs(int p, IVec *out)
{
    out->n = 0; gen++;
    for (int i = gstart[p]; i < gstart[p + 1]; i++) {
        IVec *ts = &vt[gv[i]];
        for (int j = 0; j < ts->n; j++) {
            const int *tr = &T[3 * ts->a[j]];
            for (int k = 0; k < 3; k++) {
                int r = pid[tr[k]];
                if (r != p && stamp[r] != gen) { stamp[r] = gen; iv_push(out, r); }
            }
        }
    }
}
static void push(int p)
{
    if (locked[p]) return;
    IVec nb = { 0 };
    pnbrs(p, &nb);
    for (int i = 0; i < nb.n; i++) {
        int q = nb.a[i];
        if (!bnkey[p] || iv_has(&bn[p], q)) hpush(cost(p, q), p, q);
    }
    free(nb.a);
}

/* ---- hmax: the original surface ---- */
typedef struct { int64_t key; int first, n; } Cell;          /* n points from GP[3 * first] */
static Cell *cells; static int ncells; static int *cslot; static long ncell_cap;   /* cslot: hash slot -> cell, -1: empty */
static double *GP; static double *ORIG; static long norig;
static int cbits;
static long chash(int64_t k) { uint64_t h = ((uint64_t)k ^ ((uint64_t)k >> 29)) * 0x9E3779B97F4A7C15ull; return (long)(h >> (64 - cbits)); }
static int64_t ckey(int64_t x, int64_t y, int64_t z) { return ((x & 0x1FFFFF) << 42) | ((y & 0x1FFFFF) << 21) | (z & 0x1FFFFF); }
static int64_t cidx(double v) { return (int64_t)floor(v / hmax); }
static long cfind(int64_t k)
{
    long h = chash(k);
    while (cslot[h] >= 0 && cells[cslot[h]].key != k) h = (h + 1) & (ncell_cap - 1);
    return h;
}
/* the hash grid (cells of hmax) over ORIG: GP = its points sorted by cell */
static void grid_build(void)
{
    int cap = 0, prev = -1;
    ncell_cap = 1024; cbits = 10; ncells = 0; cells = NULL;
    cslot = malloc(ncell_cap * sizeof(int));
    memset(cslot, -1, ncell_cap * sizeof(int));
    int *of = malloc((norig ? norig : 1) * sizeof(int));     /* point -> its cell */
    for (long i = 0; i < norig; i++) {
        int64_t k = ckey(cidx(ORIG[3 * i]), cidx(ORIG[3 * i + 1]), cidx(ORIG[3 * i + 2]));
        if (prev < 0 || cells[prev].key != k) {               /* samples of one face come cell by cell */
            long h = cfind(k);
            prev = cslot[h];
            if (prev < 0) {
                if (ncells == cap) { cap = cap ? cap * 2 : 512; cells = realloc(cells, cap * sizeof(Cell)); }
                prev = cslot[h] = ncells;
                cells[ncells++] = (Cell){ k, 0, 0 };
                if (2L * ncells > ncell_cap) {
                    ncell_cap *= 2; cbits++;
                    cslot = realloc(cslot, ncell_cap * sizeof(int));
                    memset(cslot, -1, ncell_cap * sizeof(int));
                    for (int c = 0; c < ncells; c++) cslot[cfind(cells[c].key)] = c;
                }
            }
        }
        cells[prev].n++; of[i] = prev;
    }
    for (int c = 0, at = 0; c < ncells; c++) { cells[c].first = at; at += cells[c].n; cells[c].n = 0; }
    GP = malloc((norig ? norig : 1) * 3 * sizeof(double));
    for (long i = 0; i < norig; i++) {
        Cell *c = &cells[of[i]];
        memcpy(&GP[3 * (c->first + c->n++)], &ORIG[3 * i], 3 * sizeof(double));
    }
    free(of);
}
/* is a grid point within hmax of p (incl: at hmax too)? The own cell first: it nearly always has one; a neighbour cell
 * farther than hmax (with a margin for rounding) is skipped */
static int grid_near(const double *p, int incl)
{
    static const signed char order[27][3] = {
        { 0, 0, 0 }, { -1, 0, 0 }, { 1, 0, 0 }, { 0, -1, 0 }, { 0, 1, 0 }, { 0, 0, -1 }, { 0, 0, 1 },
        { -1, -1, 0 }, { -1, 1, 0 }, { 1, -1, 0 }, { 1, 1, 0 }, { -1, 0, -1 }, { -1, 0, 1 }, { 1, 0, -1 }, { 1, 0, 1 },
        { 0, -1, -1 }, { 0, -1, 1 }, { 0, 1, -1 }, { 0, 1, 1 },
        { -1, -1, -1 }, { -1, -1, 1 }, { -1, 1, -1 }, { -1, 1, 1 }, { 1, -1, -1 }, { 1, -1, 1 }, { 1, 1, -1 }, { 1, 1, 1 } };
    int64_t c[3];
    double gap[3][3], h2 = hmax * hmax;           /* per axis and step -1, 0, 1: squared distance to that cell, in cells */
    for (int d = 0; d < 3; d++) {
        c[d] = cidx(p[d]);
        double f = p[d] / hmax - (double)c[d];
        gap[d][0] = f * f; gap[d][1] = 0; gap[d][2] = (1 - f) * (1 - f);
    }
    for (int o = 0; o < 27; o++) {
        int x = order[o][0], y = order[o][1], z = order[o][2];
        if (gap[0][x + 1] + gap[1][y + 1] + gap[2][z + 1] > 1.0001) continue;
        int at = cslot[cfind(ckey(c[0] + x, c[1] + y, c[2] + z))];
        if (at < 0) continue;
        const Cell *e = &cells[at];
        const double *g = &GP[3 * e->first];
        for (int i = 0; i < e->n; i++, g += 3) {
            double a = p[0] - g[0], b = p[1] - g[1], q = p[2] - g[2], r = a * a + b * b + q * q;
            if (incl ? sqrt(r) <= hmax : r < h2) return 1;
        }
    }
    return 0;
}
static void orig_build(void)
{
    long cap = 1024; norig = 0; ORIG = malloc(cap * 3 * sizeof(double));
    for (int t = 0; t < nt; t++) {
        const int *A = &P[3 * OT[3 * t]], *B = &P[3 * OT[3 * t + 1]], *C = &P[3 * OT[3 * t + 2]];
        double ab = 0, bc = 0, ca = 0;
        for (int d = 0; d < 3; d++) {
            double x = (double)A[d] - B[d], y = (double)B[d] - C[d], z = (double)C[d] - A[d];
            ab += x * x; bc += y * y; ca += z * z;
        }
        double L = fmax(sqrt(ab), fmax(sqrt(bc), sqrt(ca)));
        long k = (long)(L * 2 / hmax) + 1;
        if (k > 64) k = 64;
        if (k < 1) k = 1;
        for (long i = 0; i <= k; i++)
            for (long j = 0; j <= k - i; j++) {
                double w0 = (double)i / k, w1 = (double)j / k, w2 = (double)(k - i - j) / k;
                if (norig == cap) { cap *= 2; ORIG = realloc(ORIG, cap * 3 * sizeof(double)); }
                for (int d = 0; d < 3; d++) ORIG[3 * norig + d] = w0 * A[d] + w1 * B[d] + w2 * C[d];
                norig++;
            }
    }
    grid_build();
}
/* cKDTree.query(p, distance_upper_bound=hmax)[0] <= hmax: an original sample within hmax */
static int orig_near(const double *p) { return grid_near(p, 0); }
static int faces_ok(const double *F, int nf)
{
    for (int f = 0; f < nf; f++) {
        const double *a = &F[9 * f], *b = a + 3, *c = a + 6;
        double q[4][3];
        for (int d = 0; d < 3; d++) {
            q[0][d] = (a[d] + b[d] + c[d]) / 3;
            q[1][d] = (a[d] + b[d]) / 2; q[2][d] = (b[d] + c[d]) / 2; q[3][d] = (c[d] + a[d]) / 2;
        }
        for (int i = 0; i < 4; i++)
            if (!orig_near(q[i])) return 0;
    }
    double L = 0;
    for (int f = 0; f < nf; f++) {
        const double *a = &F[9 * f], *b = a + 3, *c = a + 6;
        double ab = 0, bc = 0, ca = 0;
        for (int d = 0; d < 3; d++) { ab += (a[d] - b[d]) * (a[d] - b[d]); bc += (b[d] - c[d]) * (b[d] - c[d]); ca += (c[d] - a[d]) * (c[d] - a[d]); }
        L = fmax(L, fmax(sqrt(ab), fmax(sqrt(bc), sqrt(ca))));
    }
    long k = (long)(L * 2 / hmax) + 1;
    if (k > 64) k = 64;
    if (k < 1) k = 1;
    for (long i = 0; i <= k; i++)
        for (long j = 0; j <= k - i; j++) {
            double w0 = (double)i / k, w1 = (double)j / k, w2 = (double)(k - i - j) / k;
            for (int f = 0; f < nf; f++) {
                const double *a = &F[9 * f];
                double s[3];
                for (int d = 0; d < 3; d++) s[d] = w0 * a[d] + w1 * a[3 + d] + w2 * a[6 + d];
                if (!orig_near(s)) return 0;
            }
        }
    return 1;
}
/* every point within hmax of a triangle of F (exact point-triangle distance, numpy's operation order). The triangle that had
 * the last point is tried first; one whose box is farther than hmax + 1 unit is skipped, but never a triangle without area:
 * the distance below is 0 for those, wherever the point is (as in the Python version) */
static int near_ok(const double *q, int nq, const double *F, int nf)
{
    static double *box; static int bcap;
    double h2 = hmax * hmax, m = hmax + 1;
    if (nf > bcap) { bcap = nf * 2; box = realloc(box, bcap * 6 * sizeof(double)); }
    for (int f = 0; f < nf; f++) {
        const double *A = &F[9 * f];
        double e0[3], e1[3];
        for (int k = 0; k < 3; k++) {
            box[6 * f + k] = fmin(A[k], fmin(A[3 + k], A[6 + k])) - m; box[6 * f + 3 + k] = fmax(A[k], fmax(A[3 + k], A[6 + k])) + m;
            e0[k] = A[3 + k] - A[k]; e1[k] = A[6 + k] - A[k];
        }
        if (e0[1] * e1[2] == e0[2] * e1[1] && e0[2] * e1[0] == e0[0] * e1[2] && e0[0] * e1[1] == e0[1] * e1[0]) return 1;
    }
    int last = 0;
    for (int i = 0; i < nq; i++) {
        const double *p = &q[3 * i];
        int ok = 0;
        for (int g_ = 0; g_ < nf && !ok; g_++) {
            int f = g_ == 0 ? last : g_ <= last ? g_ - 1 : g_;
            const double *x = &box[6 * f];
            if (p[0] < x[0] || p[1] < x[1] || p[2] < x[2] || p[0] > x[3] || p[1] > x[4] || p[2] > x[5]) continue;
            const double *A = &F[9 * f], *B = A + 3, *C = A + 6;
            double e0[3], e1[3], e2[3], n[3], d[3];
            for (int k = 0; k < 3; k++) { e0[k] = B[k] - A[k]; e1[k] = C[k] - A[k]; e2[k] = C[k] - B[k]; d[k] = p[k] - A[k]; }
            n[0] = e0[1] * e1[2] - e0[2] * e1[1]; n[1] = e0[2] * e1[0] - e0[0] * e1[2]; n[2] = e0[0] * e1[1] - e0[1] * e1[0];
            double nn = fmax(n[0] * n[0] + n[1] * n[1] + n[2] * n[2], 1e-30);
            double h = d[0] * n[0] + d[1] * n[1] + d[2] * n[2];
            double c1[3] = { d[1] * e1[2] - d[2] * e1[1], d[2] * e1[0] - d[0] * e1[2], d[0] * e1[1] - d[1] * e1[0] };
            double c2[3] = { e0[1] * d[2] - e0[2] * d[1], e0[2] * d[0] - e0[0] * d[2], e0[0] * d[1] - e0[1] * d[0] };
            double v_ = (c1[0] * n[0] + c1[1] * n[1] + c1[2] * n[2]) / nn, w_ = (c2[0] * n[0] + c2[1] * n[1] + c2[2] * n[2]) / nn;
            double D = (v_ >= 0 && w_ >= 0 && v_ + w_ <= 1) ? h * h / nn : INFINITY;
            const double *O[3] = { A, A, B }, *E[3] = { e0, e1, e2 };
            for (int s = 0; s < 3; s++) {
                double g[3];
                for (int k = 0; k < 3; k++) g[k] = p[k] - O[s][k];
                double ee = fmax(E[s][0] * E[s][0] + E[s][1] * E[s][1] + E[s][2] * E[s][2], 1e-30);
                double t = (g[0] * E[s][0] + g[1] * E[s][1] + g[2] * E[s][2]) / ee;
                t = t < 0 ? 0 : t > 1 ? 1 : t;
                for (int k = 0; k < 3; k++) g[k] = g[k] - t * E[s][k];
                D = fmin(D, g[0] * g[0] + g[1] * g[1] + g[2] * g[2]);
            }
            if (D <= h2) { ok = 1; last = f; }
        }
        if (!ok) return 0;
    }
    return 1;
}

static int intcmp(const void *a, const void *b) { int x = *(const int *)a, y = *(const int *)b; return (x > y) - (x < y); }
static void rep_unique(IVec *v)
{
    if (v->n < 2) return;
    qsort(v->a, v->n, sizeof(int), intcmp);
    int m = 1;
    for (int i = 1; i < v->n; i++)
        if (v->a[i] != v->a[m - 1]) v->a[m++] = v->a[i];
    v->n = m;
}

/* ---- point dedupe for rep (Python: ids dict on exact tuples) ---- */
typedef struct { double x, y, z; int id; } PKey;
static PKey *ptab; static long pcap; static int pbits;
static long phash(double x, double y, double z)
{
    uint64_t a, b, c;
    memcpy(&a, &x, 8); memcpy(&b, &y, 8); memcpy(&c, &z, 8);
    uint64_t h = a ^ (a >> 32);
    h = (h ^ b ^ (b >> 32)) * 0x9E3779B97F4A7C15ull;
    h = (h ^ c ^ (c >> 32)) * 0xC2B2AE3D27D4EB4Full;
    return (long)(h >> (64 - pbits));
}
static int pt_id(double x, double y, double z)
{
    if ((long)npts * 2 >= pcap) {
        PKey *old = ptab; long oc = pcap;
        pcap = pcap ? pcap * 2 : 4096; pbits = pbits ? pbits + 1 : 12;
        ptab = malloc(pcap * sizeof(PKey));
        for (long i = 0; i < pcap; i++) ptab[i].id = -1;
        for (long i = 0; i < oc; i++)
            if (old[i].id >= 0) {
                long h = phash(old[i].x, old[i].y, old[i].z);
                while (ptab[h].id >= 0) h = (h + 1) & (pcap - 1);
                ptab[h] = old[i];
            }
        free(old);
    }
    long h = phash(x, y, z);
    while (ptab[h].id >= 0) {
        if (ptab[h].x == x && ptab[h].y == y && ptab[h].z == z) return ptab[h].id;
        h = (h + 1) & (pcap - 1);
    }
    ptab[h].x = x; ptab[h].y = y; ptab[h].z = z; ptab[h].id = npts;
    PTS = realloc(PTS, (size_t)(npts + 1) * 3 * sizeof(double));
    PTS[3 * npts] = x; PTS[3 * npts + 1] = y; PTS[3 * npts + 2] = z;
    return npts++;
}

static int tri_has(const int *tr, int v) { return tr[0] == v || tr[1] == v || tr[2] == v; }

/* ---- collapse ---- */
static IVec mu, mv;           /* plan: u -> v */
static double *fbuf; static long fcap;
static double *fbuf_get(long n) { if (n > fcap) { fcap = n * 2; fbuf = realloc(fbuf, fcap * sizeof(double)); } return fbuf; }
static double *mbuf; static long mcap;
static double *qbuf; static long qcap;
static int live;

static int mget(int w)
{
    for (int i = 0; i < mu.n; i++)
        if (mu.a[i] == w) return mv.a[i];
    return -1;
}
static int plan(int pu, int pv)
{
    mu.n = mv.n = 0;
    for (int i = gstart[pu]; i < gstart[pu + 1]; i++) {
        int u = gv[i], w = -1, cnt = 0;
        IVec *ts = &vt[u];
        for (int j = 0; j < ts->n && cnt < 2; j++) {
            const int *tr = &T[3 * ts->a[j]];
            for (int k = 0; k < 3; k++)
                if (pid[tr[k]] == pv && tr[k] != w) { if (cnt == 0) { w = tr[k]; cnt = 1; } else { cnt = 2; break; } }
        }
        if (cnt != 1 || bone[w] != bone[u]) return 0;
        iv_push(&mu, u); iv_push(&mv, w);
    }
    return mu.n > 0;
}
static void face_of(int t, double *out)   /* positions of triangle t with the plan applied */
{
    for (int k = 0; k < 3; k++) {
        int w = T[3 * t + k], m = mget(w);
        const int *p = &P[3 * (m >= 0 ? m : w)];
        out[3 * k] = p[0]; out[3 * k + 1] = p[1]; out[3 * k + 2] = p[2];
    }
}
static int collapse(int pu, int pv)
{
    if (dead[pu] || dead[pv] || pu == pv) return 0;
    IVec ring = { 0 };
    pnbrs(pu, &ring);
    int found = 0;
    for (int i = 0; i < ring.n; i++) if (ring.a[i] == pv) found = 1;
    if (!found || !plan(pu, pv)) { free(ring.a); return 0; }
    for (int i = 0; i < mu.n; i++) {
        int u = mu.a[i], v = mv.a[i];
        IVec *ts = &vt[u];
        for (int j = 0; j < ts->n; j++) {
            int t = ts->a[j];
            const int *tr = &T[3 * t];
            if (tri_has(tr, v)) continue;
            int64_t n0[3], n1[3];
            normal_i(&P[3 * tr[0]], &P[3 * tr[1]], &P[3 * tr[2]], n0);
            int r0 = tr[0] == u ? v : tr[0], r1 = tr[1] == u ? v : tr[1], r2 = tr[2] == u ? v : tr[2];
            normal_i(&P[3 * r0], &P[3 * r1], &P[3 * r2], n1);
            if ((i128)n0[0] * n1[0] + (i128)n0[1] * n1[1] + (i128)n0[2] * n1[2] <= 0) { free(ring.a); return 0; }
            if (UV && !uv_ok(t, v)) { free(ring.a); return 0; }
        }
    }
    if (hmax > 0) {
        iv_push(&ring, pu); iv_push(&ring, pv);
        /* ts: the live triangles of the ring's vertices */
        tgen++;
        IVec ts = { 0 };
        for (int r = 0; r < ring.n; r++)
            for (int i = gstart[ring.a[r]]; i < gstart[ring.a[r] + 1]; i++) {
                IVec *x = &vt[gv[i]];
                for (int j = 0; j < x->n; j++)
                    if (tstamp[x->a[j]] != tgen) { tstamp[x->a[j]] = tgen; iv_push(&ts, x->a[j]); }
            }
        double *near = fbuf_get((long)ts.n * 9 + 9);
        int nn = 0;
        for (int i = 0; i < ts.n; i++) {
            int t = ts.a[i];
            const int *tr = &T[3 * t];
            int gone = 0;
            for (int k = 0; k < 3 && !gone; k++) { int m = mget(tr[k]); if (m >= 0 && tri_has(tr, m)) gone = 1; }
            if (gone) continue;
            double *f = &near[9 * nn];
            face_of(t, f);
            int eq01 = f[0] == f[3] && f[1] == f[4] && f[2] == f[5];
            int eq12 = f[3] == f[6] && f[4] == f[7] && f[5] == f[8];
            int eq02 = f[0] == f[6] && f[1] == f[7] && f[2] == f[8];
            if (!eq01 && !eq12 && !eq02) nn++;
        }
        free(ts.a);
        /* qs: the points the ring stands for */
        pgen++;
        long nq = 0;
        for (int r = 0; r < ring.n; r++) {
            IVec *x = &rep[ring.a[r]];
            for (int j = 0; j < x->n; j++)
                if (pstamp[x->a[j]] != pgen) {
                    pstamp[x->a[j]] = pgen;
                    if (nq * 3 + 3 > qcap) { qcap = (nq * 3 + 3) * 2; qbuf = realloc(qbuf, qcap * sizeof(double)); }
                    memcpy(&qbuf[3 * nq], &PTS[3 * x->a[j]], 3 * sizeof(double));
                    nq++;
                }
        }
        if (nq) {
            double c[3] = { ppos[3 * pu], ppos[3 * pu + 1], ppos[3 * pu + 2] };
            if (!nn || !near_ok(c, 1, near, nn)) { free(ring.a); return 0; }
        }
        long nm = 0;
        for (int i = gstart[pu]; i < gstart[pu + 1]; i++) {
            int u = gv[i], v = mget(u);
            IVec *x = &vt[u];
            for (int j = 0; j < x->n; j++) {
                if (tri_has(&T[3 * x->a[j]], v)) continue;
                if (nm * 9 + 9 > mcap) { mcap = (nm * 9 + 9) * 2; mbuf = realloc(mbuf, mcap * sizeof(double)); }
                face_of(x->a[j], &mbuf[9 * nm]);
                nm++;
            }
        }
        if (nm && !faces_ok(mbuf, (int)nm)) { free(ring.a); return 0; }
        if (nq && !near_ok(qbuf, (int)nq, near, nn)) { free(ring.a); return 0; }
    }
    free(ring.a);
    for (int i = 0; i < mu.n; i++) {
        int u = mu.a[i], v = mv.a[i];
        IVec cp = { 0 };
        for (int j = 0; j < vt[u].n; j++) iv_push(&cp, vt[u].a[j]);
        for (int j = 0; j < cp.n; j++) {
            int t = cp.a[j];
            if (tdead[t]) continue;
            int *tr = &T[3 * t];
            if (tri_has(tr, v)) {
                for (int k = 0; k < 3; k++) iv_del(&vt[tr[k]], t);
                tdead[t] = 1; live--;
            } else {
                for (int k = 0; k < 3; k++) if (tr[k] == u) { tr[k] = v; break; }
                iv_add(&vt[v], t);
            }
        }
        free(cp.a);
        vt[u].n = 0;
    }
    dead[pu] = 1;
    if (bnkey[pu]) {
        IVec old = bn[pu];
        bn[pu] = (IVec){ 0 }; bnkey[pu] = 0;
        for (int i = 0; i < old.n; i++) {
            int w = old.a[i];
            if (w == pu) continue;
            iv_del(&bn[w], pu);
            if (w != pv) { iv_add(&bn[w], pv); bnkey[pv] = 1; iv_add(&bn[pv], w); }
        }
        free(old.a);
    }
    for (int k = 0; k < 10; k++) Q[10 * pv + k] = Q[10 * pv + k] + Q[10 * pu + k];
    if (hmax > 0) {
        IVec *a = &rep[pv], *b = &rep[pu], m = { 0 };   /* both sorted: merge without duplicates */
        m.cap = a->n + b->n; m.a = malloc((m.cap ? m.cap : 1) * sizeof(int));
        int i = 0, j = 0;
        while (i < a->n || j < b->n) {
            int x = j >= b->n || (i < a->n && a->a[i] <= b->a[j]) ? a->a[i++] : b->a[j++];
            if (!m.n || m.a[m.n - 1] != x) m.a[m.n++] = x;
        }
        free(a->a); free(b->a);
        *a = m; *b = (IVec){ 0 };
    }
    push(pv);
    IVec nb = { 0 };
    pnbrs(pv, &nb);
    for (int i = 0; i < nb.n; i++) push(nb.a[i]);
    free(nb.a);
    return 1;
}

static int uf_root(int *up, int p)
{
    while (up[p] != p) { up[p] = up[up[p]]; p = up[p]; }
    return p;
}
static int pair_cmp(const void *a, const void *b) { int64_t x = *(const int64_t *)a, y = *(const int64_t *)b; return (x > y) - (x < y); }

/* idx: 3*ntri merged triangles; pos 3*nvert ints; uv 2*nvert or NULL; fixed: per vertex, position in FIXED.
 * out: 3*ntri, -1 for removed triangles. Returns the live triangle count. */
int decimate(int ntri, const int *idx, int nvert, const int *pos, const int *pid_, int npos, const int *bone_,
             const double *uv, double uvtol_, const unsigned char *fixed, long target, int comp, double hmax_, int *out)
{
    nt = ntri; nv = nvert; np_ = npos; P = pos; pid = pid_; bone = bone_; UV = uv; uvtol = uvtol_; hmax = hmax_; OT = idx;
    T = malloc(3 * (size_t)nt * sizeof(int)); memcpy(T, idx, 3 * (size_t)nt * sizeof(int));
    tdead = calloc(nt, 1);
    vt = calloc(nv, sizeof(IVec));
    for (int t = 0; t < nt; t++)
        for (int k = 0; k < 3; k++) iv_add(&vt[T[3 * t + k]], t);
    /* grp: positions of used vertices */
    gstart = calloc(np_ + 2, sizeof(int)); gv = malloc((nv + 1) * sizeof(int));
    char *used = calloc(np_, 1);
    for (int v = 0; v < nv; v++) if (vt[v].n) { gstart[pid[v] + 1]++; used[pid[v]] = 1; }
    for (int p = 0; p < np_; p++) gstart[p + 1] += gstart[p];
    int *fill = calloc(np_, sizeof(int));
    for (int v = 0; v < nv; v++) if (vt[v].n) gv[gstart[pid[v]] + fill[pid[v]]++] = v;
    free(fill);
    ppos = calloc(3 * (size_t)np_, sizeof(int));
    for (int v = 0; v < nv; v++) memcpy(&ppos[3 * pid[v]], &P[3 * v], 3 * sizeof(int));
    locked = calloc(np_, 1); dead = calloc(np_, 1); bnkey = calloc(np_, 1);
    bn = calloc(np_, sizeof(IVec)); Q = calloc(10 * (size_t)np_, sizeof(double)); rep = calloc(np_, sizeof(IVec));
    stamp = calloc(np_, sizeof(int)); gen = 0;
    tstamp = calloc(nt, sizeof(int)); tgen = 0;
    for (int v = 0; v < nv; v++) if (vt[v].n && fixed[v]) locked[pid[v]] = 1;
    /* hmax: rep (surface points every hmax per position) and the dense original surface */
    npts = 0; PTS = NULL; ptab = NULL; pcap = 0; pbits = 0; cells = NULL; cslot = NULL; GP = NULL; ORIG = NULL;
    if (hmax > 0) {
        for (int t = 0; t < nt; t++) {
            const int *A = &P[3 * T[3 * t]], *B = &P[3 * T[3 * t + 1]], *C = &P[3 * T[3 * t + 2]];
            int64_t m = 0;
            const int *E[3][2] = { { A, B }, { B, C }, { C, A } };
            for (int e = 0; e < 3; e++) {
                int64_t s = 0;
                for (int d = 0; d < 3; d++) { int64_t x = E[e][0][d] - E[e][1][d]; s += x * x; }
                if (s > m) m = s;
            }
            long k = (long)(pow((double)m, .5) / hmax) + 1;
            if (k > 12) k = 12;
            if (k < 1) k = 1;
            int ps[3] = { pid[T[3 * t]], pid[T[3 * t + 1]], pid[T[3 * t + 2]] };
            for (long i = 0; i <= k; i++)
                for (long j = 0; j <= k - i; j++) {
                    double q[3];
                    for (int d = 0; d < 3; d++) {
                        int64_t s = i * A[d] + j * B[d] + (k - i - j) * C[d];
                        q[d] = (double)s / (double)k;
                    }
                    int id = pt_id(q[0], q[1], q[2]);
                    for (int r = 0; r < 3; r++) {
                        if ((r == 1 && ps[1] == ps[0]) || (r == 2 && (ps[2] == ps[0] || ps[2] == ps[1]))) continue;
                        iv_push(&rep[ps[r]], id);
                    }
                }
        }
        for (int p = 0; p < np_; p++) rep_unique(&rep[p]);
        orig_build();
        pstamp = calloc(npts + 1, sizeof(int)); pgen = 0;
    }
    /* open edges, non-manifold edges */
    int64_t *ed = malloc(3 * (size_t)nt * sizeof(int64_t));
    for (int t = 0; t < nt; t++)
        for (int k = 0; k < 3; k++) {
            int a = pid[T[3 * t + k]], b = pid[T[3 * t + (k + 1) % 3]];
            int lo = a < b ? a : b, hi = a < b ? b : a;
            ed[3 * t + k] = ((int64_t)lo << 32) | (uint32_t)hi;
        }
    qsort(ed, 3 * (size_t)nt, sizeof(int64_t), pair_cmp);
    for (long i = 0; i < 3L * nt;) {
        long j = i;
        while (j < 3L * nt && ed[j] == ed[i]) j++;
        int a = (int)(ed[i] >> 32), b = (int)(uint32_t)ed[i];
        if (j - i == 1) { bnkey[a] = bnkey[b] = 1; iv_add(&bn[a], b); iv_add(&bn[b], a); }
        else if (j - i > 2) locked[a] = locked[b] = 1;
        i = j;
    }
    free(ed);
    /* small connected pieces stay whole */
    int *up = malloc(np_ * sizeof(int)), *size = calloc(np_, sizeof(int));
    for (int p = 0; p < np_; p++) up[p] = p;
    for (int t = 0; t < nt; t++) {
        int ra = uf_root(up, pid[T[3 * t]]), rb = uf_root(up, pid[T[3 * t + 1]]), rc = uf_root(up, pid[T[3 * t + 2]]);
        up[rb] = ra; up[uf_root(up, rc)] = ra;
    }
    for (int t = 0; t < nt; t++) size[uf_root(up, pid[T[3 * t]])]++;
    for (int p = 0; p < np_; p++) if (used[p] && size[uf_root(up, p)] <= comp) locked[p] = 1;
    free(up); free(size);
    /* quadrics: faces (area weighted), then open-edge planes */
    for (int t = 0; t < nt; t++) {
        const int *a = &P[3 * T[3 * t]], *b = &P[3 * T[3 * t + 1]], *c = &P[3 * T[3 * t + 2]];
        int64_t n[3];
        normal_i(a, b, c, n);
        double ln = pow(i2d((i128)n[0] * n[0] + (i128)n[1] * n[1] + (i128)n[2] * n[2]), .5);
        if (ln < 1e-9) continue;
        double w = ln * .5, nx = (double)n[0] / ln, ny = (double)n[1] / ln, nz = (double)n[2] / ln;
        double d = -(nx * a[0] + ny * a[1] + nz * a[2]);
        double q[10] = { w * (nx * nx), w * (nx * ny), w * (nx * nz), w * (nx * d), w * (ny * ny), w * (ny * nz), w * (ny * d),
                         w * (nz * nz), w * (nz * d), w * (d * d) };
        for (int k = 0; k < 3; k++) {
            double *Qp = &Q[10 * pid[T[3 * t + k]]];
            for (int i = 0; i < 10; i++) Qp[i] = Qp[i] + q[i];
        }
    }
    for (int t = 0; t < nt; t++) {
        int64_t n[3];
        normal_i(&P[3 * T[3 * t]], &P[3 * T[3 * t + 1]], &P[3 * T[3 * t + 2]], n);
        for (int k = 0; k < 3; k++) {
            int x = T[3 * t + k], y = T[3 * t + (k + 1) % 3];
            if (!bnkey[pid[x]] || !iv_has(&bn[pid[x]], pid[y])) continue;
            int64_t ex = P[3 * y] - P[3 * x], ey = P[3 * y + 1] - P[3 * x + 1], ez = P[3 * y + 2] - P[3 * x + 2];
            int64_t mx = ey * n[2] - ez * n[1], my = ez * n[0] - ex * n[2], mz = ex * n[1] - ey * n[0];
            double lm = pow(i2d((i128)mx * mx + (i128)my * my + (i128)mz * mz), .5);
            if (lm < 1e-9) continue;
            double fx = (double)mx / lm, fy = (double)my / lm, fz = (double)mz / lm;
            double dd = -(fx * P[3 * x] + fy * P[3 * x + 1] + fz * P[3 * x + 2]);
            double w = (double)(4 * (ex * ex + ey * ey + ez * ez));
            double q[10] = { w * (fx * fx), w * (fx * fy), w * (fx * fz), w * (fx * dd), w * (fy * fy), w * (fy * fz), w * (fy * dd),
                             w * (fz * fz), w * (fz * dd), w * (dd * dd) };
            int vs[2] = { x, y };
            for (int s = 0; s < 2; s++) {
                double *Qp = &Q[10 * pid[vs[s]]];
                for (int i = 0; i < 10; i++) Qp[i] = Qp[i] + q[i];
            }
        }
    }
    hn = 0;
    for (int p = 0; p < np_; p++) if (used[p]) push(p);
    live = nt;
    while (hn && live > target) {
        HE e = hpop();
        if (dead[e.p] || dead[e.q] || fabs(e.c - cost(e.p, e.q)) > 1e-6 * (1 + fabs(e.c))) continue;
        collapse(e.p, e.q);
    }
    for (int t = 0; t < nt; t++)
        for (int k = 0; k < 3; k++) out[3 * t + k] = tdead[t] ? -1 : T[3 * t + k];
    int res = live;
    /* free */
    for (int v = 0; v < nv; v++) free(vt[v].a);
    for (int p = 0; p < np_; p++) { free(bn[p].a); free(rep[p].a); }
    free(vt); free(bn); free(rep); free(T); free(tdead); free(gstart); free(gv); free(used); free(ppos); free(locked); free(dead);
    free(bnkey); free(Q); free(stamp); free(tstamp); free(PTS); free(ptab); free(cells); free(cslot); free(GP); free(ORIG);
    if (hmax > 0) free(pstamp);
    free(heap); heap = NULL; hcap = 0;
    return res;
}

/* ---- gemodel._surf_err(ia, ib, pos, step) <= R, in C: every surface sample of one list has one of the other within R ---- */
typedef struct { double *p; long n, cap; } PVec;
static void pv_add(PVec *v, double x, double y, double z)
{
    if (v->n == v->cap) { v->cap = v->cap ? v->cap * 2 : 4096; v->p = realloc(v->p, v->cap * 3 * sizeof(double)); }
    v->p[3 * v->n] = x; v->p[3 * v->n + 1] = y; v->p[3 * v->n + 2] = z; v->n++;
}
static void surf_samples(const int *ix, int n, const int *pos, double step, PVec *out)
{
    /* P[np.unique(ix)]: the corners (each once), then every triangle sampled with clip(ceil(L / step), 1, 24) steps */
    int mx = 0;
    for (int i = 0; i < n; i++) if (ix[i] > mx) mx = ix[i];
    char *seen = calloc(mx + 1, 1);
    for (int i = 0; i < n; i++) seen[ix[i]] = 1;
    for (int v = 0; v <= mx; v++) if (seen[v]) pv_add(out, pos[3 * v], pos[3 * v + 1], pos[3 * v + 2]);
    free(seen);
    for (int t = 0; t + 2 < n; t += 3) {
        const int *a = &pos[3 * ix[t]], *b = &pos[3 * ix[t + 1]], *c = &pos[3 * ix[t + 2]];
        double ab = 0, bc = 0, ca = 0;
        for (int d = 0; d < 3; d++) {
            double x = (double)b[d] - a[d], y = (double)c[d] - b[d], z = (double)a[d] - c[d];
            ab += x * x; bc += y * y; ca += z * z;
        }
        double L = fmax(sqrt(ab), fmax(sqrt(bc), sqrt(ca)));
        double kk = ceil(L / step);
        long k = kk < 1 ? 1 : kk > 24 ? 24 : (long)kk;
        for (long i = 0; i <= k; i++)
            for (long j = 0; j <= k - i; j++) {
                double w0 = (double)i / k, w1 = (double)j / k, w2 = (double)(k - i - j) / k;
                pv_add(out, w0 * a[0] + w1 * b[0] + w2 * c[0], w0 * a[1] + w1 * b[1] + w2 * c[1], w0 * a[2] + w1 * b[2] + w2 * c[2]);
            }
    }
}
static int covered(const PVec *qs, const PVec *ps, double R)
{
    hmax = R; ORIG = ps->p; norig = ps->n;
    grid_build();
    int ok = 1;
    for (long q = 0; q < qs->n && ok; q++) ok = grid_near(&qs->p[3 * q], 1);
    free(cells); free(cslot); free(GP);
    return ok;
}
int surf_ok(const int *ia, int na, const int *ib, int nb, const int *pos, double step, double R)
{
    PVec sa = { 0 }, sb = { 0 };
    surf_samples(ia, na, pos, step, &sa);
    surf_samples(ib, nb, pos, step, &sb);
    int ok = covered(&sa, &sb, R) && covered(&sb, &sa, R);
    free(sa.p); free(sb.p);
    return ok;
}

/* ---- gemodel._split: halve the longest edge (of equal ones the last) until none is longer than sqrt(lim2) ----
 * vb: rows of SV ints { x, y, z, u, v, parent a, b, normal[3], colour[4] }, *nv used, room for `most`; new corners are appended.
 * Returns the new triangle list (split_free it), *nout indices. */
enum { SV = 14 };
static double dist2(const int *a, const int *b)
{
    int64_t x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
    return (double)(x * x + y * y + z * z);
}
int *split(const int *idx, int ntri, int *vb, int *nv_, int most, double lim2, long *nout)
{
    IVec out = { 0 }, st = { 0 };
    long hcap_ = 4096, used = 0;                   /* edge (a < b) -> its midpoint */
    int64_t *hk = malloc(hcap_ * sizeof(int64_t)); int *hv = malloc(hcap_ * sizeof(int));
    memset(hk, -1, hcap_ * sizeof(int64_t));
    for (int t = 0; t < ntri; t++) {
        st.n = 0;
        for (int k = 0; k < 3; k++) iv_push(&st, idx[3 * t + k]);
        while (st.n) {
            st.n -= 3;
            int v[3] = { st.a[st.n], st.a[st.n + 1], st.a[st.n + 2] }, w = 0;
            double L = -1;
            for (int k = 0; k < 3; k++) {
                double d = dist2(&vb[SV * v[k]], &vb[SV * v[(k + 1) % 3]]);
                if (d >= L) { L = d; w = k; }
            }
            int m = -1;
            if (L > lim2) {
                int a = v[w], b = v[(w + 1) % 3];
                int64_t key = a < b ? ((int64_t)a << 32) | b : ((int64_t)b << 32) | a;
                #define SLOT(k) (((uint64_t)(k) * 0x9E3779B97F4A7C15ull >> 20) & (hcap_ - 1))
                long h = SLOT(key);
                while (hk[h] != -1 && hk[h] != key) h = (h + 1) & (hcap_ - 1);
                if (hk[h] == key) m = hv[h];
                else if (*nv_ < most) {
                    const int *A = &vb[SV * a], *B = &vb[SV * b];
                    int *M = &vb[SV * (m = (*nv_)++)], n[3];
                    for (int k = 0; k < 3; k++) { M[k] = (A[k] + B[k]) >> 1; n[k] = A[7 + k] + B[7 + k]; }
                    for (int k = 3; k < 5; k++) M[k] = (A[k] + B[k] + 1) >> 1;
                    for (int k = 10; k < 14; k++) M[k] = (A[k] + B[k] + 1) >> 1;
                    M[5] = a; M[6] = b;
                    double ln = fmax(1e-6, pow((double)(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]), .5));
                    for (int k = 0; k < 3; k++) M[7 + k] = (int)nearbyint(n[k] / ln * 127);
                    hk[h] = key; hv[h] = m;
                    if (++used * 2 > hcap_) {
                        int64_t *ok = hk; int *ov = hv; long oc = hcap_;
                        hcap_ *= 2;
                        hk = malloc(hcap_ * sizeof(int64_t)); hv = malloc(hcap_ * sizeof(int));
                        memset(hk, -1, hcap_ * sizeof(int64_t));
                        for (long i = 0; i < oc; i++) {
                            if (ok[i] == -1) continue;
                            h = SLOT(ok[i]);
                            while (hk[h] != -1) h = (h + 1) & (hcap_ - 1);
                            hk[h] = ok[i]; hv[h] = ov[i];
                        }
                        free(ok); free(ov);
                    }
                }
            }
            if (m < 0) {                           /* short enough, or the vertex budget is used up */
                for (int k = 0; k < 3; k++) iv_push(&out, v[k]);
                continue;
            }
            int a = v[0], b = v[1], c = v[2];
            int two[3][6] = { { m, b, c, a, m, c }, { a, m, c, a, b, m }, { m, b, c, a, b, m } };   /* second half, then the first (next) */
            for (int k = 0; k < 6; k++) iv_push(&st, two[w][k]);
        }
    }
    free(hk); free(hv); free(st.a);
    *nout = out.n;
    return out.a;
}
void split_free(int *p) { free(p); }

/* gemodel._keep_thin: out[v] = the connected piece (triangles that share a position) vertex v belongs to */
void pieces(const int *idx, int n, const int *pid_, int nv, int npos, int *out)
{
    int *up = malloc((npos ? npos : 1) * sizeof(int));
    for (int p = 0; p < npos; p++) up[p] = p;
    for (int t = 0; t + 2 < n; t += 3)
        for (int k = 1; k < 3; k++) up[uf_root(up, pid_[idx[t + k]])] = uf_root(up, pid_[idx[t]]);
    for (int v = 0; v < nv; v++) out[v] = uf_root(up, pid_[v]);
    free(up);
}

/* ---- layers: surfaces glued onto another one (dirt on a wall, a window frame on a house) ----
 * n triangles, 9 world coordinates each. gap[i]: distance along the normal to the nearest other triangle that faces the same way,
 * `reach` when none is nearer; front[i]: the same, only for triangles that lie behind i. Seven samples a triangle; the broad phase is a hash of 2 m cells. 0 = no memory. */
#define LAYER_CELL 2000.0
#define LAYER_HASH (1 << 18)
static unsigned layer_hash(int x, int y, int z)
{
    return ((unsigned)x * 73856093u ^ (unsigned)y * 19349663u ^ (unsigned)z * 83492791u) % LAYER_HASH;
}
static double layer_dot(const double *a, const double *b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static int layer_inside(const double *t, const double *n, const double *p)
{
    for (int e = 0; e < 3; e++) {
        const double *a = t + 3 * e, *b = t + 3 * ((e + 1) % 3);
        double u[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, v[3] = {p[0] - a[0], p[1] - a[1], p[2] - a[2]};
        double c[3] = {u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]};
        if (layer_dot(c, n) < 0.0) {
            return 0;
        }
    }
    return 1;
}
int layers(int n, const double *tri, double reach, double *gap, double *front)
{
    static const double at[7][3] = {{.34, .33, .33}, {.8, .1, .1}, {.1, .8, .1}, {.1, .1, .8}, {.45, .45, .1}, {.1, .45, .45}, {.45, .1, .45}};
    double *nrm = calloc(n + 1, 3 * sizeof *nrm);
    int *head = malloc(LAYER_HASH * sizeof *head), *cell = 0, used = 0, room = 0; /* cell: triangle, next */
    if (!nrm || !head) {
        free(nrm);
        free(head);
        return 0;
    }
    memset(head, -1, LAYER_HASH * sizeof *head);
    for (int i = 0; i < n; i++) {
        gap[i] = front[i] = reach;
    }
    for (int i = 0; i < n; i++) {
        const double *t = tri + 9 * i;
        double *m = nrm + 3 * i, u[3], v[3];
        int lo[3], hi[3];
        for (int k = 0; k < 3; k++) {
            u[k] = t[3 + k] - t[k];
            v[k] = t[6 + k] - t[k];
            lo[k] = (int)floor((fmin(t[k], fmin(t[3 + k], t[6 + k])) - reach) / LAYER_CELL);
            hi[k] = (int)floor((fmax(t[k], fmax(t[3 + k], t[6 + k])) + reach) / LAYER_CELL);
        }
        m[0] = u[1] * v[2] - u[2] * v[1];
        m[1] = u[2] * v[0] - u[0] * v[2];
        m[2] = u[0] * v[1] - u[1] * v[0];
        double l = sqrt(layer_dot(m, m));
        if (l < 1e-6 || hi[0] - lo[0] > 100 || hi[1] - lo[1] > 100 || hi[2] - lo[2] > 100) { /* no surface, or a sky */
            m[0] = m[1] = m[2] = 0.0;
            continue;
        }
        for (int k = 0; k < 3; k++) {
            m[k] /= l;
        }
        for (int x = lo[0]; x <= hi[0]; x++) {
            for (int y = lo[1]; y <= hi[1]; y++) {
                for (int z = lo[2]; z <= hi[2]; z++) {
                    double c[3] = {(x + .5) * LAYER_CELL - t[0], (y + .5) * LAYER_CELL - t[1], (z + .5) * LAYER_CELL - t[2]};
                    if (fabs(layer_dot(c, m)) > 0.87 * LAYER_CELL + reach) {
                        continue;
                    }
                    if (used == room) {
                        room = room ? 2 * room : 1 << 18;
                        int *more = realloc(cell, room * 2 * sizeof *cell);
                        if (!more) {
                            free(cell);
                            free(nrm);
                            free(head);
                            return 0;
                        }
                        cell = more;
                    }
                    unsigned h = layer_hash(x, y, z);
                    cell[2 * used] = i;
                    cell[2 * used + 1] = head[h];
                    head[h] = used++;
                }
            }
        }
    }
    for (int i = 0; i < n; i++) {
        const double *t = tri + 9 * i, *m = nrm + 3 * i;
        for (int w = 0; w < 7 && layer_dot(m, m) > 0.5; w++) {
            double p[3], r[3];
            for (int k = 0; k < 3; k++) {
                p[k] = at[w][0] * t[k] + at[w][1] * t[3 + k] + at[w][2] * t[6 + k];
            }
            int q = head[layer_hash((int)floor(p[0] / LAYER_CELL), (int)floor(p[1] / LAYER_CELL), (int)floor(p[2] / LAYER_CELL))];
            for (; q >= 0; q = cell[2 * q + 1]) {
                int j = cell[2 * q];
                const double *u = tri + 9 * j, *o = nrm + 3 * j;
                double c = layer_dot(m, o);
                if (j == i || c < 0.97) {
                    continue;
                }
                double s = ((u[0] - p[0]) * o[0] + (u[1] - p[1]) * o[1] + (u[2] - p[2]) * o[2]) / c;
                double g = fabs(s);
                double *f = s < 0.0 ? &front[i] : &front[j];
                if (g >= gap[i] && g >= gap[j] && (s == 0.0 || g >= *f)) {
                    continue;
                }
                for (int k = 0; k < 3; k++) {
                    r[k] = p[k] + s * m[k];
                }
                if (layer_inside(u, o, r)) {
                    gap[i] = g < gap[i] ? g : gap[i];
                    gap[j] = g < gap[j] ? g : gap[j];
                    if (s != 0.0 && g < *f) {
                        *f = g;
                    }
                }
            }
        }
    }
    free(cell);
    free(nrm);
    free(head);
    return 1;
}
