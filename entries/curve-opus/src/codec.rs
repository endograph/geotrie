//! Addresses. One curve over the Earth that visits likely places first, so a
//! short number is a likely place. The number, in base 94, is the code. Its
//! length selects a shelf, and position on the shelf selects the precision,
//! the patch and the cell. Nothing but the atlas and this file is consulted.
use crate::atlas::{CITIES, LAND};
use crate::geo::coslat;

pub const LIMITS: [f64; 3] = [3., 100., 10000.];
const R: f64 = 6371000.;
const RAD: f64 = std::f64::consts::PI / 180.;
const BASE: u64 = 94;
const SHELVES: usize = 7;

/// A rectangle covered by discs of radius e, centred on a square or a
/// staggered (hexagonal) grid, whichever needs fewer.
#[derive(Clone, Copy, Debug)]
struct Patch {
    first: u64,
    south: f64,
    west: f64,
    high: f64,
    wide: f64,
    ny: u64,
    nx: u64,
    /// Degrees: first row, row pitch, column pitch.
    base: f64,
    dy: f64,
    dx: f64,
    /// Cosine at the widest latitude. Distances in the plane (lat, cos * lon)
    /// are never less than on the sphere up to relative (e/R)^2 < 3e-6 / 6.
    cos: f64,
    stagger: bool,
}

impl Patch {
    fn new(limit: usize, south: f64, west: f64, high: f64, wide: f64) -> Patch {
        let e = LIMITS[limit] * (1. - 2e-6) / (R * RAD);
        let north = south + high;
        let cos = if south <= 0. && north >= 0. { 1. } else { coslat(south).max(coslat(north)) };
        let p = Patch { first: 0, south, west, high, wide, ny: 0, nx: 0, base: 0., dy: 0., dx: 0., cos, stagger: false };
        let mut best = p;
        let mut offer = |c: Patch| if best.ny == 0 || c.nx * c.ny < best.nx * best.ny { best = c };
        let w = wide * cos;
        let square = (high / (e * 2f64.sqrt())).ceil();
        for ny in [square - 1., square, square + 1., square + 2.] {
            let half = high / ny / 2.;
            if ny >= 1. && half < e {
                let nx = (w / (2. * (e * e - half * half).sqrt())).ceil();
                offer(Patch { ny: ny as u64, nx: nx as u64, base: half, dy: 2. * half, dx: wide / nx, ..p });
            }
        }
        // Rows dy apart, columns dx apart, every other row shifted dx / 2.
        // The triangle dx, dy has circumradius e when (dx/2)^2 = dy(2e - dy),
        // and the outer rows then reach dy - e beyond themselves.
        let hex = ((high + 2. * e) / (1.5 * e)).ceil() - 1.;
        for ny in [hex - 1., hex, hex + 1., hex + 2.] {
            let dy = (high + 2. * e) / (ny + 1.);
            if ny >= 2. && dy >= e && dy < 2. * e {
                let nx = (w / (2. * (dy * (2. * e - dy)).sqrt()) + 0.5).ceil();
                offer(Patch { ny: ny as u64, nx: nx as u64, base: dy - e, dy, dx: wide / (nx - 0.5), stagger: true, ..p });
            }
        }
        best
    }

    fn cell(&self, lat: f64, lon: f64) -> Option<(u64, u64)> {
        let (v, u) = (lat - self.south, (lon - self.west).rem_euclid(360.));
        if !(0. ..=self.high).contains(&v) || u > self.wide {
            return None;
        }
        let row = ((v - self.base) / self.dy).max(0.) as u64;
        (row..row + 2).filter(|&y| y < self.ny).map(|y| {
            let x = (((u - self.column(0, y)) / self.dx).max(0.).round() as u64).min(self.nx - 1);
            let (a, b) = (v - self.base - y as f64 * self.dy, (u - self.column(x, y)) * self.cos);
            (a * a + b * b, x, y)
        }).min_by(|a, b| a.0.total_cmp(&b.0)).map(|c| (c.1, c.2))
    }

    fn column(&self, x: u64, y: u64) -> f64 {
        (x as f64 + if self.stagger && y % 2 == 0 { 0. } else { 0.5 }) * self.dx
    }

    fn centre(&self, x: u64, y: u64) -> (f64, f64) {
        let lat = self.south + self.base + y as f64 * self.dy;
        (lat.clamp(-90., 90.), (self.west + self.column(x, y) + 180.).rem_euclid(360.) - 180.)
    }
}

pub struct Codec {
    /// Per shelf, in curve order.
    shelves: Vec<Vec<Patch>>,
    /// Per precision, shortest shelf first: (shelf, index of patch).
    order: [Vec<(usize, usize)>; 3],
    /// Per precision and tile: where the patch is.
    tiles: [Vec<(usize, usize)>; 3],
    pub used: [u64; SHELVES],
}

/// Side in km of the square a city gets: reference * (population / 5M)^(p/4).
/// Cores hold the same people per km^2, so area follows population.
/// Suburbs flatten out. Sizes are as large as the shelves allow.
const CITY: [(usize, usize, f64, i32); 5] = [
    // shelf, precision, km at 5M, quarter powers
    (2, 2, 66., 1),
    (3, 1, 4., 2),
    (4, 1, 72., 1),
    (5, 0, 10., 2),
    (6, 0, 203., 1),
];
/// Cities whose centre cell gets a single character.
const SINGLE: usize = 94;

impl Codec {
    pub fn new() -> Codec {
        let mut c = Codec { shelves: vec![vec![]; SHELVES], order: [vec![], vec![], vec![]], tiles: [vec![], vec![], vec![]], used: [0; SHELVES] };
        let mut cities = CITIES.to_vec();
        cities.sort_by_key(|c| (std::cmp::Reverse(c.2), c.0, c.1));
        let square = |c: &(i16, i16, u16), limit, km: f64| {
            let (lat, lon) = (c.0 as f64 / 100., c.1 as f64 / 100.);
            let high = km * 1000. / R / RAD;
            let wide = high / coslat(lat);
            Patch::new(limit, lat - high / 2., lon - wide / 2., high, wide)
        };
        for city in &cities[..SINGLE] {
            let at = c.add(1, square(city, 2, 14.1));
            c.order[2].push(at);
        }
        for (shelf, limit, km, power) in CITY {
            for city in &cities {
                let mut scale = 1.;
                let root = (city.2 as f64 / 50.).sqrt().sqrt();
                (0..power).for_each(|_| scale *= root);
                let at = c.add(shelf, square(city, limit, km * scale));
                c.order[limit].push(at);
            }
        }
        for limit in 0..3 {
            c.tiles[limit] = vec![(0, 0); 72 * 36];
            for (settled, shelf) in [(true, [7, 5, 3][limit]), (false, [7, 6, 4][limit])] {
                for t in 0..72 * 36 {
                    let (band, west) = (t / 72, t as i16 % 72 * 5 - 180);
                    if LAND[band].iter().any(|r| r.0 <= west && west < r.1) == settled {
                        let south = 85. - 5. * band as f64;
                        c.tiles[limit][t] = c.add(shelf, Patch::new(limit, south, west as f64, 5., 5.));
                    }
                }
            }
        }
        c
    }

    fn add(&mut self, shelf: usize, mut p: Patch) -> (usize, usize) {
        p.first = self.used[shelf - 1];
        self.used[shelf - 1] += p.nx * p.ny;
        assert!(self.used[shelf - 1] <= BASE.pow(shelf as u32), "shelf {shelf} overflows");
        let at = (shelf, self.shelves[shelf - 1].len());
        self.shelves[shelf - 1].push(p);
        at
    }

    pub fn encode(&self, lat: f64, lon: f64, error: f64) -> Option<String> {
        let limit = LIMITS.iter().rposition(|&e| e <= error)?;
        let lon = if lon == 180. { -180. } else { lon };
        let tile = ((90. - lat) / 5.).ceil().clamp(1., 36.) as usize * 72 - 72 + ((lon + 180.) / 5.) as usize;
        let tile = self.tiles[limit][tile];
        let hit = |&(s, i): &(usize, usize)| {
            let p = &self.shelves[s - 1][i];
            p.cell(lat, lon).map(|(x, y)| (s, p.first + hilbert_rank(p.nx, p.ny, x, y)))
        };
        let city = self.order[limit].iter().take_while(|x| x.0 <= tile.0).find_map(hit);
        let (shelf, mut v) = city.or_else(|| hit(&tile))?;
        let mut code = vec![0; shelf];
        for c in code.iter_mut().rev() {
            *c = b'!' + (v % BASE) as u8;
            v /= BASE;
        }
        Some(String::from_utf8(code).unwrap())
    }

    pub fn decode(&self, code: &[u8]) -> Option<(f64, f64)> {
        let shelf = self.shelves.get(code.len().checked_sub(1)?)?;
        let v = code.iter().try_fold(0, |v, c| (33..=126).contains(c).then(|| v * BASE + (c - b'!') as u64))?;
        let p = &shelf[shelf.partition_point(|p| p.first <= v).checked_sub(1)?];
        if v - p.first >= p.nx * p.ny {
            return None;
        }
        let (x, y) = hilbert_cell(p.nx, p.ny, v - p.first);
        Some(p.centre(x, y))
    }
}

/// Generalised Hilbert curve for any rectangle, after J. Cerveny's gilbert.
/// Descends to the part `choose` accepts, given its cell count and corners.
fn descend(nx: u64, ny: u64, mut choose: impl FnMut(u64, [i64; 4]) -> bool) -> ([i64; 2], [i64; 2], i64) {
    let sign = |v: [i64; 2]| [v[0].signum(), v[1].signum()];
    let len = |v: [i64; 2]| (v[0] + v[1]).abs();
    let add = |a: [i64; 2], b: [i64; 2]| [a[0] + b[0], a[1] + b[1]];
    let sub = |a: [i64; 2], b: [i64; 2]| [a[0] - b[0], a[1] - b[1]];
    let half = |v: [i64; 2]| [v[0].div_euclid(2), v[1].div_euclid(2)];
    let (nx, ny) = (nx as i64, ny as i64);
    let (mut p, mut a, mut b) = if nx >= ny { ([0, 0], [nx, 0], [0, ny]) } else { ([0, 0], [0, ny], [nx, 0]) };
    loop {
        let (w, h, da, db) = (len(a), len(b), sign(a), sign(b));
        if h == 1 {
            return (p, da, w);
        }
        if w == 1 {
            return (p, db, h);
        }
        let (mut a2, mut b2) = (half(a), half(b));
        let parts = if 2 * w > 3 * h {
            if len(a2) % 2 != 0 && w > 2 {
                a2 = add(a2, da);
            }
            vec![(p, a2, b), (add(p, a2), sub(a, a2), b)]
        } else {
            if len(b2) % 2 != 0 && h > 2 {
                b2 = add(b2, db);
            }
            let turn = add(add(p, sub(a, da)), sub(b2, db));
            vec![(p, b2, a2), (add(p, b2), a, sub(b, b2)), (turn, sub([0, 0], b2), sub(a2, a))]
        };
        let last = parts.len() - 1;
        for (i, (q, u, v)) in parts.into_iter().enumerate() {
            let far = sub(add(q, add(u, v)), add(sign(u), sign(v)));
            let span = [q[0].min(far[0]), q[0].max(far[0]), q[1].min(far[1]), q[1].max(far[1])];
            if choose((len(u) * len(v)) as u64, span) || i == last {
                (p, a, b) = (q, u, v);
                break;
            }
        }
    }
}

fn hilbert_rank(nx: u64, ny: u64, x: u64, y: u64) -> u64 {
    let (x, y, mut rank) = (x as i64, y as i64, 0);
    let (p, _, _) = descend(nx, ny, |size, [x0, x1, y0, y1]| {
        let here = (x0..=x1).contains(&x) && (y0..=y1).contains(&y);
        if !here {
            rank += size;
        }
        here
    });
    rank + (x - p[0]).unsigned_abs() + (y - p[1]).unsigned_abs()
}

fn hilbert_cell(nx: u64, ny: u64, mut rank: u64) -> (u64, u64) {
    let (p, d, _) = descend(nx, ny, |size, _| {
        let here = rank < size;
        if !here {
            rank -= size;
        }
        here
    });
    ((p[0] + d[0] * rank as i64) as u64, (p[1] + d[1] * rank as i64) as u64)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn curve_is_a_bijection_on_every_small_rectangle() {
        for nx in 1..24 {
            for ny in 1..24 {
                let mut seen = vec![false; (nx * ny) as usize];
                for r in 0..nx * ny {
                    let (x, y) = hilbert_cell(nx, ny, r);
                    assert!(!std::mem::replace(&mut seen[(x + nx * y) as usize], true));
                    assert_eq!(hilbert_rank(nx, ny, x, y), r);
                }
            }
        }
    }

    /// Random points, edges and corners of every patch, by the reference metric.
    #[test]
    fn every_patch_keeps_its_promise() {
        let c = Codec::new();
        let mut seed = 1u64;
        let mut random = || {
            seed = seed.wrapping_mul(6364136223846793005).wrapping_add(1442695040888963407);
            ((seed >> 40) as f64 / (1u64 << 24) as f64 * 1.2 - 0.1).clamp(0., 1.)
        };
        let mut worst = [0f64; 3];
        for (limit, e) in LIMITS.into_iter().enumerate() {
            for &(s, i) in c.order[limit].iter().chain(&c.tiles[limit]) {
                let p = &c.shelves[s - 1][i];
                for _ in 0..200 {
                    let lat = (p.south + p.high * random()).clamp(p.south, p.south + p.high);
                    let lon = (p.west + p.wide * random() + 180.).rem_euclid(360.) - 180.;
                    let Some((x, y)) = p.cell(lat, lon) else { continue };
                    let (a, b) = p.centre(x, y);
                    let d = crate::geo::exact(lat, lon, a, b);
                    assert!(d <= e, "{p:?} {lat} {lon} {d}");
                    worst[limit] = worst[limit].max(d / e);
                }
            }
        }
        assert!(worst.iter().all(|w| *w > 0.97), "grid finer than needed: {worst:?}");
    }

    #[test]
    fn cities_are_on_settled_tiles() {
        for c in CITIES {
            let (band, lon) = (((9000 - c.0 as i32) / 500) as usize, c.1 / 100);
            let lon = if c.1 < 0 && c.1 % 100 != 0 { lon - 1 } else { lon };
            assert!(LAND[band].iter().any(|r| r.0 <= lon && lon < r.1), "{c:?}");
        }
    }
}
