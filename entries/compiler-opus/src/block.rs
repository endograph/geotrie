//! A block holds up to 256 rows. Each column picks its own encoding:
//!   coordinates  scaled decimal integers when every value round-trips, else
//!                raw double bits; either way offsets from the block minimum
//!   ids          offsets from the block minimum
//!   tokens       sorted runs, so a token filter is a slice, not a test per row
use crate::util::*;

pub const MAX_ROWS: usize = 256;
pub const HEADER: usize = 32;
const RAW: u8 = 255;

const P10: [f64; 15] =
    [1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14];

#[derive(Clone, Copy)]
pub struct Row {
    pub lat: f64,
    pub lon: f64,
    pub id: u64,
    pub tok: u32,
}

struct Column {
    codec: u8,
    width: usize,
    base: u64,
}

fn decimal(x: f64, p: f64) -> Option<i64> {
    let i = (x * p).round();
    // Dividing two exactly represented numbers rounds once, as parsing does.
    (i.abs() < 9e15 && i / p == x).then_some(i as i64)
}

/// Ablation switch: COMPILER_RAW=1 keeps every coordinate as raw double bits.
fn raw_only() -> bool {
    static RAW_ONLY: std::sync::OnceLock<bool> = std::sync::OnceLock::new();
    *RAW_ONLY.get_or_init(|| std::env::var_os("COMPILER_RAW").is_some())
}

fn plan(values: impl Iterator<Item = f64> + Clone) -> Column {
    let (mut lo, mut hi) = (u64::MAX, 0);
    for v in values.clone() {
        lo = lo.min(v.to_bits());
        hi = hi.max(v.to_bits());
    }
    let raw = Column { codec: RAW, width: width(hi - lo), base: lo };
    let mut e = if raw_only() { P10.len() } else { 0 };
    'scale: while e < P10.len() {
        let (mut lo, mut hi) = (i64::MAX, i64::MIN);
        for v in values.clone() {
            let Some(i) = decimal(v, P10[e]) else {
                e += 1;
                continue 'scale;
            };
            lo = lo.min(i);
            hi = hi.max(i);
        }
        let w = width((hi - lo) as u64);
        if w < raw.width {
            return Column { codec: e as u8, width: w, base: lo as u64 };
        }
        break;
    }
    raw
}

fn pack_column(out: &mut Vec<u8>, c: &Column, values: impl Iterator<Item = f64>) {
    pack(out, c.width, values.map(|v| {
        let v = if c.codec == RAW {
            v.to_bits()
        } else {
            decimal(v, P10[c.codec as usize]).unwrap() as u64
        };
        v.wrapping_sub(c.base)
    }));
}

/// Rows must be sorted by token. Runs are (token, end) pairs.
pub fn encode(out: &mut Vec<u8>, rows: &[Row], runs: &[(u32, u16)], tok_bytes: usize) {
    let lat = plan(rows.iter().map(|r| r.lat));
    let lon = plan(rows.iter().map(|r| r.lon));
    let id0 = rows.iter().map(|r| r.id).min().unwrap();
    let id1 = rows.iter().map(|r| r.id).max().unwrap();
    let id_w = width(id1 - id0);
    out.extend([(rows.len() - 1) as u8, (runs.len() - 1) as u8, lat.codec, lat.width as u8]);
    out.extend([lon.codec, lon.width as u8, id_w as u8, 0]);
    for base in [lat.base, lon.base, id0] {
        out.extend(base.to_le_bytes());
    }
    for r in runs {
        out.extend(&r.0.to_le_bytes()[..tok_bytes]);
    }
    if runs.len() > 1 {
        out.extend(runs.iter().map(|r| (r.1 - 1) as u8));
    }
    pack_column(out, &lat, rows.iter().map(|r| r.lat));
    pack_column(out, &lon, rows.iter().map(|r| r.lon));
    pack(out, id_w, rows.iter().map(|r| r.id - id0));
    out.resize(out.len().next_multiple_of(8), 0);
}

pub struct Block<'a> {
    b: &'a [u8],
    pub n: usize,
    pub runs: usize,
    toks: usize,
    tok_bytes: usize,
    lat: usize,
    lon: usize,
    ids: usize,
}

impl<'a> Block<'a> {
    #[inline]
    pub fn new(b: &'a [u8], at: usize, tok_bytes: usize) -> Self {
        let b = &b[at..];
        let (n, runs) = (b[0] as usize + 1, b[1] as usize + 1);
        let lat = HEADER + runs * tok_bytes + if runs > 1 { runs } else { 0 };
        let lon = lat + packed_len(b[3] as usize, n);
        let ids = lon + packed_len(b[5] as usize, n);
        Block { b, n, runs, toks: HEADER, tok_bytes, lat, lon, ids }
    }

    #[inline]
    pub fn token(&self, run: usize) -> u32 {
        let at = self.toks + run * self.tok_bytes;
        let mut v = [0; 4];
        v[..self.tok_bytes].copy_from_slice(&self.b[at..at + self.tok_bytes]);
        u32::from_le_bytes(v)
    }

    #[inline]
    pub fn end(&self, run: usize) -> usize {
        if self.runs == 1 {
            return self.n;
        }
        self.b[self.toks + self.runs * self.tok_bytes + run] as usize + 1
    }

    /// Row range carrying a token.
    #[inline]
    pub fn slice(&self, tok: u32) -> (usize, usize) {
        let (mut lo, mut hi) = (0, self.runs);
        while lo < hi {
            let mid = (lo + hi) / 2;
            if self.token(mid) < tok { lo = mid + 1 } else { hi = mid }
        }
        if lo == self.runs || self.token(lo) != tok {
            return (0, 0);
        }
        (if lo == 0 { 0 } else { self.end(lo - 1) }, self.end(lo))
    }

    /// All rows share one position.
    #[inline]
    pub fn is_point(&self) -> bool {
        self.b[3] == 0 && self.b[5] == 0
    }

    pub fn codecs(&self) -> [(u8, u8); 3] {
        [(self.b[2], self.b[3]), (self.b[4], self.b[5]), (0, self.b[6])]
    }

    #[inline]
    fn column(&self, head: usize, base: usize, at: usize, s: usize, out: &mut [f64]) {
        let mut ints = [0; MAX_ROWS];
        let ints = &mut ints[..out.len()];
        unpack_run(self.b, at, self.b[head + 1] as usize, s, ints);
        let base = u64_at(self.b, base);
        if self.b[head] == RAW {
            for (o, v) in out.iter_mut().zip(ints) {
                *o = f64::from_bits(base.wrapping_add(*v));
            }
        } else {
            let p = P10[self.b[head] as usize];
            for (o, v) in out.iter_mut().zip(ints) {
                *o = base.wrapping_add(*v) as i64 as f64 / p;
            }
        }
    }

    #[inline]
    pub fn coords(&self, s: usize, lat: &mut [f64], lon: &mut [f64]) {
        self.column(2, 8, self.lat, s, lat);
        self.column(4, 16, self.lon, s, lon);
    }

    #[inline]
    pub fn min_id(&self) -> u64 {
        u64_at(self.b, 24)
    }

    #[inline]
    pub fn id(&self, i: usize) -> u64 {
        self.min_id() + unpack(self.b, self.ids, self.b[6] as usize, i)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn round_trip(rows: &mut [Row]) -> [(u8, u8); 3] {
        rows.sort_by_key(|r| r.tok);
        let mut runs: Vec<(u32, u16)> = vec![];
        for (i, r) in rows.iter().enumerate() {
            if runs.last().is_none_or(|l| l.0 != r.tok) {
                runs.push((r.tok, 0));
            }
            runs.last_mut().unwrap().1 = i as u16 + 1;
        }
        let mut b = vec![];
        encode(&mut b, rows, &runs, 2);
        b.extend([0; 8]);
        let v = Block::new(&b, 0, 2);
        let (mut lat, mut lon) = (vec![0.0; rows.len()], vec![0.0; rows.len()]);
        v.coords(0, &mut lat, &mut lon);
        for (i, r) in rows.iter().enumerate() {
            assert_eq!((lat[i].to_bits(), lon[i].to_bits(), v.id(i)),
                       (r.lat.to_bits(), r.lon.to_bits(), r.id));
            let (s, e) = v.slice(r.tok);
            assert!(s <= i && i < e && rows[s..e].iter().all(|q| q.tok == r.tok));
        }
        assert_eq!(v.slice(60000), (0, 0));
        v.codecs()
    }

    #[test]
    fn columns_are_lossless() {
        let mut g = Rng(5);
        for n in [1, 2, 63, 256] {
            for places in [0, 1, 5, 7, 14, 99] {
                for spread in [0.0, 1e-3, 80.0] {
                    let mut rows: Vec<Row> = (0..n).map(|_| {
                        let mut coord = |mid: f64| {
                            let v = mid + (g.unit() - 0.5) * spread;
                            if places == 99 { v } else {
                                format!("{v:.places$}").parse::<f64>().unwrap() + 0.0
                            }
                        };
                        let (lat, lon) = (coord(1.0), coord(-122.4));
                        Row { lat, lon, id: g.next() | 1, tok: g.below(300) as u32 }
                    }).collect();
                    let c = round_trip(&mut rows);
                    if places <= 7 && spread == 1e-3 && n > 1 {
                        assert!(c[1].1 == 0 || c[1].0 as usize <= places, "decimal codec expected {c:?}");
                    }
                }
            }
        }
    }
}
