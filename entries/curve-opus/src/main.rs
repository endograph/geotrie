mod atlas;
mod codec;
mod curve;
mod geo;
mod index;

use index::{Index, Query, Row, Search};
use std::collections::HashMap;
use std::io::{BufRead, Write};

type Result<T> = std::result::Result<T, String>;

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let args: Vec<&str> = args.iter().map(|s| s.as_str()).collect();
    let done = match args[..] {
        ["build", points, index, ref rest @ ..] => build(points, index, rest),
        ["query", index] => query(index),
        ["stats", index, queries] => stats(index, queries),
        ["encode"] => encode(),
        ["decode"] => decode(),
        ["shelves"] => shelves(),
        _ => Err("usage: run build POINTS INDEX [--workload QUERIES | --curve hilbert|morton]\n       run query INDEX | encode | decode | stats INDEX QUERIES | shelves".into()),
    };
    if let Err(e) = done {
        eprintln!("geocurve: {e}");
        std::process::exit(1);
    }
}

fn read(path: &str) -> Result<Vec<u8>> {
    std::fs::read(path).map_err(|e| format!("{path}: {e}"))
}

fn fields<const N: usize>(line: &[u8]) -> Result<[&str; N]> {
    let line = std::str::from_utf8(line).map_err(|_| "not UTF-8")?.trim_end_matches(['\n', '\r']);
    let mut f = line.split('\t');
    let mut out = [""; N];
    for o in &mut out {
        *o = f.next().ok_or_else(|| format!("expected {N} fields: {line:?}"))?;
    }
    if f.next().is_some() { Err(format!("expected {N} fields: {line:?}")) } else { Ok(out) }
}

fn number<T: std::str::FromStr>(s: &str) -> Result<T> {
    s.parse().map_err(|_| format!("bad number {s:?}"))
}

fn place(lat: &str, lon: &str) -> Result<(f64, f64)> {
    let (a, b): (f64, f64) = (number(lat)?, number(lon)?);
    if a.abs() <= 90. && b.abs() <= 180. { Ok((a, b)) } else { Err(format!("not on Earth: {lat} {lon}")) }
}

fn parse_query(line: &[u8]) -> Result<Query> {
    let [lat, lon, k, radius, token] = fields(line)?;
    let (lat, lon) = place(lat, lon)?;
    let radius: f64 = number(radius)?;
    if radius.is_nan() {
        return Err("bad radius".into());
    }
    let token = (token != "-").then(|| token.as_bytes().to_vec());
    Ok(Query { lat, lon, k: number(k)?, radius, token })
}

fn lines(bytes: &[u8]) -> impl Iterator<Item = &[u8]> {
    bytes.split(|&c| c == b'\n').filter(|l| !l.is_empty())
}

fn build(points: &str, path: &str, options: &[&str]) -> Result<()> {
    let (mut kind, mut workload) = (curve::Kind::Shape, vec![]);
    for o in options.chunks(2) {
        match o {
            ["--curve", "hilbert"] => kind = curve::Kind::Hilbert,
            ["--curve", "morton"] => kind = curve::Kind::Morton,
            ["--workload", file] => {
                kind = curve::Kind::Trained;
                workload = lines(&read(file)?).map(parse_query).collect::<Result<_>>()?;
            }
            _ => return Err(format!("unknown option {o:?}")),
        }
    }
    let (rows, words) = {
        let text = read(points)?;
        let mut names: HashMap<Vec<u8>, u32> = HashMap::new();
        let mut words = vec![];
        let mut rows = vec![];
        for (i, line) in lines(&text).enumerate() {
            let row = (|| {
                let [id, lat, lon, token] = fields(line)?;
                let (lat, lon) = place(lat, lon)?;
                let token = match names.get(token.as_bytes()) {
                    Some(&t) => t,
                    None => {
                        words.push(token.as_bytes().to_vec());
                        names.insert(token.as_bytes().to_vec(), words.len() as u32 - 1);
                        words.len() as u32 - 1
                    }
                };
                Ok(Row { lat, lon, id: number(id)?, token })
            })();
            rows.push(row.map_err(|e: String| format!("{points}:{}: {e}", i + 1))?);
        }
        (rows, words)
    };
    let image = index::build(rows, words, kind, &workload);
    // Never expose a half-written index.
    let part = format!("{path}.part");
    std::fs::write(&part, image).and_then(|_| std::fs::rename(&part, path)).map_err(|e| format!("{path}: {e}"))
}

extern "C" {
    fn mmap(addr: *mut u8, len: usize, prot: i32, flags: i32, fd: i32, offset: i64) -> *mut u8;
}

/// Map read-only for the life of the process.
fn map(path: &str) -> Result<&'static [u8]> {
    use std::os::fd::AsRawFd;
    let file = std::fs::File::open(path).map_err(|e| format!("{path}: {e}"))?;
    let len = file.metadata().map_err(|e| format!("{path}: {e}"))?.len() as usize;
    if len == 0 {
        return Err(format!("{path}: empty"));
    }
    // PROT_READ and MAP_SHARED are both 1 on Linux and Apple. Indexes are
    // replaced by rename, never edited, so the bytes stay constant.
    let p = unsafe { mmap(std::ptr::null_mut(), len, 1, 1, file.as_raw_fd(), 0) };
    if p as isize == -1 {
        return Err(format!("{path}: {}", std::io::Error::last_os_error()));
    }
    Ok(unsafe { std::slice::from_raw_parts(p, len) })
}

/// One answer line per input line, flushed. Bad input answers blank on
/// stdout, explains itself on stderr, and fails the process at the end.
fn serve(mut answer: impl FnMut(&[u8], &mut Vec<u8>) -> Result<()>) -> Result<()> {
    let (mut input, mut output) = (std::io::stdin().lock(), std::io::stdout().lock());
    let (mut line, mut out, mut bad) = (vec![], vec![], 0);
    loop {
        line.clear();
        if input.read_until(b'\n', &mut line).map_err(|e| e.to_string())? == 0 {
            return if bad == 0 { Ok(()) } else { Err(format!("{bad} bad lines")) };
        }
        out.clear();
        if let Err(e) = answer(&line, &mut out) {
            eprintln!("geocurve: {e}");
            bad += 1;
            out.clear();
        }
        out.push(b'\n');
        // Unbuffered: one write per answer is the flush.
        output.write_all(&out).and_then(|_| output.flush()).map_err(|e| e.to_string())?;
    }
}

fn digits(out: &mut Vec<u8>, mut x: u64) {
    let mut b = [0; 20];
    let mut i = 20;
    loop {
        i -= 1;
        b[i] = b'0' + (x % 10) as u8;
        x /= 10;
        if x == 0 {
            return out.extend(&b[i..]);
        }
    }
}

fn query(path: &str) -> Result<()> {
    let index = Index::open(map(path)?)?;
    let mut search = Search::default();
    serve(|line, out| {
        search.run(&index, &parse_query(line)?);
        for (i, id) in search.ids.iter().enumerate() {
            if i > 0 {
                out.push(b' ');
            }
            digits(out, *id);
        }
        Ok(())
    })
}

fn encode() -> Result<()> {
    let codec = codec::Codec::new();
    serve(|line, out| {
        let [lat, lon, error] = fields(line)?;
        let (lat, lon) = place(lat, lon)?;
        let code = codec.encode(lat, lon, number(error)?).ok_or("max error must be at least 3")?;
        Ok(out.extend(code.as_bytes()))
    })
}

fn decode() -> Result<()> {
    let codec = codec::Codec::new();
    serve(|line, out| {
        let code = line.strip_suffix(b"\n").unwrap_or(line);
        let (lat, lon) = codec.decode(code).ok_or("not a code")?;
        write!(out, "{lat}\t{lon}").map_err(|e| e.to_string())
    })
}

/// In-process kernel: per query line, nanoseconds (best of 5), blocks,
/// box groups, runs of the reference formula, results.
fn stats(path: &str, queries: &str) -> Result<()> {
    let index = Index::open(map(path)?)?;
    let queries: Vec<Query> = lines(&read(queries)?).map(parse_query).collect::<Result<_>>()?;
    let mut search = Search::default();
    let mut best = vec![u128::MAX; queries.len()];
    for _ in 0..5 {
        for (q, b) in queries.iter().zip(&mut best) {
            let start = std::time::Instant::now();
            search.run(&index, q);
            *b = start.elapsed().as_nanos().min(*b);
        }
    }
    let mut out = std::io::BufWriter::new(std::io::stdout().lock());
    for (q, b) in queries.iter().zip(best) {
        search.run(&index, q);
        writeln!(out, "{b}\t{}\t{}\t{}\t{}", search.blocks, search.groups, search.exact, search.ids.len()).map_err(|e| e.to_string())?;
    }
    Ok(())
}

fn shelves() -> Result<()> {
    for (i, used) in codec::Codec::new().used.iter().enumerate() {
        let room = 94u64.pow(i as u32 + 1);
        println!("{}\t{used}\t{room}\t{:.3}", i + 1, *used as f64 / room as f64);
    }
    Ok(())
}
