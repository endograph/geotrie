//! Code <-> place. Every code names one circle in a near-optimal hexagonal
//! covering of the sphere. Codes carry no order: the shortest numbers go to
//! the places most likely to be named, and nothing else depends on them.
use crate::geo::{canon, Origin, R, RAD};
use crate::prior;

const STRIPS: usize = 180;
pub const ERRORS: [f64; 3] = [10000.0, 100.0, 3.0];
pub const DENSE: u64 = 94;
const SPOKEN: &[u8; 32] = b"0123456789abcdefghjkmnpqrstvwxyz";

/// Only + and *: libm must not decide what a published code means.
fn cos_deg(deg: f64) -> f64 {
    let x = deg * RAD;
    let (y, mut sum) = (x * x, 1.0);
    for k in (1..=13).rev() {
        let k = k as f64;
        sum = 1.0 - sum * y / ((2.0 * k - 1.0) * (2.0 * k));
    }
    sum
}

/// Rows of cells in one precision. Every strip shares the same rows; the
/// number of cells per row shrinks towards the poles.
struct Level {
    rows: u64,
    first: f64,
    step: f64,
    cols: Vec<u64>,
    /// Codes before each tile, in rank order, and finally after all of them.
    before: Vec<u64>,
}

pub struct Codec {
    tiles: Vec<u64>,
    /// strip and column by rank, and rank by first[strip] + column.
    order: Vec<(u16, u16)>,
    rank: Vec<u32>,
    first: Vec<usize>,
    levels: Vec<Level>,
}

fn widest(strip: usize) -> f64 {
    // Latitude of the strip edge nearest the equator.
    cos_deg(if strip >= 90 { strip - 90 } else { 89 - strip } as f64)
}

/// Columns of the first cell at or after a tile's western edge.
fn west(tile: u64, tiles: u64, cols: u64) -> u64 {
    (tile * cols).div_ceil(tiles)
}

impl Level {
    /// Rows of circles of radius e, alternate rows shifted by half a cell.
    /// With d = distance from the strip edge to the first row, rows e + d
    /// apart and columns 2√(e²-d²) apart, all gaps have circumradius e.
    fn new(error: f64) -> Level {
        let e = error * (1.0 - 1e-6);
        let height = R * RAD;
        let shape = |m: f64| {
            let d = (height - (m - 1.0) * e) / (m + 1.0);
            (d >= 0.0 && d < e).then(|| (d, 2.0 * (e * e - d * d).sqrt()))
        };
        let ideal = (height / (1.5 * e)).floor();
        let (mut m, mut best) = (0.0, f64::INFINITY);
        for i in -8..=8 {
            let rows = ideal + i as f64;
            if let (true, Some((_, w))) = (rows >= 1.0, shape(rows)) {
                if rows / w < best {
                    (m, best) = (rows, rows / w);
                }
            }
        }
        let (d, w) = shape(m).unwrap();
        let around = 2.0 * std::f64::consts::PI * R;
        Level {
            rows: m as u64,
            first: d / height,
            step: (e + d) / height,
            cols: (0..STRIPS).map(|s| (around * widest(s) / w).ceil() as u64).collect(),
            before: vec![],
        }
    }

    fn center(&self, strip: usize, row: u64, col: u64) -> (f64, f64) {
        let shift = (row & 1) as f64 / 2.0;
        (
            strip as f64 - 90.0 + (self.first + row as f64 * self.step),
            (col as f64 + shift) * 360.0 / self.cols[strip] as f64 - 180.0,
        )
    }
}

impl Codec {
    pub fn new() -> Codec {
        let tiles: Vec<u64> = (0..STRIPS)
            .map(|s| ((cos_deg((s as f64 - 89.5).abs()) * 360.0 + 0.5) as u64).max(1))
            .collect();
        let mut first = vec![0];
        for t in &tiles {
            first.push(first.last().unwrap() + *t as usize);
        }
        let mut rank = vec![u32::MAX; first[STRIPS]];
        let mut order = vec![];
        let mut add = |s: usize, t: usize| {
            if rank[first[s] + t] == u32::MAX {
                rank[first[s] + t] = order.len() as u32;
                order.push((s as u16, t as u16));
            }
        };

        // Each city claims its own tile, then every city grows outwards.
        for (reach, corners) in [(0.0, 1), (0.45, 4), (0.9, 8)] {
            for &(lat, lon) in prior::CITIES {
                let (lat, lon) = (lat as f64 / 10.0, lon as f64 / 10.0);
                for (a, b) in [(1., 1.), (-1., 1.), (1., -1.), (-1., -1.),
                               (1., 0.), (-1., 0.), (0., 1.), (0., -1.)].iter().take(corners) {
                    let s = (lat + a * reach + 90.0) as usize;
                    let x = (lon + b * reach / cos_deg(lat.abs()) + 540.0) % 360.0;
                    add(s, (x * tiles[s] as f64 / 360.0) as usize);
                }
            }
        }
        // Then land by distance from the equator, then everything else.
        for want in [true, false] {
            for i in 0..STRIPS {
                let s = if i % 2 == 0 { 90 + i / 2 } else { 89 - i / 2 };
                for t in 0..tiles[s] {
                    let lon = (t as f64 + 0.5) * 360.0 / tiles[s] as f64 - 180.0;
                    if !want || prior::land(s as f64 - 89.5, lon) {
                        add(s, t as usize);
                    }
                }
            }
        }

        // One number line: all 10 km cells, all 100 m cells, all 3 m cells.
        let mut total = 0;
        let levels = ERRORS.iter().map(|&e| {
            let mut level = Level::new(e);
            for &(s, t) in &order {
                level.before.push(total);
                let (t, n, all) = (t as u64, tiles[s as usize], level.cols[s as usize]);
                total += level.rows * (west(t + 1, n, all) - west(t, n, all));
            }
            level.before.push(total);
            level
        }).collect();
        Codec { tiles, order, rank, first, levels }
    }

    fn number(&self, level: &Level, s: usize, row: u64, col: u64) -> u64 {
        let (n, all) = (self.tiles[s], level.cols[s]);
        let t = col * n / all;
        let (a, b) = (west(t, n, all), west(t + 1, n, all));
        level.before[self.rank[self.first[s] + t as usize] as usize] + row * (b - a) + col - a
    }

    /// Shortest code within the error, then the most accurate one.
    pub fn encode(&self, lat: f64, lon: f64, error: f64, base: u64) -> Option<u64> {
        let (e, level) = ERRORS.iter().zip(&self.levels).find(|(e, _)| **e <= error)?;
        let (lat, lon) = canon(lat, lon);
        let from = Origin::new(lat, lon);
        let home = ((lat + 90.0) as usize).min(STRIPS - 1);
        let mut best: Option<(usize, f64, u64)> = None;
        for s in home.saturating_sub(1)..=(home + 1).min(STRIPS - 1) {
            let y = (lat + 90.0 - s as f64 - level.first) / level.step;
            let near = |i: f64| (y.floor() + i).clamp(0.0, level.rows as f64 - 1.0) as u64;
            for row in near(-1.0)..=near(2.0) {
                let all = level.cols[s];
                let x = (lon + 180.0) * all as f64 / 360.0 - (row & 1) as f64 / 2.0;
                for i in -1..=2 {
                    let col = (x.floor() as i64 + i).rem_euclid(all as i64) as u64;
                    let (a, b) = level.center(s, row, col);
                    let d = from.distance(a, b);
                    if d <= *e {
                        let code = self.number(level, s, row, col);
                        let key = (length(code, base), d, code);
                        if best.is_none_or(|b| key < b) {
                            best = Some(key);
                        }
                    }
                }
            }
        }
        best.map(|b| b.2)
    }

    pub fn decode(&self, code: u64) -> Option<(f64, f64)> {
        let level = self.levels.iter().find(|l| code < *l.before.last().unwrap())?;
        let r = level.before.partition_point(|&b| b <= code) - 1;
        let (s, t) = self.order[r];
        let (s, t) = (s as usize, t as u64);
        let (n, all) = (self.tiles[s], level.cols[s]);
        let (a, b) = (west(t, n, all), west(t + 1, n, all));
        let i = code - level.before[r];
        Some(level.center(s, i / (b - a), a + i % (b - a)))
    }

    /// Bytes of tables compiled in, and bytes expanded from them at startup.
    pub fn table_bytes(&self) -> (usize, usize) {
        let grown = self.order.len() * 8 + self.first.len() * 8 + self.tiles.len() * 8
            + self.levels.iter().map(|l| (l.before.len() + l.cols.len()) * 8).sum::<usize>();
        (prior::bytes(), grown)
    }
}

/// Bijective numeration: every string is a different number, no padding,
/// so length itself carries information.
fn length(mut code: u64, base: u64) -> usize {
    let mut n = 1;
    while code >= base {
        code = code / base - 1;
        n += 1;
    }
    n
}

pub fn write(mut code: u64, base: u64) -> String {
    let mut out = vec![];
    loop {
        let d = (code % base) as u8;
        out.push(if base == DENSE { 33 + d } else { SPOKEN[d as usize] });
        if code < base {
            break;
        }
        code = code / base - 1;
    }
    out.reverse();
    String::from_utf8(out).unwrap()
}

pub fn read(text: &str, base: u64) -> Option<u64> {
    let mut code: Option<u64> = None;
    for c in text.bytes() {
        let d = if base == DENSE {
            (33..=126).contains(&c).then(|| c - 33)? as u64
        } else {
            let c = match c.to_ascii_lowercase() { b'o' => b'0', b'i' | b'l' => b'1', c => c };
            SPOKEN.iter().position(|&s| s == c)? as u64
        };
        code = Some(match code {
            None => d,
            Some(n) => n.checked_add(1)?.checked_mul(base)?.checked_add(d)?,
        });
    }
    code
}

#[cfg(test)]
mod tests {
    use super::*;

    const GOLDEN: u64 = 7205209347342141454;

    struct Rng(u64);
    impl Rng {
        fn unit(&mut self) -> f64 {
            self.0 = self.0.wrapping_add(0x9e3779b97f4a7c15);
            let mut z = self.0;
            z = (z ^ (z >> 30)).wrapping_mul(0xbf58476d1ce4e5b9);
            z = (z ^ (z >> 27)).wrapping_mul(0x94d049bb133111eb);
            ((z ^ (z >> 31)) >> 11) as f64 / (1u64 << 53) as f64
        }
    }

    fn round_trip(c: &Codec, lat: f64, lon: f64) {
        for e in ERRORS {
            for base in [94, 32] {
                let code = c.encode(lat, lon, e, base)
                    .unwrap_or_else(|| panic!("uncovered {lat} {lon} {e}"));
                assert_eq!(read(&write(code, base), base), Some(code));
                let (a, b) = c.decode(code).unwrap();
                assert!((-90.0..=90.0).contains(&a) && (-180.0..180.0).contains(&b));
                assert!(Origin::new(lat, lon).distance(a, b) <= e);
            }
        }
    }

    #[test]
    fn covers_random_and_edges() {
        let (c, mut g) = (Codec::new(), Rng(1));
        for i in 0..200_000 {
            let lat = match i % 4 {
                0 => (g.unit() * 180.0).floor() - 90.0,          // strip seams
                1 => 90.0 - 10f64.powf(-9.0 * g.unit()),          // polar cap
                _ => (g.unit() * 2.0 - 1.0).asin() / RAD,
            };
            let lon = if i % 7 == 0 { -180.0 + 1e-9 * g.unit() } else { g.unit() * 360.0 - 180.0 };
            round_trip(&c, lat, lon);
            round_trip(&c, -lat, -lon);
        }
        for lat in [-90.0, -89.0, 0.0, 89.0, 90.0] {
            for lon in [-180.0, 0.0, 180.0] {
                round_trip(&c, lat, lon);
            }
        }
    }

    /// The worst points of a covering are the circumcentres of its triangles
    /// and the midpoints on strip edges. Hit them on purpose.
    #[test]
    fn covers_deepest_holes() {
        let (c, mut g) = (Codec::new(), Rng(2));
        for level in &c.levels {
            for _ in 0..100_000 {
                let s = (g.unit() * 180.0) as usize;
                let row = (g.unit() * level.rows as f64) as u64;
                let col = (g.unit() * level.cols[s] as f64) as u64;
                let (a, b) = level.center(s, row, col);
                let lon = b + 180.0 / level.cols[s] as f64;
                for up in [level.first, -level.first] {
                    round_trip(&c, (a + up).clamp(-90.0, 90.0), if lon >= 180.0 { lon - 360.0 } else { lon });
                }
            }
        }
    }

    #[test]
    fn numbering_is_a_bijection() {
        let (c, mut g) = (Codec::new(), Rng(3));
        let all = *c.levels[0].before.last().unwrap();
        let total = *c.levels[2].before.last().unwrap();
        for i in 0..all + 1_000_000 {
            let code = if i < all { i } else { (g.unit() * total as f64) as u64 };
            let l = c.levels.iter().find(|l| code < *l.before.last().unwrap()).unwrap();
            let (a, b) = c.decode(code).unwrap();
            let s = (a + 90.0) as usize;
            let row = ((a + 90.0 - s as f64 - l.first) / l.step).round() as u64;
            let col = ((b + 180.0) * l.cols[s] as f64 / 360.0 - (row & 1) as f64 / 2.0).round() as u64;
            assert_eq!(c.number(l, s, row, col), code);
        }
        assert!(c.decode(total).is_none());
        assert_eq!(length(total - 1, DENSE), 7);
    }

    /// Golden vectors. A failure means published codes changed meaning.
    #[test]
    fn frozen_edition() {
        let c = Codec::new();
        let sizes: Vec<u64> = c.levels.iter().map(|l| *l.before.last().unwrap()).collect();
        assert_eq!(sizes, [2082336, 19814332716, 22023731991796]);
        for (lat, lon, codes) in [
            (37.77, -122.42, ["@h", "F&o{", "'0#p3]"]),
            (0.0, 180.0, ["qQ_", "y?k$4", "+&,S\\Ae"]),
            (90.0, 0.0, ["\"OYv", "\"ae)Z4", "?v;xOhJ"]),
            (-33.86, 151.21, ["Kf", "Ql'K", "(\\a]`a"]),
        ] {
            assert_eq!(ERRORS.map(|e| write(c.encode(lat, lon, e, DENSE).unwrap(), DENSE)), codes);
        }
        // Every bit of 200,000 decoded places, so a compiler or CPU which
        // changes the arithmetic is caught too.
        let (mut hash, mut g) = (0xcbf29ce484222325u64, Rng(9));
        for i in 0..200_000 {
            let (a, b) = c.decode((g.unit() * sizes[i % 3] as f64) as u64).unwrap();
            for v in [a, b] {
                hash = (hash ^ v.to_bits()).wrapping_mul(0x100000001b3);
            }
        }
        assert_eq!(hash, GOLDEN);
    }
}
