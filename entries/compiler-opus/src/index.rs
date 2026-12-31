//! Reader. Maps the file and runs best-first search over whatever layout the
//! compiler chose. The search code has no layout cases beyond "tree" or "list".
use crate::block::{Block, MAX_ROWS};
use crate::build::{BLOCK_REF, FANOUT, HEADER, LONG_LIST, MAGIC};
use crate::geo::*;
use crate::util::*;
use std::cmp::Reverse;
use std::collections::BinaryHeap;

pub struct Map {
    ptr: *mut u8,
    len: usize,
}

extern "C" {
    fn mmap(at: *mut u8, len: usize, prot: i32, flags: i32, fd: i32, off: i64) -> *mut u8;
    fn munmap(at: *mut u8, len: usize) -> i32;
}

impl Map {
    pub fn open(path: &str) -> Result<Self, String> {
        use std::os::fd::AsRawFd;
        let fail = |e: std::io::Error| format!("{path}: {e}");
        let f = std::fs::File::open(path).map_err(fail)?;
        let len = f.metadata().map_err(fail)?.len() as usize;
        if len < HEADER + 8 {
            return Err(format!("{path}: not an index"));
        }
        // PROT_READ, MAP_PRIVATE. Builds replace files by rename, never in place.
        let ptr = unsafe { mmap(std::ptr::null_mut(), len, 1, 2, f.as_raw_fd(), 0) };
        if ptr as isize == -1 {
            return Err(fail(std::io::Error::last_os_error()));
        }
        Ok(Map { ptr, len })
    }

    pub fn bytes(&self) -> &[u8] {
        unsafe { std::slice::from_raw_parts(self.ptr, self.len) }
    }
}

impl Drop for Map {
    fn drop(&mut self) {
        unsafe { munmap(self.ptr, self.len) };
    }
}

pub struct Index<'a> {
    b: &'a [u8],
    pub rows: usize,
    pub tokens: usize,
    pub slots: usize,
    root: u32,
    mask_bytes: usize,
    tok_bytes: usize,
    slot_w: usize,
    boxes: &'a [Rect],
    at: [usize; 6],
}

pub struct Query<'a> {
    pub lat: f64,
    pub lon: f64,
    pub k: usize,
    pub radius: f64,
    pub token: Option<&'a [u8]>,
}

/// A candidate with its approximate haversine h.
#[derive(Clone, Copy)]
pub struct Hit {
    h: f64,
    pub id: u64,
    lat: f64,
    lon: f64,
}

#[derive(Default)]
pub struct Work {
    pub nodes: usize,
    pub blocks: usize,
    pub rows: usize,
    /// Rows that survived the filter when read.
    pub kept: usize,
    pub exact: usize,
}

/// Buffers reused between queries.
#[derive(Default)]
pub struct Scratch {
    frontier: BinaryHeap<Reverse<u128>>,
    /// The k smallest h so far, as bits. They bound the search.
    top: BinaryHeap<u64>,
    pub hits: Vec<Hit>,
    tied: Vec<(u64, Hit)>,
    pub work: Work,
}

// Frontier items: a tag above bit 32, then a node ref, a block ref, or the
// ordinal of a group within the token's block list.
const TREE: u64 = 0;
const GROUP: u64 = 1 << 32;

enum Plan {
    Tree,
    List { at: usize, len: usize },
}

struct Search<'q> {
    origin: Origin,
    filter: Filter,
    k: usize,
    radius: f64,
    tok: Option<u32>,
    limit: f64,
    s: &'q mut Scratch,
}

fn rects(b: &[u8]) -> &[Rect] {
    // Rect is four plain floats and the file is little-endian, as is every host
    // this targets. Misaligned input yields a nonempty prefix and is rejected.
    let (pre, r, post) = unsafe { b.align_to::<Rect>() };
    assert!(pre.is_empty() && post.is_empty(), "misaligned index");
    r
}

impl<'a> Index<'a> {
    pub fn new(b: &'a [u8]) -> Result<Self, String> {
        if b.len() < HEADER + 8 || &b[..8] != MAGIC || u64_at(b, 16) != b.len() as u64 {
            return Err("not an index, or truncated".into());
        }
        let at: [usize; 6] = std::array::from_fn(|i| u64_at(b, 48 + i * 8) as usize);
        let slots = u32_at(b, 36) as usize;
        let boxes_end = HEADER + slots * 16;
        if boxes_end > at[0] || !at.is_sorted() || at[5] > b.len() || cfg!(target_endian = "big") {
            return Err("damaged index".into());
        }
        Ok(Index {
            b,
            rows: u64_at(b, 24) as usize,
            tokens: u32_at(b, 32) as usize,
            slots,
            root: u32_at(b, 40),
            mask_bytes: b[44] as usize,
            tok_bytes: b[45] as usize,
            slot_w: width(slots.saturating_sub(1) as u64),
            boxes: rects(&b[HEADER..boxes_end]),
            at,
        })
    }

    pub fn verify(&self) -> bool {
        checksum(&self.b[16..]) == u64_at(self.b, 8)
    }

    /// Bytes per section: boxes, refs, masks, directory, names, lists, blocks.
    pub fn sections(&self) -> [usize; 7] {
        let edges = [&[HEADER], &self.at[..], &[self.b.len()]].concat();
        std::array::from_fn(|i| edges[i + 1] - edges[i])
    }

    fn reference(&self, slot: usize) -> u32 {
        u32_at(self.b, self.at[0] + slot * 4)
    }

    fn has_bit(&self, slot: usize, bit: usize) -> bool {
        self.b[self.at[1] + slot * self.mask_bytes + bit / 8] >> (bit % 8) & 1 == 1
    }

    fn info(&self, t: usize) -> [usize; 3] {
        std::array::from_fn(|i| u32_at(self.b, self.at[2] + t * 12 + i * 4) as usize)
    }

    pub fn name(&self, t: usize) -> &'a [u8] {
        let start = if t == 0 { 0 } else { self.info(t - 1)[0] };
        &self.b[self.at[3] + start..self.at[3] + self.info(t)[0]]
    }

    fn lookup(&self, token: &[u8]) -> Option<usize> {
        let (mut lo, mut hi) = (0, self.tokens);
        while lo < hi {
            let mid = (lo + hi) / 2;
            if self.name(mid) < token { lo = mid + 1 } else { hi = mid }
        }
        (lo < self.tokens && self.name(lo) == token).then_some(lo)
    }

    pub fn block(&self, reference: u32) -> Block<'a> {
        Block::new(self.b, self.at[5] + (reference & !BLOCK_REF) as usize * 8, self.tok_bytes)
    }

    pub fn blocks(&self) -> impl Iterator<Item = Block<'a>> + '_ {
        (0..self.slots).map(|s| self.reference(s)).filter(|r| r & BLOCK_REF != 0).map(|r| self.block(r))
    }

    /// Leaves ranked rows in `s.hits`.
    pub fn search(&self, q: &Query, s: &mut Scratch) {
        s.hits.clear();
        s.top.clear();
        s.frontier.clear();
        if self.rows == 0 {
            return;
        }
        let mut bit = None;
        let (tok, plan) = match q.token {
            None => (None, Plan::Tree),
            Some(name) => {
                let Some(t) = self.lookup(name) else { return };
                let [_, at, len] = self.info(t);
                if len == 0 {
                    bit = Some(at);
                }
                (Some(t as u32), if len == 0 { Plan::Tree } else { Plan::List { at, len } })
            }
        };
        let origin = Origin::new(q.lat, q.lon);
        let k = if q.k >= self.rows { 0 } else { q.k };
        let mut x = Search {
            filter: Filter::new(&origin),
            origin,
            k,
            radius: if q.radius < 0.0 { f64::INFINITY } else { q.radius },
            tok,
            limit: f64::INFINITY,
            s,
        };
        x.limit = cutoff(x.radius);
        match plan {
            Plan::Tree => self.expand(&mut x, self.root, bit),
            Plan::List { at, len: 1 } => x.scan(&self.block(self.reference(at))),
            Plan::List { at, len } if len > LONG_LIST => {
                let groups = len.div_ceil(FANOUT);
                let at = self.at[4] + at;
                let bounds = rects(&self.b[at..at + groups * 16]);
                let mut h = [0.0; FANOUT];
                for (i, c) in bounds.chunks(FANOUT).enumerate() {
                    let h = &mut h[..c.len()];
                    x.filter.boxes(c, h);
                    x.s.work.nodes += 1;
                    for (j, &h) in h.iter().enumerate() {
                        x.push(h, GROUP | (i * FANOUT + j) as u64);
                    }
                }
            }
            Plan::List { at, len } => {
                for g in 0..len.div_ceil(FANOUT) {
                    self.open_group(&mut x, self.at[4] + at, len, g);
                }
            }
        }
        while let Some(Reverse(item)) = x.s.frontier.pop() {
            // Strictly greater: an equal bound may hide an equal distance with a
            // smaller id. `limit` already includes the numeric margin.
            if f64::from_bits((item >> 64) as u64) > x.limit {
                break;
            }
            let item = item as u64;
            if item & GROUP != 0 {
                if let Plan::List { at, len } = plan {
                    let packed = self.at[4] + at + len.div_ceil(FANOUT) * 16;
                    self.open_group(&mut x, packed, len, item as u32 as usize);
                }
            } else if item as u32 & BLOCK_REF != 0 {
                x.scan(&self.block(item as u32));
            } else {
                self.expand(&mut x, item as u32, bit);
            }
        }
        x.rank();
    }

    fn expand(&self, x: &mut Search, node: u32, bit: Option<usize>) {
        let (first, n) = ((node >> 4) as usize, (node & 15) as usize + 1);
        let mut h = [0.0; FANOUT];
        x.filter.boxes(&self.boxes[first..first + n], &mut h[..n]);
        x.s.work.nodes += 1;
        for (i, &h) in h[..n].iter().enumerate() {
            if h <= x.limit && bit.is_none_or(|b| self.has_bit(first + i, b)) {
                x.push(h, TREE | self.reference(first + i) as u64);
            }
        }
    }

    fn open_group(&self, x: &mut Search, packed: usize, len: usize, g: usize) {
        let first = g * FANOUT;
        let n = FANOUT.min(len - first);
        let slots: [usize; FANOUT] =
            std::array::from_fn(|i| if i < n { unpack(self.b, packed, self.slot_w, first + i) as usize } else { 0 });
        let boxes = slots.map(|s| self.boxes[s]);
        let mut h = [0.0; FANOUT];
        x.filter.boxes(&boxes[..n], &mut h[..n]);
        x.s.work.nodes += 1;
        for (&h, &slot) in h[..n].iter().zip(&slots) {
            if h <= x.limit {
                x.push(h, TREE | self.reference(slot) as u64);
            }
        }
    }
}

impl Search<'_> {
    #[inline]
    fn push(&mut self, h: f64, item: u64) {
        if h <= self.limit {
            self.s.frontier.push(Reverse((h.to_bits() as u128) << 64 | item as u128));
        }
    }

    fn scan(&mut self, b: &Block) {
        let (s, mut e) = match self.tok {
            None => (0, b.n),
            Some(t) => b.slice(t),
        };
        if s == e {
            return;
        }
        if self.k > 0 && b.is_point() && (self.tok.is_some() || b.runs == 1) {
            // A mall, a tower, a default geocode. All tie, ids ascend in a run.
            e = e.min(s + self.k);
        }
        let n = e - s;
        self.s.work.blocks += 1;
        self.s.work.rows += n;
        let (mut lat, mut lon, mut h) = ([0.0; MAX_ROWS], [0.0; MAX_ROWS], [0.0; MAX_ROWS]);
        b.coords(s, &mut lat[..n], &mut lon[..n]);
        self.filter.rows(&lat[..n], &lon[..n], &mut h[..n]);
        if self.k > 0 && n > self.k {
            // k rows here already bound the answer. Tighten first, so that only
            // plausible rows pay for an id, a copy and a heap update.
            let mut near = [0u64; MAX_ROWS];
            let mut m = 0;
            for v in &h[..n] {
                near[m] = v.to_bits();
                m += (*v <= self.limit) as usize;
            }
            if m > self.k {
                let kth = *near[..m].select_nth_unstable(self.k - 1).1;
                self.limit = self.limit.min(cutoff_h(f64::from_bits(kth)));
            }
        }
        for i in 0..n {
            if h[i] > self.limit {
                continue;
            }
            self.s.work.kept += 1;
            self.s.hits.push(Hit { h: h[i], id: b.id(s + i), lat: lat[i], lon: lon[i] });
            if self.k > 0 {
                let bits = h[i].to_bits();
                if self.s.top.len() < self.k {
                    self.s.top.push(bits);
                } else if bits < *self.s.top.peek().unwrap() {
                    *self.s.top.peek_mut().unwrap() = bits;
                }
            }
        }
        if self.k > 0 && self.s.top.len() == self.k {
            self.limit = self.limit.min(cutoff_h(f64::from_bits(*self.s.top.peek().unwrap())));
        }
    }

    /// Put candidates in reference order. Approximate h settles any pair further
    /// apart than its error. Only the rest need the reference distance.
    fn rank(&mut self) {
        let (o, r, limit) = (&self.origin, self.radius, self.limit);
        let Scratch { hits, tied, work, .. } = &mut *self.s;
        let sure = certain(r);
        hits.retain(|x| {
            x.h <= limit && (x.h < sure || {
                work.exact += 1;
                o.exact(x.lat, x.lon) <= r
            })
        });
        hits.sort_unstable_by_key(|x| x.h.to_bits());
        let mut start = 0;
        while start < hits.len() && (self.k == 0 || start < self.k) {
            let mut end = start + 1;
            while end < hits.len() && hits[end].h <= cutoff_h(hits[end - 1].h) {
                end += 1;
            }
            if end - start > 1 {
                tied.clear();
                let mut last = (f64::NAN, f64::NAN, 0);
                for x in &hits[start..end] {
                    if (last.0, last.1) != (x.lat, x.lon) {
                        last = (x.lat, x.lon, o.exact(x.lat, x.lon).to_bits());
                        work.exact += 1;
                    }
                    tied.push((last.2, *x));
                }
                tied.sort_unstable_by_key(|t| (t.0, t.1.id));
                hits[start..end].iter_mut().zip(&*tied).for_each(|(x, t)| *x = t.1);
            }
            start = end;
        }
        if self.k > 0 {
            hits.truncate(self.k);
        }
    }
}
