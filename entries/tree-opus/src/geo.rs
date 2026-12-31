//! One identity drives every module:
//!   hav(d) = sin²(Δφ/2) + cos φ₁ cos φ₂ sin²(Δλ/2)
//! Every term is non-negative, so bounding each term bounds the distance.
use std::f64::consts::PI;

pub const R: f64 = 6371000.0;
pub const RAD: f64 = PI / 180.0;

/// Both date-line spellings become -180. Longitude is meaningless at a pole.
pub fn canon(lat: f64, lon: f64) -> (f64, f64) {
    if lat.abs() == 90.0 {
        return (lat, 0.0);
    }
    // Adding zero turns -0.0 into 0.0.
    (lat + 0.0, if lon == 180.0 { -180.0 } else { lon + 0.0 })
}

pub fn valid(lat: f64, lon: f64) -> bool {
    (-90.0..=90.0).contains(&lat) && (-180.0..=180.0).contains(&lon)
}

/// Reference metric. Evaluation order matches the published judge, so on one
/// libm the resulting doubles, and therefore ties, are identical.
pub struct Origin {
    pub lat: f64,
    pub lon: f64,
    p: f64,
    cosp: f64,
}

impl Origin {
    pub fn new(lat: f64, lon: f64) -> Self {
        let (lat, lon) = canon(lat, lon);
        let p = lat * RAD;
        Origin { lat, lon, p, cosp: p.cos() }
    }

    /// The argument must be canonical.
    #[inline]
    pub fn distance(&self, lat: f64, lon: f64) -> f64 {
        if self.lat == lat && self.lon == lon {
            return 0.0;
        }
        if self.lat.abs() == 90.0 || lat.abs() == 90.0 {
            return R * ((self.lat - lat).abs() * RAD);
        }
        let mut m = (lon - self.lon + 180.0) % 360.0;
        if m < 0.0 {
            m += 360.0;
        }
        let d = (m - 180.0) * RAD;
        let q = lat * RAD;
        let u = ((self.p - q) / 2.0).sin();
        let v = (d / 2.0).sin();
        let h = square(u) + self.cosp * q.cos() * square(v);
        2.0 * R * h.min(1.0).sqrt().asin()
    }
}

extern "C" {
    fn pow(x: f64, y: f64) -> f64;
}

/// Python's `x**2` calls libm `pow`, which on macOS differs from `x * x` in the
/// last bit about once in 750 inputs. That can swap near-ties, so call the same
/// function. The opaque exponent stops LLVM rewriting it as a multiplication.
#[inline]
fn square(x: f64) -> f64 {
    unsafe { pow(x, std::hint::black_box(2.0)) }
}

/// hav threshold which no point within `d` metres can exceed, even after
/// the reference metric's rounding (< 2e-15 in hav, see README).
pub fn hav_limit(d: f64) -> f64 {
    let x = d / (2.0 * R);
    if x >= PI / 2.0 {
        return 2.0;
    }
    let s = x.sin();
    s * s * (1.0 + 1e-9) + 1e-14
}

/// Round a hav threshold up far enough to absorb the f32 kernel's error.
pub fn limit32(h: f64) -> f32 {
    (h * (1.0 + 2e-5)) as f32
}

/// sin x on [0, π/2]. Relative error below 1e-6, including at tiny x.
#[inline(always)]
pub fn sin32(x: f32) -> f32 {
    let y = x * x;
    x * (1.0 + y * (-1.0 / 6.0 + y * (1.0 / 120.0 + y * (-1.0 / 5040.0
        + y * (1.0 / 362880.0 - y * (1.0 / 39916800.0))))))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn kernel_relative_error() {
        for i in 1..=2_000_000u32 {
            let x = i as f32 * (std::f32::consts::FRAC_PI_2 / 2_000_000.0);
            for x in [x, x * 1e-6] {
                let t = (x as f64).sin();
                assert!(((sin32(x) as f64 - t) / t).abs() < 1e-6, "{x}");
            }
        }
    }
}
