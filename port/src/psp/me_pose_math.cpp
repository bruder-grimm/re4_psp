// me_pose_math.cpp - the math the Media Engine's copy of the enemy pose code calls (build.py me_pose compiles this
// file only into that copy, with RE4_ME_POSE; every function here becomes me_X). The CPU's versions are VFPU code
// (port/glue/sdkmath.c) and the ME has no VFPU: these are the SDK's C versions (decomp/src/lib mtx.c, quat.c, vec.c)
// and Cephes single-precision sin / cos / acos. No calls out of the copy, no writes to anything but the arguments.
#ifdef RE4_ME_POSE
#include "model.h"
#include "em.h"
#include "atari.h"
#include "db_log.h"

static inline f32 root(f32 x) { return __builtin_sqrtf(x); }

// Cephes sinf / cosf: |x| folded to an octant, then a polynomial. flip 0: sine, 1: cosine.
static f32 sincos(f32 x, int cosine)
{
    int sign = 1;
    if (x < 0.0f) {
        x = -x;
        if (!cosine) {
            sign = -1;
        }
    }
    if (!(x < 8388608.0f)) {
        return 0.0f;  // out of range or NaN: no pose uses such an angle
    }
    int j = (int)(x * 1.27323954473516f);
    f32 y = (f32)j;
    if (j & 1) {
        j++;
        y += 1.0f;
    }
    j &= 7;
    if (j > 3) {
        j -= 4;
        sign = -sign;
    }
    if (cosine && j > 1) {
        sign = -sign;
    }
    x = ((x - y * 0.78515625f) - y * 2.4187564849853515625e-4f) - y * 3.77489497744594108e-8f;
    f32 z = x * x;
    if ((j == 1 || j == 2) != (cosine != 0)) {
        y = ((2.443315711809948e-5f * z - 1.388731625493765e-3f) * z + 4.166664568298827e-2f) * z * z - 0.5f * z + 1.0f;
    } else {
        y = ((-1.9515295891e-4f * z + 8.3321608736e-3f) * z - 1.6666654611e-1f) * z * x + x;
    }
    return sign < 0 ? -y : y;
}
static inline f32 sine(f32 x) { return sincos(x, 0); }
static inline f32 cosine(f32 x) { return sincos(x, 1); }

// Cephes asinf on |x| <= 0.5
static f32 asinSmall(f32 x)
{
    f32 z = x * x;
    return ((((4.2163199048e-2f * z + 2.4181311049e-2f) * z + 4.5470025998e-2f) * z + 7.4953002686e-2f) * z +
            1.6666752422e-1f) *
               z * x +
           x;
}

extern "C" {
f32 acosf(f32 x)
{
    x = x > 1.0f ? 1.0f : x < -1.0f ? -1.0f : x;  // as sdkmath.c
    if (x > 0.5f) {
        return 2.0f * asinSmall(root(0.5f * (1.0f - x)));
    }
    if (x < -0.5f) {
        return 3.14159265358979f - 2.0f * asinSmall(root(0.5f * (1.0f + x)));
    }
    return 1.5707963267948966f - asinSmall(x);
}

void glue_sincos3(const float *ang, float *s, float *c)
{
    for (int i = 0; i < 3; i++) {
        s[i] = sine(ang[i]);
        c[i] = cosine(ang[i]);
    }
}

void PSMTXIdentity(Mtx m)
{
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 4; j++) {
            m[i][j] = i == j ? 1.0f : 0.0f;
        }
    }
}

void PSMTXCopy(const Mtx src, Mtx dst)
{
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 4; j++) {
            dst[i][j] = src[i][j];
        }
    }
}

void PSMTXConcat(const Mtx a, const Mtx b, Mtx ab)
{
    Mtx t;
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 4; j++) {
            t[i][j] = a[i][0] * b[0][j] + a[i][1] * b[1][j] + a[i][2] * b[2][j];
        }
        t[i][3] += a[i][3];
    }
    PSMTXCopy(t, ab);
}

u32 PSMTXInverse(const Mtx src, Mtx inv)
{
    Mtx m;
    f32 det = ((((src[2][1] * (src[0][2] * src[1][0])) +
                 ((src[2][2] * (src[0][0] * src[1][1])) + (src[2][0] * (src[0][1] * src[1][2])))) -
                (src[0][2] * (src[2][0] * src[1][1]))) -
               (src[2][2] * (src[1][0] * src[0][1]))) -
              (src[1][2] * (src[0][0] * src[2][1]));
    if (0 == det) {
        return 0;
    }
    det = 1 / det;
    m[0][0] = (det * +((src[1][1] * src[2][2]) - (src[2][1] * src[1][2])));
    m[0][1] = (det * -((src[0][1] * src[2][2]) - (src[2][1] * src[0][2])));
    m[0][2] = (det * +((src[0][1] * src[1][2]) - (src[1][1] * src[0][2])));
    m[1][0] = (det * -((src[1][0] * src[2][2]) - (src[2][0] * src[1][2])));
    m[1][1] = (det * +((src[0][0] * src[2][2]) - (src[2][0] * src[0][2])));
    m[1][2] = (det * -((src[0][0] * src[1][2]) - (src[1][0] * src[0][2])));
    m[2][0] = (det * +((src[1][0] * src[2][1]) - (src[2][0] * src[1][1])));
    m[2][1] = (det * -((src[0][0] * src[2][1]) - (src[2][0] * src[0][1])));
    m[2][2] = (det * +((src[0][0] * src[1][1]) - (src[1][0] * src[0][1])));
    m[0][3] = ((-m[0][0] * src[0][3]) - (m[0][1] * src[1][3])) - (m[0][2] * src[2][3]);
    m[1][3] = ((-m[1][0] * src[0][3]) - (m[1][1] * src[1][3])) - (m[1][2] * src[2][3]);
    m[2][3] = ((-m[2][0] * src[0][3]) - (m[2][1] * src[1][3])) - (m[2][2] * src[2][3]);
    PSMTXCopy(m, inv);
    return 1;
}

void PSMTXMultVec(const Mtx m, const Vec *src, Vec *dst)
{
    f32 x = src->x, y = src->y, z = src->z;
    dst->x = m[0][0] * x + m[0][1] * y + m[0][2] * z + m[0][3];
    dst->y = m[1][0] * x + m[1][1] * y + m[1][2] * z + m[1][3];
    dst->z = m[2][0] * x + m[2][1] * y + m[2][2] * z + m[2][3];
}

void PSMTXMultVecSR(const Mtx m, const Vec *src, Vec *dst)
{
    f32 x = src->x, y = src->y, z = src->z;
    dst->x = m[0][0] * x + m[0][1] * y + m[0][2] * z;
    dst->y = m[1][0] * x + m[1][1] * y + m[1][2] * z;
    dst->z = m[2][0] * x + m[2][1] * y + m[2][2] * z;
}

void PSMTXScale(Mtx m, f32 x, f32 y, f32 z)
{
    PSMTXIdentity(m);
    m[0][0] = x;
    m[1][1] = y;
    m[2][2] = z;
}

void PSMTXRotRad(Mtx m, char axis, f32 rad)
{
    f32 s = sine(rad), c = cosine(rad);
    PSMTXIdentity(m);
    if (axis == 'x' || axis == 'X') {
        m[1][1] = c;
        m[1][2] = -s;
        m[2][1] = s;
        m[2][2] = c;
    } else if (axis == 'y' || axis == 'Y') {
        m[0][0] = c;
        m[0][2] = s;
        m[2][0] = -s;
        m[2][2] = c;
    } else if (axis == 'z' || axis == 'Z') {
        m[0][0] = c;
        m[0][1] = -s;
        m[1][0] = s;
        m[1][1] = c;
    }
}

f32 PSVECMag(const Vec *v) { return root(v->x * v->x + v->y * v->y + v->z * v->z); }

void PSVECNormalize(const Vec *src, Vec *unit)
{
    f32 sq = src->x * src->x + src->y * src->y + src->z * src->z;
    f32 mag = sq >= 1.17549435e-38f ? 1.0f / root(sq) : 0.0f;  // no length: 0, as sdkmath.c
    unit->x = src->x * mag;
    unit->y = src->y * mag;
    unit->z = src->z * mag;
}

void PSMTXRotAxisRad(Mtx m, const Vec *axis, f32 rad)
{
    Vec n;
    PSVECNormalize(axis, &n);
    if (n.x * n.x + n.y * n.y + n.z * n.z == 0.0f) {  // no axis: no rotation, as sdkmath.c
        rad = 0.0f;
    }
    f32 s = sine(rad), c = cosine(rad), t = 1 - c;
    f32 x = n.x, y = n.y, z = n.z;
    m[0][0] = (c + (t * (x * x)));
    m[0][1] = (y * (t * x)) - (s * z);
    m[0][2] = (z * (t * x)) + (s * y);
    m[0][3] = 0;
    m[1][0] = ((y * (t * x)) + (s * z));
    m[1][1] = (c + (t * (y * y)));
    m[1][2] = ((z * (t * y)) - (s * x));
    m[1][3] = 0;
    m[2][0] = ((z * (t * x)) - (s * y));
    m[2][1] = ((z * (t * y)) + (s * x));
    m[2][2] = (c + (t * (z * z)));
    m[2][3] = 0;
}

void PSMTXQuat(Mtx m, const Quaternion *q)
{
    f32 s = 2 / ((q->w * q->w) + ((q->z * q->z) + ((q->x * q->x) + (q->y * q->y))));
    f32 xs = q->x * s, ys = q->y * s, zs = q->z * s;
    f32 wx = q->w * xs, wy = q->w * ys, wz = q->w * zs;
    f32 xx = q->x * xs, xy = q->x * ys, xz = q->x * zs;
    f32 yy = q->y * ys, yz = q->y * zs, zz = q->z * zs;
    m[0][0] = (1 - (yy + zz));
    m[0][1] = (xy - wz);
    m[0][2] = (xz + wy);
    m[0][3] = 0;
    m[1][0] = (xy + wz);
    m[1][1] = (1 - (xx + zz));
    m[1][2] = (yz - wx);
    m[1][3] = 0;
    m[2][0] = (xz - wy);
    m[2][1] = (yz + wx);
    m[2][2] = (1 - (xx + yy));
    m[2][3] = 0;
}

void C_QUATMtx(Quaternion *r, const Mtx m)
{
    f32 tr = m[0][0] + m[1][1] + m[2][2], s;
    if (tr > 0.0f) {
        s = root(tr + 1.0f);
        r->w = s * 0.5f;
        s = 0.5f / s;
        r->x = (m[2][1] - m[1][2]) * s;
        r->y = (m[0][2] - m[2][0]) * s;
        r->z = (m[1][0] - m[0][1]) * s;
    } else {
        f32 q[3];
        int i = 0;
        if (m[1][1] > m[0][0]) {
            i = 1;
        }
        if (m[2][2] > m[i][i]) {
            i = 2;
        }
        int j = i == 2 ? 0 : i + 1;
        int k = j == 2 ? 0 : j + 1;
        s = root((m[i][i] - (m[j][j] + m[k][k])) + 1.0f);
        q[i] = s * 0.5f;
        if (s != 0.0f) {
            s = 0.5f / s;
        }
        r->w = (m[k][j] - m[j][k]) * s;
        q[j] = (m[i][j] + m[j][i]) * s;
        q[k] = (m[i][k] + m[k][i]) * s;
        r->x = q[0];
        r->y = q[1];
        r->z = q[2];
    }
}

void C_QUATSlerp(const Quaternion *p, const Quaternion *q, Quaternion *r, f32 t)
{
    f32 cos_th = p->x * q->x + p->y * q->y + p->z * q->z + p->w * q->w;
    f32 tp, tq = 1.0f;
    if (cos_th < 0.0f) {
        cos_th = -cos_th;
        tq = -tq;
    }
    if (cos_th <= 0.99999f) {
        f32 theta = acosf(cos_th);
        f32 sin_th = sine(theta);
        tp = sine((1.0f - t) * theta) / sin_th;
        tq *= sine(t * theta) / sin_th;
    } else {
        tp = 1.0f - t;
        tq *= t;
    }
    f32 x = (tp * p->x) + (tq * q->x), y = (tp * p->y) + (tq * q->y), z = (tp * p->z) + (tq * q->z),
        w = (tp * p->w) + (tq * q->w);
    r->x = x;
    r->y = y;
    r->z = z;
    r->w = w;
}
}  // extern "C"

f32 GetDistance3(Vec *v0, Vec *v1)
{
    f32 x = v1->x - v0->x, y = v1->y - v0->y, z = v1->z - v0->z;
    return root(x * x + y * y + z * z);
}

int cEm::checkStatus(int id) { return (status >> id) & 1; }

// error reports: the ME cannot log (a syscall). The CPU's pose of the same model reports them.
void cLog::err(int, int, const char *, ...) {}

// never reached: MotionPoseFlush gives the ME no model while enemy floor queries are on (r2off 0x40000000)
f32 cSatMgr::getFloor(Vec *, Vec **, f32, f32, int) { return -100000.0f; }
#endif
