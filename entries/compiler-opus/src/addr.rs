//! Addresses are compiled too. A small frozen table of regions, in priority
//! order, is allotted number ranges in the shortest code length with room left.
//! The length plus the number identify region, precision and cell, so a code
//! needs no header. The table is a prior on where people are. Being wrong about
//! it costs characters, never accuracy, because the whole globe is a region.
use crate::geo::{Origin, RADIUS};
use crate::prior::{LAND, DENSE, METROS};

const FIRST: u8 = 33;
const BASE: u64 = 94;
pub const ERRORS: [f64; 3] = [10000.0, 100.0, 3.0];
/// Longest code for each precision. The globe always fits at this length.
const GLOBAL_CHARS: [usize; 3] = [4, 6, 7];
const MAX_CHARS: usize = 7;

/// Part of a region with one cell shape: `n` rows of cells, columns staggered
/// in alternate rows. Rows have m cells and m + 1 cells in turn.
#[derive(Clone, Copy)]
struct Band {
    lat0: f64,
    /// Metres from the band edge to the first row, and between rows.
    edge: f64,
    pitch: f64,
    n: u64,
    m: u64,
    first: u64,
}

struct Grid {
    zone: [f64; 4],
    error: usize,
    chars: usize,
    base: u64,
    cells: u64,
    bands: Vec<Band>,
}

const METRES_PER_DEGREE: f64 = RADIUS * std::f64::consts::PI / 180.0;

fn band(lat0: f64, height: f64, width: f64, e: f64) -> Band {
    // Slack for curvature within a cell (about 1e-7 at 10 km) and rounding.
    let e = e * (1.0 - 1e-6);
    let lat1 = lat0 + height;
    let widest = if lat0 <= 0.0 && lat1 >= 0.0 { 1.0 } else { lat0.abs().min(lat1.abs()).to_radians().cos() };
    let (h, w) = (height * METRES_PER_DEGREE, width * METRES_PER_DEGREE * widest);
    // With n rows, solve h = 2t + (n-1)(e+t). Then a point is within e of a
    // centre as long as columns are at most 2·sqrt(e² - t²) apart.
    let ideal = ((h - e) / (1.5 * e)).max(0.0) as u64 + 1;
    let mut best = Band { lat0, edge: 0.0, pitch: 0.0, n: u64::MAX, m: 1, first: 0 };
    for n in ideal.saturating_sub(2).max(1)..ideal + 4 {
        let t = (h - (n - 1) as f64 * e) / (n + 1) as f64;
        if !(0.0..e).contains(&t) {
            continue;
        }
        let m = (w / (2.0 * (e * e - t * t).sqrt()) * (1.0 + 1e-9)).ceil().max(1.0) as u64;
        if best.n == u64::MAX || n * m + n / 2 < best.n * best.m + best.n / 2 {
            best = Band { lat0, edge: t, pitch: e + t, n, m, first: 0 };
        }
    }
    assert!(best.n != u64::MAX);
    best
}

impl Grid {
    /// Bands about a degree tall, trying a few heights and keeping the smallest.
    fn new(zone: [f64; 4], error: usize) -> Grid {
        let (height, width) = (zone[1] - zone[0], zone[3] - zone[2]);
        let mut best: Option<Grid> = None;
        for step in [0.6, 1.0, 1.4, 2.5] {
            let parts = (height / step).ceil().max(1.0);
            let mut cells = 0;
            let bands = (0..parts as usize)
                .map(|i| {
                    let mut b = band(zone[0] + height * i as f64 / parts, height / parts, width, ERRORS[error]);
                    b.first = cells;
                    cells += b.n * b.m + b.n / 2;
                    b
                })
                .collect();
            if best.as_ref().is_none_or(|b| cells < b.cells) {
                best = Some(Grid { zone, error, chars: 0, base: 0, cells, bands });
            }
        }
        best.unwrap()
    }

    fn contains(&self, lat: f64, lon: f64) -> bool {
        let z = &self.zone;
        z[0] <= lat && lat <= z[1] && z[2] <= lon && lon <= z[3]
    }

    fn centre(&self, b: &Band, row: u64, col: u64) -> (f64, f64) {
        let lat = b.lat0 + (b.edge + row as f64 * b.pitch) / METRES_PER_DEGREE;
        let shift = if row % 2 == 0 { 0.5 } else { 0.0 };
        let lon = self.zone[2] + (col as f64 + shift) * (self.zone[3] - self.zone[2]) / b.m as f64;
        (lat.clamp(-90.0, 90.0), lon.clamp(-180.0, 180.0))
    }

    fn cell(&self, lat: f64, lon: f64) -> (f64, u64) {
        let height = (self.zone[1] - self.zone[0]) / self.bands.len() as f64;
        let i = ((lat - self.zone[0]) / height) as usize;
        let b = &self.bands[i.min(self.bands.len() - 1)];
        let y = (((lat - b.lat0) * METRES_PER_DEGREE - b.edge) / b.pitch).floor();
        let x = (lon - self.zone[2]) / (self.zone[3] - self.zone[2]) * b.m as f64;
        let origin = Origin::new(lat, lon);
        let mut best = (f64::INFINITY, 0);
        for row in [y, y + 1.0].map(|r| r.clamp(0.0, (b.n - 1) as f64) as u64) {
            let odd = row % 2;
            let col = (x + 0.5 * odd as f64).floor() as u64;
            let col = col.min(b.m - 1 + odd);
            let (p, q) = self.centre(b, row, col);
            let (p, q) = crate::geo::canonical(p, q);
            let d = origin.exact(p, q);
            if d < best.0 {
                best = (d, b.first + row * b.m + row / 2 + col);
            }
        }
        best
    }

    fn decode(&self, cell: u64) -> (f64, f64) {
        let b = &self.bands[self.bands.partition_point(|b| b.first <= cell) - 1];
        let (pair, rest) = ((cell - b.first) / (2 * b.m + 1), (cell - b.first) % (2 * b.m + 1));
        let (row, col) = if rest < b.m { (pair * 2, rest) } else { (pair * 2 + 1, rest - b.m) };
        self.centre(b, row, col)
    }
}

pub struct Atlas {
    grids: Vec<Grid>,
}

impl Atlas {
    /// Deterministic: the same table always yields the same codes. Changing the
    /// table or this function is a new, incompatible edition.
    pub fn new(prior: bool) -> Atlas {
        let mut used = [0u64; MAX_CHARS + 1];
        let mut a = Atlas { grids: vec![] };
        for (error, chars) in GLOBAL_CHARS.into_iter().enumerate() {
            let got = a.allot(&mut used, [-90.0, 90.0, -180.0, 180.0], error, chars);
            assert!(got, "globe must fit");
        }
        if !prior {
            return a;
        }
        let metros = || METROS.iter().map(|&(lat, lon)| {
            let (lat, lon) = (lat as f64 / 10.0, lon as f64 / 10.0);
            let half = 0.6 / lat.to_radians().cos();
            [lat - 0.6, lat + 0.6, (lon - half).max(-180.0), (lon + half).min(180.0)]
        });
        let boxes = |t: &'static [[i16; 4]]| t.iter().map(|b| b.map(|v| v as f64));
        for (error, zones) in [
            (0, metros().chain(boxes(LAND)).collect::<Vec<_>>()),
            (1, metros().chain(boxes(LAND)).collect()),
            (2, boxes(DENSE).chain(metros()).collect()),
        ] {
            for z in zones {
                let covered = a.grids.iter().any(|g| {
                    g.error == error && g.chars < GLOBAL_CHARS[error] && g.zone[0] <= z[0]
                        && g.zone[1] >= z[1] && g.zone[2] <= z[2] && g.zone[3] >= z[3]
                });
                if !covered {
                    a.allot(&mut used, z, error, 1);
                }
            }
        }
        a
    }

    fn allot(&mut self, used: &mut [u64], zone: [f64; 4], error: usize, from: usize) -> bool {
        let mut g = Grid::new(zone, error);
        for chars in from..=GLOBAL_CHARS[error] {
            let worth = chars < GLOBAL_CHARS[error] || from == chars;
            if worth && used[chars] + g.cells <= BASE.pow(chars as u32) {
                (g.chars, g.base) = (chars, used[chars]);
                used[chars] += g.cells;
                self.grids.push(g);
                return true;
            }
        }
        false
    }

    pub fn encode(&self, lat: f64, lon: f64, metres: f64) -> Option<String> {
        let error = ERRORS.iter().position(|&e| e <= metres)?;
        let (lat, lon) = crate::geo::canonical(lat, lon);
        let mut best: Option<(usize, u64)> = None;
        for g in self.grids.iter().filter(|g| g.error == error) {
            // The date line belongs to boxes on both sides of it.
            for lon in [lon, if lon == -180.0 { 180.0 } else { lon }] {
                if g.contains(lat, lon) && best.is_none_or(|b| g.chars < b.0) {
                    let (d, cell) = g.cell(lat, lon);
                    if d <= ERRORS[error] {
                        best = Some((g.chars, g.base + cell));
                    }
                }
            }
        }
        let (chars, mut v) = best?;
        let mut s = vec![0; chars];
        for c in s.iter_mut().rev() {
            *c = FIRST + (v % BASE) as u8;
            v /= BASE;
        }
        Some(String::from_utf8(s).unwrap())
    }

    pub fn decode(&self, code: &str) -> Option<(f64, f64)> {
        if code.is_empty() || code.len() > MAX_CHARS {
            return None;
        }
        let v = code.bytes().try_fold(0, |v, c| {
            (FIRST..FIRST + BASE as u8).contains(&c).then(|| v * BASE + (c - FIRST) as u64)
        })?;
        let g = self.grids.iter().find(|g| g.chars == code.len() && (g.base..g.base + g.cells).contains(&v))?;
        Some(g.decode(v - g.base))
    }

    /// (chars, cells used, cells available), then regions per precision and length.
    pub fn report(&self) {
        for c in 1..=MAX_CHARS {
            let of = |e: usize| self.grids.iter().filter(move |g| g.chars == c && g.error == e);
            let used: u64 = (0..3).flat_map(of).map(|g| g.cells).sum();
            println!("{c} chars: {:5.1}% used, regions at 10 km / 100 m / 3 m: {} / {} / {}",
                100.0 * used as f64 / BASE.pow(c as u32) as f64, of(0).count(), of(1).count(), of(2).count());
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::util::Rng;

    #[test]
    fn every_code_is_within_its_bound() {
        let mut g = Rng(1);
        for prior in [true, false] {
            let a = Atlas::new(prior);
            for i in 0..200000 {
                let (mut lat, mut lon) = ((g.unit() * 2.0 - 1.0).asin().to_degrees(), g.unit() * 360.0 - 180.0);
                match i % 8 {
                    0 => lat = [-90.0, 90.0, 0.0, 89.99999, -89.9999999][g.below(5)],
                    1 => lon = [-180.0, 180.0, 0.0, 179.9999999, -179.99999][g.below(5)],
                    2 => (lat, lon) = (lat.round(), lon.round()),
                    3 | 4 => {
                        let m = METROS[g.below(METROS.len())];
                        lat = m.0 as f64 / 10.0 + (g.unit() - 0.5) * 1.3;
                        lon = m.1 as f64 / 10.0 + (g.unit() - 0.5) * 1.3;
                    }
                    _ => {}
                }
                for e in ERRORS {
                    let s = a.encode(lat, lon, e).unwrap();
                    let (x, y) = a.decode(&s).unwrap();
                    let (x, y) = crate::geo::canonical(x, y);
                    assert!(Origin::new(lat, lon).exact(x, y) <= e, "{lat} {lon} {e} {s}");
                }
            }
        }
    }

    #[test]
    fn worst_corners_stay_inside() {
        // Points halfway between centres are the farthest a cell can reach.
        let a = Atlas::new(true);
        let mut g = Rng(2);
        for grid in &a.grids {
            let e = ERRORS[grid.error];
            for _ in 0..300 {
                let b = &grid.bands[g.below(grid.bands.len())];
                let row = g.below(b.n as usize) as f64;
                let w = (grid.zone[3] - grid.zone[2]) / b.m as f64;
                for up in [-b.edge, 0.0, b.edge, b.pitch - b.edge] {
                    let lat = (b.lat0 + (b.edge + row * b.pitch + up) / METRES_PER_DEGREE)
                        .clamp(grid.zone[0], grid.zone[1]);
                    let lon = grid.zone[2] + w * g.below(b.m as usize * 2 + 1) as f64 / 2.0;
                    let (d, _) = grid.cell(lat, lon.min(grid.zone[3]));
                    assert!(d <= e, "{lat} {lon} {e} {d}");
                }
            }
        }
    }
}
