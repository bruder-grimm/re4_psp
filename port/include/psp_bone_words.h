#ifndef RE4_PSP_BONE_WORDS_H
#define RE4_PSP_BONE_WORDS_H

/* One GE CALL target: slot, matrix in column order, RET and padding. */
static inline void re4_pack_bone_words(const float m[3][4], u32 *out, unsigned int index, float translation_scale)
{
    typedef unsigned int __attribute__((may_alias)) FloatBits;
    const FloatBits *bits = (const FloatBits *)m;
    union {
        float value;
        unsigned int bits;
    } x, y, z;
    x.value = m[0][3] * translation_scale;
    y.value = m[1][3] * translation_scale;
    z.value = m[2][3] * translation_scale;
#define RE4_BONE(bits) (0x2b000000u | (bits) >> 8)
    out[0] = 0x2a000000u | (index % 8) * 12;
    out[1] = RE4_BONE(bits[0]);
    out[2] = RE4_BONE(bits[4]);
    out[3] = RE4_BONE(bits[8]);
    out[4] = RE4_BONE(bits[1]);
    out[5] = RE4_BONE(bits[5]);
    out[6] = RE4_BONE(bits[9]);
    out[7] = RE4_BONE(bits[2]);
    out[8] = RE4_BONE(bits[6]);
    out[9] = RE4_BONE(bits[10]);
    out[10] = RE4_BONE(x.bits);
    out[11] = RE4_BONE(y.bits);
    out[12] = RE4_BONE(z.bits);
#undef RE4_BONE
    out[13] = 0x0b000000u;
    out[14] = out[15] = 0;
}

/* Synthetic palette entries use three source bones and the game's
 * percentage weights, with the remainder assigned to the last bone. */
static inline float re4_probe_weight(unsigned int index, int bone, float total)
{
    if (bone == 2) {
        return 1.0f - total;
    }
    return (float)(10 + (index + 7 * bone) % 31) * 0.01f;
}

#endif
