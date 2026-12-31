//! The metric. `exact` is the authority for order and radius. `fast` is a
//! vectorisable approximation whose disagreement with `exact` is below `slack`.
use std::f64::consts::PI;

pub const DIAMETER: f64 = 12742000.;
const RAD: f64 = PI / 180.;

/// One name per place: poles have no longitude, the date line is -180.
pub fn canonical(lat: f64, lon: f64) -> (f64, f64) {
    let lon = if lat.abs() == 90. || lon == 0. { 0. } else if lon == 180. { -180. } else { lon };
    (lat + 0., lon)
}

/// libm pow, kept from becoming x * x. The two differ in the last bit about
/// once per thousand inputs, enough to swap a near tie against the reference.
fn square(x: f64) -> f64 {
    x.powf(std::hint::black_box(2.))
}

/// Haversine metres between canonical points.
pub fn exact(a: f64, b: f64, x: f64, y: f64) -> f64 {
    if a == x && (a.abs() == 90. || b == y) {
        return 0.;
    }
    if a.abs() == 90. || x.abs() == 90. {
        return DIAMETER / 2. * ((a - x).abs() * RAD);
    }
    let d = ((y - b + 180.).rem_euclid(360.) - 180.) * RAD;
    let (p, q) = (a * RAD, x * RAD);
    let (s, t) = (((p - q) / 2.).sin(), (d / 2.).sin());
    let h = square(s) + p.cos() * q.cos() * square(t);
    DIAMETER * h.min(1.).sqrt().asin()
}

/// sin on [-pi/2, pi/2] from + and * only: vectorises, and is bit-identical on
/// every IEEE machine, which the address codec relies on.
#[inline(always)]
pub fn sin(x: f64) -> f64 {
    const C: [f64; 10] = [
        1. / 51090942171709440000., -1. / 121645100408832000., 1. / 355687428096000.,
        -1. / 1307674368000., 1. / 6227020800., -1. / 39916800., 1. / 362880.,
        -1. / 5040., 1. / 120., -1. / 6.,
    ];
    let z = x * x;
    let mut p = C[0];
    let mut i = 1;
    while i < 10 {
        p = p * z + C[i];
        i += 1;
    }
    x + x * z * p
}

/// cos of a latitude in degrees, accurate next to the poles.
#[inline(always)]
pub fn coslat(lat: f64) -> f64 {
    sin((90. - lat.abs()) * RAD)
}

/// sin^2 of half the central angle. Monotone in distance, no cancellation.
#[inline(always)]
pub fn fast(a: f64, b: f64, cos_a: f64, x: f64, y: f64) -> f64 {
    let t = y - b + 180.;
    let t = if t < 0. { t + 360. } else { t };
    let t = if t >= 360. { t - 360. } else { t };
    let s = sin((a - x) * (RAD / 2.));
    let u = sin((t - 180.) * (RAD / 2.));
    s * s + cos_a * coslat(x) * (u * u)
}

/// Bound on |fast - h(exact)|. Coordinate subtraction loses about 1e-15 rad,
/// which is 1e-15 * sqrt(h) here; polynomials lose a few ulps of h.
#[inline(always)]
pub fn slack(h: f64) -> f64 {
    4e-15 * h.sqrt() + 1e-14 * h + 1e-29
}

/// Radius in metres to the same scale. Negative means unlimited.
pub fn radius_h(r: f64) -> f64 {
    if r < 0. || r >= DIAMETER * 1f64.asin() {
        return f64::INFINITY;
    }
    let s = (r / DIAMETER).sin();
    s * s
}

/// Full circle in 2^32 steps, so longitude arithmetic wraps for free.
pub fn grid_lat(lat: f64) -> u32 {
    ((lat + 90.) * (4294967296. / 360.)) as u32
}
pub fn grid_lon(lon: f64) -> u32 {
    ((lon + 180.) * (4294967296. / 360.)) as u32
}

/// Conservative latitude/longitude box on the grid.
#[derive(Clone, Copy, Debug)]
#[repr(C)]
pub struct Box2 {
    pub south: u32,
    pub north: u32,
    pub west: u32,
    pub width: u32,
    pub cos: f32,
}

impl Box2 {
    /// From inclusive grid extremes. Two steps (2 cm) of padding absorb the
    /// truncation of both the stored points and the query.
    pub fn new(s: u32, n: u32, w: u32, e: u32) -> Box2 {
        let (south, north) = (s.saturating_sub(2), n.saturating_add(2));
        let wide = e - w >= u32::MAX - 4;
        let deg = |g: u32| (g as f64 * (360. / 4294967296.) - 90.).clamp(-90., 90.);
        Box2 {
            south,
            north,
            west: if wide { 0 } else { w.wrapping_sub(2) },
            width: if wide { u32::MAX } else { e - w + 4 },
            cos: coslat(deg(south)).min(coslat(deg(north))).max(0.) as f32,
        }
    }
}

#[inline(always)]
fn sin32(x: f32) -> f32 {
    let z = x * x;
    x + x * z * (-1. / 6. + z * (1. / 120. + z * (-1. / 5040. + z * (1. / 362880. - z / 39916800.))))
}

/// Lower bound on `fast` for anything in the box: each term of the haversine
/// sum at its own minimum, then shaved by more than f32 can lose.
#[inline(always)]
pub fn bound(lat: u32, lon: u32, cos: f32, south: u32, north: u32, west: u32, width: u32, c: f32) -> f32 {
    const HALF: f32 = (PI / 4294967296.) as f32;
    let dlat = south.saturating_sub(lat).max(lat.saturating_sub(north));
    let a = lon.wrapping_sub(west);
    let out = a.wrapping_sub(width).min(0u32.wrapping_sub(a));
    let dlon = if a <= width { 0 } else { out };
    let (s, t) = (sin32(dlat as f32 * HALF), sin32(dlon as f32 * HALF));
    (s * s + cos * c * (t * t)) * 0.99999
}

#[cfg(test)]
mod tests {
    use super::*;

    /// The two inequalities the search rests on, over a million nasty pairs.
    #[test]
    fn slack_and_bound_hold() {
        let mut seed = 7u64;
        let mut r = || {
            seed = seed.wrapping_mul(6364136223846793005).wrapping_add(1442695040888963407);
            (seed >> 11) as f64 / (1u64 << 53) as f64
        };
        let mut worst = 0f64;
        for i in 0..1_000_000 {
            let (a, b) = (r() * 180. - 90., r() * 360. - 180.);
            let a = if i % 7 == 0 { (90. - 10f64.powf(-r() * 14.)) * a.signum() } else { a };
            let size = 10f64.powf(2.3 - r() * 16.);
            let (mut x, mut y) = (a + (r() - 0.5) * size, b + (r() - 0.5) * size);
            if i % 5 == 0 {
                (x, y) = (-x, y + 180.); // near the antipode
            }
            let (a, b) = canonical(a, b);
            let (x, y) = canonical(x.clamp(-90., 90.), (y + 180.).rem_euclid(360.) - 180.);
            let d = ((y - b + 180.).rem_euclid(360.) - 180.) * RAD;
            let (p, q) = (a * RAD, x * RAD);
            let h = square(((p - q) / 2.).sin()) + p.cos() * q.cos() * square((d / 2.).sin());
            let f = fast(a, b, coslat(a), x, y);
            worst = worst.max((f - h).abs() / slack(f));
            let (g, u) = (grid_lat(x), grid_lon(y));
            let grow = (r() * 1e6) as u32;
            let c = Box2::new(g.saturating_sub(grow), g.saturating_add(grow).min(1 << 31), u.saturating_sub(grow), u.saturating_add(grow));
            let l = bound(grid_lat(a), grid_lon(b), coslat(a) as f32, c.south, c.north, c.west, c.width, c.cos);
            assert!(l as f64 <= f, "bound {l} above {f} at {a} {b} {x} {y}");
        }
        println!("worst disagreement, as a share of slack: {worst}");
        assert!(worst < 0.5, "{worst}");
    }
}
