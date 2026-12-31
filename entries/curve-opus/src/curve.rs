//! Curve generation.
//!
//! A recursive bisection with a chosen axis, cut and direction at every step
//! is a space-filling curve. Morton and Hilbert fix those choices in advance.
//! `Shape` makes them from the places: halve the longer side of their extent.
//! `Trained` also has a sample workload, may cut by word as well as by place,
//! and takes the cut that costs the sample the fewest extra block visits per
//! bit of address it resolves. Both sides telescope: leaf
//! visits = root visits + sum of extra visits, and the bits always sum to
//! log2(blocks) per point, so greedy ratio is spending against a fixed bill.
use crate::geo::{bound, Box2};

pub const BLOCK: usize = 64;
pub const FAN: usize = 16;

#[derive(Clone, Copy)]
pub struct Item {
    pub lat: u32,
    pub lon: u32,
    /// Frequency rank of the word, and its bit in a block's word mask.
    pub token: u32,
    pub row: u32,
    pub mask: u64,
}

/// A sample query: anything within `h` of here must be read.
#[derive(Clone, Copy)]
pub struct Ball {
    pub lat: u32,
    pub lon: u32,
    pub cos: f32,
    pub h: f32,
    pub want: u64,
}

#[derive(Clone, Copy, PartialEq, Debug)]
pub enum Kind {
    /// Halve the longer side of what is there.
    Shape,
    /// Cheapest cut for a sample workload.
    Trained,
    Hilbert,
    Morton,
}

#[derive(Clone, Copy)]
struct Extent {
    s: u32,
    n: u32,
    w: u32,
    e: u32,
    mask: u64,
}
impl Extent {
    const NONE: Extent = Extent { s: u32::MAX, n: 0, w: u32::MAX, e: 0, mask: 0 };
    fn add(&mut self, p: &Item) {
        self.join(&Extent { s: p.lat, n: p.lat, w: p.lon, e: p.lon, mask: p.mask });
    }
    fn join(&mut self, o: &Extent) {
        self.s = self.s.min(o.s);
        self.n = self.n.max(o.n);
        self.w = self.w.min(o.w);
        self.e = self.e.max(o.e);
        self.mask |= o.mask;
    }
    fn mid(&self) -> (f32, f32) {
        ((self.s as f32 + self.n as f32) / 2., (self.w as f32 + self.e as f32) / 2.)
    }
}

fn extent(items: &[Item]) -> Extent {
    let mut e = Extent::NONE;
    items.iter().for_each(|p| e.add(p));
    e
}

pub fn box_of(items: &[Item]) -> Box2 {
    let e = extent(items);
    Box2::new(e.s, e.n, e.w, e.e)
}

/// Would the search open this node? The same test the search runs.
#[inline(always)]
fn hits(q: &Ball, b: &Box2, mask: u64) -> bool {
    (bound(q.lat, q.lon, q.cos, b.south, b.north, b.west, b.width, b.cos) <= q.h) & (q.want & mask != 0)
}

pub fn generate(items: &mut [Item], kind: Kind, balls: &[Ball]) {
    match kind {
        Kind::Hilbert => items.sort_by_cached_key(|p| hilbert(p.lat, p.lon)),
        Kind::Morton => items.sort_by_cached_key(|p| spread(p.lat) << 1 | spread(p.lon)),
        _ => split(items, kind, balls.to_vec(), None, None),
    }
    // Order inside a block is free. Grouping by word makes a filter a range
    // and leaves one run per distinct word instead of a code per point.
    for b in items.chunks_mut(BLOCK) {
        b.sort_unstable_by_key(|p| (p.token, p.lat, p.lon, p.row));
    }
}

fn spread(x: u32) -> u64 {
    let mut x = x as u64;
    for (s, m) in [
        (16, 0x0000ffff0000ffff), (8, 0x00ff00ff00ff00ff), (4, 0x0f0f0f0f0f0f0f0f),
        (2, 0x3333333333333333), (1, 0x5555555555555555),
    ] {
        x = (x | x << s) & m;
    }
    x
}

fn hilbert(mut x: u32, mut y: u32) -> u64 {
    let mut d = 0;
    for i in (0..32).rev() {
        let (a, b) = (x >> i & 1, y >> i & 1);
        d = d << 2 | ((3 * a) ^ b) as u64;
        if b == 0 {
            if a == 1 {
                x = !x;
                y = !y;
            }
            std::mem::swap(&mut x, &mut y);
        }
    }
    d
}

type Spot = Option<(f32, f32)>;

/// Put the points of `items` in curve order. Cuts fall on multiples of the
/// largest block power below the length, so the search tree over the result
/// is implicit and every block but the last is full.
/// `from` and `to` are where the curve comes from and goes next.
fn split(items: &mut [Item], kind: Kind, balls: Vec<Ball>, from: Spot, to: Spot) {
    let n = items.len();
    if n <= BLOCK {
        return;
    }
    let mut step = BLOCK;
    while step * FAN < n {
        step *= FAN;
    }
    let parts = n.div_ceil(step);
    let all = extent(items);
    let whole = Box2::new(all.s, all.n, all.w, all.e);
    let height = (all.n - all.s) as f32;
    let width = (all.e - all.w) as f32 * whole.cos.max(0.01);

    // Enter on the side the curve arrives from, else leave towards the next.
    let mid = all.mid();
    let descending = |axis: usize| {
        let pick = |p: (f32, f32)| [p.0 - mid.0, p.1 - mid.1][axis];
        from.map_or(false, |p| pick(p) > 0.) || from.is_none() && to.map_or(false, |p| pick(p) < 0.)
    };
    let long = (width > height) as usize;
    let down = [descending(0), descending(1), descending(long)];

    // Balls that reach this node. The rest cannot tell cuts apart.
    let mut balls = balls;
    balls.retain(|q| hits(q, &whole, all.mask));

    let mut best = (f32::INFINITY, 0, parts / 2);
    if kind == Kind::Shape || balls.len() < 4 {
        best.1 = long;
    } else {
        let axes = if balls.iter().any(|q| q.want != u64::MAX) { 3 } else { 2 };
        for axis in 0..axes {
            arrange(items, axis, long, down[axis], step);
            let part: Vec<Extent> = items.chunks(step).map(extent).collect();
            let mut after = vec![Extent::NONE; parts + 1];
            for i in (0..parts).rev() {
                after[i] = after[i + 1];
                after[i].join(&part[i]);
            }
            let mut before = Extent::NONE;
            for cut in 1..parts {
                before.join(&part[cut - 1]);
                let (a, b) = (before, after[cut]);
                let (ma, mb) = (a.mask, b.mask);
                let (a, b) = (Box2::new(a.s, a.n, a.w, a.e), Box2::new(b.s, b.n, b.w, b.e));
                let visits: u32 = balls.iter().map(|q| hits(q, &a, ma) as u32 + hits(q, &b, mb) as u32).sum();
                let extra = visits as f32 - balls.len() as f32;
                let p = (cut * step) as f32 / n as f32;
                let bits = -(p * p.log2() + (1. - p) * (1. - p).log2());
                // With few samples left, lean on the shape of the cell: a cut
                // is as long as the side it does not divide.
                let side = [width, height, width + height][axis] / (width + height + 1.);
                let score = (extra + 2. * side) / bits;
                if score < best.0 {
                    best = (score, axis, cut);
                }
            }
        }
    }
    let (_, axis, cut) = best;
    arrange(items, axis, long, down[axis], step);
    let (a, b) = items.split_at_mut(cut * step);
    let (ma, mb) = (extent(a).mid(), extent(b).mid());
    if n > 30000 {
        let copy = balls.clone();
        std::thread::scope(|s| {
            s.spawn(move || split(a, kind, copy, from, Some(mb)));
            split(b, kind, balls, Some(ma), to);
        });
    } else {
        split(a, kind, balls.clone(), from, Some(mb));
        split(b, kind, balls, Some(ma), to);
    }
}

/// Order along an axis, only as finely as the candidate cuts need.
/// Axis 2 is the word, then the longer side.
fn arrange(items: &mut [Item], axis: usize, long: usize, down: bool, step: usize) {
    let flip = if down { u32::MAX } else { 0 };
    // Break ties by the other axis so a stack of equal values still separates.
    let key = |p: &Item| {
        let (a, b) = if axis == 0 || axis == 2 && long == 0 { (p.lat, p.lon) } else { (p.lon, p.lat) };
        if axis == 2 { (p.token as u64) << 32 | (a ^ flip) as u64 } else { ((a ^ flip) as u64) << 32 | b as u64 }
    };
    fn cuts(items: &mut [Item], step: usize, key: &impl Fn(&Item) -> u64) {
        let parts = items.len().div_ceil(step);
        if parts > 1 {
            let (a, _, _) = items.select_nth_unstable_by_key(parts / 2 * step, key);
            let at = a.len();
            let (a, b) = items.split_at_mut(at);
            cuts(a, step, key);
            cuts(b, step, key);
        }
    }
    cuts(items, step, &key);
}
