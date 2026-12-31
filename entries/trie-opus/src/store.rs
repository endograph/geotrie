//! One immutable file: rows sorted by address, boxes over runs of rows, postings.
//!
//! Everything about space and words is expressed in one coordinate, the row number,
//! which is a row's rank in address order. A word's posting list is therefore
//! already a spatial index, and a tree node is just a range of row numbers.
//!
//! header   magic, then the u64 fields of `Layout`
//! boxes    per level, groups of 16 children as f32 south[16] north[16] west[16] east[16]
//! blocks   per 64 rows, 36 bytes: bases for lat, lon, id, data offset, widths
//! data     per block, three bit-packed columns of 64 lanes, so a width is a word count
//! words    sorted dictionary: u32 text ends, then u32 posting ends, then text
//! dense    per frequent word: u32 word, u32 count, then bitmap and rank samples
//! sparse   remaining postings, bit-packed row numbers
use crate::code;
use crate::geo::{canonical, Boxes, FAN};
use std::collections::HashMap;
use std::io::{Error, ErrorKind, Result, Write};
use std::path::Path;

pub const BLOCK: usize = 64;
const MAGIC: &[u8; 8] = b"trieopu1";
const HEAD: usize = 8 + 8 * 11;
const META: usize = 36;
/// A bitmap word per block, a rank sample per this many blocks.
const SAMPLE: usize = 8;
const RAW: u8 = 127;
const DECIMAL: u8 = 64; // 0..64 binary places, 64.. decimal places

#[derive(Clone, Copy, Default, Debug)]
pub struct Layout {
    pub rows: usize,
    pub words: usize,
    pub frequent: usize,
    pub width: usize, // bits in a sparse posting
    pub boxes: usize,
    pub blocks: usize,
    pub data: usize,
    pub dictionary: usize,
    pub dense: usize,
    pub sparse: usize,
    pub end: usize,
}

impl Layout {
    fn fields(&self) -> [usize; 11] {
        [self.rows, self.words, self.frequent, self.width, self.boxes, self.blocks, self.data,
         self.dictionary, self.dense, self.sparse, self.end]
    }
}

pub fn bad(what: impl Into<String>) -> Error {
    Error::new(ErrorKind::InvalidData, what.into())
}

/// Nodes per level, blocks first, ending with at most FAN nodes.
pub fn levels(rows: usize) -> Vec<usize> {
    let mut out = vec![rows.div_ceil(BLOCK)];
    while out[out.len() - 1] > FAN {
        out.push(out[out.len() - 1].div_ceil(FAN));
    }
    out
}

fn bitmap_words(rows: usize) -> usize {
    rows.div_ceil(BLOCK)
}

fn dense_stride(rows: usize) -> usize {
    8 + 8 * bitmap_words(rows) + 4 * (bitmap_words(rows) / SAMPLE + 1)
}

// ---------------------------------------------------------------- building

struct Row<'a> {
    key: u64,
    id: u64,
    lat: f64,
    lon: f64,
    word: &'a [u8],
}

fn parse(line: &[u8]) -> Option<Row<'_>> {
    let mut f = line.split(|&c| c == b'\t');
    let mut text = || std::str::from_utf8(f.next()?).ok();
    let id: u64 = text()?.parse().ok()?;
    let (lat, lon): (f64, f64) = (text()?.parse().ok()?, text()?.parse().ok()?);
    let word = text()?.as_bytes();
    let fine = id > 0 && lat.abs() <= 90. && lon.abs() <= 180. && f.next().is_none()
        && !word.is_empty() && word != b"-" && word.iter().all(u8::is_ascii_graphic);
    let (lat, lon) = canonical(lat, lon);
    fine.then(|| Row { key: code::key(lat, lon), id, lat, lon, word })
}

fn read_rows(text: &[u8]) -> Result<Vec<Row<'_>>> {
    let threads = std::thread::available_parallelism().map_or(1, |n| n.get()).min(8);
    let mut parts = vec![];
    let mut rest = text;
    for left in (1..=threads).rev() {
        let mut cut = rest.len() / left;
        while cut < rest.len() && (cut == 0 || rest[cut - 1] != b'\n') {
            cut += 1;
        }
        let (part, tail) = rest.split_at(cut);
        parts.push(part);
        rest = tail;
    }
    let work = |part| -> Result<Vec<Row>> {
        <[u8]>::split(part, |&c| c == b'\n')
            .filter(|l| !l.is_empty())
            .map(|l| parse(l).ok_or_else(|| bad(format!("bad point: {}", String::from_utf8_lossy(l)))))
            .collect()
    };
    let mut rows = vec![];
    std::thread::scope(|s| {
        let jobs: Vec<_> = parts.into_iter().map(|p| s.spawn(move || work(p))).collect();
        for job in jobs {
            rows.append(&mut job.join().expect("parser thread")?);
        }
        Ok::<_, Error>(())
    })?;
    Ok(rows)
}

/// Pack 64 lanes of `width` bits into `width` little-endian words.
fn pack(lanes: &[u64], width: usize, out: &mut Vec<u8>) {
    let mut words = vec![0u64; (lanes.len() * width).div_ceil(64)];
    for (i, &v) in lanes.iter().enumerate() {
        let bit = i * width;
        let wide = (v as u128) << (bit % 64);
        if width > 0 {
            words[bit / 64] |= wide as u64;
        }
        if (wide >> 64) != 0 {
            words[bit / 64 + 1] |= (wide >> 64) as u64;
        }
    }
    out.extend(words.iter().flat_map(|w| w.to_le_bytes()));
}

fn bits(max: u64) -> usize {
    64 - max.leading_zeros() as usize
}

/// Lossless integer form of a column: the cheapest of decimal places, binary
/// places, or raw doubles that reproduces every value exactly.
fn quantise(values: &[f64]) -> (u8, i64, usize, Vec<u64>) {
    let mut best: Option<(u8, i64, usize, Vec<u64>)> = None;
    let mut offer = |scale: u8, ints: Vec<i64>| {
        let base = *ints.iter().min().unwrap();
        let lanes: Vec<u64> = ints.iter().map(|v| v.wrapping_sub(base) as u64).collect();
        let width = bits(*lanes.iter().max().unwrap());
        if best.as_ref().is_none_or(|b| width < b.2) {
            best = Some((scale, base, width, lanes));
        }
    };
    let fits = |scale: u8| -> Option<Vec<i64>> {
        values.iter().map(|&v| {
            let q = (v * power(scale)).round();
            (q.abs() < 9e15 || scale < DECIMAL && q.abs() < 9e18).then_some(())?;
            (restore(scale, q as i64) == v).then_some(q as i64)
        }).collect()
    };
    if let Some((scale, ints)) = (DECIMAL..DECIMAL + 16).find_map(|s| Some((s, fits(s)?))) {
        offer(scale, ints);
    }
    if let Some((scale, ints)) = (30..DECIMAL).find_map(|s| Some((s, fits(s)?))) {
        offer(scale, ints);
    }
    offer(RAW, values.iter().map(|v| v.to_bits() as i64).collect());
    best.unwrap()
}

fn power(scale: u8) -> f64 {
    const TENS: [f64; 16] = [1., 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15];
    if scale < DECIMAL { (1u64 << scale) as f64 } else { TENS[(scale - DECIMAL) as usize & 15] }
}

#[inline(always)]
fn restore(scale: u8, q: i64) -> f64 {
    if scale == RAW { f64::from_bits(q as u64) } else { q as f64 / power(scale) }
}

fn outward(b: [f64; 4]) -> [f32; 4] {
    let down = |v: f64| { let f = v as f32; if f as f64 > v { f.next_down() } else { f } };
    let up = |v: f64| { let f = v as f32; if (f as f64) < v { f.next_up() } else { f } };
    [down(b[0]), up(b[1]), down(b[2]), up(b[3])]
}

/// Controls for the ablations in the README. The default is the real thing.
#[derive(Default, Clone, Copy)]
pub struct Options {
    /// Derive boxes from first and last address only, as if none were stored.
    pub address_boxes: bool,
    /// Sort by a plain Hilbert curve on (lat, lon) instead of by address.
    pub hilbert: bool,
}

fn hilbert(lat: f64, lon: f64) -> u64 {
    let scale = (1u64 << 31) as f64;
    let mut x = ((lon + 180.) / 360. * scale) as u64;
    let mut y = ((lat + 90.) / 180. * (scale - 1.)) as u64;
    let mut d = 0;
    for i in (0..31).rev() {
        let (rx, ry) = (x >> i & 1, y >> i & 1);
        d = d << 2 | (3 * rx) ^ ry;
        if ry == 0 {
            if rx == 1 {
                (x, y) = (!x & 0x7fffffff, !y & 0x7fffffff);
            }
            (x, y) = (y, x);
        }
    }
    d
}

pub fn build(source: &Path, target: &Path, options: Options) -> Result<()> {
    let text = std::fs::read(source)?;
    let mut rows = read_rows(&text)?;
    if rows.len() > u32::MAX as usize {
        return Err(bad("more than 2^32-1 points"));
    }
    let mut ids: Vec<u64> = rows.iter().map(|r| r.id).collect();
    ids.sort_unstable();
    if let Some(w) = ids.windows(2).find(|w| w[0] == w[1]) {
        return Err(bad(format!("duplicate id {}", w[0])));
    }
    drop(ids);
    if options.hilbert {
        rows.iter_mut().for_each(|r| r.key = hilbert(r.lat, r.lon));
    }
    let order = |r: &Row| (r.key, r.lat.to_bits(), r.lon.to_bits(), r.id);
    rows.sort_unstable_by_key(order);

    let mut at = Layout { rows: rows.len(), boxes: HEAD, ..Layout::default() };
    let mut out = vec![0; HEAD];

    // Boxes, bottom up.
    let mut level: Vec<[f32; 4]> = rows.chunks(BLOCK).map(|c| {
        outward(if options.address_boxes {
            code::cover(c[0].key, c[c.len() - 1].key)
        } else {
            c.iter().fold([90., -90., 180., -180.], |b, r| {
                [b[0].min(r.lat), b[1].max(r.lat), b[2].min(r.lon), b[3].max(r.lon)]
            })
        })
    }).collect();
    loop {
        for group in level.chunks(FAN) {
            for side in 0..4 {
                for i in 0..FAN {
                    out.extend(group.get(i).map_or(0., |b| b[side]).to_le_bytes());
                }
            }
        }
        if level.len() <= FAN {
            break;
        }
        level = level.chunks(FAN).map(|g| {
            g.iter().fold([90f32, -90., 180., -180.], |a, b| {
                [a[0].min(b[0]), a[1].max(b[1]), a[2].min(b[2]), a[3].max(b[3])]
            })
        }).collect();
    }

    // Columns.
    at.blocks = out.len();
    let mut data = vec![];
    for chunk in rows.chunks(BLOCK) {
        let column = |f: fn(&Row) -> f64| quantise(&chunk.iter().map(f).collect::<Vec<_>>());
        let (lat, lon) = (column(|r| r.lat), column(|r| r.lon));
        let base = chunk.iter().map(|r| r.id).min().unwrap();
        let ids: Vec<u64> = chunk.iter().map(|r| r.id - base).collect();
        let width = bits(*ids.iter().max().unwrap());
        out.extend(lat.1.to_le_bytes());
        out.extend(lon.1.to_le_bytes());
        out.extend(base.to_le_bytes());
        // Offset in words: 40 bits address 8 TB of columns.
        let start = data.len() as u64 / 8;
        out.extend(&start.to_le_bytes()[..5]);
        out.extend([lat.2 as u8, lon.2 as u8, width as u8, lat.0, lon.0, 0, 0]);
        for (lanes, width) in [(&lat.3, lat.2), (&lon.3, lon.2), (&ids, width)] {
            let mut lanes = lanes.clone();
            lanes.resize(BLOCK, 0);
            pack(&lanes, width, &mut data);
        }
    }
    at.data = out.len();
    out.append(&mut data);

    // Words. Counting sort keeps every posting list in address order.
    let mut names: HashMap<&[u8], u32> = HashMap::new();
    let mut tags: Vec<u32> = rows.iter().map(|r| {
        let next = names.len() as u32;
        *names.entry(r.word).or_insert(next)
    }).collect();
    let mut words: Vec<(&[u8], u32)> = names.into_iter().collect();
    words.sort_unstable();
    let mut rank = vec![0u32; words.len()];
    words.iter().enumerate().for_each(|(i, w)| rank[w.1 as usize] = i as u32);
    let mut count = vec![0usize; words.len()];
    for t in &mut tags {
        *t = rank[*t as usize];
        count[*t as usize] += 1;
    }
    at.words = words.len();
    at.width = bits(rows.len().saturating_sub(1) as u64);
    let dense: Vec<bool> = count.iter().map(|&c| c * at.width > 8 * dense_stride(rows.len())).collect();
    at.dictionary = out.len();
    let mut end = 0u32;
    for (w, _) in &words {
        end = end.checked_add(w.len() as u32).ok_or_else(|| bad("dictionary over 4 GB"))?;
        out.extend(end.to_le_bytes());
    }
    let mut next = vec![0usize; words.len()];
    let mut total = 0;
    for w in 0..words.len() {
        next[w] = total;
        total += if dense[w] { 0 } else { count[w] };
        out.extend((total as u32).to_le_bytes());
    }
    words.iter().for_each(|w| out.extend(w.0));

    at.dense = out.len();
    let mut maps: HashMap<u32, Vec<u64>> = HashMap::new();
    let mut lists = vec![0u64; total];
    for (row, &t) in tags.iter().enumerate() {
        if dense[t as usize] {
            maps.entry(t).or_insert_with(|| vec![0; bitmap_words(rows.len())])[row / 64] |= 1 << (row % 64);
        } else {
            lists[next[t as usize]] = row as u64;
            next[t as usize] += 1;
        }
    }
    let mut maps: Vec<_> = maps.into_iter().collect();
    maps.sort_unstable();
    at.frequent = maps.len();
    for (t, map) in maps {
        out.extend(t.to_le_bytes());
        out.extend((count[t as usize] as u32).to_le_bytes());
        out.extend(map.iter().flat_map(|w| w.to_le_bytes()));
        let mut seen = 0u32;
        for i in 0..=map.len() / SAMPLE {
            out.extend(seen.to_le_bytes());
            seen += map.iter().skip(i * SAMPLE).take(SAMPLE).map(|w| w.count_ones()).sum::<u32>();
        }
    }
    at.sparse = out.len();
    pack(&lists, at.width, &mut out);
    at.end = out.len();

    out[..8].copy_from_slice(MAGIC);
    for (i, v) in at.fields().into_iter().enumerate() {
        out[8 + 8 * i..16 + 8 * i].copy_from_slice(&(v as u64).to_le_bytes());
    }
    // Rename into place, so a reader never sees half an index.
    let mut part = target.as_os_str().to_owned();
    part.push(format!(".{}.tmp", std::process::id()));
    let done = std::fs::File::create(&part)
        .and_then(|mut f| { f.write_all(&out)?; f.sync_all() })
        .and_then(|_| std::fs::rename(&part, target));
    if done.is_err() {
        let _ = std::fs::remove_file(&part);
    }
    done
}

// ---------------------------------------------------------------- reading

#[derive(Clone, Copy)]
pub enum Filter {
    Any,
    /// Range of positions in the sparse postings.
    List(usize, usize),
    /// Byte offset of the bitmap.
    Map(usize),
}

pub struct Store<'a> {
    bytes: &'a [u8],
    pub at: Layout,
    /// (first byte, nodes), blocks first
    pub levels: Vec<(usize, usize)>,
}

#[derive(Clone, Copy)]
struct Column {
    start: usize,
    width: usize,
    base: i64,
    scale: u8,
}

impl<'a> Store<'a> {
    pub fn open(bytes: &'a [u8]) -> Result<Self> {
        if bytes.len() < HEAD || &bytes[..8] != MAGIC {
            return Err(bad("not a trie-opus index"));
        }
        let f = |i: usize| u64::from_le_bytes(bytes[8 + 8 * i..16 + 8 * i].try_into().unwrap()) as usize;
        let at = Layout {
            rows: f(0), words: f(1), frequent: f(2), width: f(3), boxes: f(4), blocks: f(5), data: f(6),
            dictionary: f(7), dense: f(8), sparse: f(9), end: f(10),
        };
        if at.end != bytes.len() || at.rows > u32::MAX as usize || at.width > 32 {
            return Err(bad("truncated or damaged index"));
        }
        let mut start = at.boxes;
        let levels: Vec<_> = levels(at.rows).into_iter().map(|n| {
            let here = (start, n);
            start += n.div_ceil(FAN) * size_of::<Boxes>();
            here
        }).collect();
        if start > at.blocks || at.blocks + at.rows.div_ceil(BLOCK) * META > at.data {
            return Err(bad("damaged index"));
        }
        Ok(Store { bytes, at, levels })
    }

    #[inline(always)]
    fn u64(&self, at: usize) -> u64 {
        u64::from_le_bytes(self.bytes[at..at + 8].try_into().unwrap())
    }

    #[inline(always)]
    fn u32(&self, at: usize) -> u32 {
        u32::from_le_bytes(self.bytes[at..at + 4].try_into().unwrap())
    }

    pub fn boxes(&self, level: usize, group: usize) -> Boxes {
        let start = self.levels[level].0 + group * size_of::<Boxes>();
        let raw = &self.bytes[start..start + size_of::<Boxes>()];
        let mut out = [[0.; FAN]; 4];
        for (v, b) in out.as_flattened_mut().iter_mut().zip(raw.chunks_exact(4)) {
            *v = f32::from_le_bytes(b.try_into().unwrap());
        }
        out
    }

    /// Lane `i` of a packed run of `width` bits per lane starting at byte `start`.
    #[inline(always)]
    fn lane(&self, start: usize, width: usize, i: usize) -> u64 {
        if width == 0 {
            return 0;
        }
        let bit = i * width;
        let at = start + bit / 64 * 8;
        let shift = bit % 64;
        let mut v = self.u64(at) >> shift;
        if shift + width > 64 {
            v |= self.u64(at + 8) << (64 - shift);
        }
        v & (!0 >> (64 - width))
    }

    fn columns(&self, block: usize) -> [Column; 3] {
        let at = self.at.blocks + block * META;
        let m = &self.bytes[at..at + META];
        let base = |i: usize| i64::from_le_bytes(m[8 * i..8 * i + 8].try_into().unwrap());
        let word = u64::from_le_bytes(m[24..32].try_into().unwrap()) & 0xff_ffff_ffff;
        let mut start = self.at.data + word as usize * 8;
        let mut next = |i: usize, scale: u8| {
            let c = Column { start, width: m[29 + i] as usize, base: base(i), scale };
            start += c.width * 8;
            c
        };
        [next(0, m[32]), next(1, m[33]), next(2, 0)]
    }

    fn unpack(&self, c: Column, out: &mut [f64; BLOCK]) {
        if c.scale == RAW {
            for (i, v) in out.iter_mut().enumerate() {
                *v = f64::from_bits(self.lane(c.start, c.width, i).wrapping_add(c.base as u64));
            }
            return;
        }
        let by = power(c.scale);
        let mut ints = [0i64; BLOCK];
        for (i, v) in ints.iter_mut().enumerate() {
            *v = (self.lane(c.start, c.width, i) as i64).wrapping_add(c.base);
        }
        for (v, q) in out.iter_mut().zip(ints) {
            *v = q as f64 / by;
        }
    }

    /// Coordinates of all 64 lanes. Lanes past the last row are padding.
    pub fn block(&self, block: usize, lat: &mut [f64; BLOCK], lon: &mut [f64; BLOCK]) {
        let [a, b, _] = self.columns(block);
        self.unpack(a, lat);
        self.unpack(b, lon);
    }

    pub fn point(&self, row: usize) -> (f64, f64) {
        let [a, b, _] = self.columns(row / BLOCK);
        let get = |c: Column| {
            restore(c.scale, (self.lane(c.start, c.width, row % BLOCK) as i64).wrapping_add(c.base))
        };
        (get(a), get(b))
    }

    pub fn id(&self, row: usize) -> u64 {
        let c = self.columns(row / BLOCK)[2];
        self.lane(c.start, c.width, row % BLOCK) + c.base as u64
    }

    /// None when no row carries the word.
    pub fn filter(&self, word: &[u8]) -> Option<Filter> {
        if word == b"-" {
            return Some(Filter::Any);
        }
        let (ends, posts) = (self.at.dictionary, self.at.dictionary + 4 * self.at.words);
        let text = posts + 4 * self.at.words;
        let end = |table: usize, i: usize| if i == 0 { 0 } else { self.u32(table + 4 * i - 4) as usize };
        let name = |i: usize| &self.bytes[text + end(ends, i)..text + end(ends, i + 1)];
        let i = lower(0, self.at.words, |i| name(i) < word);
        if i == self.at.words || name(i) != word {
            return None;
        }
        let (from, to) = (end(posts, i), end(posts, i + 1));
        if from < to {
            return Some(Filter::List(from, to));
        }
        let entry = |j: usize| self.at.dense + j * dense_stride(self.at.rows);
        let j = lower(0, self.at.frequent, |j| (self.u32(entry(j)) as usize) < i);
        let full = self.u32(entry(j) + 4) as usize == self.at.rows;
        Some(if full { Filter::Any } else { Filter::Map(entry(j) + 8) })
    }

    pub fn posting(&self, i: usize) -> usize {
        self.lane(self.at.sparse, self.at.width, i) as usize
    }

    /// Restrict a filter to rows [from, to), which start and end on blocks.
    pub fn within(&self, filter: Filter, from: usize, to: usize) -> Option<Filter> {
        match filter {
            Filter::Any => Some(filter),
            Filter::List(a, b) => {
                let a = lower(a, b, |i| self.posting(i) < from);
                let b = lower(a, b, |i| self.posting(i) < to);
                (a < b).then_some(Filter::List(a, b))
            }
            Filter::Map(map) => {
                let (a, b) = (from / BLOCK, to.min(self.at.rows).div_ceil(BLOCK));
                let some = if a % SAMPLE == 0 {
                    let rank = |i: usize| self.u32(map + 8 * bitmap_words(self.at.rows) + 4 * i);
                    let whole = b / SAMPLE;
                    rank(a / SAMPLE) < rank(whole) || (whole * SAMPLE..b).any(|w| self.mask(map, w) != 0)
                } else {
                    (a..b).any(|w| self.mask(map, w) != 0)
                };
                some.then_some(filter)
            }
        }
    }

    pub fn mask(&self, map: usize, block: usize) -> u64 {
        self.u64(map + 8 * block)
    }

    /// Rows whose address starts with `code`, found by binary search on addresses.
    pub fn prefix(&self, code: &str) -> Option<(usize, usize)> {
        let (lo, hi) = code::interval(code)?;
        let below = |k: u64| lower(0, self.at.rows, |i| {
            let (lat, lon) = self.point(i);
            code::key(lat, lon) < k
        });
        Some((below(lo), below(hi)))
    }

    pub fn anatomy(&self) -> Vec<(&'static str, usize)> {
        let a = &self.at;
        vec![("header", a.boxes), ("boxes", a.blocks - a.boxes), ("block meta", a.data - a.blocks),
             ("columns", a.dictionary - a.data), ("dictionary", a.dense - a.dictionary),
             ("bitmaps", a.sparse - a.dense), ("postings", a.end - a.sparse)]
    }
}

/// First index in [lo, hi) where `less` stops holding.
fn lower(mut lo: usize, mut hi: usize, less: impl Fn(usize) -> bool) -> usize {
    while lo < hi {
        let mid = lo + (hi - lo) / 2;
        if less(mid) { lo = mid + 1 } else { hi = mid }
    }
    lo
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::code::tests::Rng;

    #[test]
    fn columns_are_lossless() {
        let mut g = Rng(3);
        let cases: Vec<Vec<f64>> = vec![
            (0..64).map(|_| g.lon()).collect(),
            (0..64).map(|_| 37.77 + g.signed() * 1e-3).collect(),
            (0..64).map(|_| (g.lon() * 1e5).round() / 1e5).collect(),
            vec![5e-324, 180., -1e-300, 0., 1e-17],
            vec![0.],
            vec![-180.; 64],
        ];
        for values in cases {
            let (scale, base, width, lanes) = quantise(&values);
            for (v, l) in values.iter().zip(lanes) {
                assert!(bits(l) <= width);
                assert_eq!(restore(scale, (l as i64).wrapping_add(base)).to_bits(), v.to_bits());
            }
        }
        assert!(quantise(&[37.77, 37.78]).2 <= 1);
        assert!(quantise(&(0..64).map(|_| 37.77 + g.signed() * 1e-3).collect::<Vec<_>>()).2 < 40);
    }
}
