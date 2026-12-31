//! The address: a path in a 94-way trie over the sphere, one printable character
//! per level. The first character picks a frozen region, smaller where people
//! are. Each later character picks a child in a grid whose shape keeps cells
//! square on the ground. Prefix = enclosing cell. Byte order = storage order.
use crate::geo::{canonical, cosine_deg, distance};
use crate::roots::ROOTS;
use std::sync::OnceLock;

pub const DEPTH: usize = 9; // characters in a storage key, 94^9 < 2^64
const LIMIT: usize = 14;
const BASE: u8 = 33;
const WAYS: usize = 94;

/// How a cell's curve is laid over its grid. It enters at one corner and leaves at
/// the far end of one side. Bit 0: that side runs along rows (northward) rather
/// than columns. Bits 1 and 2: mirrored in latitude, in longitude.
type Turn = u8;

fn ends(t: Turn) -> [(f64, f64); 2] {
    let flip = |(y, x): (f64, f64)| {
        (if t & 2 != 0 { 1. - y } else { y }, if t & 4 != 0 { 1. - x } else { x })
    };
    [flip((0., 0.)), flip(if t & 1 != 0 { (1., 0.) } else { (0., 1.) })]
}

/// Curve through a grid: digit -> (row, col, turn of that child) and back.
struct Walk {
    path: Vec<(u8, u8, Turn)>,
    rank: Vec<u8>, // by row * cols + col
}

/// A grid of rows x cols children, walked northward or eastward.
struct Shape {
    rows: u64,
    cols: u64,
    walks: [Walk; 2],
}

impl Walk {
    fn new(rows: usize, cols: usize, north: bool) -> Self {
        let mut cells = vec![];
        if north {
            curve(0, 0, 0, rows as i32, cols as i32, 0, &mut cells);
        } else {
            curve(0, 0, cols as i32, 0, 0, rows as i32, &mut cells);
        }
        let mut rank = vec![0; cells.len()];
        for (i, &(r, c)) in cells.iter().enumerate() {
            rank[r as usize * cols + c as usize] = i as u8;
        }
        // Choose child turns so each curve starts where the last one stopped.
        // Shortest path over 8 turns per child, joining the parent's own ends.
        let gap = |a: (f64, f64), b: (f64, f64)| (a.0 - b.0) * (a.0 - b.0) + (a.1 - b.1) * (a.1 - b.1);
        let place = |i: usize, p: (f64, f64)| (cells[i].0 as f64 + p.0, cells[i].1 as f64 + p.1);
        let [enter, leave] = ends(north as Turn);
        let mut cost: Vec<f64> = (0..8).map(|t| gap(ends(t)[0], enter)).collect();
        let mut from = vec![[0u8; 8]];
        for i in 1..cells.len() {
            let mut back = [0; 8];
            cost = (0..8u8).map(|t| {
                let jump = |u: u8| cost[u as usize] + gap(place(i - 1, ends(u)[1]), place(i, ends(t)[0]));
                let u = (1..8).fold(0, |a, b| if jump(b) < jump(a) { b } else { a });
                back[t as usize] = u;
                jump(u)
            }).collect();
            from.push(back);
        }
        let total = |t: u8| cost[t as usize] + gap(ends(t)[1], leave);
        let mut turn = (1..8).fold(0, |a, b| if total(b) < total(a) { b } else { a });
        let mut path: Vec<_> = cells.iter().map(|&(r, c)| (r, c, 0)).collect();
        for i in (0..cells.len()).rev() {
            path[i].2 = turn;
            turn = from[i][turn as usize];
        }
        Walk { path, rank }
    }
}

fn shapes() -> &'static [Shape] {
    static SHAPES: OnceLock<Vec<Shape>> = OnceLock::new();
    SHAPES.get_or_init(|| {
        let mut out: Vec<Shape> = vec![];
        for rows in (1..=WAYS).rev() {
            let cols = WAYS / rows;
            if out.last().is_some_and(|s| s.cols == cols as u64) {
                continue; // fewer rows for the same columns
            }
            let walks = [false, true].map(|north| Walk::new(rows, cols, north));
            out.push(Shape { rows: rows as u64, cols: cols as u64, walks });
        }
        out
    })
}

/// Hilbert-like walk over any rectangle: along (ax, ay), across (bx, by).
fn curve(x: i32, y: i32, ax: i32, ay: i32, bx: i32, by: i32, out: &mut Vec<(u8, u8)>) {
    let (w, h) = ((ax + ay).abs(), (bx + by).abs());
    let (dax, day, dbx, dby) = (ax.signum(), ay.signum(), bx.signum(), by.signum());
    if h == 1 {
        out.extend((0..w).map(|i| ((y + i * day) as u8, (x + i * dax) as u8)));
        return;
    }
    if w == 1 {
        out.extend((0..h).map(|i| ((y + i * dby) as u8, (x + i * dbx) as u8)));
        return;
    }
    let (mut ax2, mut ay2, mut bx2, mut by2) = (ax >> 1, ay >> 1, bx >> 1, by >> 1);
    if 2 * w > 3 * h {
        if (ax2 + ay2) % 2 != 0 && w > 2 {
            (ax2, ay2) = (ax2 + dax, ay2 + day);
        }
        curve(x, y, ax2, ay2, bx, by, out);
        curve(x + ax2, y + ay2, ax - ax2, ay - ay2, bx, by, out);
    } else {
        if (bx2 + by2) % 2 != 0 && h > 2 {
            (bx2, by2) = (bx2 + dbx, by2 + dby);
        }
        curve(x, y, bx2, by2, ax2, ay2, out);
        curve(x + bx2, y + by2, ax, ay, bx - bx2, by - by2, out);
        let (px, py) = (x + ax - dax + bx2 - dbx, y + ay - day + by2 - dby);
        curve(px, py, -bx2, -by2, ax2 - ax, ay2 - ay, out);
    }
}

/// Position on a grid of rows x cols laid over one root. Every step uses only IEEE
/// + - * /, so an address means the same place on every machine.
#[derive(Clone, Copy)]
pub struct Cell {
    root: usize,
    rows: u64,
    cols: u64,
    row: u64,
    col: u64,
    turn: Turn,
}

impl Cell {
    fn root(root: usize) -> Self {
        Cell { root, rows: 1, cols: 1, row: 0, col: 0, turn: ROOTS[root].4 }
    }

    /// south, north, west, east
    pub fn edges(&self) -> [f64; 4] {
        let (s, n, w, e, _) = ROOTS[self.root];
        let y = (n as f64 - s as f64) / self.rows as f64;
        let x = (e as f64 - w as f64) / self.cols as f64;
        let (row, col) = (self.row as f64, self.col as f64);
        [s as f64 + y * row, s as f64 + y * (row + 1.), w as f64 + x * col, w as f64 + x * (col + 1.)]
    }

    pub fn centre(&self) -> (f64, f64) {
        let [s, n, w, e] = self.edges();
        ((s + n) / 2., (w + e) / 2.)
    }

    /// Grid whose children have the smallest diagonal on the ground.
    fn shape(&self) -> &'static Shape {
        let [s, n, w, e] = self.edges();
        let widest = if s <= 0. && n >= 0. { 1. } else { cosine_deg(s.abs().min(n.abs())) };
        let (h, w) = (n - s, (e - w) * widest);
        let cost = |g: &Shape| {
            let (y, x) = (h / g.rows as f64, w / g.cols as f64);
            y * y + x * x
        };
        let mut best = &shapes()[0];
        for g in &shapes()[1..] {
            if cost(g) < cost(best) {
                best = g;
            }
        }
        best
    }

    /// Mirror a grid position between the cell's own frame and the map's.
    fn mirror(&self, g: &Shape, row: u64, col: u64) -> (u64, u64) {
        (if self.turn & 2 != 0 { g.rows - 1 - row } else { row }, if self.turn & 4 != 0 { g.cols - 1 - col } else { col })
    }

    fn down_in(&self, g: &Shape, digit: usize) -> Option<Self> {
        let &(row, col, turn) = g.walks[(self.turn & 1) as usize].path.get(digit)?;
        let (row, col) = self.mirror(g, row as u64, col as u64);
        Some(Cell {
            root: self.root,
            rows: self.rows * g.rows,
            cols: self.cols * g.cols,
            row: self.row * g.rows + row,
            col: self.col * g.cols + col,
            turn: turn ^ self.turn & 6,
        })
    }

    fn down(&self, digit: usize) -> Option<Self> {
        self.down_in(self.shape(), digit)
    }

    /// Child holding a point of this cell.
    fn toward(&self, lat: f64, lon: f64) -> (usize, Self) {
        let g = self.shape();
        let (s, n, w, e, _) = ROOTS[self.root];
        let pick = |v: f64, lo: f64, hi: f64, total: u64, base: u64, ways: u64| {
            let slot = ((v - lo) / (hi - lo) * total as f64) as u64;
            slot.saturating_sub(base).min(ways - 1)
        };
        let row = pick(lat, s as f64, n as f64, self.rows * g.rows, self.row * g.rows, g.rows);
        let col = pick(lon, w as f64, e as f64, self.cols * g.cols, self.col * g.cols, g.cols);
        let (row, col) = self.mirror(g, row, col);
        let digit = g.walks[(self.turn & 1) as usize].rank[(row * g.cols + col) as usize] as usize;
        (digit, self.down_in(g, digit).unwrap())
    }
}

fn root_of(lat: f64, lon: f64) -> usize {
    let holds = |r: &(i8, i8, i16, i16, u8)| {
        r.0 as f64 <= lat && (lat < r.1 as f64 || r.1 == 90) && r.2 as f64 <= lon && lon < r.3 as f64
    };
    ROOTS.iter().position(holds).expect("roots tile the sphere")
}

/// Shortest prefix of the point's path whose centre is within `error` metres.
pub fn encode(lat: f64, lon: f64, error: f64) -> Option<String> {
    let (lat, lon) = canonical(lat, lon);
    let root = root_of(lat, lon);
    let mut cell = Cell::root(root);
    let mut out = String::from((BASE + root as u8) as char);
    while !(distance((lat, lon), cell.centre()) <= error) {
        if out.len() == LIMIT {
            return None;
        }
        let (digit, next) = cell.toward(lat, lon);
        out.push((BASE + digit as u8) as char);
        cell = next;
    }
    Some(out)
}

pub fn decode(code: &str) -> Option<Cell> {
    let mut digits = code.bytes().map(|c| c.checked_sub(BASE).map(usize::from));
    let root = digits.next()??;
    if root >= ROOTS.len() || code.len() > LIMIT {
        return None;
    }
    digits.try_fold(Cell::root(root), |cell, d| cell.down(d?))
}

/// The first DEPTH characters of a point's address as a base-94 integer.
pub fn key(lat: f64, lon: f64) -> u64 {
    let root = root_of(lat, lon);
    let mut cell = Cell::root(root);
    let mut key = root as u64;
    for _ in 1..DEPTH {
        let (digit, next) = cell.toward(lat, lon);
        key = key * WAYS as u64 + digit as u64;
        cell = next;
    }
    key
}

/// Half-open interval of keys below an address.
pub fn interval(code: &str) -> Option<(u64, u64)> {
    decode(code)?;
    let head = &code.as_bytes()[..code.len().min(DEPTH)];
    let value = head.iter().fold(0, |v, c| v * WAYS as u64 + (c - BASE) as u64);
    let span = (WAYS as u64).pow((DEPTH - head.len()) as u32);
    Some((value * span, (value + 1) * span))
}

/// Box around every cell with a key in [first, last]: the geometry that addresses
/// give away for free. Used by the ablation that stores no measured boxes.
pub fn cover(first: u64, last: u64) -> [f64; 4] {
    let digit = |key: u64, i: usize| (key / (WAYS as u64).pow((DEPTH - 1 - i) as u32)) as usize % WAYS;
    let (a, b) = (digit(first, 0), digit(last, 0));
    let mut span: Vec<Cell> = (a..=b).map(Cell::root).collect();
    let mut i = 1;
    while span.len() == 1 && i < DEPTH {
        span = (digit(first, i)..=digit(last, i)).filter_map(|d| span[0].down(d)).collect();
        i += 1;
    }
    span.iter().map(Cell::edges).fold([90., -90., 180., -180.], |x, y| {
        [x[0].min(y[0]), x[1].max(y[1]), x[2].min(y[2]), x[3].max(y[3])]
    })
}

#[cfg(test)]
pub mod tests {
    use super::*;

    /// splitmix64
    pub struct Rng(pub u64);
    impl Rng {
        pub fn next(&mut self) -> u64 {
            self.0 = self.0.wrapping_add(0x9e3779b97f4a7c15);
            let z = (self.0 ^ self.0 >> 30).wrapping_mul(0xbf58476d1ce4e5b9);
            let z = (z ^ z >> 27).wrapping_mul(0x94d049bb133111eb);
            z ^ z >> 31
        }
        pub fn unit(&mut self) -> f64 {
            (self.next() >> 11) as f64 / (1u64 << 53) as f64
        }
        pub fn signed(&mut self) -> f64 {
            self.unit() * 2. - 1.
        }
        pub fn lat(&mut self) -> f64 {
            self.signed().asin().to_degrees()
        }
        pub fn lon(&mut self) -> f64 {
            self.signed() * 180.
        }
    }

    #[test]
    fn roots_tile_the_sphere() {
        assert!(ROOTS.len() <= WAYS);
        for lat in -90..90 {
            for lon in -180..180 {
                let n = ROOTS.iter().filter(|r| {
                    r.0 as i32 <= lat && lat < r.1 as i32 && r.2 as i32 <= lon && lon < r.3 as i32
                }).count();
                assert_eq!(n, 1, "{lat} {lon}");
            }
        }
    }

    #[test]
    fn grids_are_bijections() {
        for g in shapes() {
            for w in &g.walks {
                assert_eq!(w.path.len() as u64, g.rows * g.cols);
                assert!(w.path.len() <= WAYS);
                for (i, &(r, c, _)) in w.path.iter().enumerate() {
                    assert_eq!(w.rank[r as usize * g.cols as usize + c as usize] as usize, i);
                }
            }
        }
    }

    #[test]
    fn round_trip_prefix_and_order() {
        let mut g = Rng(1);
        let mut seen = vec![];
        for i in 0..200_000 {
            let (lat, lon) = match i % 5 {
                0 => (90. * (1. - 2. * (i / 5 % 2) as f64), g.lon()),
                1 => ((90. - 10f64.powf(-9. * g.unit())) * g.signed().signum(), g.lon()),
                2 => (3. * (g.signed() * 30.).round(), 3. * (g.signed() * 60.).round()),
                _ => (g.lat(), g.lon()),
            };
            let mut longer = encode(lat, lon, 0.01).unwrap();
            for e in [3., 100., 10000.] {
                let code = encode(lat, lon, e).unwrap();
                assert!(longer.starts_with(&code));
                let cell = decode(&code).unwrap();
                assert!(distance(canonical(lat, lon), cell.centre()) <= e);
                assert!(code.len() <= 9, "{lat} {lon} {e} {code}");
                let (lat, lon) = canonical(lat, lon);
                let (lo, hi) = interval(&code).unwrap();
                let k = key(lat, lon);
                assert!(lo <= k && k < hi);
                let [s, n, w, x] = cell.edges();
                assert!(s <= lat + 1e-12 && lat <= n + 1e-12 && w <= lon + 1e-12 && lon <= x + 1e-12);
            }
            longer.truncate(DEPTH);
            if longer.len() == DEPTH {
                let (lat, lon) = canonical(lat, lon);
                seen.push((longer, key(lat, lon)));
            }
        }
        let mut by_text = seen.clone();
        by_text.sort();
        seen.sort_by_key(|x| x.1);
        assert_eq!(by_text, seen, "bytewise order of addresses is key order");
    }

    #[test]
    fn frozen_addresses() {
        let golden = include_str!("../tests/golden.tsv");
        for line in golden.lines() {
            let f: Vec<&str> = line.split('\t').collect();
            let n = |i: usize| f[i].parse::<f64>().unwrap();
            assert_eq!(encode(n(0), n(1), n(2)).unwrap(), f[3], "{line}");
        }
    }

    #[test]
    fn refuses_what_is_not_an_address() {
        for bad in ["", " ", "\u{7f}", "é", "!!!!!!!!!!!!!!!"] {
            assert!(decode(bad).is_none(), "{bad:?}");
        }
        // Most grids have fewer than 94 cells, so some digits name nothing.
        let unused = (33..127u8).filter(|&c| decode(&format!("A#){}", c as char)).is_none()).count();
        assert!(unused > 0 && unused < 20, "{unused}");
    }
}
