mod bits;
mod build;
mod code;
mod geo;
mod prior;
mod tree;

use std::io::{stdin, stdout, BufRead, Error, ErrorKind, Result, Write};
use std::time::Instant;

fn bad(what: impl std::fmt::Display) -> Error {
    Error::new(ErrorKind::InvalidData, what.to_string())
}

fn each_line(mut f: impl FnMut(&str) -> Result<()>) -> Result<()> {
    let (mut input, mut line) = (stdin().lock(), String::new());
    while { line.clear(); input.read_line(&mut line)? > 0 } {
        f(line.trim_end_matches(['\n', '\r']))?;
    }
    Ok(())
}

struct Query<'a> { lat: f64, lon: f64, k: usize, radius: f64, token: &'a str }

fn parse(line: &str) -> Option<Query<'_>> {
    let mut f = line.split('\t');
    let q = Query {
        lat: f.next()?.parse().ok()?,
        lon: f.next()?.parse().ok()?,
        k: f.next()?.parse().ok()?,
        radius: f.next()?.parse().ok()?,
        token: f.next()?,
    };
    (f.next().is_none() && geo::valid(q.lat, q.lon) && !q.radius.is_nan()).then_some(q)
}

fn push_ids(ids: &[u64], out: &mut Vec<u8>) {
    let mut digits = [0u8; 20];
    for (i, &id) in ids.iter().enumerate() {
        if i > 0 {
            out.push(b' ');
        }
        let (mut n, mut at) = (id, 20);
        while { at -= 1; digits[at] = b'0' + (n % 10) as u8; n /= 10; n > 0 } {}
        out.extend(&digits[at..]);
    }
    out.push(b'\n');
}

fn query(index: &str) -> Result<()> {
    let tree = tree::Tree::open(index)?;
    let (mut ids, mut out, mut to) = (vec![], vec![], stdout().lock());
    each_line(|line| {
        let q = parse(line).ok_or_else(|| bad(format!("bad query: {line}")))?;
        tree.search(q.lat, q.lon, q.k, q.radius, q.token, &mut ids);
        out.clear();
        push_ids(&ids, &mut out);
        to.write_all(&out)?;
        to.flush()
    })
}

/// Kernel timing without pipes or formatting. One line per query:
/// nanoseconds, nodes, leaves, rows, exact distances, results.
fn bench(index: &str) -> Result<()> {
    let start = Instant::now();
    let tree = tree::Tree::open(index)?;
    eprintln!("open {} ns", start.elapsed().as_nanos());
    let (mut ids, mut out) = (vec![], String::new());
    each_line(|line| {
        let q = parse(line).ok_or_else(|| bad(format!("bad query: {line}")))?;
        let start = Instant::now();
        let w = tree.search(q.lat, q.lon, q.k, q.radius, q.token, &mut ids);
        let t = start.elapsed().as_nanos();
        out += &format!("{t}\t{}\t{}\t{}\t{}\t{}\n", w.nodes, w.leaves, w.rows, w.exact, ids.len());
        Ok(())
    })?;
    stdout().write_all(out.as_bytes())
}

fn encode(base: u64) -> Result<()> {
    let codec = code::Codec::new();
    each_line(|line| {
        let f: Vec<f64> = line.split('\t').map(|x| x.parse().map_err(bad)).collect::<Result<_>>()?;
        let [lat, lon, error] = f[..] else { return Err(bad("expected latitude, longitude, error")) };
        if !geo::valid(lat, lon) {
            return Err(bad(format!("coordinates out of range: {line}")));
        }
        let code = codec.encode(lat, lon, error, base).ok_or_else(|| bad("smallest supported error is 3 m"))?;
        writeln!(stdout(), "{}", code::write(code, base))
    })
}

fn decode(base: u64) -> Result<()> {
    let codec = code::Codec::new();
    each_line(|line| {
        let place = code::read(line, base).and_then(|c| codec.decode(c));
        let (lat, lon) = place.ok_or_else(|| bad(format!("not a code: {line}")))?;
        writeln!(stdout(), "{lat}\t{lon}")
    })
}

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let args: Vec<&str> = args.iter().map(|s| s.as_str()).collect();
    let done = match args[..] {
        ["build", points, index] => build::build(points, index),
        ["query", index] => query(index),
        ["bench", index] => bench(index),
        ["encode"] => encode(code::DENSE),
        ["decode"] => decode(code::DENSE),
        ["encode", "spoken"] => encode(32),
        ["decode", "spoken"] => decode(32),
        ["tables"] => {
            let (stored, grown) = code::Codec::new().table_bytes();
            writeln!(stdout(), "compiled in {stored} bytes, expanded {grown} bytes")
        }
        _ => {
            eprintln!("usage: run build POINTS INDEX | query INDEX | encode [spoken] | decode [spoken] | bench INDEX | tables");
            std::process::exit(2);
        }
    };
    if let Err(e) = done {
        if e.kind() != ErrorKind::BrokenPipe {
            eprintln!("tree-opus: {e}");
        }
        std::process::exit(1);
    }
}
