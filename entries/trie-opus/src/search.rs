//! Best-first branch and bound over ranges of row numbers.
//!
//! Traversal uses fast scores with a widened cutoff, never the reference metric.
//! Survivors, usually k plus near-ties, are then ranked by the reference metric.
use crate::geo::{ceiling, distance, widen, Origin, FAN};
use crate::store::{Filter, Store, BLOCK};
use std::cmp::Ordering;
use std::collections::BinaryHeap;

/// Below this many matches, score the posting list directly.
const LIST: usize = 48;
/// Below this many postings in a block, fetch rows singly instead of unpacking it.
const SINGLE: usize = 12;

#[derive(Default, Debug, Clone, Copy)]
pub struct Work {
    pub groups: usize,
    pub blocks: usize,
    pub rows: usize,
    pub finalists: usize,
}

struct Node {
    bound: f64,
    level: usize, // 0 is a block
    index: usize,
    filter: Filter,
}

impl Ord for Node {
    fn cmp(&self, other: &Self) -> Ordering {
        other.bound.total_cmp(&self.bound).then(other.level.cmp(&self.level))
    }
}
impl PartialOrd for Node {
    fn partial_cmp(&self, other: &Self) -> Option<Ordering> {
        Some(self.cmp(other))
    }
}
impl PartialEq for Node {
    fn eq(&self, other: &Self) -> bool {
        self.cmp(other).is_eq()
    }
}
impl Eq for Node {}

#[derive(PartialEq, PartialOrd)]
struct Score(f64);
impl Eq for Score {}
impl Ord for Score {
    fn cmp(&self, other: &Self) -> Ordering {
        self.0.total_cmp(&other.0)
    }
}

/// Reusable buffers, one per session.
#[derive(Default)]
pub struct Searcher {
    queue: BinaryHeap<Node>,
    best: BinaryHeap<Score>, // k smallest scores so far
    kept: Vec<(f64, u32)>,
    ranked: Vec<(f64, u64)>,
    pub work: Work,
}

struct Frame<'s> {
    k: usize,
    cut: f64,
    best: &'s mut BinaryHeap<Score>,
    kept: &'s mut Vec<(f64, u32)>,
}

impl Frame<'_> {
    #[inline(always)]
    fn offer(&mut self, score: f64, row: usize) {
        if score > self.cut {
            return;
        }
        self.kept.push((score, row as u32));
        if self.k == 0 {
            return;
        }
        if self.best.len() < self.k {
            self.best.push(Score(score));
        } else if score < self.best.peek().unwrap().0 {
            *self.best.peek_mut().unwrap() = Score(score);
        } else {
            return;
        }
        if self.best.len() == self.k {
            // k rows are certainly this close, each score carrying one error.
            // Twice widened covers theirs and the candidate's.
            self.cut = self.cut.min(widen(widen(self.best.peek().unwrap().0)));
        }
    }
}

impl Searcher {
    /// IDs with distances, nearest first, ties by ID. k = 0 and radius < 0 are unlimited.
    pub fn near(&mut self, s: &Store, lat: f64, lon: f64, k: usize, radius: f64, word: &[u8]) -> &[(f64, u64)] {
        let Searcher { queue, best, kept, ranked, work } = self;
        (queue.clear(), best.clear(), kept.clear(), ranked.clear());
        *work = Work::default();
        let origin = Origin::new(lat, lon);
        let Some(filter) = s.filter(word) else { return ranked };
        let mut f = Frame { k, cut: widen(ceiling(radius)), best, kept };
        let (mut lats, mut lons, mut scores) = ([0.; BLOCK], [0.; BLOCK], [0.; BLOCK]);
        match filter {
            Filter::List(a, b) if b - a <= LIST => {
                for i in a..b {
                    let row = s.posting(i);
                    let (y, x) = s.point(row);
                    f.offer(origin.score(y, x), row);
                }
                work.rows = b - a;
            }
            _ if s.at.rows > 0 => {
                queue.push(Node { bound: 0., level: s.levels.len(), index: 0, filter });
            }
            _ => {}
        }
        while let Some(node) = queue.pop() {
            if node.bound > f.cut {
                break;
            }
            if node.level > 0 {
                work.groups += 1;
                let level = node.level - 1;
                let bounds = origin.bounds(&s.boxes(level, node.index));
                let first = node.index * FAN;
                let span = BLOCK * FAN.pow(level as u32);
                for index in first..(first + FAN).min(s.levels[level].1) {
                    let bound = bounds[index - first];
                    if bound <= f.cut {
                        if let Some(filter) = s.within(node.filter, index * span, (index + 1) * span) {
                            queue.push(Node { bound, level, index, filter });
                        }
                    }
                }
                continue;
            }
            work.blocks += 1;
            let first = node.index * BLOCK;
            if let Filter::List(a, b) = node.filter {
                if b - a <= SINGLE {
                    for i in a..b {
                        let row = s.posting(i);
                        let (y, x) = s.point(row);
                        f.offer(origin.score(y, x), row);
                    }
                    work.rows += b - a;
                    continue;
                }
            }
            s.block(node.index, &mut lats, &mut lons);
            for i in 0..BLOCK {
                scores[i] = origin.score(lats[i], lons[i]);
            }
            let mut mask = !0 >> (BLOCK - (s.at.rows - first).min(BLOCK));
            match node.filter {
                Filter::Any => {}
                Filter::Map(map) => mask &= s.mask(map, node.index),
                Filter::List(a, b) => mask = (a..b).fold(0, |m, i| m | 1 << (s.posting(i) - first)),
            }
            work.rows += BLOCK;
            while mask != 0 {
                let i = mask.trailing_zeros() as usize;
                f.offer(scores[i], first + i);
                mask &= mask - 1;
            }
        }
        let cut = f.cut;
        kept.retain(|c| c.0 <= cut);
        work.finalists = kept.len();
        kept.sort_unstable_by_key(|c| c.1); // storage order, so equal coordinates are adjacent
        let mut last = ((f64::NAN, f64::NAN), 0.);
        for &(_, row) in kept.iter() {
            let p = s.point(row as usize);
            if p != last.0 {
                last = (p, distance(origin.at, p));
            }
            if radius < 0. || last.1 <= radius {
                ranked.push((last.1, s.id(row as usize)));
            }
        }
        let order = |a: &(f64, u64), b: &(f64, u64)| a.0.total_cmp(&b.0).then(a.1.cmp(&b.1));
        if k > 0 && ranked.len() > k {
            ranked.select_nth_unstable_by(k, order);
            ranked.truncate(k);
        }
        ranked.sort_unstable_by(order);
        ranked
    }
}
