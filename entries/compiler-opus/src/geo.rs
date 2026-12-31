//! Two distance kernels. `exact` defines the order and reproduces the reference
//! formula operation by operation. `Filter` is a branch-free approximation with
//! a proven margin, used only to discard rows and boxes.
use std::hint::black_box;

pub const RADIUS: f64 = 6371000.0;
pub const DIAMETER: f64 = 12742000.0;
const RAD: f64 = std::f64::consts::PI / 180.0;

extern "C" {
    fn sin(x: f64) -> f64;
    fn pow(x: f64, y: f64) -> f64;
}

// LLVM folds sin+cos of one argument into sincos and pow(x, 2) into x*x. Either
// may change the last bit, and the last bit decides near-ties. Keep them opaque.
#[inline(never)]
fn libm_sin(x: f64) -> f64 {
    unsafe { sin(x) }
}

#[inline(never)]
fn square(x: f64) -> f64 {
    unsafe { pow(x, black_box(2.0)) }
}

/// Longitude in [-180, 180), with every longitude at a pole mapped to zero.
pub fn canonical(lat: f64, lon: f64) -> (f64, f64) {
    let lon = if lat.abs() == 90.0 {
        0.0
    } else if lon == 180.0 {
        -180.0
    } else {
        lon + 0.0 // -0.0 becomes 0.0
    };
    (lat + 0.0, lon)
}

pub fn valid(lat: f64, lon: f64) -> bool {
    (-90.0..=90.0).contains(&lat) && (-180.0..=180.0).contains(&lon)
}

pub struct Origin {
    pub lat: f64,
    pub lon: f64,
    phi: f64,
    cos: f64,
}

impl Origin {
    pub fn new(lat: f64, lon: f64) -> Self {
        let (lat, lon) = canonical(lat, lon);
        let phi = lat * RAD;
        Origin { lat, lon, phi, cos: phi.cos() }
    }

    /// Metres from the origin to a canonical point.
    pub fn exact(&self, x: f64, y: f64) -> f64 {
        let (a, b) = (self.lat, self.lon);
        if a == x && (a.abs() == 90.0 || (b - y) % 360.0 == 0.0) {
            return 0.0;
        }
        if a.abs() == 90.0 || x.abs() == 90.0 {
            return RADIUS * ((a - x).abs() * RAD);
        }
        let mut m = (y - b + 180.0) % 360.0;
        if m < 0.0 {
            m += 360.0;
        }
        let d = (m - 180.0) * RAD;
        let q = x * RAD;
        let h = square(libm_sin((self.phi - q) / 2.0))
            + self.cos * q.cos() * square(libm_sin(d / 2.0));
        DIAMETER * h.min(1.0).sqrt().asin()
    }
}

/// Approximate haversine terms work in h = sin²(angle / 2). Every quantity here
/// is accurate to better than a tenth of MARGIN in sqrt(h), 13 micrometres.
pub const MARGIN: f64 = 1e-12;

/// Largest approximate h that could still belong to a row within `metres`.
pub fn cutoff(metres: f64) -> f64 {
    let half = metres / DIAMETER;
    if half >= std::f64::consts::FRAC_PI_2 {
        return f64::INFINITY;
    }
    widen(half.sin())
}

/// Rows whose approximate h is below this are certainly within `metres`.
pub fn certain(metres: f64) -> f64 {
    let half = metres / DIAMETER;
    if half > std::f64::consts::FRAC_PI_2 * (1.0 + MARGIN) {
        return f64::INFINITY;
    }
    let s = half.sin() - MARGIN;
    if s <= 0.0 { -1.0 } else { s * s * (1.0 - MARGIN) }
}

/// Like `cutoff`, starting from an approximate h of a known row.
pub fn cutoff_h(h: f64) -> f64 {
    widen(h.max(0.0).sqrt() + MARGIN)
}

fn widen(s: f64) -> f64 {
    let s = s + MARGIN;
    s * s * (1.0 + MARGIN)
}

#[inline(always)]
fn fma(a: f64, b: f64, c: f64) -> f64 {
    if cfg!(any(target_arch = "aarch64", target_feature = "fma")) {
        a.mul_add(b, c)
    } else {
        a * b + c
    }
}

/// sin² by Taylor through x^17. On |x| <= pi/2 the truncated tail is below
/// (pi/2)^19 / 19! = 4.4e-14.
#[inline(always)]
fn sin2(x: f64) -> f64 {
    let z = x * x;
    let mut p = 1.0 / 355687428096000.0;
    p = fma(p, z, -1.0 / 1307674368000.0);
    p = fma(p, z, 1.0 / 6227020800.0);
    p = fma(p, z, -1.0 / 39916800.0);
    p = fma(p, z, 1.0 / 362880.0);
    p = fma(p, z, -1.0 / 5040.0);
    p = fma(p, z, 1.0 / 120.0);
    p = fma(p, z, -1.0 / 6.0);
    p = fma(p, z, 1.0);
    z * p * p
}

#[inline(always)]
fn cos_deg(lat: f64) -> f64 {
    (1.0 - 2.0 * sin2(lat * (RAD / 2.0))).max(0.0)
}

#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Rect {
    pub lat0: f32,
    pub lat1: f32,
    pub lon0: f32,
    pub lon1: f32,
}

pub const NOWHERE: Rect =
    Rect { lat0: f32::INFINITY, lat1: -f32::INFINITY, lon0: f32::INFINITY, lon1: -f32::INFINITY };

fn below(x: f64) -> f32 {
    let y = x as f32;
    if y as f64 > x { y.next_down() } else { y }
}

fn above(x: f64) -> f32 {
    let y = x as f32;
    if (y as f64) < x { y.next_up() } else { y }
}

impl Rect {
    pub fn add(&mut self, lat: f64, lon: f64) {
        self.lat0 = self.lat0.min(below(lat));
        self.lat1 = self.lat1.max(above(lat));
        self.lon0 = self.lon0.min(below(lon));
        self.lon1 = self.lon1.max(above(lon));
    }

    pub fn union(&mut self, o: &Rect) {
        self.lat0 = self.lat0.min(o.lat0);
        self.lat1 = self.lat1.max(o.lat1);
        self.lon0 = self.lon0.min(o.lon0);
        self.lon1 = self.lon1.max(o.lon1);
    }
}

/// Origin prepared for the filter kernels.
pub struct Filter {
    lat: f64,
    lon: f64,
    cos: f64,
}

impl Filter {
    pub fn new(o: &Origin) -> Self {
        Filter { lat: o.lat, lon: o.lon, cos: cos_deg(o.lat) }
    }

    /// h for each row.
    #[inline]
    pub fn rows(&self, lat: &[f64], lon: &[f64], out: &mut [f64]) {
        let n = out.len();
        let (lat, lon) = (&lat[..n], &lon[..n]);
        for i in 0..n {
            let d = (lon[i] - self.lon).abs();
            let d = d.min(360.0 - d);
            out[i] = sin2((lat[i] - self.lat) * (RAD / 2.0))
                + self.cos * cos_deg(lat[i]) * sin2(d * (RAD / 2.0));
        }
    }

    /// Lower bound on h over each box. Every term of the haversine is minimised
    /// separately: the latitude gap, the wrapped longitude gap, and the cosine,
    /// which is concave on [-90, 90] and so smallest at one end of the box.
    #[inline]
    pub fn boxes(&self, boxes: &[Rect], out: &mut [f64]) {
        for (boxes, out) in boxes[..out.len()].chunks(16).zip(out.chunks_mut(16)) {
            let (mut up, mut side, mut far) = ([0.0; 16], [0.0; 16], [0.0; 16]);
            for (i, b) in boxes.iter().enumerate() {
                let (lat0, lat1) = (b.lat0 as f64, b.lat1 as f64);
                let (lon0, lon1) = (b.lon0 as f64, b.lon1 as f64);
                up[i] = (lat0 - self.lat).max(self.lat - lat1).max(0.0);
                let (east, west) = (lon0 - self.lon, self.lon - lon1);
                // Going the other way round is 360 minus the box and this gap.
                // If both are negative the origin is inside. Outward rounding
                // can push a full-circle box a hair past the seam, hence min.
                let gap = east.max(west);
                side[i] = gap.min(360.0 + east.min(west)).max(0.0).min(180.0);
                far[i] = lat0.abs().max(lat1.abs());
            }
            for (i, out) in out.iter_mut().enumerate() {
                *out = sin2(up[i] * (RAD / 2.0)) + self.cos * cos_deg(far[i]) * sin2(side[i] * (RAD / 2.0));
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::util::Rng;

    fn point(g: &mut Rng) -> (f64, f64) {
        let special: [f64; 8] = [-90.0, 90.0, 0.0, 180.0, -180.0, 89.9999999, 1e-9, 179.9999999];
        let mut pick = |span: f64| match g.below(5) {
            0 => special[g.below(8)].clamp(-span, span),
            1 => ((g.unit() * 2.0 - 1.0) * span * 10.0).round() / 10.0,
            _ => (g.unit() * 2.0 - 1.0) * span,
        };
        (pick(90.0), pick(180.0))
    }

    #[test]
    fn filter_never_rejects_a_row_at_its_own_distance() {
        let mut g = Rng(7);
        for i in 0..400000 {
            let (a, b) = point(&mut g);
            let (mut x, mut y) = point(&mut g);
            if i % 3 == 0 {
                x = (a + (g.unit() - 0.5) * 1e-5).clamp(-90.0, 90.0);
                y = (b + (g.unit() - 0.5) * 1e-5).clamp(-180.0, 180.0);
            }
            if i % 7 == 0 {
                (x, y) = (-a, if b > 0.0 { b - 180.0 } else { b + 180.0 }); // antipode
            }
            let (x, y) = canonical(x, y);
            let o = Origin::new(a, b);
            let d = o.exact(x, y);
            let mut h = [0.0];
            Filter::new(&o).rows(&[x], &[y], &mut h);
            assert!(h[0] <= cutoff(d) && h[0] > certain(d), "{a} {b} {x} {y} {d} {h:?}");
            // And the approximation is tight, not merely one-sided.
            let s = (d / DIAMETER).sin();
            assert!((h[0].sqrt() - s).abs() < MARGIN / 10.0, "{a} {b} {x} {y}");
        }
    }

    #[test]
    fn box_bounds_hold_for_every_member() {
        let mut g = Rng(11);
        for _ in 0..60000 {
            let (a, b) = point(&mut g);
            let o = Origin::new(a, b);
            let (cx, cy) = point(&mut g);
            let size = 10f64.powi(-(g.below(7) as i32)) * 100.0;
            let mut r = NOWHERE;
            let mut members = vec![];
            for _ in 0..6 {
                let (x, y) = canonical(
                    (cx + (g.unit() - 0.5) * size).clamp(-90.0, 90.0),
                    (cy + (g.unit() - 0.5) * size).clamp(-180.0, 180.0),
                );
                r.add(x, y);
                members.push((x, y));
            }
            let mut h = [0.0];
            Filter::new(&o).boxes(&[r], &mut h);
            for (x, y) in members {
                assert!(h[0] <= cutoff(o.exact(x, y)), "{a} {b} {x} {y} {r:?}");
            }
        }
    }
}
