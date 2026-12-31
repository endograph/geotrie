//! Chooses the 94 first characters of the address trie. Design-time only.
//!
//! Finds the kd-partition on a 3 degree lattice that minimises mean code length,
//! averaged over 3 m, 100 m and 10 km, by dynamic programming with a price per leaf.
//! The prior is mostly uniform over the sphere. A small share (default 1%) follows
//! hand-estimated regional populations, written from general knowledge, not a
//! dataset. It mainly decides which regions get the short codes. Then orders the regions into a chain and turns their curves.
//! Prints src/roots.rs.
//!
//!     rustc -O design/roots.rs -o /tmp/roots && /tmp/roots > src/roots.rs
use std::f64::consts::PI;

const FAN: usize = 94;
const EFFECTIVE: f64 = 88.; // usable children per level, after rounding and cell shape
const STEP: usize = 3;
const NY: usize = 180 / STEP;
const NX: usize = 360 / STEP;

/// lat, lon, millions of people, spread in degrees
const PEOPLE: &str = "41 -74 50 1.5|42 -87 45 3|34 -118 24 1|37.5 -121.5 15 1|47.5 -122.3 9 1|33 -97 28 2
30 -95 12 1.5|33 -84 35 3|27 -81 21 1.5|39.5 -105 6 1.5|33.4 -112 7 1|45 -93 8 2|44 -78 20 2
19.4 -99 50 1.5|21 -103 25 2|25.5 -101 15 2.5|15 -89 45 2|20 -76 35 3|10 -67 25 2|5 -75 45 2
-1 -79 17 1.5|-10 -76 30 3|-23 -46.5 60 2|-20 -43 30 2|-10 -37 50 2.5|-28 -51 28 2|-15 -50 15 4
-34.6 -59 25 2|-32 -64 12 3|-33.5 -71 18 1.5|-17 -66 11 2|52 -1 60 1.5|51 5 45 1.5|48.8 2.4 30 2
45 5 25 2|51 10 70 2.5|45 10 40 2|41 14 25 1.5|40 -4 35 2.5|40 -8.5 10 1|52 19 45 2.5|47 19 35 2.5
44 24 45 3|50 31 35 3|55.7 37.6 35 2.5|55 50 40 5|56 14 20 3|38 24 11 1.5|41 29 30 1.5|38 35 50 3
55 75 25 7|33 36 40 1.5|32 46 45 2.5|35.5 51 45 2|33 53 40 4|22 41 25 3|24.5 50 25 2.5|15 45 40 2.5
30.5 31 85 1|26 32 25 1.5|34 -6 38 2|36 3 45 2|33 10 15 2|12 -8 40 4|7 -4 60 3|7 4 110 2
11 8 100 2.5|5.5 9 40 2|5 19 25 4|-4 15 40 2|-1 29 60 2|9 39 120 2.5|0 34 90 2|-6 37 55 3
-15 34 50 3|-12 15 30 3|-26 28 40 2|-32 26 20 3|-19 47 28 2.5|3 45 18 2|15 32 45 3
31.5 73.5 150 2|25.5 68 60 1.5|28.5 77 200 2.5|26 82 230 2.5|23.7 89.5 260 1.5|19 74 130 2
22.5 72 70 2|17 80 100 2.5|12 77.5 130 2|7.5 80.5 22 1|34 68 40 2.5|41 68 65 4|47 70 15 5
26 96 25 3|18 96 40 2|14.5 101 60 2|21 106 55 1.5|11 106 55 1.5|3 101.5 32 1.5|-6.5 107 90 1.5
-7.5 111.5 80 1.5|0 101 55 3|-3 118 40 4|14.5 121 65 1.5|9.5 124 45 2|-6 146 12 3
23 113.5 110 1.5|31 120 180 2|39 117 150 2|34.5 114 220 2.5|30 113.5 140 2.5|29.5 105 130 2
25 103 90 2.5|26 118 60 2|36 107 80 2.5|43 125 100 3|40 111 40 3|24 121 23 1|40 82 25 6
37.5 127 52 1.2|39.5 126 26 1.2|35.6 139.6 45 1.2|34.8 135.8 30 1.2|34 131 20 1.5|40 141 12 2|43 142 5 1.5
-34 151 11 2|-37.8 145 8 1.5|-27.5 153 5 1.5|-32 116 2.5 1.5|-37 175 5 2|48 107 3 3";

fn band(a: f64, b: f64) -> f64 {
    (b - 90.).to_radians().sin() - (a - 90.).to_radians().sin()
}

/// Probability of each lattice cell.
fn mass(settled: f64) -> Vec<f64> {
    let mut grid = vec![0.; NY * NX];
    let mut total = 0.;
    for item in PEOPLE.split(['|', '\n']) {
        let v: Vec<f64> = item.split_whitespace().map(|x| x.parse().unwrap()).collect();
        let (lat, lon, people, s) = (v[0], v[1], v[2], v[3]);
        let mut cells = vec![];
        for i in 0..180 {
            for j in 0..360 {
                let dy = i as f64 - 89.5 - lat;
                let dx = (j as f64 - 179.5 - lon + 540.).rem_euclid(360.) - 180.;
                let d = (dy * dy + (dx * lat.to_radians().cos()).powi(2)) / s / s;
                if d < 9. {
                    cells.push((i / STEP * NX + j / STEP, (-d / 2.).exp()));
                }
            }
        }
        let weight: f64 = cells.iter().map(|c| c.1).sum();
        total += people;
        for (c, w) in cells {
            grid[c] += people * w / weight;
        }
    }
    for (c, g) in grid.iter_mut().enumerate() {
        let south = (c / NX * STEP) as f64;
        *g = settled * *g / total + (1. - settled) * band(south, south + STEP as f64) / (2 * NX) as f64;
    }
    grid
}

/// Share of a square cell lying within e of its centre.
fn covered(side: f64, e: f64) -> f64 {
    let half = side / 2.;
    if e >= half * 2f64.sqrt() {
        return 1.;
    }
    if e <= half {
        return PI * e * e / side / side;
    }
    let t = (half / e).acos();
    (PI * e * e - 4. * e * e * (t - t.sin() * t.cos())) / side / side
}

/// Mean characters over the three precisions for a root of this area.
fn length(area: f64) -> f64 {
    let mut out = 0.;
    for e in [3., 100., 10000.] {
        let mut cell = area;
        loop {
            let miss = 1. - covered(cell.sqrt(), e);
            out += 1.;
            if miss <= 0. {
                break;
            }
            out -= 1. - miss;
            cell /= EFFECTIVE;
        }
    }
    out / 3.
}

struct Plan {
    leaf: Vec<f32>,
    best: Vec<f32>,
    cut: Vec<u8>, // 0 leaf, 1..NY latitude cut, NY.. longitude cut
}

fn at(a: usize, b: usize, c: usize, d: usize) -> usize {
    ((a * (NY + 1) + b) * (NX + 1) + c) * (NX + 1) + d
}

impl Plan {
    fn new(settled: f64) -> Self {
        let grid = mass(settled);
        let mut cum = vec![0.; (NY + 1) * (NX + 1)];
        for i in 0..NY {
            let mut run = 0.;
            for j in 0..NX {
                run += grid[i * NX + j];
                cum[(i + 1) * (NX + 1) + j + 1] = cum[i * (NX + 1) + j + 1] + run;
            }
        }
        let size = (NY + 1) * (NY + 1) * (NX + 1) * (NX + 1);
        let mut leaf = vec![0f32; size];
        for a in 0..NY {
            for b in a + 1..=NY {
                let strip = 6371000f64.powi(2) * band((a * STEP) as f64, (b * STEP) as f64);
                let by_width: Vec<f64> = (0..=NX)
                    .map(|w| if w == 0 { 0. } else { length(strip * ((w * STEP) as f64).to_radians()) })
                    .collect();
                for c in 0..NX {
                    for d in c + 1..=NX {
                        let share = cum[b * (NX + 1) + d] - cum[a * (NX + 1) + d]
                            - cum[b * (NX + 1) + c] + cum[a * (NX + 1) + c];
                        leaf[at(a, b, c, d)] = (share * by_width[d - c]) as f32;
                    }
                }
            }
        }
        Plan { leaf, best: vec![0.; size], cut: vec![0; size] }
    }

    fn solve(&mut self, price: f32) {
        for h in 1..=NY {
            for a in 0..=NY - h {
                let b = a + h;
                for w in 1..=NX {
                    for c in 0..=NX - w {
                        let d = c + w;
                        let me = at(a, b, c, d);
                        let (mut best, mut cut) = (self.leaf[me] + price, 0);
                        for m in a + 1..b {
                            let v = self.best[at(a, m, c, d)] + self.best[at(m, b, c, d)];
                            if v < best {
                                (best, cut) = (v, m as u8);
                            }
                        }
                        for m in c + 1..d {
                            let v = self.best[at(a, b, c, m)] + self.best[at(a, b, m, d)];
                            if v < best {
                                (best, cut) = (v, (NY + m) as u8);
                            }
                        }
                        self.best[me] = best;
                        self.cut[me] = cut;
                    }
                }
            }
        }
    }

    fn leaves(&self, a: usize, b: usize, c: usize, d: usize, out: &mut Vec<[usize; 4]>) {
        match self.cut[at(a, b, c, d)] as usize {
            0 => out.push([a, b, c, d]),
            m if m < NY => {
                self.leaves(a, m, c, d, out);
                self.leaves(m, b, c, d, out);
            }
            m => {
                self.leaves(a, b, c, m - NY, out);
                self.leaves(a, b, m - NY, d, out);
            }
        }
    }
}

type Region = [usize; 4];

/// Entry and exit corner of a region under a turn, as in src/code.rs.
fn ends(r: &Region, turn: u8) -> [(f64, f64); 2] {
    let [a, b, c, d] = r.map(|v| (v * STEP) as f64);
    let at = |y: bool, x: bool| {
        (if y != (turn & 2 != 0) { b } else { a }, if x != (turn & 4 != 0) { d } else { c })
    };
    [at(false, false), at(turn & 1 != 0, turn & 1 == 0)]
}

/// Total jump between consecutive regions for the best choice of turns.
fn chain(order: &[Region]) -> (f64, Vec<u8>) {
    let mut cost = [0.; 8];
    let mut from = vec![[0u8; 8]];
    for pair in order.windows(2) {
        let (mut next, mut back) = ([f64::INFINITY; 8], [0; 8]);
        for u in 0..8 {
            let (y, x) = ends(&pair[0], u)[1];
            for t in 0..8 {
                let (v, w) = ends(&pair[1], t)[0];
                // Boxes do not wrap, so neither does this distance.
                let dx = (x - w) * ((y + v) / 2. - 90.).to_radians().cos();
                let total = cost[u as usize] + ((y - v) * (y - v) + dx * dx).sqrt();
                if total < next[t as usize] {
                    (next[t as usize], back[t as usize]) = (total, u);
                }
            }
        }
        cost = next;
        from.push(back);
    }
    let mut turn = (0..8).min_by(|&a, &b| cost[a].total_cmp(&cost[b])).unwrap() as u8;
    let total = cost[turn as usize];
    let mut turns = vec![0; order.len()];
    for i in (0..order.len()).rev() {
        turns[i] = turn;
        turn = from[i][turn as usize];
    }
    (total, turns)
}

/// Anneal the order of regions, so a run of rows crossing from one first character
/// to the next stays in one part of the world.
fn arrange(mut order: Vec<Region>) -> Vec<(Region, u8)> {
    let mut seed = 1u64;
    let mut random = move |n: usize| {
        seed ^= seed << 13;
        seed ^= seed >> 7;
        seed ^= seed << 17;
        (seed >> 11) as usize % n
    };
    const STEPS: usize = 400_000;
    let mut now = chain(&order).0;
    eprint!("jumps {now:.0} degrees");
    let mut best = (now, order.clone());
    for step in 0..STEPS {
        let heat = 20. * 0.005f64.powf(step as f64 / STEPS as f64);
        let (a, b) = (random(order.len()), random(order.len()));
        let (lo, hi) = (a.min(b), a.max(b));
        let mut next = order.clone();
        match random(3) {
            0 => next[lo..=hi].reverse(),
            1 => next[lo..=hi].rotate_left(1),
            _ => next[lo..=hi].rotate_right(1),
        }
        let cost = chain(&next).0;
        if cost < now || (random(1 << 30) as f64 / (1u64 << 30) as f64) < ((now - cost) / heat).exp() {
            (now, order) = (cost, next);
            if now < best.0 {
                best = (now, order.clone());
            }
        }
    }
    eprintln!(", arranged {:.0}", best.0);
    let turns = chain(&best.1).1;
    best.1.into_iter().zip(turns).collect()
}

fn main() {
    let settled = std::env::args().nth(1).map_or(0.01, |x| x.parse().unwrap());
    let mut plan = Plan::new(settled);
    let (mut lo, mut hi) = (1e-4f64, 1e-2f64);
    let mut kept = vec![];
    for _ in 0..8 {
        let price = (lo * hi).sqrt();
        plan.solve(price as f32);
        let mut out = vec![];
        plan.leaves(0, NY, 0, NX, &mut out);
        if out.len() > FAN {
            lo = price;
        } else {
            (hi, kept) = (price, out);
        }
    }
    // Congruent regions all split at one price, so the count jumps past FAN. Spend
    // what is left on the regions whose cheaper-price split gains most per leaf.
    plan.solve(lo as f32);
    while kept.len() < FAN {
        let mut best = (0., 0, vec![]);
        for (i, r) in kept.iter().enumerate() {
            let mut parts = vec![];
            plan.leaves(r[0], r[1], r[2], r[3], &mut parts);
            let sum: f32 = parts.iter().map(|q| plan.leaf[at(q[0], q[1], q[2], q[3])]).sum();
            let gain = (plan.leaf[at(r[0], r[1], r[2], r[3])] - sum) / (parts.len() as f32 - 1.);
            if parts.len() > 1 && kept.len() + parts.len() - 1 <= FAN && gain > best.0 {
                best = (gain, i, parts);
            }
        }
        if best.2.is_empty() {
            break;
        }
        kept.splice(best.1..=best.1, best.2);
    }
    let mean: f32 = kept.iter().map(|q| plan.leaf[at(q[0], q[1], q[2], q[3])]).sum();
    eprintln!("{} roots, modelled mean characters {mean:.4}", kept.len());
    println!("// Generated by design/roots.rs. (south, north, west, east) in whole degrees,\n// then the turn of the curve inside.");
    println!("pub const ROOTS: [(i8, i8, i16, i16, u8); {}] = [", kept.len());
    for ([a, b, c, d], turn) in arrange(kept) {
        let f = |v: usize, o: i32| (v * STEP) as i32 - o;
        println!("    ({}, {}, {}, {}, {turn}),", f(a, 90), f(b, 90), f(c, 180), f(d, 180));
    }
    println!("];");
}
