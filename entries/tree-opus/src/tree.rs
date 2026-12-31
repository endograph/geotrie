//! The reader. Maps the file and searches it in place.
use crate::bits;
use crate::geo::{hav_limit, limit32, sin32, Origin, RAD};
use std::cmp::Reverse;
use std::collections::BinaryHeap;
use std::io::{Error, ErrorKind, Result};

pub const LEAF: usize = if cfg!(leaf32) { 32 } else if cfg!(leaf128) { 128 } else { 64 };
pub const FANOUT: usize = 16;
pub const MAGIC: u64 = u64::from_le_bytes(*b"TREEOPU1");
/// Bounds use 2^32 units per turn: longitude wraps exactly like a u32.
pub const UNIT: f64 = 4294967296.0 / 360.0;
const HALF_UNIT: f32 = (RAD / UNIT / 2.0) as f32;

#[repr(C)]
#[derive(Default, Clone, Copy)]
pub struct Header {
    pub magic: u64,
    pub size: u64,
    pub rows: u64,
    pub leaves: u64,
    pub tokens: u64,
    pub token_bytes: u64,
    pub levels: u64,
    pub level: [u64; 8],
    pub names: u64,
    pub lists: u64,
    pub offsets: u64,
    pub leaf: u64,
}

impl Header {
    pub fn bytes(&self) -> &[u8] {
        // All fields are u64, so there is no padding.
        unsafe { std::slice::from_raw_parts((self as *const Self).cast(), std::mem::size_of::<Self>()) }
    }
}

/// The bounds of up to 16 children.
#[repr(C)]
#[derive(Clone, Copy)]
struct Node {
    south: [i32; FANOUT],
    north: [i32; FANOUT],
    west: [u32; FANOUT],
    span: [u32; FANOUT],
    cos: [f32; FANOUT],
}

extern "C" {
    fn mmap(addr: *mut u8, len: usize, prot: i32, flags: i32, fd: i32, off: i64) -> *mut u8;
}

fn map(path: &str) -> Result<&'static [u8]> {
    use std::os::fd::AsRawFd;
    let file = std::fs::File::open(path)?;
    let len = file.metadata()?.len() as usize;
    if len < std::mem::size_of::<Header>() {
        return Err(Error::new(ErrorKind::InvalidData, "not an index"));
    }
    // PROT_READ = 1, MAP_PRIVATE = 2 on macOS, Linux and the BSDs. The mapping
    // lives until exit. Builds replace files by rename, never in place.
    let p = unsafe { mmap(std::ptr::null_mut(), len, 1, 2, file.as_raw_fd(), 0) };
    if p as isize == -1 {
        return Err(Error::last_os_error());
    }
    Ok(unsafe { std::slice::from_raw_parts(p, len) })
}

/// View plain integers in place. Checks range and alignment.
fn view<T>(data: &'static [u8], at: u64, count: u64) -> Option<&'static [T]> {
    let end = at.checked_add(count.checked_mul(std::mem::size_of::<T>() as u64)?)?;
    let part = data.get(at as usize..end as usize)?;
    let (a, b, c) = unsafe { part.align_to::<T>() };
    (a.is_empty() && c.is_empty()).then_some(b)
}

pub struct Tree {
    levels: Vec<&'static [Node]>,
    names: &'static [u32],
    text: &'static [u8],
    dir: &'static [[u32; 2]],
    lists: &'static [u32],
    offsets: &'static [u32],
    data: &'static [u8],
    token_bytes: usize,
    pub rows: usize,
}

/// Which leaves can hold a match. Exact, unlike a hashed summary.
#[derive(Clone, Copy)]
enum Filter {
    Any,
    List(u32, &'static [u32]),
    Bits(u32, &'static [u32]),
}

impl Filter {
    fn token(&self) -> Option<u32> {
        match *self {
            Filter::Any => None,
            Filter::List(t, _) | Filter::Bits(t, _) => Some(t),
        }
    }

    /// Is there a matching leaf in from..to?
    #[inline]
    fn any(&self, from: usize, to: usize) -> bool {
        match self {
            Filter::Any => true,
            Filter::List(_, l) => {
                let i = l.partition_point(|&x| (x as usize) < from);
                i < l.len() && (l[i] as usize) < to
            }
            Filter::Bits(_, w) => {
                if to - from < 32 {
                    let mask = ((1u32 << (to - from)) - 1) << (from % 32);
                    return w.get(from / 32).is_some_and(|w| w & mask != 0);
                }
                w[(from / 32).min(w.len())..(to / 32).min(w.len())].iter().any(|w| *w != 0)
            }
        }
    }
}

#[derive(Default, Clone, Copy)]
pub struct Work {
    pub nodes: usize,
    pub leaves: usize,
    pub rows: usize,
    pub exact: usize,
}

struct Candidate {
    h: f32,
    lat: f64,
    lon: f64,
    id: u64,
}

/// Everything that may still be an answer, and the hav value beyond which
/// nothing can be. Exact distances wait until the end.
struct Best {
    k: usize,
    limit: f32,
    pool: Vec<Candidate>,
    settled: usize,
}

impl Best {
    /// Once k candidates exist, their kth approximate score bounds the answer.
    /// Large k amortises the selection over several leaves.
    fn tighten(&mut self, from: &Origin) {
        // Selection cost must follow growth, whether k or a pile of ties is large.
        if self.pool.len() < self.k || (self.pool.len() - self.settled) * 16 < self.k.max(self.settled) {
            return;
        }
        let (_, kth, _) = self.pool.select_nth_unstable_by(self.k - 1, |a, b| a.h.total_cmp(&b.h));
        // 1e-5 covers the kernel's error here, limit32 covers it for the rest.
        // If a radius rejects one of the k, it rejects everything farther too.
        let limit = limit32(kth.h as f64 * (1.0 + 1e-5) + 1e-14).min(self.limit);
        self.limit = limit;
        // The first k all pass, so only the tail needs another look.
        let mut keep = self.k;
        for i in self.k..self.pool.len() {
            if self.pool[i].h <= limit {
                self.pool.swap(keep, i);
                keep += 1;
            }
        }
        self.pool.truncate(keep);
        // Ties the kernel cannot separate would accumulate for ever. Settle
        // them by the real order, which also bounds memory.
        if keep > 2 * self.k + 1024 {
            self.pool.sort_by_cached_key(|c| (from.distance(c.lat, c.lon).to_bits(), c.id));
            self.pool.truncate(self.k);
        }
        self.settled = self.pool.len();
    }
}

struct Search {
    from: Origin,
    lat: i32,
    lon: u32,
    cos: f32,
}

impl Search {
    /// Lower bounds in hav. Each term is minimised over the box on its own.
    #[inline]
    fn bounds(&self, n: &Node) -> [f32; FANOUT] {
        let mut out = [0f32; FANOUT];
        for i in 0..FANOUT {
            // Two units of slack cover rounding the query to a unit.
            let up = n.south[i].saturating_sub(self.lat).max(self.lat.saturating_sub(n.north[i]));
            let up = up.saturating_sub(2).max(0);
            let off = self.lon.wrapping_sub(n.west[i]);
            let past = off.wrapping_sub(n.span[i]);
            let gap = if off <= n.span[i] { 0 } else { past.min(off.wrapping_neg()) };
            let gap = gap.min(i32::MAX as u32) as i32;
            let gap = gap.saturating_sub(2).max(0);
            let a = sin32(up as f32 * HALF_UNIT);
            let b = sin32(gap as f32 * HALF_UNIT);
            out[i] = a * a + self.cos * n.cos[i] * (b * b);
        }
        out
    }
}

impl Tree {
    pub fn open(path: &str) -> Result<Tree> {
        let data = map(path)?;
        Self::parse(data).ok_or_else(|| Error::new(ErrorKind::InvalidData, "damaged or foreign index"))
    }

    fn parse(data: &'static [u8]) -> Option<Tree> {
        let h = view::<Header>(data, 0, 1)?[0];
        if h.magic != MAGIC || h.size != data.len() as u64 || h.levels > 7 || cfg!(target_endian = "big")
            || h.leaves != h.rows.div_ceil(LEAF as u64)
        {
            return None;
        }
        let mut width = h.leaves;
        let mut levels = vec![];
        for at in &h.level[..h.levels as usize] {
            width = width.div_ceil(FANOUT as u64);
            levels.push(view(data, *at, width)?);
        }
        if (h.rows > 0) != (width == 1) {
            return None;
        }
        let names = view::<u32>(data, h.names, h.tokens + 1)?;
        Some(Tree {
            levels,
            names,
            text: view(data, h.names + 4 * (h.tokens + 1), *names.last()? as u64)?,
            dir: view(data, h.lists, h.tokens)?,
            lists: view(data, h.lists + 8 * h.tokens, h.offsets.checked_sub(h.lists + 8 * h.tokens)? / 4)?,
            offsets: view(data, h.offsets, h.leaves)?,
            data: data.get(h.leaf as usize..)?,
            token_bytes: h.token_bytes as usize,
            rows: h.rows as usize,
        })
    }

    fn filter(&self, token: &str) -> Option<Filter> {
        if token == "-" {
            return Some(Filter::Any);
        }
        let name = |i: usize| &self.text[self.names[i] as usize..self.names[i + 1] as usize];
        let (mut a, mut b) = (0, self.dir.len());
        while a < b {
            let mid = (a + b) / 2;
            if name(mid) < token.as_bytes() { a = mid + 1 } else { b = mid }
        }
        if a == self.dir.len() || name(a) != token.as_bytes() {
            return None;
        }
        let [at, len] = self.dir[a].map(|x| x as usize);
        Some(if len == 0 {
            Filter::Bits(a as u32, &self.lists[at..at + self.offsets.len().div_ceil(32)])
        } else {
            Filter::List(a as u32, &self.lists[at..at + len])
        })
    }

    fn scan(&self, s: &Search, leaf: usize, token: Option<u32>, best: &mut Best, work: &mut Work) {
        let d = &self.data[self.offsets[leaf] as usize * 4..];
        let [count, groups, lat_mode, lat_width, lon_mode, lon_width, id_width, _] = d[..8] else { return };
        let word = |i: usize| u64::from_le_bytes(d[i..i + 8].try_into().unwrap());
        let (count, groups) = (count as usize, groups as usize);
        let tokens = &d[32..32 + groups * self.token_bytes];
        let ends = &d[32 + tokens.len()..][..groups];
        let (mut from, mut to) = (0, count);
        if let Some(t) = token {
            let t = &t.to_le_bytes()[..self.token_bytes];
            let Some(g) = tokens.chunks_exact(self.token_bytes).position(|x| x == t) else { return };
            from = if g == 0 { 0 } else { ends[g - 1] as usize };
            to = ends[g] as usize;
        }
        let lats = &d[32 + tokens.len() + groups..];
        let lons = &lats[(count * lat_width as usize).div_ceil(8)..];
        let ids = &lons[(count * lon_width as usize).div_ceil(8)..];

        let n = to - from;
        let (mut lat, mut lon, mut h) = ([0f64; LEAF], [0f64; LEAF], [0f32; LEAF]);
        bits::floats(lats, lat_mode, lat_width, word(8) as i64, from, &mut lat[..n]);
        bits::floats(lons, lon_mode, lon_width, word(16) as i64, from, &mut lon[..n]);
        // Same identity in f32. Differences are taken in f64 first, so the
        // error stays relative even for points a millimetre apart.
        const HALF: f32 = (RAD / 2.0) as f32;
        for i in 0..n {
            let up = (lat[i] - s.from.lat).abs() as f32;
            let gap = (lon[i] - s.from.lon).abs();
            let gap = gap.min(360.0 - gap) as f32;
            let a = sin32(up * HALF);
            let b = sin32(gap * HALF);
            let cos = sin32((90.0 - lat[i].abs()) as f32 * RAD as f32);
            h[i] = a * a + s.cos * cos * (b * b);
        }
        work.leaves += 1;
        work.rows += n;
        for i in 0..n {
            if h[i] <= best.limit {
                let id = word(24) + bits::get(ids, id_width, from + i);
                best.pool.push(Candidate { h: h[i], lat: lat[i], lon: lon[i], id });
            }
        }
        best.tighten(&s.from);
    }

    /// IDs ordered by (distance, ID). k = 0 is unlimited, radius < 0 likewise.
    pub fn search(&self, lat: f64, lon: f64, k: usize, radius: f64, token: &str, out: &mut Vec<u64>) -> Work {
        out.clear();
        let mut work = Work::default();
        let Some(filter) = self.filter(token) else { return work };
        if self.rows == 0 {
            return work;
        }
        let from = Origin::new(lat, lon);
        let s = Search {
            lat: (from.lat * UNIT).round() as i32,
            lon: (from.lon * UNIT).round() as i64 as u32,
            // Clamped because the cosine at a pole may round below zero.
            cos: ((from.lat * RAD).cos().max(0.0) * (1.0 - 1e-6)) as f32,
            from,
        };
        let radius = if radius < 0.0 { f64::INFINITY } else { radius };
        let mut best = Best {
            k: if k == 0 { usize::MAX } else { k },
            limit: limit32(hav_limit(radius)),
            pool: Vec::with_capacity(2 * LEAF),
            settled: 0,
        };

        // Best first. A positive float's bits sort like the float, so the
        // whole entry is one integer: bound, level, position.
        let mut queue = BinaryHeap::with_capacity(64);
        let entry = |h: f32, level: usize, i: usize| Reverse((h.to_bits() as u64) << 32 | (level << 29 | i) as u64);
        match filter {
            // Few candidate leaves: bound them all and skip the tree.
            Filter::List(_, leaves) if !cfg!(blind) && leaves.len() <= 4 * FANOUT => {
                for part in leaves.chunks(FANOUT) {
                    let mut n = self.levels[0][0];
                    for (i, &l) in part.iter().enumerate() {
                        let (from, j) = (&self.levels[0][l as usize / FANOUT], l as usize % FANOUT);
                        n.south[i] = from.south[j];
                        n.north[i] = from.north[j];
                        n.west[i] = from.west[j];
                        n.span[i] = from.span[j];
                        n.cos[i] = from.cos[j];
                    }
                    work.nodes += 1;
                    let h = s.bounds(&n);
                    queue.extend(part.iter().zip(h).filter(|(_, h)| *h <= best.limit)
                        .map(|(&l, h)| entry(h, 0, l as usize)));
                }
            }
            _ => queue.push(entry(0.0, self.levels.len(), 0)),
        }
        while let Some(Reverse(e)) = queue.pop() {
            // Equality must continue: a tie can still win on ID.
            if f32::from_bits((e >> 32) as u32) > best.limit {
                break;
            }
            let (level, i) = ((e as usize & 0xffffffff) >> 29, e as usize & 0x1fffffff);
            if level == 0 {
                self.scan(&s, i, filter.token(), &mut best, &mut work);
                continue;
            }
            work.nodes += 1;
            let h = s.bounds(&self.levels[level - 1][i]);
            // Leaves below one child. FANOUT is 2^4.
            let size = 1usize << (4 * (level - 1));
            let first = i * FANOUT;
            let end = self.offsets.len().div_ceil(size).min(first + FANOUT);
            for c in first..end {
                let h = h[c - first];
                if h <= best.limit && (cfg!(blind) || filter.any(c * size, (c + 1) * size)) {
                    queue.push(entry(h, level - 1, c));
                }
            }
        }
        work.exact = best.pool.len();
        let mut hits: Vec<(u64, u64)> = best.pool.iter()
            // Distances are never negative, so their bits sort like the values.
            .map(|c| (s.from.distance(c.lat, c.lon).to_bits(), c.id))
            .filter(|h| f64::from_bits(h.0) <= radius)
            .collect();
        hits.sort_unstable();
        hits.truncate(best.k);
        out.extend(hits.iter().map(|h| h.1));
        work
    }
}
