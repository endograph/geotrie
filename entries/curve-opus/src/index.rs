//! One immutable file: a curve cut into blocks, an implicit tree of boxes over
//! it, a dictionary, and position lists for rare words. The reader works
//! directly on the mapped bytes.
use crate::curve::{self, Ball, Item, Kind, BLOCK, FAN};
use crate::geo::{self, bound, canonical, coslat, exact, fast, grid_lat, grid_lon, slack, Box2};
use std::collections::BinaryHeap;

const MAGIC: u64 = u64::from_le_bytes(*b"GEOCURV1");
const HEADER: usize = 128;
/// Words with at most this many places get an explicit position list.
const RARE: usize = 512;

pub struct Row {
    pub lat: f64,
    pub lon: f64,
    pub id: u64,
    pub token: u32,
}

#[derive(Clone)]
pub struct Query {
    pub lat: f64,
    pub lon: f64,
    pub k: usize,
    pub radius: f64,
    pub token: Option<Vec<u8>>,
}

/// Sixteen sibling boxes, one column per field for SIMD.
#[repr(C)]
struct Group {
    mask: [u64; FAN],
    south: [u32; FAN],
    north: [u32; FAN],
    west: [u32; FAN],
    width: [u32; FAN],
    cos: [f32; FAN],
}
const GROUP: usize = std::mem::size_of::<Group>();

/// Exclusive bits for the common words, shared bits for the tail.
fn word_bit(id: u32, vocab: usize) -> u64 {
    if vocab <= 64 || id < 32 {
        1 << id
    } else {
        1 << (32 + (id.wrapping_mul(2654435769) >> 27))
    }
}

// ---- coordinate columns -------------------------------------------------

/// A column is exact integers over a common scale: 2^-s, or 10^-p when the
/// input was decimal, or raw bits when neither is narrow enough.
const RAW: u8 = 255;
const DECIMAL: u8 = 128;
const TEN: [f64; 14] = [1., 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13];

struct Column {
    mode: u8,
    bits: u8,
    base: i64,
    deltas: Vec<u64>,
}

fn width_of(x: u64) -> u8 {
    let w = 64 - x.leading_zeros() as u8;
    if w > 57 { 64 } else { w } // 57 bits always fit one unaligned load
}

fn column(values: &[f64]) -> Column {
    let pack = |mode: u8, ints: Vec<i64>| {
        let base = *ints.iter().min().unwrap();
        let deltas: Vec<u64> = ints.iter().map(|x| (x - base) as u64).collect();
        Column { mode, bits: width_of(*deltas.iter().max().unwrap()), base, deltas }
    };
    let mut best = Column { mode: RAW, bits: 64, base: 0, deltas: values.iter().map(|x| x.to_bits()).collect() };
    let shift = values.iter().filter(|x| **x != 0.).map(|x| {
        let b = x.to_bits();
        let e = (b >> 52 & 2047) as i64;
        1075 - e.max(1) - (b & ((1 << 52) - 1) | 1 << 52).trailing_zeros() as i64
    }).max().unwrap_or(0).max(0);
    if shift <= 54 { // 2^54 * 180 < 2^62
        let c = pack(shift as u8, values.iter().map(|x| (x * (1u64 << shift) as f64) as i64).collect());
        if c.bits < best.bits {
            best = c;
        }
    }
    let decimal = (0..TEN.len()).find(|&p| values.iter().all(|x| (x * TEN[p]).round() / TEN[p] == *x));
    if let Some(p) = decimal {
        let c = pack(DECIMAL + p as u8, values.iter().map(|x| (x * TEN[p]).round() as i64).collect());
        if c.bits < best.bits {
            best = c;
        }
    }
    best
}

fn put_bits(out: &mut Vec<u8>, values: &[u64], bits: u8) {
    let (mut acc, mut have) = (0u128, 0);
    for v in values {
        acc |= (*v as u128) << have;
        have += bits as u32;
        while have >= 8 {
            out.push(acc as u8);
            acc >>= 8;
            have -= 8;
        }
    }
    if have > 0 {
        out.push(acc as u8);
    }
}

fn packed(n: usize, bits: u8) -> usize {
    (n * bits as usize).div_ceil(8)
}

#[inline(always)]
fn load(bytes: &[u8], at: usize) -> u64 {
    u64::from_le_bytes(bytes[at..at + 8].try_into().unwrap())
}

#[inline(always)]
fn get_bits(bytes: &[u8], i: usize, bits: u8) -> u64 {
    let at = i * bits as usize;
    let mask = if bits == 64 { u64::MAX } else { (1 << bits) - 1 };
    load(bytes, at >> 3) >> (at & 7) & mask
}

#[derive(Clone, Copy)]
struct Scale {
    mode: u8,
    bits: u8,
    base: i64,
}
impl Scale {
    #[inline(always)]
    fn one(&self, delta: u64) -> f64 {
        let v = self.base.wrapping_add(delta as i64) as f64;
        match self.mode {
            RAW => f64::from_bits(delta),
            m if m >= DECIMAL => v / TEN[(m - DECIMAL) as usize],
            s => v * (1. / (1u64 << s) as f64),
        }
    }
    fn read(&self, bytes: &[u8], range: std::ops::Range<usize>, out: &mut [f64; BLOCK]) {
        let mut raw = [0u64; BLOCK];
        for i in range.clone() {
            raw[i] = get_bits(bytes, i, self.bits);
        }
        if self.mode == RAW {
            range.for_each(|i| out[i] = f64::from_bits(raw[i]));
        } else if self.mode >= DECIMAL {
            let d = TEN[(self.mode - DECIMAL) as usize];
            range.for_each(|i| out[i] = self.base.wrapping_add(raw[i] as i64) as f64 / d);
        } else {
            let m = 1. / (1u64 << self.mode) as f64;
            range.for_each(|i| out[i] = self.base.wrapping_add(raw[i] as i64) as f64 * m);
        }
    }
}

// ---- writer -------------------------------------------------------------

/// Curve, then image. `workload` is only read by the trained curve.
pub fn build(rows: Vec<Row>, words: Vec<Vec<u8>>, kind: Kind, workload: &[Query]) -> Vec<u8> {
    // Rename words by frequency.
    let mut count = vec![0usize; words.len()];
    rows.iter().for_each(|r| count[r.token as usize] += 1);
    let mut rank: Vec<u32> = (0..words.len() as u32).collect();
    rank.sort_by_key(|&w| (std::cmp::Reverse(count[w as usize]), w));
    let mut name = vec![0u32; words.len()];
    rank.iter().enumerate().for_each(|(i, &w)| name[w as usize] = i as u32);

    let mut rows = rows;
    rows.iter_mut().for_each(|r| {
        (r.lat, r.lon) = canonical(r.lat, r.lon);
        r.token = name[r.token as usize];
    });
    let mut items: Vec<Item> = rows.iter().enumerate().map(|(i, r)| Item {
        lat: grid_lat(r.lat), lon: grid_lon(r.lon), token: r.token, row: i as u32, mask: word_bit(r.token, words.len()),
    }).collect();
    let words: Vec<(Vec<u8>, usize)> = rank.iter().map(|&w| (words[w as usize].clone(), count[w as usize])).collect();

    let mut balls = vec![];
    if kind == Kind::Trained {
        // Draft with the shape-only curve, ask it how far each query reaches.
        curve::generate(&mut items, Kind::Shape, &[]);
        let draft = image(&rows, &items, &words);
        balls = reach(&Index::open(&draft).unwrap(), workload);
    }
    curve::generate(&mut items, kind, &balls);
    image(&rows, &items, &words)
}

fn reach(index: &Index, sample: &[Query]) -> Vec<Ball> {
    let cores = std::thread::available_parallelism().map_or(1, |n| n.get());
    std::thread::scope(|s| {
        let jobs: Vec<_> = sample.chunks(sample.len().div_ceil(cores).max(1)).map(|part| s.spawn(move || {
            let mut search = Search::default();
            part.iter().filter_map(|q| {
                let want = match &q.token {
                    None => u64::MAX,
                    // Position lists do not walk the tree.
                    Some(w) => index.word(w).filter(|w| w.count > RARE).map(|w| word_bit(w.id, index.vocab))?,
                };
                search.run(index, q);
                let (lat, lon) = canonical(q.lat, q.lon);
                Some(Ball {
                    lat: grid_lat(lat), lon: grid_lon(lon), cos: coslat(lat) as f32,
                    h: search.reach.min(1.) as f32, want,
                })
            }).collect::<Vec<_>>()
        })).collect();
        jobs.into_iter().flat_map(|j| j.join().unwrap()).collect()
    })
}

fn image(rows: &[Row], items: &[Item], words: &[(Vec<u8>, usize)]) -> Vec<u8> {
    let n = items.len();
    let mut out = vec![0u8; HEADER];
    let mut header = vec![MAGIC, n as u64, words.len() as u64];

    // Boxes, bottom level first.
    let mut nodes: Vec<(Box2, u64)> = items.chunks(BLOCK).map(|b| {
        (curve::box_of(b), b.iter().fold(0, |m, p| m | p.mask))
    }).collect();
    let mut ends: Vec<(u32, u32, u32, u32)> = items.chunks(BLOCK).map(|b| {
        b.iter().fold((u32::MAX, 0, u32::MAX, 0), |e, p| (e.0.min(p.lat), e.1.max(p.lat), e.2.min(p.lon), e.3.max(p.lon)))
    }).collect();
    header.push(out.len() as u64);
    while !nodes.is_empty() {
        for g in nodes.chunks(FAN) {
            let at = |i: usize| g.get(i).map_or((Box2 { south: u32::MAX, north: 0, west: 0, width: 0, cos: 0. }, 0), |x| *x);
            (0..FAN).for_each(|i| out.extend(at(i).1.to_le_bytes()));
            (0..FAN).for_each(|i| out.extend(at(i).0.south.to_le_bytes()));
            (0..FAN).for_each(|i| out.extend(at(i).0.north.to_le_bytes()));
            (0..FAN).for_each(|i| out.extend(at(i).0.west.to_le_bytes()));
            (0..FAN).for_each(|i| out.extend(at(i).0.width.to_le_bytes()));
            (0..FAN).for_each(|i| out.extend(at(i).0.cos.to_le_bytes()));
        }
        if nodes.len() <= FAN {
            break;
        }
        ends = ends.chunks(FAN).map(|c| c.iter().fold((u32::MAX, 0, u32::MAX, 0), |e, p| {
            (e.0.min(p.0), e.1.max(p.1), e.2.min(p.2), e.3.max(p.3))
        })).collect();
        nodes = nodes.chunks(FAN).zip(&ends).map(|(c, e)| {
            (Box2::new(e.0, e.1, e.2, e.3), c.iter().fold(0, |m, x| m | x.1))
        }).collect();
    }

    // Blocks.
    let word_bytes = if words.len() <= 256 { 1 } else if words.len() <= 65536 { 2 } else { 4 };
    let mut data = vec![];
    let mut directory = vec![];
    for b in items.chunks(BLOCK) {
        while data.len() % 4 != 0 {
            data.push(0);
        }
        directory.push((data.len() / 4) as u32);
        let col = |f: fn(&Row) -> f64| column(&b.iter().map(|p| f(&rows[p.row as usize])).collect::<Vec<_>>());
        let (lat, lon) = (col(|r| r.lat), col(|r| r.lon));
        let ids: Vec<u64> = b.iter().map(|p| rows[p.row as usize].id).collect();
        let first = *ids.iter().min().unwrap();
        let ids: Vec<u64> = ids.iter().map(|x| x - first).collect();
        let id_bits = width_of(*ids.iter().max().unwrap());
        let ends: Vec<usize> = (1..=b.len()).filter(|&i| i == b.len() || b[i].token != b[i - 1].token).collect();
        data.extend([lat.mode, lat.bits, lon.mode, lon.bits, id_bits, ends.len() as u8, 0, 0]);
        data.extend(lat.base.to_le_bytes());
        data.extend(lon.base.to_le_bytes());
        data.extend(first.to_le_bytes());
        ends.iter().for_each(|&e| data.push(e as u8));
        ends.iter().for_each(|&e| data.extend(&b[e - 1].token.to_le_bytes()[..word_bytes]));
        put_bits(&mut data, &lat.deltas, lat.bits);
        put_bits(&mut data, &lon.deltas, lon.bits);
        put_bits(&mut data, &ids, id_bits);
    }
    assert!(data.len() / 4 < u32::MAX as usize, "index too large");
    header.push(out.len() as u64);
    directory.iter().for_each(|x| out.extend(x.to_le_bytes()));
    header.push(out.len() as u64);
    out.extend(&data);

    // Dictionary in byte order, position lists for rare words.
    let mut lists = vec![vec![]; words.len()];
    items.iter().enumerate().for_each(|(i, p)| if words[p.token as usize].1 <= RARE {
        lists[p.token as usize].push(i as u64);
    });
    let mut order: Vec<usize> = (0..words.len()).collect();
    order.sort_by_key(|&i| &words[i].0);
    let (mut text, mut dict, mut posts) = (vec![], vec![], vec![]);
    for i in order {
        dict.extend((text.len() as u32).to_le_bytes());
        dict.extend((i as u32).to_le_bytes());
        dict.extend((words[i].1 as u32).to_le_bytes());
        dict.extend((posts.len() as u32).to_le_bytes());
        text.extend(&words[i].0);
        put_bits(&mut posts, &lists[i], width_of(n as u64));
    }
    dict.extend((text.len() as u32).to_le_bytes());
    dict.extend([0; 12]);
    for section in [dict, text, posts] {
        while out.len() % 4 != 0 {
            out.push(0);
        }
        header.push(out.len() as u64);
        out.extend(section);
    }
    out.extend([0; 8]); // so an 8-byte load at the last bit stays inside
    header.push(out.len() as u64);
    header.iter().enumerate().for_each(|(i, x)| out[i * 8..i * 8 + 8].copy_from_slice(&x.to_le_bytes()));
    out
}

// ---- reader -------------------------------------------------------------

pub struct Index<'a> {
    bytes: &'a [u8],
    levels: Vec<&'a [Group]>,
    pub n: usize,
    vocab: usize,
    word_bytes: usize,
    directory: usize,
    blocks: usize,
    dict: usize,
    text: usize,
    posts: usize,
}

#[derive(Clone, Copy)]
pub struct Word {
    pub id: u32,
    count: usize,
    list: usize,
}

struct Block<'a> {
    lat: Scale,
    lon: Scale,
    first: u64,
    id_bits: u8,
    runs: usize,
    head: &'a [u8],
    lats: &'a [u8],
    lons: &'a [u8],
    ids: &'a [u8],
}

impl<'a> Index<'a> {
    pub fn open(bytes: &'a [u8]) -> Result<Index<'a>, String> {
        if bytes.len() < HEADER + 8 || load(bytes, 0) != MAGIC {
            return Err("not a geocurve index".into());
        }
        let h: Vec<usize> = (0..10).map(|i| load(bytes, i * 8) as usize).collect();
        if h[9] != bytes.len() || h[3..].windows(2).any(|w| w[0] > w[1]) {
            return Err("truncated or damaged index".into());
        }
        let (n, vocab) = (h[1], h[2]);
        let mut levels = vec![];
        let (mut at, mut nodes) = (h[3], n.div_ceil(BLOCK));
        while nodes > 0 {
            let groups = nodes.div_ceil(FAN);
            let raw = bytes.get(at..at + groups * GROUP).ok_or("truncated boxes")?;
            // Plain integers and floats: every bit pattern is a valid Group.
            let (skew, view, _) = unsafe { raw.align_to::<Group>() };
            if !skew.is_empty() || cfg!(target_endian = "big") {
                return Err("index needs 8-byte alignment and a little-endian host".into());
            }
            levels.push(view);
            at += groups * GROUP;
            nodes = if nodes <= FAN { 0 } else { groups };
        }
        if at != h[4] || h[4] + n.div_ceil(BLOCK) * 4 != h[5] || h[6] + (vocab + 1) * 16 != h[7] {
            return Err("inconsistent index".into());
        }
        let word_bytes = if vocab <= 256 { 1 } else if vocab <= 65536 { 2 } else { 4 };
        Ok(Index { bytes, levels, n, vocab, word_bytes, directory: h[4], blocks: h[5], dict: h[6], text: h[7], posts: h[8] })
    }

    fn u32(&self, at: usize) -> usize {
        u32::from_le_bytes(self.bytes[at..at + 4].try_into().unwrap()) as usize
    }

    pub fn word(&self, w: &[u8]) -> Option<Word> {
        let (mut lo, mut hi) = (0, self.vocab);
        while lo < hi {
            let mid = (lo + hi) / 2;
            let at = self.dict + mid * 16;
            let text = &self.bytes[self.text + self.u32(at)..self.text + self.u32(at + 16)];
            match text.cmp(w) {
                std::cmp::Ordering::Equal => {
                    return Some(Word { id: self.u32(at + 4) as u32, count: self.u32(at + 8), list: self.posts + self.u32(at + 12) })
                }
                std::cmp::Ordering::Less => lo = mid + 1,
                _ => hi = mid,
            }
        }
        None
    }

    fn len(&self, block: usize) -> usize {
        BLOCK.min(self.n - block * BLOCK)
    }

    #[inline(always)]
    fn block(&self, i: usize) -> Block<'a> {
        let b = &self.bytes[self.blocks + 4 * self.u32(self.directory + 4 * i)..];
        let n = self.len(i);
        let scale = |j: usize| Scale { mode: b[j], bits: b[j + 1], base: load(b, 8 + 4 * j) as i64 };
        let (lat, lon, runs) = (scale(0), scale(2), b[5] as usize);
        let lats = &b[32 + runs * (1 + self.word_bytes)..];
        let lons = &lats[packed(n, lat.bits)..];
        let ids = &lons[packed(n, lon.bits)..];
        Block { lat, lon, first: load(b, 24), id_bits: b[4], runs, head: &b[32..], lats, lons, ids }
    }

    fn run(&self, b: &Block, id: u32) -> std::ops::Range<usize> {
        for r in 0..b.runs {
            let at = b.runs + r * self.word_bytes;
            let mut w = [0; 4];
            w[..self.word_bytes].copy_from_slice(&b.head[at..at + self.word_bytes]);
            if u32::from_le_bytes(w) == id {
                return if r == 0 { 0 } else { b.head[r - 1] as usize }..b.head[r] as usize;
            }
        }
        0..0
    }

    fn point(&self, pos: usize) -> (f64, f64) {
        let (b, i) = (self.block(pos / BLOCK), pos % BLOCK);
        (b.lat.one(get_bits(b.lats, i, b.lat.bits)), b.lon.one(get_bits(b.lons, i, b.lon.bits)))
    }
}

#[derive(Clone, Copy)]
struct Hit {
    h: f64,
    id: u64,
    pos: u32,
}

/// Reusable query state.
#[derive(Default)]
pub struct Search {
    hits: Vec<Hit>,
    queue: BinaryHeap<std::cmp::Reverse<u64>>,
    ties: Vec<(f64, u64)>,
    pub ids: Vec<u64>,
    /// Final pruning distance, for training.
    pub reach: f64,
    pub blocks: usize,
    pub groups: usize,
    /// Haversines that needed the reference formula.
    pub exact: usize,
}

struct Target {
    lat: f64,
    lon: f64,
    cos: f64,
    limit: f64,
    k: usize,
    /// Hits to hold before selecting again. Grows with what survives, so a
    /// stack of identical places stays linear.
    full: usize,
}

impl Search {
    pub fn run(&mut self, index: &Index, q: &Query) {
        self.hits.clear();
        self.queue.clear();
        self.ids.clear();
        (self.reach, self.blocks, self.groups, self.exact) = (0., 0, 0, 0);
        let word = match &q.token {
            None => None,
            Some(w) => match index.word(w) {
                None => return,
                found => found,
            },
        };
        if index.n == 0 {
            return;
        }
        let (lat, lon) = canonical(q.lat, q.lon);
        let edge = geo::radius_h(q.radius);
        let mut t = Target { lat, lon, cos: coslat(lat), k: q.k, full: q.k, limit: if edge.is_finite() { edge + 2. * slack(edge) } else { 4. } };
        match word {
            Some(w) if w.count <= RARE => self.list(index, &mut t, w),
            _ => self.walk(index, &mut t, word.map(|w| w.id)),
        }
        self.reach = t.limit;
        self.finish(index, q, lat, lon, edge);
    }

    fn list(&mut self, index: &Index, t: &mut Target, w: Word) {
        let bits = width_of(index.n as u64);
        let mut open = (usize::MAX, None);
        for i in 0..w.count {
            let pos = get_bits(&index.bytes[w.list..], i, bits) as usize;
            if open.0 != pos / BLOCK {
                open = (pos / BLOCK, Some(index.block(pos / BLOCK)));
                self.blocks += 1;
            }
            let (b, j) = (open.1.as_ref().unwrap(), pos % BLOCK);
            let y = b.lat.one(get_bits(b.lats, j, b.lat.bits));
            let x = b.lon.one(get_bits(b.lons, j, b.lon.bits));
            let h = fast(t.lat, t.lon, t.cos, y, x);
            if h <= t.limit {
                self.hits.push(Hit { h, id: b.first + get_bits(b.ids, j, b.id_bits), pos: pos as u32 });
            }
        }
        self.tighten(t);
    }

    /// Best first over the implicit tree. Nothing is read whose bound exceeds
    /// the current kth distance, and equality is always read.
    fn walk(&mut self, index: &Index, t: &mut Target, word: Option<u32>) {
        let (lat, lon, cos) = (grid_lat(t.lat), grid_lon(t.lon), t.cos as f32);
        let want = word.map_or(u64::MAX, |w| word_bit(w, index.vocab));
        let top = index.levels.len();
        // Key: bound bits, then level above blocks (3 bits), then node.
        let mut next = Some((top, 0));
        while let Some((level, node)) = next {
            if level == 0 {
                self.scan(index, t, node, word);
            } else {
                self.groups += 1;
                let g = &index.levels[level - 1][node];
                let mut d = [0f32; FAN];
                for i in 0..FAN {
                    d[i] = bound(lat, lon, cos, g.south[i], g.north[i], g.west[i], g.width[i], g.cos[i]);
                }
                for i in 0..FAN {
                    if d[i] as f64 <= t.limit && g.mask[i] & want != 0 {
                        let node = ((level - 1) << 29 | node * FAN + i) as u64;
                        self.queue.push(std::cmp::Reverse((d[i].to_bits() as u64) << 32 | node));
                    }
                }
            }
            next = self.queue.pop().and_then(|std::cmp::Reverse(x)| {
                (f32::from_bits((x >> 32) as u32) as f64 <= t.limit)
                    .then_some(((x >> 29 & 7) as usize, (x & ((1 << 29) - 1)) as usize))
            });
        }
    }

    fn scan(&mut self, index: &Index, t: &mut Target, node: usize, word: Option<u32>) {
        self.blocks += 1;
        let b = index.block(node);
        let range = match word {
            None => 0..index.len(node),
            Some(w) => index.run(&b, w),
        };
        if range.is_empty() {
            return;
        }
        let (mut lat, mut lon, mut h) = ([0f64; BLOCK], [0f64; BLOCK], [0f64; BLOCK]);
        b.lat.read(b.lats, range.clone(), &mut lat);
        b.lon.read(b.lons, range.clone(), &mut lon);
        for i in range.clone() {
            h[i] = fast(t.lat, t.lon, t.cos, lat[i], lon[i]);
        }
        for i in range {
            if h[i] <= t.limit {
                let id = b.first + get_bits(b.ids, i, b.id_bits);
                self.hits.push(Hit { h: h[i], id, pos: (node * BLOCK + i) as u32 });
            }
        }
        self.tighten(t);
    }

    /// Drop what k others certainly beat.
    fn tighten(&mut self, t: &mut Target) {
        if t.k > 0 && self.hits.len() >= t.full {
            let (_, kth, _) = self.hits.select_nth_unstable_by(t.k - 1, |a, b| a.h.total_cmp(&b.h));
            t.limit = t.limit.min(kth.h + 2. * slack(kth.h));
            let limit = t.limit;
            self.hits.retain(|x| x.h <= limit);
            t.full = self.hits.len() + self.hits.len() / 8 + 1;
        }
    }

    /// Order by the reference metric, calling it only where the fast one
    /// cannot decide: runs of near ties and points on the radius.
    fn finish(&mut self, index: &Index, q: &Query, lat: f64, lon: f64, edge: f64) {
        self.hits.sort_unstable_by_key(|x| x.h.to_bits());
        let k = if q.k == 0 { usize::MAX } else { q.k };
        let near_edge = |h: f64| edge.is_finite() && h >= edge - 2. * slack(edge);
        let mut i = 0;
        while i < self.hits.len() && self.ids.len() < k {
            let mut j = i + 1;
            while j < self.hits.len() && self.hits[j].h - self.hits[j - 1].h <= 2. * slack(self.hits[j].h) {
                j += 1;
            }
            if j == i + 1 && !near_edge(self.hits[i].h) {
                self.ids.push(self.hits[i].id);
            } else {
                self.ties.clear();
                for x in &self.hits[i..j] {
                    let (y, z) = index.point(x.pos as usize);
                    let d = exact(lat, lon, y, z);
                    if q.radius < 0. || d <= q.radius {
                        self.ties.push((d, x.id));
                    }
                }
                self.exact += j - i;
                self.ties.sort_unstable_by(|a, b| a.0.total_cmp(&b.0).then(a.1.cmp(&b.1)));
                self.ids.extend(self.ties.iter().map(|x| x.1));
            }
            i = j;
        }
        self.ids.truncate(k);
    }
}
