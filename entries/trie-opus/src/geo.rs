//! Spherical distance, a cheap vectorisable stand-in, and the margin between them.
use std::hint::black_box;

pub const RADIUS: f64 = 6371000.;
const RAD: f64 = std::f64::consts::PI / 180.;

extern "C" {
    fn pow(x: f64, y: f64) -> f64;
}

/// libm pow is not always x*x (about 1 in 760 differ on macOS), and one ulp can
/// swap two results. Call it as the reference does, hidden from the optimiser.
fn square(x: f64) -> f64 {
    unsafe { pow(x, black_box(2.)) }
}

pub fn canonical(lat: f64, lon: f64) -> (f64, f64) {
    // Adding zero folds -0 into 0.
    (lat + 0., if lat.abs() == 90. { 0. } else if lon == 180. { -180. } else { lon + 0. })
}

/// The reference metric, operation for operation, on canonical coordinates.
pub fn distance((a, b): (f64, f64), (x, y): (f64, f64)) -> f64 {
    if a == x && (a.abs() == 90. || (b - y) % 360. == 0.) {
        return 0.;
    }
    if a.abs() == 90. || x.abs() == 90. {
        return RADIUS * ((a - x).abs() * RAD);
    }
    let mut turn = (y - b + 180.) % 360.;
    if turn < 0. {
        turn += 360.;
    }
    let d = (turn - 180.) * RAD;
    let (p, q) = (a * RAD, x * RAD);
    let h = square(((p - q) / 2.).sin()) + p.cos() * q.cos() * square((d / 2.).sin());
    2. * RADIUS * h.min(1.).sqrt().asin()
}

/// Sine on [-pi/2, pi/2] from + and * only, so it vectorises and gives the same
/// bits on every IEEE machine. Relative error below 1e-11.
#[inline(always)]
pub fn sine(x: f64) -> f64 {
    let z = x * x;
    let mut y = 1.;
    for r in [1. / 272., 1. / 210., 1. / 156., 1. / 110., 1. / 72., 1. / 42., 1. / 20., 1. / 6.] {
        y = 1. - z * r * y;
    }
    x * y
}

#[inline(always)]
pub fn cosine_deg(lat: f64) -> f64 {
    sine((90. - lat.abs()) * RAD)
}

/// Scores are h = sin^2(angle/2). The fast score and the reference agree in sqrt(h)
/// to far better than 1e-9 relative plus 1e-14 absolute. Widening covers several
/// such errors, so a row or box scoring above widen(h) is certainly beyond h.
pub fn widen(h: f64) -> f64 {
    let s = (h.sqrt() + 1e-13) * (1. + 1e-8);
    s * s
}

/// Score that no row within `metres` can exceed.
pub fn ceiling(metres: f64) -> f64 {
    let half = metres / (2. * RADIUS);
    if metres < 0. || half > 1.57 {
        return f64::INFINITY;
    }
    widen(half.sin() * half.sin())
}

pub struct Origin {
    pub at: (f64, f64),
    cos: f64,
    sin: f64,
}

pub const FAN: usize = 16;
pub type Boxes = [[f32; FAN]; 4]; // south, north, west, east

impl Origin {
    pub fn new(lat: f64, lon: f64) -> Self {
        let at = canonical(lat, lon);
        Origin { at, cos: cosine_deg(at.0), sin: sine(at.0 * RAD) }
    }

    #[inline(always)]
    fn half_turn(&self, lon: f64) -> f64 {
        let d = (lon - self.at.1).abs();
        d.min(360. - d) * (RAD / 2.)
    }

    #[inline(always)]
    pub fn score(&self, lat: f64, lon: f64) -> f64 {
        let y = sine((lat - self.at.0) * (RAD / 2.));
        let x = sine(self.half_turn(lon));
        y * y + self.cos * cosine_deg(lat) * x * x
    }

    /// Minimum score over each latitude-longitude box. For a fixed meridian the
    /// cosine of the angle is a sinusoid in latitude: its peak is either inside the
    /// box, or the nearest point is a corner. Score grows with longitude offset, so
    /// only the nearer edge (or the origin's own meridian) matters.
    pub fn bounds(&self, b: &Boxes) -> [f64; FAN] {
        let mut out = [0.; FAN];
        for i in 0..FAN {
            let (south, north) = (b[0][i] as f64, b[1][i] as f64);
            let (west, east) = (b[2][i] as f64, b[3][i] as f64);
            let edge = self.half_turn(west).min(self.half_turn(east));
            let within = (west <= self.at.1) & (self.at.1 <= east);
            let x = sine(if within { 0. } else { edge });
            let x = x * x;
            let corner = |lat: f64| {
                let y = sine((lat - self.at.0) * (RAD / 2.));
                y * y + self.cos * cosine_deg(lat) * x
            };
            let along = self.cos * (1. - 2. * x);
            let above = self.sin * cosine_deg(south) - along * sine(south * RAD);
            let below = along * sine(north * RAD) - self.sin * cosine_deg(north);
            let c = self.cos * self.cos * 4. * x * (1. - x);
            let inside = c / (2. * (1. + (1. - c).max(0.).sqrt()));
            let corners = corner(south).min(corner(north));
            // The tolerance errs toward `inside`, which is a lower bound everywhere.
            out[i] = if (above >= -1e-9) & (below >= -1e-9) { inside } else { corners };
        }
        out
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::code::tests::Rng;

    #[test]
    fn score_tracks_reference() {
        let mut g = Rng(7);
        for i in 0..2_000_000 {
            let (a, b) = canonical(g.lat(), g.lon());
            let step = 10f64.powi(-(i % 14));
            let p = if i % 2 == 0 {
                canonical(g.lat(), g.lon())
            } else {
                canonical((a + step * g.signed()).clamp(-90., 90.), (b + step * g.signed()).clamp(-180., 180.))
            };
            let fast = Origin::new(a, b).score(p.0, p.1).sqrt();
            let d = distance((a, b), p);
            let slow = (d / (2. * RADIUS)).sin();
            assert!((fast - slow).abs() <= 1e-9 * slow + 1e-14, "{a} {b} {p:?} {fast} {slow}");
            let h = Origin::new(a, b).score(p.0, p.1);
            assert!(h <= ceiling(d), "{a} {b} {p:?}");
        }
    }

    #[test]
    fn boxes_bound_their_points_tightly() {
        let mut g = Rng(8);
        for i in 0..100_000 {
            let size = 10f64.powi(-(i % 5));
            let south = g.lat();
            let north = (south + 180. * size * g.unit()).min(90.);
            let west = g.lon();
            let east = (west + 360. * size * g.unit()).min(180.);
            let edges = [south, north, west, east].map(|x| [x as f32; FAN]);
            // Use the rounded box itself, since rounding direction is the builder's job.
            let [s, n, w, e] = edges.map(|x| x[0] as f64);
            let origin = if i % 3 == 0 {
                Origin::new((s + size * 9. * g.signed()).clamp(-90., 90.), (w + size * 9. * g.signed()).clamp(-180., 180.))
            } else {
                Origin::new(g.lat(), g.lon())
            };
            let low = origin.bounds(&edges)[0];
            let mut best = f64::INFINITY;
            for y in 0..=24 {
                for x in 0..=24 {
                    let lat = s + (n - s) * y as f64 / 24.;
                    let lon = w + (e - w) * x as f64 / 24.;
                    best = best.min(origin.score(lat, lon));
                }
            }
            assert!(low <= widen(best), "{:?} {:?} {low} {best}", origin.at, (s, n, w, e));
            // A 25x25 lattice misses the true minimum by at most half a step each way.
            let slack = ((n - s) + (e - w)) / 48. * RAD / 2.;
            assert!(best.sqrt() <= low.sqrt() + slack + 1e-7, "{:?} {:?} {low} {best}", origin.at, (s, n, w, e));
        }
    }
}
