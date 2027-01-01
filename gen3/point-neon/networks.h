#pragma once
// Optimal SIMD sorting networks for 16, 32, 48, and 64 candidates (smallest 12).
#include <arm_neon.h>
#include <cstdint>

namespace pneon {

using V = uint32x4_t;
using u64x = uint64x2_t;

#define PNEON_INLINE inline __attribute__((always_inline))
#define PNEON_COLD __attribute__((noinline, cold))

PNEON_INLINE void cx(V& a, V& b) {
    V t = vminq_u32(a, b);
    b = vmaxq_u32(a, b);
    a = t;
}

alignas(16) constexpr uint8_t kBackward[16] = {
    12, 13, 14, 15, 8, 9, 10, 11, 4, 5, 6, 7, 0, 1, 2, 3
};

PNEON_INLINE V rev4(V a) {
    return vreinterpretq_u32_u8(vqtbl1q_u8(vreinterpretq_u8_u32(a), vld1q_u8(kBackward)));
}

PNEON_INLINE void transpose4(V& a, V& b, V& c, V& d) {
    V p = vzip1q_u32(a, c), q = vzip2q_u32(a, c);
    V r = vzip1q_u32(b, d), s = vzip2q_u32(b, d);
    a = vzip1q_u32(p, r);
    b = vzip2q_u32(p, r);
    c = vzip1q_u32(q, s);
    d = vzip2q_u32(q, s);
}

// Sort two independent bitonic 4-sequences simultaneously.
PNEON_INLINE void finish4x2(V& a, V& b) {
    u64x x = vreinterpretq_u64_u32(a), y = vreinterpretq_u64_u32(b);
    V p = vreinterpretq_u32_u64(vtrn1q_u64(x, y));
    V q = vreinterpretq_u32_u64(vtrn2q_u64(x, y));
    cx(p, q);
    V r = vtrn1q_u32(p, q), s = vtrn2q_u32(p, q);
    cx(r, s);
    a = vzip1q_u32(r, s);
    b = vzip2q_u32(r, s);
}

// Smallest 12 of two sorted 8-runs (a0, a1) and (b0, b1).
PNEON_INLINE void merge8to12(V a0, V a1, V b0, V b1, V out[3]) {
    V y0 = rev4(b1), y1 = rev4(b0);
    cx(a0, y0);
    cx(a1, y1);
    cx(a0, a1);
    V z = vminq_u32(y0, y1), z2 = z;
    finish4x2(a0, a1);
    finish4x2(z, z2);
    out[0] = a0;
    out[1] = a1;
    out[2] = z;
}

// Smallest 12 of two sorted 12-runs.
PNEON_INLINE void merge12(V a[3], const V b[3]) {
    V p = vminq_u32(a[0], rev4(b[2]));
    V q = vminq_u32(a[1], rev4(b[1]));
    V r = vminq_u32(a[2], rev4(b[0]));
    cx(p, r);
    cx(q, r);
    V r2 = r;
    finish4x2(p, q);
    finish4x2(r, r2);
    a[0] = p;
    a[1] = q;
    a[2] = r;
}

template <int R>
PNEON_INLINE void sortColumns(V* k) {
    if constexpr (R == 4) { // 5 exchanges
        cx(k[0], k[2]); cx(k[1], k[3]);
        cx(k[0], k[1]); cx(k[2], k[3]);
        cx(k[1], k[2]);
    } else if constexpr (R == 8) { // 19 exchanges
        cx(k[0], k[2]); cx(k[1], k[3]); cx(k[4], k[6]); cx(k[5], k[7]);
        cx(k[0], k[4]); cx(k[1], k[5]); cx(k[2], k[6]); cx(k[3], k[7]);
        cx(k[0], k[1]); cx(k[2], k[3]); cx(k[4], k[5]); cx(k[6], k[7]);
        cx(k[2], k[4]); cx(k[3], k[5]);
        cx(k[1], k[4]); cx(k[3], k[6]);
        cx(k[1], k[2]); cx(k[3], k[4]); cx(k[5], k[6]);
    } else if constexpr (R == 12) { // 39 exchanges
        cx(k[0], k[8]); cx(k[1], k[7]); cx(k[2], k[6]); cx(k[3], k[11]); cx(k[4], k[10]); cx(k[5], k[9]);
        cx(k[0], k[1]); cx(k[2], k[5]); cx(k[3], k[4]); cx(k[6], k[9]); cx(k[7], k[8]); cx(k[10], k[11]);
        cx(k[0], k[2]); cx(k[1], k[6]); cx(k[5], k[10]); cx(k[9], k[11]);
        cx(k[0], k[3]); cx(k[1], k[2]); cx(k[4], k[6]); cx(k[5], k[7]); cx(k[8], k[11]); cx(k[9], k[10]);
        cx(k[1], k[4]); cx(k[3], k[5]); cx(k[6], k[8]); cx(k[7], k[10]);
        cx(k[1], k[3]); cx(k[2], k[5]); cx(k[6], k[9]); cx(k[8], k[10]);
        cx(k[2], k[3]); cx(k[4], k[5]); cx(k[6], k[7]); cx(k[8], k[9]);
        cx(k[4], k[6]); cx(k[5], k[7]);
        cx(k[3], k[4]); cx(k[5], k[6]); cx(k[7], k[8]);
    } else if constexpr (R == 16) { // 60 exchanges
        cx(k[0], k[13]); cx(k[1], k[12]); cx(k[2], k[15]); cx(k[3], k[14]);
        cx(k[4], k[8]); cx(k[5], k[6]); cx(k[7], k[11]); cx(k[9], k[10]);
        cx(k[0], k[5]); cx(k[1], k[7]); cx(k[2], k[9]); cx(k[3], k[4]);
        cx(k[6], k[13]); cx(k[8], k[14]); cx(k[10], k[15]); cx(k[11], k[12]);
        cx(k[0], k[1]); cx(k[2], k[3]); cx(k[4], k[5]); cx(k[6], k[8]);
        cx(k[7], k[9]); cx(k[10], k[11]); cx(k[12], k[13]); cx(k[14], k[15]);
        cx(k[0], k[2]); cx(k[1], k[3]); cx(k[4], k[10]); cx(k[5], k[11]);
        cx(k[6], k[7]); cx(k[8], k[9]); cx(k[12], k[14]); cx(k[13], k[15]);
        cx(k[1], k[2]); cx(k[3], k[12]); cx(k[4], k[6]); cx(k[5], k[7]);
        cx(k[8], k[10]); cx(k[9], k[11]); cx(k[13], k[14]);
        cx(k[1], k[4]); cx(k[2], k[6]); cx(k[5], k[8]); cx(k[7], k[10]);
        cx(k[9], k[13]); cx(k[11], k[14]);
        cx(k[2], k[4]); cx(k[3], k[6]); cx(k[9], k[12]); cx(k[11], k[13]);
        cx(k[3], k[5]); cx(k[6], k[8]); cx(k[7], k[9]); cx(k[10], k[12]);
        cx(k[3], k[4]); cx(k[5], k[6]); cx(k[7], k[8]); cx(k[9], k[10]); cx(k[11], k[12]);
        cx(k[6], k[7]); cx(k[8], k[9]);
    }
}

// Smallest 12 of 4*R keys, ascending.
template <int R>
PNEON_INLINE void smallest12(V k[R], V out[3]) {
    sortColumns<R>(k);
    if constexpr (R == 4) {
        transpose4(k[0], k[1], k[2], k[3]);
        V p = k[0], q = rev4(k[1]); cx(p, q); finish4x2(p, q);
        V r = k[2], s = rev4(k[3]); cx(r, s); finish4x2(r, s);
        merge8to12(p, q, r, s, out);
    } else if constexpr (R == 8) {
        transpose4(k[0], k[1], k[2], k[3]);
        transpose4(k[4], k[5], k[6], k[7]);
        V a[3], c[3];
        merge8to12(k[0], k[4], k[1], k[5], a);
        merge8to12(k[2], k[6], k[3], k[7], c);
        merge12(a, c);
        out[0] = a[0]; out[1] = a[1]; out[2] = a[2];
    } else {
        transpose4(k[0], k[1], k[2], k[3]);
        transpose4(k[4], k[5], k[6], k[7]);
        transpose4(k[8], k[9], k[10], k[11]);
        V a[3] = {k[0], k[4], k[8]}, b[3] = {k[1], k[5], k[9]};
        V c[3] = {k[2], k[6], k[10]}, d[3] = {k[3], k[7], k[11]};
        merge12(a, b);
        merge12(c, d);
        merge12(a, c);
        out[0] = a[0]; out[1] = a[1]; out[2] = a[2];
    }
}

} // namespace pneon
