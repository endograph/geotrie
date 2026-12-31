// Exact signs of orient2d and incircle on IEEE doubles.
// A floating filter settles nearly every call. The rest are evaluated as
// nonoverlapping expansions (Dekker, Shewchuk), so the sign is never a guess.
// Requires round-to-even, no contraction, and no over/underflow. project()
// keeps coordinates in {0} or [1e-30, 1e17], far from both.
#pragma once
#include <cmath>
#include <cstdint>

namespace exact {

inline void two_sum(double a, double b, double &x, double &y) {
    x = a + b;
    double bv = x - a, av = x - bv;
    y = (a - av) + (b - bv);
}
inline void two_prod(double a, double b, double &x, double &y) {
    x = a * b;
    y = std::fma(a, b, -x);
}

template <int N> struct Exp {
    int n = 0;
    double c[N];  // increasing magnitude, zero-free
    void put(double v) { if (v != 0) c[n++] = v; }
    double sign() const { return n ? c[n - 1] : 0; }
};

inline Exp<2> diff(double a, double b) {
    Exp<2> r;
    double x, y;
    two_sum(a, -b, x, y);
    r.put(y);
    r.put(x);
    return r;
}

template <int A, int B> void add(const Exp<A> &a, const Exp<B> &b, Exp<A + B> &r) {
    r.n = 0;
    int i = 0, j = 0;
    auto next = [&] {
        if (j == b.n || (i < a.n && std::fabs(a.c[i]) < std::fabs(b.c[j]))) return a.c[i++];
        return b.c[j++];
    };
    int total = a.n + b.n;
    if (!total) return;
    double q = next();
    for (int t = 1; t < total; t++) {
        double x, y;
        two_sum(q, next(), x, y);
        r.put(y);
        q = x;
    }
    r.put(q);
}

template <int A> void scale(const Exp<A> &a, double b, Exp<2 * A> &r) {
    r.n = 0;
    if (!a.n) return;
    double q, h;
    two_prod(a.c[0], b, q, h);
    r.put(h);
    for (int i = 1; i < a.n; i++) {
        double p1, p0, s;
        two_prod(a.c[i], b, p1, p0);
        two_sum(q, p0, s, h);
        r.put(h);
        two_sum(p1, s, q, h);
        r.put(h);
    }
    r.put(q);
}

template <int A, int B> void mul(const Exp<A> &a, const Exp<B> &b, Exp<2 * A * B> &r) {
    r.n = 0;
    Exp<2 * A * B + 2 * A> t;
    Exp<2 * A> s;
    for (int i = 0; i < b.n; i++) {
        scale(a, b.c[i], s);
        add(r, s, t);
        r.n = t.n;
        for (int j = 0; j < t.n; j++) r.c[j] = t.c[j];
    }
}
template <int A> void negate(Exp<A> &a) { for (int i = 0; i < a.n; i++) a.c[i] = -a.c[i]; }

// a*d - b*c for two-term inputs
inline Exp<16> cross(const Exp<2> &a, const Exp<2> &b, const Exp<2> &c, const Exp<2> &d) {
    Exp<8> l, r;
    Exp<16> out;
    mul(a, d, l);
    mul(b, c, r);
    negate(r);
    add(l, r, out);
    return out;
}

struct P { double x, y; };
constexpr double eps = 0x1p-53;

inline double orient_exact(P a, P b, P c) {
    return cross(diff(a.x, c.x), diff(a.y, c.y), diff(b.x, c.x), diff(b.y, c.y)).sign();
}
// > 0 when c is left of a->b
inline double orient(P a, P b, P c) {
    double l = (a.x - c.x) * (b.y - c.y), r = (a.y - c.y) * (b.x - c.x), det = l - r;
    double bound = (3 + 16 * eps) * eps * (std::fabs(l) + std::fabs(r));
    if (det > bound || -det > bound) return det;
    return orient_exact(a, b, c);
}

inline double incircle_exact(P a, P b, P c, P d) {
    Exp<2> ax = diff(a.x, d.x), ay = diff(a.y, d.y), bx = diff(b.x, d.x), by = diff(b.y, d.y),
           cx = diff(c.x, d.x), cy = diff(c.y, d.y);
    auto term = [](const Exp<2> &x, const Exp<2> &y, const Exp<16> &m, Exp<512> &r) {
        Exp<8> xx, yy;
        Exp<16> lift;
        mul(x, x, xx);
        mul(y, y, yy);
        add(xx, yy, lift);
        mul(m, lift, r);
    };
    Exp<512> s, t, u;
    term(ax, ay, cross(bx, by, cx, cy), s);
    term(bx, by, cross(cx, cy, ax, ay), t);
    term(cx, cy, cross(ax, ay, bx, by), u);
    Exp<1024> st;
    add(s, t, st);
    Exp<1536> all;
    add(st, u, all);
    return all.sign();
}
// > 0 when d is strictly inside the circle through counterclockwise a, b, c
inline double incircle(P a, P b, P c, P d) {
    double ax = a.x - d.x, ay = a.y - d.y, bx = b.x - d.x, by = b.y - d.y, cx = c.x - d.x, cy = c.y - d.y;
    double bc = bx * cy, cb = cx * by, ca = cx * ay, ac = ax * cy, ab = ax * by, ba = bx * ay;
    double al = ax * ax + ay * ay, bl = bx * bx + by * by, cl = cx * cx + cy * cy;
    double det = al * (bc - cb) + bl * (ca - ac) + cl * (ab - ba);
    double perm = (std::fabs(bc) + std::fabs(cb)) * al + (std::fabs(ca) + std::fabs(ac)) * bl +
                  (std::fabs(ab) + std::fabs(ba)) * cl;
    double bound = (10 + 96 * eps) * eps * perm;
    if (det > bound || -det > bound) return det;
    return incircle_exact(a, b, c, d);
}

}  // namespace exact
