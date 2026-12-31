//! The compiler. Split the planet into regions of a few thousand rows, lay out
//! each region several ways, replay probe searches against every candidate and
//! keep the cheapest. Then link the regions into one tree and one file.
use crate::block::{self, Row};
use crate::geo::*;
use crate::util::*;
use std::collections::HashMap;
use std::io::{BufRead, BufReader, Write};
use std::sync::Mutex;

pub const MAGIC: &[u8; 8] = b"GEOCOMP1";
pub const HEADER: usize = 128;
pub const FANOUT: usize = 16;
/// Tokens in more blocks than this are found through tree masks if a mask bit
/// is free. Everything else gets a list of blocks.
pub const LONG_LIST: usize = 128;
pub const BLOCK_REF: u32 = 1 << 31;
const REGION: usize = 16384;

/// Cost model in nanoseconds, fitted once on an Apple M4 with `bench`. It only
/// ranks layouts. A wrong constant can cost speed but never correctness.
const NS_BLOCK: f64 = 131.0;
const NS_ROW: f64 = 3.0;
const NS_NODE: f64 = 106.0;
const NS_SEARCH: f64 = 231.0;
/// The fit is off by up to 11% for nine workloads in ten. Leave the default,
/// mixed-64, only for a predicted gain the model can actually resolve.
const RESOLUTION: f64 = 0.9;
/// Exchange rate between file size and time.
const NS_PER_BYTE_PER_ROW: f64 = 50.0;

type Res<T> = Result<T, String>;

/// How a region groups its rows before each group is split by location.
#[derive(Clone, Copy, PartialEq, Debug)]
pub enum Grouping {
    /// One spatial tree holding every token.
    Mixed,
    /// The most common token alone, the rest together.
    Head,
    /// Common tokens together, each uncommon one alone.
    PeelRare,
    /// Every token alone.
    Isolate,
}
use Grouping::*;

const GROUPINGS: [Grouping; 4] = [Mixed, Head, PeelRare, Isolate];
const LEAVES: [usize; 3] = [64, 128, 256];

#[derive(Default)]
struct Tree {
    leaves: usize,
    block: usize,
    kids: Vec<Tree>,
}

impl Tree {
    fn leaf(block: usize) -> Self {
        Tree { leaves: 1, block, kids: vec![] }
    }

    fn join(mut kids: Vec<Tree>) -> Self {
        if kids.len() == 1 {
            return kids.pop().unwrap();
        }
        Tree { leaves: kids.iter().map(|k| k.leaves).sum(), block: 0, kids }
    }

    fn shift(&mut self, by: usize) {
        self.block += by;
        self.kids.iter_mut().for_each(|k| k.shift(by));
    }
}

struct Leaf {
    rect: Rect,
    /// Byte offset in the region, later in the block section.
    at: usize,
    rows: std::ops::Range<usize>,
    runs: Vec<(u32, u16)>,
}

struct Layout {
    grouping: Grouping,
    leaf: usize,
    rows: Vec<Row>,
    leaves: Vec<Leaf>,
    bytes: Vec<u8>,
    tree: Tree,
}

/// Halve along the longer side until pieces fit, keeping all but one full.
fn split(rows: &mut [Row], base: usize, leaf: usize, emit: &mut dyn FnMut(&mut [Row], usize) -> usize) -> Tree {
    if rows.len() <= leaf {
        return Tree::leaf(emit(rows, base));
    }
    let (mut lo, mut hi) = ([f64::INFINITY; 2], [f64::NEG_INFINITY; 2]);
    for r in rows.iter() {
        for (i, v) in [r.lat, r.lon].into_iter().enumerate() {
            lo[i] = lo[i].min(v);
            hi[i] = hi[i].max(v);
        }
    }
    let shrink = ((lo[0] + hi[0]) / 2.0).to_radians().cos();
    let by_lat = hi[0] - lo[0] > (hi[1] - lo[1]) * shrink;
    let mid = rows.len().div_ceil(leaf) / 2 * leaf;
    rows.select_nth_unstable_by(mid, |a, b| {
        let (p, q) = if by_lat { ((a.lat, a.lon), (b.lat, b.lon)) } else { ((a.lon, a.lat), (b.lon, b.lat)) };
        p.0.total_cmp(&q.0).then(p.1.total_cmp(&q.1)).then(a.id.cmp(&b.id))
    });
    let (a, b) = rows.split_at_mut(mid);
    Tree::join(vec![split(a, base, leaf, emit), split(b, base + mid, leaf, emit)])
}

/// Token groups as sorted lists of local tokens. Tokens too small to fill half a
/// block share a tail group, otherwise fragmentation would eat the gain.
fn partition(counts: &[(usize, u32)], n: usize, g: Grouping, leaf: usize) -> Vec<Vec<u32>> {
    let (mut core, mut tail, mut out) = (vec![], vec![], vec![]);
    for (rank, &(c, t)) in counts.iter().enumerate() {
        let own = match g {
            Mixed => false,
            Head => rank == 0,
            PeelRare => c * 8 < n,
            Isolate => true,
        };
        if !own {
            core.push(t);
        } else if c * 2 >= leaf {
            out.push(vec![t]);
        } else {
            tail.push(t);
        }
    }
    out.extend([core, tail]);
    out.retain(|g| !g.is_empty());
    out
}

fn lay_out(rows: &[Row], groups: &[Vec<u32>], grouping: Grouping, leaf: usize, tok_bytes: usize) -> Layout {
    let mut order: Vec<Row> = Vec::with_capacity(rows.len());
    let mut ends = vec![];
    if groups.len() == 1 {
        order.extend(rows);
        ends.push(order.len());
    } else {
        let home: HashMap<u32, usize> =
            groups.iter().enumerate().flat_map(|(i, g)| g.iter().map(move |&t| (t, i))).collect();
        let homes: Vec<usize> = rows.iter().map(|r| home[&r.tok]).collect();
        for g in 0..groups.len() {
            order.extend(rows.iter().zip(&homes).filter(|(_, &h)| h == g).map(|(r, _)| *r));
            ends.push(order.len());
        }
    }
    let (mut leaves, mut bytes, mut trees, mut start) = (vec![], vec![], vec![], 0);
    for end in ends {
        trees.push(split(&mut order[start..end], start, leaf, &mut |rows, base| {
            rows.sort_unstable_by_key(|r| (r.tok, r.id));
            let mut l = Leaf { rect: NOWHERE, at: bytes.len(), rows: base..base + rows.len(), runs: vec![] };
            for (i, r) in rows.iter().enumerate() {
                l.rect.add(r.lat, r.lon);
                if l.runs.last().is_none_or(|x| x.0 != r.tok) {
                    l.runs.push((r.tok, 0));
                }
                l.runs.last_mut().unwrap().1 = i as u16 + 1;
            }
            block::encode(&mut bytes, rows, &l.runs, tok_bytes);
            leaves.push(l);
            leaves.len() - 1
        }));
        start = end;
    }
    Layout { grouping, leaf, rows: order, leaves, bytes, tree: Tree::join(trees) }
}

struct Probe {
    at: Origin,
    k: usize,
    tok: Option<u32>,
    weight: f64,
}

/// Searches a region should expect. Origins follow the rows, with some spread
/// evenly over the box. Half ask for anything, a quarter for a token as common
/// as the data, a quarter for any local token with equal chance.
fn probes(rows: &[Row], counts: &[(usize, u32)], g: &mut Rng, any: f64) -> Vec<Probe> {
    let mut r = NOWHERE;
    rows.iter().for_each(|x| r.add(x.lat, x.lon));
    let (dy, dx) = ((r.lat1 - r.lat0) as f64, (r.lon1 - r.lon0) as f64);
    let mut out = vec![];
    for i in 0..32 {
        let p = rows[g.below(rows.len())];
        let (y, x) = if i % 4 == 3 {
            (r.lat0 as f64 + g.unit() * dy, r.lon0 as f64 + g.unit() * dx)
        } else {
            (p.lat + (g.unit() - 0.5) * dy * 0.01, p.lon + (g.unit() - 0.5) * dx * 0.01)
        };
        let (y, x) = (y.clamp(-90.0, 90.0), x.clamp(-180.0, 180.0));
        let k = [1, 10, 10, 100][i / 4 % 4];
        let toks = [None, Some(rows[g.below(rows.len())].tok), Some(counts[g.below(counts.len())].1)];
        for (tok, weight) in toks.into_iter().zip([any, (1.0 - any) / 2.0, (1.0 - any) / 2.0]) {
            out.push(Probe { at: Origin::new(y, x), k, tok, weight: weight / 32.0 });
        }
    }
    out
}

/// Boxes and leaf ranges of the nodes a binary tree becomes once widened.
fn wide_nodes(t: &Tree, leaves: &[Leaf], out: &mut Vec<(Rect, usize, usize)>) {
    if t.kids.is_empty() {
        return;
    }
    let mut kids: Vec<&Tree> = t.kids.iter().collect();
    while let Some(i) = (0..kids.len())
        .filter(|&i| !kids[i].kids.is_empty() && kids.len() - 1 + kids[i].kids.len() <= FANOUT)
        .max_by_key(|&i| (kids[i].leaves, std::cmp::Reverse(i)))
    {
        let k = kids[i];
        kids.splice(i..=i, &k.kids);
    }
    let mut first = t;
    while let Some(k) = first.kids.first() {
        first = k;
    }
    let range = first.block..first.block + t.leaves;
    let mut r = NOWHERE;
    leaves[range.clone()].iter().for_each(|l| r.union(&l.rect));
    out.push((r, range.start, range.end));
    kids.into_iter().for_each(|k| wide_nodes(k, leaves, out));
}

/// Replay a search over the region and price the work the real reader would do:
/// every tree node and block whose bound beats the final answer.
fn price(l: &Layout, probes: &[Probe]) -> f64 {
    let mut nodes = vec![];
    wide_nodes(&l.tree, &l.leaves, &mut nodes);
    let mut rects: Vec<Rect> = l.leaves.iter().map(|x| x.rect).collect();
    let n_leaves = rects.len();
    rects.extend(nodes.iter().map(|n| n.0));
    let (mut bound, mut near) = (vec![0.0; rects.len()], vec![]);
    let mut held = vec![0u32; n_leaves + 1];
    let (lat, lon): (Vec<f64>, Vec<f64>) = l.rows.iter().map(|r| (r.lat, r.lon)).unzip();
    let mut h = [0.0; block::MAX_ROWS];
    let mut total = 0.0;
    for p in probes {
        let f = Filter::new(&p.at);
        f.boxes(&rects, &mut bound);
        near.clear();
        for (i, leaf) in l.leaves.iter().enumerate() {
            let n = leaf.rows.len();
            held[i + 1] = held[i];
            let (s, e) = match p.tok {
                None => (0, n),
                Some(t) => match leaf.runs.binary_search_by_key(&t, |r| r.0) {
                    Ok(0) => (0, leaf.runs[0].1 as usize),
                    Ok(j) => (leaf.runs[j - 1].1 as usize, leaf.runs[j].1 as usize),
                    Err(_) => continue,
                },
            };
            held[i + 1] += 1;
            near.push((bound[i], leaf.rows.start + s, leaf.rows.start + e));
        }
        near.sort_unstable_by(|a, b| a.0.total_cmp(&b.0));
        let mut top = std::collections::BinaryHeap::new();
        let mut cost = 0.0;
        for &(b, s, e) in &near {
            if top.len() == p.k && b.to_bits() > *top.peek().unwrap() {
                break;
            }
            let h = &mut h[..e - s];
            f.rows(&lat[s..e], &lon[s..e], h);
            for v in h {
                if top.len() < p.k {
                    top.push(v.to_bits());
                } else if v.to_bits() < *top.peek().unwrap() {
                    *top.peek_mut().unwrap() = v.to_bits();
                }
            }
            cost += NS_BLOCK + NS_ROW * (e - s) as f64;
        }
        let last = if top.len() == p.k { f64::from_bits(*top.peek().unwrap()) } else { f64::INFINITY };
        let open = nodes.iter().zip(&bound[n_leaves..]).filter(|(n, b)| **b <= last && held[n.2] > held[n.1]);
        total += p.weight * (cost + NS_NODE * open.count() as f64);
    }
    NS_SEARCH + total + NS_PER_BYTE_PER_ROW * l.bytes.len() as f64 / l.rows.len() as f64
}

/// Ablation switch: COMPILER_LAYOUT=auto (default) or e.g. mixed-64, isolate-128.
fn forced() -> Res<Option<(Grouping, usize)>> {
    let v = std::env::var("COMPILER_LAYOUT").unwrap_or_default();
    if v.is_empty() || v == "auto" {
        return Ok(None);
    }
    for g in GROUPINGS {
        for l in LEAVES {
            if v == format!("{g:?}-{l}").to_lowercase() {
                return Ok(Some((g, l)));
            }
        }
    }
    Err(format!("unknown COMPILER_LAYOUT {v}"))
}

fn compile_region(rows: &[Row], seed: u64, tok_bytes: usize, any: f64, forced: Option<(Grouping, usize)>) -> Layout {
    let mut counts: HashMap<u32, usize> = HashMap::new();
    rows.iter().for_each(|r| *counts.entry(r.tok).or_default() += 1);
    let mut counts: Vec<(usize, u32)> = counts.into_iter().map(|(t, c)| (c, t)).collect();
    counts.sort_unstable_by_key(|&(c, t)| (std::cmp::Reverse(c), t));
    if let Some((g, l)) = forced {
        return lay_out(rows, &partition(&counts, rows.len(), g, l), g, l, tok_bytes);
    }
    let probes = probes(rows, &counts, &mut Rng(seed), any);
    let mut best: Option<(f64, Layout)> = None;
    for leaf in LEAVES {
        let mut seen = vec![];
        for g in GROUPINGS {
            let groups = partition(&counts, rows.len(), g, leaf);
            if seen.contains(&groups) {
                continue;
            }
            let l = lay_out(rows, &groups, g, leaf, tok_bytes);
            seen.push(groups);
            let default = best.is_none();
            let c = price(&l, &probes) * if default { RESOLUTION } else { 1.0 };
            if best.as_ref().is_none_or(|b| c < b.0) {
                best = Some((c, l));
            }
        }
        if rows.len() <= leaf {
            break;
        }
    }
    best.unwrap().1
}

fn read(path: &str) -> Res<(Vec<Row>, Vec<Vec<u8>>)> {
    let file = std::fs::File::open(path).map_err(|e| format!("{path}: {e}"))?;
    let mut input = BufReader::with_capacity(1 << 20, file);
    let (mut rows, mut names) = (vec![], vec![]);
    let mut known: HashMap<Vec<u8>, u32> = HashMap::new();
    let mut line = vec![];
    for number in 1.. {
        line.clear();
        if input.read_until(b'\n', &mut line).map_err(|e| format!("{path}: {e}"))? == 0 {
            break;
        }
        let bad = |why: &str| format!("{path}:{number}: {why}");
        let text = std::str::from_utf8(&line).map_err(|_| bad("not UTF-8"))?;
        let text = text.trim_end_matches(['\n', '\r']);
        let mut f = text.split('\t');
        let (Some(id), Some(lat), Some(lon), Some(tok), None) = (f.next(), f.next(), f.next(), f.next(), f.next()) else {
            return Err(bad("expected four fields"));
        };
        let id: u64 = id.parse().map_err(|_| bad("bad id"))?;
        let lat: f64 = lat.parse().map_err(|_| bad("bad latitude"))?;
        let lon: f64 = lon.parse().map_err(|_| bad("bad longitude"))?;
        if id == 0 || !valid(lat, lon) || tok.is_empty() || tok == "-" {
            return Err(bad("value out of range"));
        }
        let tok = match known.get(tok.as_bytes()) {
            Some(&t) => t,
            None => {
                let t = names.len() as u32;
                names.push(tok.as_bytes().to_vec());
                known.insert(names[t as usize].clone(), t);
                t
            }
        };
        let (lat, lon) = canonical(lat, lon);
        rows.push(Row { lat, lon, id, tok });
    }
    drop(known);
    // Renumber tokens alphabetically so lookup is a binary search.
    let mut order: Vec<u32> = (0..names.len() as u32).collect();
    order.sort_unstable_by(|a, b| names[*a as usize].cmp(&names[*b as usize]));
    let mut rank = vec![0; names.len()];
    order.iter().enumerate().for_each(|(i, &t)| rank[t as usize] = i as u32);
    rows.iter_mut().for_each(|r| r.tok = rank[r.tok as usize]);
    names.sort_unstable();
    let mut ids: Vec<u64> = rows.iter().map(|r| r.id).collect();
    ids.sort_unstable();
    if let Some(w) = ids.windows(2).find(|w| w[0] == w[1]) {
        return Err(format!("{path}: duplicate id {}", w[0]));
    }
    Ok((rows, names))
}

/// Widen a binary tree node to at most FANOUT children, opening the largest.
fn widen(t: Tree) -> Vec<Tree> {
    if t.kids.is_empty() {
        return vec![t];
    }
    let mut out = t.kids;
    // A region can have more token groups than one node holds.
    while out.len() > FANOUT {
        let half = out.split_off(out.len() / 2);
        if half.len() <= FANOUT && out.len() <= FANOUT {
            return vec![Tree::join(out), Tree::join(half)];
        }
        let mut parts: Vec<Tree> = vec![];
        for mut side in [out, half] {
            while !side.is_empty() {
                let rest = side.split_off(side.len().min(FANOUT));
                parts.push(Tree::join(side));
                side = rest;
            }
        }
        out = parts;
    }
    loop {
        let pick = (0..out.len())
            .filter(|&i| !out[i].kids.is_empty() && out.len() - 1 + out[i].kids.len() <= FANOUT)
            .max_by_key(|&i| (out[i].leaves, std::cmp::Reverse(i)));
        let Some(i) = pick else { return out };
        let kids = std::mem::take(&mut out[i].kids);
        out.splice(i..=i, kids);
    }
}

pub fn build(points: &str, index: &str) -> Res<()> {
    let forced = forced()?;
    let any = match std::env::var("COMPILER_ANY") {
        Ok(v) => v.parse().ok().filter(|v| (0.0..=1.0).contains(v)).ok_or("bad COMPILER_ANY")?,
        Err(_) => 0.5,
    };
    let (mut rows, names) = read(points)?;
    let total = rows.len();
    let tok_bytes = match names.len() {
        0..=0x100 => 1,
        0..=0x10000 => 2,
        _ => 4,
    };

    // Cut the planet into regions, then compile them on every core. Seeds depend
    // on the region number alone, so the file does not depend on scheduling.
    let mut cuts = vec![];
    let mut world = if total == 0 {
        Tree::default()
    } else {
        split(&mut rows, 0, REGION, &mut |r, base| {
            cuts.push(base..base + r.len());
            cuts.len() - 1
        })
    };
    let done: Mutex<Vec<Option<Layout>>> = Mutex::new((0..cuts.len()).map(|_| None).collect());
    let next = Mutex::new(0..cuts.len());
    std::thread::scope(|s| {
        for _ in 0..std::thread::available_parallelism().map_or(1, |n| n.get()).min(cuts.len()) {
            s.spawn(|| loop {
                let Some(i) = next.lock().unwrap().next() else { break };
                let mut l = compile_region(&rows[cuts[i].clone()], i as u64, tok_bytes, any, forced);
                l.rows = vec![];
                done.lock().unwrap()[i] = Some(l);
            });
        }
    });
    drop(rows);

    // Link regions.
    let (mut leaves, mut blocks) = (vec![], vec![]);
    let mut roots = vec![];
    let mut report: HashMap<String, usize> = HashMap::new();
    for l in done.into_inner().unwrap() {
        let mut l = l.unwrap();
        *report.entry(format!("{:?}-{}", l.grouping, l.leaf).to_lowercase()).or_default() += 1;
        l.tree.shift(leaves.len());
        roots.push(Some(l.tree));
        for mut x in l.leaves {
            x.at += blocks.len();
            leaves.push(x);
        }
        blocks.append(&mut l.bytes);
    }
    fn graft(t: &mut Tree, roots: &mut [Option<Tree>]) {
        if t.kids.is_empty() {
            *t = roots[t.block].take().unwrap();
        } else {
            t.kids.iter_mut().for_each(|k| graft(k, roots));
            t.leaves = t.kids.iter().map(|k| k.leaves).sum();
        }
    }
    if total > 0 {
        graft(&mut world, &mut roots);
    }
    if blocks.len() / 8 >= BLOCK_REF as usize || leaves.len() >= 1 << 26 {
        return Err("too many rows for one file".into());
    }

    // Number slots breadth first. Children always follow their parent.
    let (mut refs, mut rects) = (vec![], vec![]);
    let mut slot_of = vec![0u32; leaves.len()];
    let mut root = 0;
    let mut queue = std::collections::VecDeque::new();
    if total > 0 {
        queue.push_back((world, None));
    }
    while let Some((t, parent)) = queue.pop_front() {
        let kids = widen(t);
        let me = (refs.len() as u32) << 4 | (kids.len() as u32 - 1);
        match parent {
            None => root = me,
            Some(p) => refs[p] = me,
        }
        for k in kids {
            let slot = refs.len();
            if k.kids.is_empty() {
                refs.push(BLOCK_REF | (leaves[k.block].at / 8) as u32);
                rects.push(leaves[k.block].rect);
                slot_of[k.block] = slot as u32;
            } else {
                refs.push(0);
                rects.push(NOWHERE);
                queue.push_back((k, Some(slot)));
            }
        }
    }

    // Which blocks hold each token, in spatial order.
    let mut starts = vec![0usize; names.len() + 1];
    leaves.iter().flat_map(|l| &l.runs).for_each(|r| starts[r.0 as usize + 1] += 1);
    (0..names.len()).for_each(|i| starts[i + 1] += starts[i]);
    let mut fill = starts.clone();
    let mut holders = vec![0u32; starts[names.len()]];
    for (i, l) in leaves.iter().enumerate() {
        for r in &l.runs {
            holders[fill[r.0 as usize]] = i as u32;
            fill[r.0 as usize] += 1;
        }
    }
    let holders = |t: usize| &holders[starts[t]..starts[t + 1]];
    let mut wide: Vec<usize> = (0..names.len()).filter(|&t| holders(t).len() > LONG_LIST).collect();
    wide.sort_by_key(|&t| std::cmp::Reverse(holders(t).len()));
    wide.truncate(64);
    let mask_bytes = if wide.is_empty() { 0 } else { wide.len().div_ceil(8).next_power_of_two() };
    let mut masks = vec![0u64; refs.len()];
    for (bit, &t) in wide.iter().enumerate() {
        holders(t).iter().for_each(|&l| masks[slot_of[l as usize] as usize] |= 1 << bit);
    }
    for i in (0..refs.len()).rev() {
        if refs[i] & BLOCK_REF == 0 {
            let first = (refs[i] >> 4) as usize;
            for c in first..=first + (refs[i] & 15) as usize {
                masks[i] |= masks[c];
                let r = rects[c];
                rects[i].union(&r);
            }
        }
    }

    // Token directory and block lists.
    let slot_w = width(refs.len().saturating_sub(1) as u64);
    let (mut info, mut text, mut lists) = (vec![], vec![], vec![]);
    for (t, name) in names.iter().enumerate() {
        text.extend(name);
        let held = holders(t);
        let slot = |&l: &u32| slot_of[l as usize];
        let (place, len) = if let Some(bit) = wide.iter().position(|&w| w == t) {
            (bit, 0)
        } else if held.len() == 1 {
            (slot(&held[0]) as usize, 1)
        } else {
            if held.len() > LONG_LIST {
                lists.resize(lists.len().next_multiple_of(16), 0);
            }
            let at = lists.len();
            if held.len() > LONG_LIST {
                for group in held.chunks(FANOUT) {
                    let mut r = NOWHERE;
                    group.iter().for_each(|l| r.union(&leaves[*l as usize].rect));
                    put_rect(&mut lists, &r);
                }
            }
            pack(&mut lists, slot_w, held.iter().map(|l| slot(l) as u64));
            (at, held.len())
        };
        for v in [text.len(), place, len] {
            info.extend(u32::try_from(v).map_err(|_| "token directory too large")?.to_le_bytes());
        }
    }

    // Header, then sections in a fixed order.
    let mut out = vec![0u8; HEADER];
    out[..8].copy_from_slice(MAGIC);
    out[24..32].copy_from_slice(&(total as u64).to_le_bytes());
    out[32..36].copy_from_slice(&(names.len() as u32).to_le_bytes());
    out[36..40].copy_from_slice(&(refs.len() as u32).to_le_bytes());
    out[40..44].copy_from_slice(&root.to_le_bytes());
    out[44] = mask_bytes as u8;
    out[45] = tok_bytes as u8;
    rects.iter().for_each(|r| put_rect(&mut out, r));
    let refs: Vec<u8> = refs.iter().flat_map(|r| r.to_le_bytes()).collect();
    let masks: Vec<u8> = masks.iter().flat_map(|m| m.to_le_bytes().into_iter().take(mask_bytes)).collect();
    for (i, section) in [refs, masks, info, text, lists, blocks].into_iter().enumerate() {
        out.resize(out.len().next_multiple_of(16), 0);
        let at = out.len() as u64;
        out[48 + i * 8..56 + i * 8].copy_from_slice(&at.to_le_bytes());
        out.extend(section);
    }
    out.extend([0; 8]);
    let len = out.len() as u64;
    out[16..24].copy_from_slice(&len.to_le_bytes());
    let sum = checksum(&out[16..]);
    out[8..16].copy_from_slice(&sum.to_le_bytes());

    // Replace the target in one step so a crash never leaves half an index.
    let tmp = format!("{index}.{}.tmp", std::process::id());
    let write = || -> std::io::Result<()> {
        let mut f = std::fs::File::create(&tmp)?;
        f.write_all(&out)?;
        f.sync_all()?;
        std::fs::rename(&tmp, index)
    };
    write().map_err(|e| {
        let _ = std::fs::remove_file(&tmp);
        format!("{index}: {e}")
    })?;
    if std::env::var_os("COMPILER_REPORT").is_some() {
        let mut report: Vec<_> = report.into_iter().collect();
        report.sort_by_key(|r| (std::cmp::Reverse(r.1), r.0.clone()));
        eprintln!("{total} rows, {} blocks, {} bytes, regions by layout {report:?}", leaves.len(), out.len());
    }
    Ok(())
}

fn put_rect(out: &mut Vec<u8>, r: &Rect) {
    for v in [r.lat0, r.lat1, r.lon0, r.lon1] {
        out.extend(v.to_le_bytes());
    }
}
