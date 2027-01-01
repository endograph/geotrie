#pragma once
// Cell geometry and candidate reduction, carried over from gen4/opus/cells.inc.
// Included inside struct AtlasBuilder.
    static Rect rect(const Cell& c) {
        auto at = [](u32 k, int bits) { return (double(k) * double(u64(1) << (32 - bits)) - 0x1p31) / cellScale; };
        return {at(c.a, c.da), at(c.a + 1, c.da), at(c.b, c.db), at(c.b + 1, c.db)};
    }
    static Site lift(u32 face, double a, double b, double m) { // normalize (a,b,m)
        double c[3]; int axis = face / 2;
        double s = 1 / std::sqrt(a * a + b * b + m * m);
        c[axis] = face & 1 ? -m * s : m * s; c[axes[axis][0]] = a * s; c[axes[axis][1]] = b * s;
        return {c[0], c[1], c[2], 0};
    }
    static bool plane(u32 face, const Site& q, double out[2]) { // stereographic
        const double* v = &q.x; int axis = face / 2;
        double t = 1 + (face & 1 ? -v[axis] : v[axis]);
        out[0] = v[axes[axis][0]] / t; out[1] = v[axes[axis][1]] / t;
        return t > .5;
    }
    // Face points have a^2 + b^2 <= 2/3, so some corner rectangles are unreachable.
    static bool reachable(const Cell& c) {
        Rect r = rect(c);
        double a = std::max(0., std::max(r.a0, -r.a1)), b = std::max(0., std::max(r.b0, -r.b1));
        return a * a + b * b < .6666667;
    }
    // Four directions whose convex cone contains the cell. Work in the gnomonic
    // plane F = (a,b)/m, where such cones are convex quadrilaterals.
    static void corners(const Cell& c, Site out[4]) {
        Rect r = rect(c); constexpr double slack = 4e-15; // covers rounding in locate() and here
        double a = std::max(std::fabs(r.a0), std::fabs(r.a1)), b = std::max(std::fabs(r.b0), std::fabs(r.b1));
        double rr = a * a + b * b, sa = r.a1 - r.a0, sb = r.b1 - r.b0, side = std::max(sa, sb), least = std::min(sa, sb);
        double q[4][2];
        // Images of cell edges bend by at most max|F''| side^2 / 8, and
        // |F''| <= 3 r / m^5 along either axis. Push each chord out that far.
        double m = std::sqrt(std::max(.1, 1 - rr)), e = 3 * std::sqrt(rr) / (m * m * m * m * m) * side * side / 8 + slack;
        if (rr < .75 && e < .12 * least) {
            double v[4][2] = {{r.a0, r.b0}, {r.a1, r.b0}, {r.a1, r.b1}, {r.a0, r.b1}}, nn[4][2]; // nn: unit outward normals
            for (auto& w : v) { double t = 1 / std::sqrt(1 - w[0] * w[0] - w[1] * w[1]); w[0] *= t; w[1] *= t; }
            for (int i = 0; i < 4; i++) {
                double* s = v[i]; double* t = v[(i + 1) & 3];
                double x = t[1] - s[1], y = s[0] - t[0], l = 1 / std::sqrt(x * x + y * y);
                nn[i][0] = x * l; nn[i][1] = y * l;
            }
            for (int i = 0; i < 4; i++) { // the shift d of corner i has n.d = e for both its edges
                double *s = nn[(i + 3) & 3], *t = nn[i], det = s[0] * t[1] - s[1] * t[0];
                q[i][0] = v[i][0] + e * (t[1] - s[1]) / det; q[i][1] = v[i][1] + e * (s[0] - t[0]) / det;
            }
        } else { // bounding box clipped to the face
            auto f = [](double x, double y) { double m = 1 - x * x - y * y; return m <= x * x ? (x < 0 ? -1. : 1.) : x / std::sqrt(m); };
            double la = std::max(0., std::max(r.a0, -r.a1)), lb = std::max(0., std::max(r.b0, -r.b1));
            double u0 = f(r.a0, r.a0 < 0 ? b : lb) - slack, u1 = f(r.a1, r.a1 > 0 ? b : lb) + slack;
            double v0 = f(r.b0, r.b0 < 0 ? a : la) - slack, v1 = f(r.b1, r.b1 > 0 ? a : la) + slack;
            double box[4][2] = {{u0, v0}, {u1, v0}, {u1, v1}, {u0, v1}}; memcpy(q, box, sizeof q);
        }
        for (int i = 0; i < 4; i++) out[i] = lift(c.face, q[i][0], q[i][1], 1);
    }
    // Stereographic bounds of the cell's part of the face. s = a / (1 + m) grows
    // with a, and its magnitude grows with |b|. On the face m >= |a|.
    static void extent(const Cell& c, double lo[2], double hi[2]) {
        Rect r = rect(c);
        double e[2][2] = {{r.a0, r.a1}, {r.b0, r.b1}};
        for (int i : {0, 1}) {
            double *o = e[1 - i], most = std::max(std::fabs(o[0]), std::fabs(o[1])), least = std::max(0., std::max(o[0], -o[1]));
            auto top = [&](double v) { // largest value where the first coordinate is at most v
                v = std::min(v, .7071068); double w = 1 - v * v;
                double m = v > 0 ? std::max(v, std::sqrt(std::max(0., w - most * most))) : std::sqrt(std::max(0., w - least * least));
                return v / (1 + m);
            };
            hi[i] = top(e[i][1]) + 1e-14; lo[i] = -top(-e[i][0]) - 1e-14;
        }
    }
    static Cell half(const Cell& c, int axis, int s) {
        Cell k = c;
        if (axis) k.db++, k.b = k.b * 2 + u32(s); else k.da++, k.a = k.a * 2 + u32(s);
        return k;
    }

    // Keep points with fewer than ten dominators. A point nearer to all four
    // corner directions is nearer everywhere in their cone, whether or not it is
    // itself kept. Ten "witnesses" settle most points cheaply: whatever is farther
    // than all of them at all corners is out. The rest are compared pairwise.
    static constexpr size_t rough = 1200; // longer lists only get the witness test
    vector<double> far[4]; vector<float> up[4], down[4]; vector<u32> pick; vector<std::pair<float, u32>> byReach;
    struct Ten { double d[10]; u32 i[10]; Ten() { std::fill(d, d + 10, 1e9); std::fill(i, i + 10, 0u); }
        EARTH_INLINE void add(double v, u32 k) { if (!(v < d[9])) return; int j = 9; while (j && v < d[j - 1]) { d[j] = d[j - 1]; i[j] = i[j - 1]; j--; } d[j] = v; i[j] = k; } };
    // Ten smallest of m values, first come first kept on ties. Most blocks hold none.
    static EARTH_INLINE void smallestTen(const double* v, size_t m, Ten& t) {
        size_t i = 0;
        for (; i + 8 <= m; i += 8) {
            float64x2_t a = vminq_f64(vminq_f64(vld1q_f64(v + i), vld1q_f64(v + i + 2)), vminq_f64(vld1q_f64(v + i + 4), vld1q_f64(v + i + 6)));
            if (vminvq_f64(a) < t.d[9]) for (size_t j = i; j < i + 8; j++) t.add(v[j], u32(j));
        }
        for (; i < m; i++) t.add(v[i], u32(i));
    }
    vector<double> farthest;
    void reduce(const Cell& cell, const List& in, List& out) {
        size_t m = in.size(); done += m;
        Site c[4]; corners(cell, c);
        const double diag = std::max(dist2(c[0], c[2]), dist2(c[1], c[3])), rel = 1 + 1e-14, abs = 1e-14 * diag;
        const double *x = in.x.data(), *y = in.y.data(), *z = in.z.data();
        for (int j = 0; j < 4; j++) {
            far[j].resize(m); double* d = far[j].data(); const Site k = c[j];
            for (size_t i = 0; i < m; i++) { double dx = x[i] - k.x, dy = y[i] - k.y, dz = z[i] - k.z; d[i] = dx * dx + dy * dy + dz * dz; }
        }
        const double* d[4] = {far[0].data(), far[1].data(), far[2].data(), far[3].data()};
        farthest.resize(m); double* reach = farthest.data(); // to the worst corner
        for (size_t i = 0; i < m; i++) { double a = d[0][i] > d[1][i] ? d[0][i] : d[1][i], b = d[2][i] > d[3][i] ? d[2][i] : d[3][i]; reach[i] = a > b ? a : b; }
        int sets = m > 10 ? m > 150 ? 5 : 1 : 0; double limit[5][4];
        for (int w = 0; w < sets; w++) { // nearest to the whole cell, then to each corner
            Ten t; smallestTen(w ? d[w - 1] : reach, m, t);
            for (int j = 0; j < 4; j++) { double v = 0; for (u32 i : t.i) v = std::max(v, d[j][i]); limit[w][j] = v * rel + abs; }
        }
        pick.clear();
        for (size_t i = 0; i < m; i++) {
            bool keep = true;
            for (int w = 0; w < sets && keep; w++) { const double* l = limit[w]; keep = (d[0][i] <= l[0]) | (d[1][i] <= l[1]) | (d[2][i] <= l[2]) | (d[3][i] <= l[3]); }
            if (keep) pick.push_back(u32(i));
        }
        Rect r = rect(cell); int ia = axes[cell.face / 2][0], ib = axes[cell.face / 2][1];
        const double* ca = ia == 0 ? x : ia == 1 ? y : z; const double* cb = ib == 0 ? x : ib == 1 ? y : z;
        size_t k = pick.size(), got = 0; out.room(k); out.at.resize(k); double *ox = out.x.data(), *oy = out.y.data(), *oz = out.z.data(); u32* oat = out.at.data(); u8* oown = out.own.data();
        auto take = [&](size_t i) { ox[got] = x[i]; oy[got] = y[i]; oz[got] = z[i]; oat[got] = in.at[i]; oown[got++] = u8(in.own[i] & (ca[i] >= r.a0) & (ca[i] < r.a1) & (cb[i] >= r.b0) & (cb[i] < r.b1)); };
        if (k > rough || k <= 10) { for (u32 i : pick) take(i); return; }
        done += k * k / 32; // pairwise comparisons, in units of one distance test
        if (k > 64) { // likely dominators first, so that counting stops early
            byReach.clear(); for (u32 i : pick) byReach.push_back({float(reach[i]), i});
            std::sort(byReach.begin(), byReach.end()); for (size_t i = 0; i < k; i++) pick[i] = byReach[i].second;
        }
        // Single precision relative to the nearest distance, rounded against us.
        size_t padded = (k + 15) & ~size_t(15);
        for (int j = 0; j < 4; j++) {
            up[j].resize(padded); down[j].resize(padded);
            double low = 1e9; for (u32 i : pick) low = std::min(low, d[j][i]);
            for (size_t i = 0; i < k; i++) {
                double v = d[j][pick[i]];
                up[j][i] = float((v * rel + abs - low) * (1 + 0x1p-22) + 1e-35); down[j][i] = float((v - low) * (1 - 0x1p-22) - 1e-35);
            }
            for (size_t i = k; i < padded; i++) up[j][i] = 9;
        }
        for (size_t i = 0; i < k; i++) {
            float32x4_t p0 = vdupq_n_f32(down[0][i]), p1 = vdupq_n_f32(down[1][i]), p2 = vdupq_n_f32(down[2][i]), p3 = vdupq_n_f32(down[3][i]);
            u32 count = twin.empty() ? 0 : twins(in, pick[i], k);
            for (size_t b = 0; b < padded && count < 10; b += 16) {
                uint32x4_t sum = vdupq_n_u32(0);
                for (size_t g = b; g < b + 16; g += 4) {
                    uint32x4_t e = vandq_u32(vandq_u32(vcltq_f32(vld1q_f32(&up[0][g]), p0), vcltq_f32(vld1q_f32(&up[1][g]), p1)),
                                             vandq_u32(vcltq_f32(vld1q_f32(&up[2][g]), p2), vcltq_f32(vld1q_f32(&up[3][g]), p3)));
                    sum = vsubq_u32(sum, e);
                }
                count += vaddvq_u32(sum);
            }
            if (count < 10) take(pick[i]);
        }
        out.at.resize(got);
    }
    // Copies of a site tie everywhere; those with a smaller ID win.
    vector<u32> twin; // site number, or 0 if unique; empty when all points differ
    u32 twins(const List& in, u32 i, size_t k) const {
        u32 site = twin[in.at[i]], c = 0; if (!site) return 0;
        for (size_t j = 0; j < k && c < 10; j++) c += twin[in.at[pick[j]]] == site && p[in.at[pick[j]]].id < p[in.at[i]].id;
        return c;
    }
    void findTwins() {
        vector<u32> o(n); for (size_t i = 0; i < n; i++) o[i] = u32(i);
        auto less = [&](u32 i, u32 j) { const Site &s = p[i], &t = p[j]; return s.x != t.x ? s.x < t.x : s.y != t.y ? s.y < t.y : s.z < t.z; };
        std::sort(o.begin(), o.end(), less); u32 site = 0;
        for (size_t i = 0; i < n;) { size_t j = i + 1; while (j < n && !less(o[i], o[j])) j++;
            if (j > i + 1) { if (twin.empty()) twin.assign(n, 0); site++; for (size_t g = i; g < j; g++) twin[o[g]] = site; }
            i = j; }
    }
