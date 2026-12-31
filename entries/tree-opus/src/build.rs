//! Records -> partition -> file. The tree is free to cut either axis at every
//! step. Positions in the file follow from the cuts, never the reverse.
use crate::bits;
use crate::geo::{canon, valid, RAD};
use crate::tree::{Header, FANOUT, LEAF, MAGIC, UNIT};
use std::collections::HashMap;
use std::fs::File;
use std::io::{BufRead, BufReader, BufWriter, Error, ErrorKind, Result, Write};

#[derive(Clone, Copy)]
pub struct Row {
    lat: f64,
    lon: f64,
    id: u64,
    token: u32,
}

fn bad(line: usize, what: &str) -> Error {
    Error::new(ErrorKind::InvalidData, format!("line {line}: {what}"))
}

fn read(path: &str) -> Result<(Vec<Row>, Vec<String>)> {
    let mut input = BufReader::with_capacity(1 << 20, File::open(path)?);
    let (mut rows, mut names) = (vec![], HashMap::<String, u32>::new());
    let (mut line, mut n) = (String::new(), 0);
    while { line.clear(); input.read_line(&mut line)? > 0 } {
        n += 1;
        let text = line.trim_end_matches(['\n', '\r']);
        if text.is_empty() {
            continue;
        }
        let mut f = text.split('\t');
        let (Some(id), Some(lat), Some(lon), Some(token), None) =
            (f.next(), f.next(), f.next(), f.next(), f.next()) else {
            return Err(bad(n, "expected four tab-separated fields"));
        };
        let id = id.parse().ok().filter(|i| *i > 0).ok_or_else(|| bad(n, "bad id"))?;
        let lat = lat.parse().map_err(|_| bad(n, "bad latitude"))?;
        let lon = lon.parse().map_err(|_| bad(n, "bad longitude"))?;
        if !valid(lat, lon) {
            return Err(bad(n, "coordinates out of range"));
        }
        if token.is_empty() || token == "-" {
            return Err(bad(n, "bad token"));
        }
        let (lat, lon) = canon(lat, lon);
        let token = match names.get(token) {
            Some(&t) => t,
            None => {
                let t = names.len() as u32;
                names.insert(token.to_string(), t);
                t
            }
        };
        rows.push(Row { lat, lon, id, token });
    }

    // Number tokens alphabetically so lookup is a binary search.
    let mut sorted: Vec<(String, u32)> = names.into_iter().collect();
    sorted.sort_unstable();
    let mut renumber = vec![0; sorted.len()];
    for (new, (_, old)) in sorted.iter().enumerate() {
        renumber[*old as usize] = new as u32;
    }
    for r in &mut rows {
        r.token = renumber[r.token as usize];
    }
    let mut ids: Vec<u64> = rows.iter().map(|r| r.id).collect();
    ids.sort_unstable();
    if let Some(w) = ids.windows(2).find(|w| w[0] == w[1]) {
        return Err(Error::new(ErrorKind::InvalidData, format!("duplicate id {}", w[0])));
    }
    Ok((rows, sorted.into_iter().map(|s| s.0).collect()))
}

/// Half perimeter on the ground, in degrees.
#[cfg(not(hilbert))]
fn margin(rows: &[Row]) -> f64 {
    let (mut a, mut b, mut c, mut d) = (90f64, -90f64, 180f64, -180f64);
    for r in rows {
        a = a.min(r.lat);
        b = b.max(r.lat);
        c = c.min(r.lon);
        d = d.max(r.lon);
    }
    b - a + (d - c) * ((a + b) / 2.0 * RAD).cos()
}

/// Ablation: rank rows along a Hilbert curve, then fill leaves in that order.
/// Reader, format, leaf size and fanout stay the same.
#[cfg(hilbert)]
fn partition(rows: &mut [Row], _: usize, _: usize) {
    let key = |r: &Row| {
        let mut x = ((r.lon + 180.0) * UNIT) as u64 as u32;
        let mut y = ((r.lat + 90.0) * UNIT) as u64 as u32;
        let mut d = 0u64;
        for i in (0..32).rev() {
            let (rx, ry) = (x >> i & 1, y >> i & 1);
            d = d << 2 | ((3 * rx) ^ ry) as u64;
            if ry == 0 {
                if rx == 1 {
                    (x, y) = (!x, !y);
                }
                (x, y) = (y, x);
            }
        }
        d
    };
    rows.sort_by_cached_key(|r| (key(r), r.id));
    rows.chunks_mut(LEAF).for_each(|l| l.sort_unstable_by_key(|r| (r.token, r.id)));
}

/// Cut so every subtree except the last is full. Take whichever axis leaves
/// the two halves with less total perimeter.
#[cfg(not(hilbert))]
fn partition(rows: &mut [Row], unit: usize, threads: usize) {
    if rows.len() <= LEAF {
        // Token is the last dimension: a filter reads one slice of a leaf.
        rows.sort_unstable_by_key(|r| (r.token, r.id));
        return;
    }
    let mut unit = unit;
    while unit >= rows.len() {
        unit /= FANOUT;
    }
    let cut = rows.len().div_ceil(unit).div_ceil(2) * unit;
    let by_lat = |a: &Row, b: &Row| a.lat.total_cmp(&b.lat).then(a.id.cmp(&b.id));
    let by_lon = |a: &Row, b: &Row| a.lon.total_cmp(&b.lon).then(a.id.cmp(&b.id));
    rows.select_nth_unstable_by(cut, by_lat);
    let lat = margin(&rows[..cut]) + margin(&rows[cut..]);
    rows.select_nth_unstable_by(cut, by_lon);
    if lat <= margin(&rows[..cut]) + margin(&rows[cut..]) || cfg!(one_axis) {
        rows.select_nth_unstable_by(cut, by_lat);
    }
    let (a, b) = rows.split_at_mut(cut);
    if threads > 1 {
        std::thread::scope(|s| {
            s.spawn(|| partition(a, unit, threads / 2));
            partition(b, unit, threads / 2);
        });
    } else {
        partition(a, unit, 1);
        partition(b, unit, 1);
    }
}

/// Bounds in file units, rounded outwards.
#[derive(Clone, Copy)]
struct Bound {
    south: i32,
    north: i32,
    west: i64,
    east: i64,
    cos: f32,
}

impl Bound {
    const NONE: Bound =
        Bound { south: i32::MAX, north: i32::MIN, west: i64::MAX, east: i64::MIN, cos: 1.0 };

    fn of(rows: &[Row]) -> Bound {
        let mut b = Bound::NONE;
        for r in rows {
            b.south = b.south.min((r.lat * UNIT).floor() as i32);
            b.north = b.north.max((r.lat * UNIT).ceil() as i32);
            b.west = b.west.min((r.lon * UNIT).floor() as i64);
            b.east = b.east.max((r.lon * UNIT).ceil() as i64);
            // Rounded down. Never negative.
            b.cos = b.cos.min(((r.lat * RAD).cos() * (1.0 - 1e-6)) as f32);
        }
        b
    }

    fn join(all: &[Bound]) -> Bound {
        all.iter().fold(Bound::NONE, |a, b| Bound {
            south: a.south.min(b.south),
            north: a.north.max(b.north),
            west: a.west.min(b.west),
            east: a.east.max(b.east),
            cos: a.cos.min(b.cos),
        })
    }
}

/// A box touching both sides of the date line spans 2^32 units, one more than
/// fits. The reader's two units of slack cover the one given up here.
fn span(b: Bound) -> u32 {
    u32::try_from(b.east - b.west).unwrap_or(u32::MAX)
}

fn leaf(rows: &[Row], out: &mut Vec<u8>, token_bytes: usize) {
    let lat = bits::fit(&rows.iter().map(|r| r.lat).collect::<Vec<_>>());
    let lon = bits::fit(&rows.iter().map(|r| r.lon).collect::<Vec<_>>());
    let low = rows.iter().map(|r| r.id).min().unwrap();
    let high = rows.iter().map(|r| r.id).max().unwrap();
    let ids = bits::width(high - low);
    let groups: Vec<_> = rows.chunk_by(|a, b| a.token == b.token).collect();
    out.extend([rows.len() as u8, groups.len() as u8, lat.mode, lat.width, lon.mode, lon.width, ids, 0]);
    out.extend(lat.base.to_le_bytes());
    out.extend(lon.base.to_le_bytes());
    out.extend(low.to_le_bytes());
    for g in &groups {
        out.extend(&g[0].token.to_le_bytes()[..token_bytes]);
    }
    let mut end = 0;
    for g in &groups {
        end += g.len();
        out.push(end as u8);
    }
    for c in [&lat, &lon] {
        bits::put(out, c.width, c.ints.iter().map(|i| i.wrapping_sub(c.base) as u64));
    }
    bits::put(out, ids, rows.iter().map(|r| r.id - low));
}

fn align(out: &mut Vec<u8>) {
    out.resize(out.len().next_multiple_of(8), 0);
}

pub fn build(points: &str, index: &str) -> Result<()> {
    let (mut rows, names) = read(points)?;
    let mut unit = LEAF;
    while unit < rows.len() {
        unit *= FANOUT;
    }
    let threads = std::thread::available_parallelism().map_or(1, |n| n.get().min(8));
    partition(&mut rows, unit, threads.next_power_of_two());

    let leaves = rows.len().div_ceil(LEAF);
    let mut head = Header {
        magic: MAGIC, rows: rows.len() as u64, leaves: leaves as u64, tokens: names.len() as u64,
        ..Default::default()
    };
    head.token_bytes = match names.len() { 0..=256 => 1, 257..=65536 => 2, _ => 4 };

    let mut out = vec![0; std::mem::size_of::<Header>()];
    let mut level: Vec<Bound> = rows.chunks(LEAF).map(Bound::of).collect();
    while !level.is_empty() {
        head.level[head.levels as usize] = out.len() as u64;
        head.levels += 1;
        // Each node is one contiguous block of its children's bounds by field.
        for node in level.chunks(FANOUT) {
            let pad = |i: usize| *node.get(i).unwrap_or(&Bound { west: 0, east: 0, ..Bound::NONE });
            (0..FANOUT).for_each(|i| out.extend(pad(i).south.to_le_bytes()));
            (0..FANOUT).for_each(|i| out.extend(pad(i).north.to_le_bytes()));
            (0..FANOUT).for_each(|i| out.extend((pad(i).west as u32).to_le_bytes()));
            (0..FANOUT).for_each(|i| out.extend(span(pad(i)).to_le_bytes()));
            (0..FANOUT).for_each(|i| out.extend(pad(i).cos.to_le_bytes()));
        }
        if level.len() == 1 {
            break;
        }
        level = level.chunks(FANOUT).map(Bound::join).collect();
    }

    // For each token, the leaves holding it: a sorted list or a bitmap.
    let mut lists: Vec<Vec<u32>> = vec![vec![]; names.len()];
    for (i, l) in rows.chunks(LEAF).enumerate() {
        for g in l.chunk_by(|a, b| a.token == b.token) {
            lists[g[0].token as usize].push(i as u32);
        }
    }
    head.names = out.len() as u64;
    let mut at = 0u32;
    for n in names.iter().map(|n| n.len() as u32).chain([0]) {
        out.extend(at.to_le_bytes());
        at = at.checked_add(n).ok_or_else(|| bad(0, "token dictionary exceeds 4 GiB"))?;
    }
    names.iter().for_each(|n| out.extend(n.as_bytes()));
    align(&mut out);
    head.lists = out.len() as u64;
    // Directory in words: (start, length), length 0 marking a bitmap.
    let words = leaves.div_ceil(32);
    let mut at = 0u32;
    for l in &lists {
        let dense = l.len() > words;
        out.extend(at.to_le_bytes());
        out.extend((if dense { 0 } else { l.len() as u32 }).to_le_bytes());
        at = at.checked_add(l.len().min(words) as u32).ok_or_else(|| bad(0, "too many token entries"))?;
    }
    for l in lists {
        if l.len() > words {
            let mut map = vec![0u32; words];
            l.iter().for_each(|i| map[*i as usize / 32] |= 1 << (i % 32));
            map.iter().for_each(|w| out.extend(w.to_le_bytes()));
        } else {
            l.iter().for_each(|i| out.extend(i.to_le_bytes()));
        }
    }
    align(&mut out);

    head.offsets = out.len() as u64;
    let directory = out.len();
    out.resize(directory + leaves * 4, 0);
    align(&mut out);
    head.leaf = out.len() as u64;
    let mut place = Vec::with_capacity(leaves);

    // Publish by rename so a reader never maps half a file.
    let tmp = format!("{index}.tmp.{}", std::process::id());
    let mut write = || -> Result<()> {
        // Leaf data can dwarf the directory, so stream it into place after a gap.
        use std::io::{Seek, SeekFrom};
        let mut file = File::create(&tmp)?;
        file.seek(SeekFrom::Start(out.len() as u64))?;
        let mut w = BufWriter::with_capacity(1 << 20, &mut file);
        let (mut at, mut buf) = (0u64, vec![]);
        for l in rows.chunks(LEAF) {
            place.push(u32::try_from(at / 4).map_err(|_| bad(0, "leaf data exceeds 16 GiB"))?);
            buf.clear();
            leaf(l, &mut buf, head.token_bytes as usize);
            buf.resize(buf.len().next_multiple_of(4), 0);
            w.write_all(&buf)?;
            at += buf.len() as u64;
        }
        w.write_all(&[0; 8])?;
        w.flush()?;
        drop(w);
        head.size = out.len() as u64 + at + 8;
        for (i, p) in place.iter().enumerate() {
            out[directory + i * 4..][..4].copy_from_slice(&p.to_le_bytes());
        }
        out[..std::mem::size_of::<Header>()].copy_from_slice(head.bytes());
        file.seek(SeekFrom::Start(0))?;
        file.write_all(&out)?;
        file.sync_all()?;
        std::fs::rename(&tmp, index)
    };
    write().inspect_err(|_| drop(std::fs::remove_file(&tmp)))
}
