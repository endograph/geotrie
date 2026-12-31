mod addr;
mod block;
mod build;
mod geo;
mod index;
mod prior;
mod util;

use index::{Index, Map, Query, Scratch};
use std::io::{BufRead, Write};
use std::time::Instant;

type Res<T> = Result<T, String>;

fn parse(line: &str) -> Option<Query<'_>> {
    let mut f = line.split('\t');
    let q = Query {
        lat: f.next()?.parse().ok()?,
        lon: f.next()?.parse().ok()?,
        k: f.next()?.parse().ok()?,
        radius: f.next()?.parse().ok()?,
        token: f.next().map(|t| (t != "-").then_some(t.as_bytes()))?,
    };
    (f.next().is_none() && geo::valid(q.lat, q.lon) && !q.radius.is_nan()).then_some(q)
}

/// Call `f` for each stdin line, then write and flush its output line.
fn serve(mut f: impl FnMut(&str, &mut Vec<u8>) -> Res<()>) -> Res<()> {
    let (mut input, mut output) = (std::io::stdin().lock(), std::io::stdout().lock());
    let (mut line, mut out) = (String::new(), vec![]);
    for number in 1.. {
        line.clear();
        if input.read_line(&mut line).map_err(|e| e.to_string())? == 0 {
            break;
        }
        out.clear();
        f(line.trim_end_matches(['\n', '\r']), &mut out).map_err(|e| format!("line {number}: {e}"))?;
        out.push(b'\n');
        output.write_all(&out).and_then(|_| output.flush()).map_err(|e| e.to_string())?;
    }
    Ok(())
}

fn put_ids(out: &mut Vec<u8>, hits: &[index::Hit]) {
    for (i, h) in hits.iter().enumerate() {
        if i > 0 {
            out.push(b' ');
        }
        let (mut v, mut digits, mut n) = (h.id, [0; 20], 20);
        loop {
            n -= 1;
            digits[n] = b'0' + (v % 10) as u8;
            v /= 10;
            if v == 0 {
                break;
            }
        }
        out.extend(&digits[n..]);
    }
}

/// In-process search time, without pipes or formatting.
fn bench(index: &Index, path: &str) -> Res<()> {
    let text = std::fs::read_to_string(path).map_err(|e| format!("{path}: {e}"))?;
    let queries: Vec<Query> = text.lines().map(|l| parse(l).ok_or("bad query")).collect::<Result<_, _>>()?;
    if queries.is_empty() {
        return Err("no queries".into());
    }
    let mut s = Scratch::default();
    // Best of seven rounds per query, so percentiles describe queries rather than
    // interruptions. Earlier rounds warm caches and the clock and do not count.
    let mut times = vec![f64::INFINITY; queries.len()];
    let start = Instant::now();
    let mut round = 0;
    while round < 7 {
        let warm = start.elapsed().as_millis() >= 100;
        s.work = Default::default();
        for (q, best) in queries.iter().zip(&mut times) {
            let t = Instant::now();
            index.search(q, &mut s);
            if warm {
                *best = best.min(t.elapsed().as_nanos() as f64 / 1000.0);
            }
        }
        round += warm as usize;
    }
    times.sort_by(f64::total_cmp);
    let at = |p: f64| times[((times.len() - 1) as f64 * p) as usize];
    let (n, w) = (queries.len() as f64, &s.work);
    println!("us p50 {:.2} p95 {:.2} p99 {:.2} mean {:.2} | per query: nodes {:.1} blocks {:.1} rows {:.0} kept {:.1} exact {:.1}",
        at(0.5), at(0.95), at(0.99), times.iter().sum::<f64>() / times.len() as f64,
        w.nodes as f64 / n, w.blocks as f64 / n, w.rows as f64 / n, w.kept as f64 / n, w.exact as f64 / n);
    Ok(())
}

fn stats(index: &Index) {
    println!("rows {} tokens {} slots {}", index.rows, index.tokens, index.slots);
    let names = ["boxes", "refs", "masks", "directory", "names", "lists", "blocks"];
    for (name, bytes) in names.iter().zip(index.sections()) {
        println!("{name:10} {bytes}");
    }
    let (mut blocks, mut single, mut decimal, mut bits) = (0, 0, 0, [0usize; 3]);
    for b in index.blocks() {
        blocks += 1;
        single += (b.runs == 1) as usize;
        let c = b.codecs();
        decimal += (c[0].0 != 255 && c[1].0 != 255) as usize;
        (0..3).for_each(|i| bits[i] += c[i].1 as usize * b.n);
    }
    let per = |i: usize| bits[i] as f64 / index.rows.max(1) as f64;
    println!("blocks {blocks}, single token {single}, decimal coordinates {decimal}");
    println!("mean bits per row: lat {:.1} lon {:.1} id {:.1}", per(0), per(1), per(2));
}

fn run() -> Res<()> {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let args: Vec<&str> = args.iter().map(String::as_str).collect();
    let prior = std::env::var_os("COMPILER_NO_PRIOR").is_none();
    match args[..] {
        ["build", points, index] => build::build(points, index),
        ["query", path] => {
            let map = Map::open(path)?;
            let index = Index::new(map.bytes())?;
            let mut s = Scratch::default();
            serve(|line, out| {
                index.search(&parse(line).ok_or("bad query")?, &mut s);
                put_ids(out, &s.hits);
                Ok(())
            })
        }
        ["encode"] => {
            let atlas = addr::Atlas::new(prior);
            serve(|line, out| {
                let v: Vec<f64> = line.split('\t').map(|f| f.parse().map_err(|_| "bad number")).collect::<Result<_, _>>()?;
                let [lat, lon, e] = v[..] else { return Err("expected three fields".into()) };
                if !geo::valid(lat, lon) {
                    return Err("position out of range".into());
                }
                out.extend(atlas.encode(lat, lon, e).ok_or("max error below 3 m is not supported")?.bytes());
                Ok(())
            })
        }
        ["decode"] => {
            let atlas = addr::Atlas::new(prior);
            serve(|line, out| {
                let (lat, lon) = atlas.decode(line).ok_or("not a code")?;
                write!(out, "{lat}\t{lon}").map_err(|e| e.to_string())
            })
        }
        ["codes"] => Ok(addr::Atlas::new(prior).report()),
        ["stats", path] => Ok(stats(&Index::new(Map::open(path)?.bytes())?)),
        ["verify", path] => {
            Index::new(Map::open(path)?.bytes())?.verify().then_some(()).ok_or("checksum mismatch".into())
        }
        ["bench", path, queries] => {
            let map = Map::open(path)?;
            bench(&Index::new(map.bytes())?, queries)
        }
        _ => Err("usage: run build POINTS INDEX | query INDEX | encode | decode | stats INDEX | verify INDEX | bench INDEX QUERIES | codes".into()),
    }
}

fn main() {
    if let Err(e) = run() {
        eprintln!("geoc: {e}");
        std::process::exit(1);
    }
}
