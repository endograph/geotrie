mod code;
mod geo;
mod roots;
mod search;
mod store;

use std::fs::File;
use std::io::{stdin, stdout, BufRead, BufWriter, Result, Write};
use std::os::fd::AsRawFd;
use std::path::Path;
use store::{bad, Options, Store};

extern "C" {
    fn mmap(at: *mut u8, len: usize, prot: i32, flags: i32, fd: i32, offset: i64) -> *mut u8;
}

/// Map a file read-only for the life of the process.
fn map(path: &str) -> Result<&'static [u8]> {
    let file = File::open(path)?;
    let len = file.metadata()?.len() as usize;
    if len == 0 {
        return Err(bad("empty index"));
    }
    // PROT_READ, MAP_PRIVATE. Builds replace indexes by rename, never in place.
    let at = unsafe { mmap(std::ptr::null_mut(), len, 1, 2, file.as_raw_fd(), 0) };
    if at as isize == -1 {
        return Err(std::io::Error::last_os_error());
    }
    Ok(unsafe { std::slice::from_raw_parts(at, len) })
}

struct Query<'a> {
    lat: f64,
    lon: f64,
    k: usize,
    radius: f64,
    word: &'a str,
}

fn query(line: &str) -> Option<Query<'_>> {
    let f: Vec<&str> = line.split('\t').collect();
    let &[lat, lon, k, radius, word] = &f[..] else { return None };
    let q = Query { lat: lat.parse().ok()?, lon: lon.parse().ok()?, k: k.parse().ok()?, radius: radius.parse().ok()?, word };
    (q.lat.abs() <= 90. && q.lon.abs() <= 180. && !q.radius.is_nan()).then_some(q)
}

/// Answer every input line with one output line, flushed before reading the next.
fn serve(mut answer: impl FnMut(&str, &mut Vec<u8>) -> Option<()>, flush: bool) -> Result<()> {
    let mut input = stdin().lock();
    let mut output = BufWriter::with_capacity(1 << 16, stdout().lock());
    let (mut line, mut out) = (String::new(), vec![]);
    while { line.clear(); input.read_line(&mut line)? > 0 } {
        let text = line.strip_suffix('\n').unwrap_or(&line);
        out.clear();
        if answer(text, &mut out).is_none() {
            output.flush()?;
            return Err(bad(format!("cannot answer {text:?}")));
        }
        out.push(b'\n');
        output.write_all(&out)?;
        if flush {
            output.flush()?;
        }
    }
    output.flush()
}

fn put(ids: impl Iterator<Item = u64>, out: &mut Vec<u8>) {
    for id in ids {
        if !out.is_empty() {
            out.push(b' ');
        }
        let (mut digits, mut n, mut at) = ([0u8; 20], id, 20);
        while { at -= 1; digits[at] = b'0' + (n % 10) as u8; n /= 10; n > 0 } {}
        out.extend(&digits[at..]);
    }
}

fn encode(line: &str, out: &mut Vec<u8>) -> Option<()> {
    let f: Vec<f64> = line.split('\t').map(|x| x.parse().ok()).collect::<Option<_>>()?;
    let &[lat, lon, error] = &f[..] else { return None };
    (lat.abs() <= 90. && lon.abs() <= 180.).then_some(())?;
    out.extend(code::encode(lat, lon, error)?.bytes());
    Some(())
}

fn decode(line: &str, out: &mut Vec<u8>) -> Option<()> {
    let (lat, lon) = code::decode(line)?.centre();
    write!(out, "{lat}\t{lon}").ok()
}

/// In-process latency: best of `repeat` runs per query, with work counters.
fn bench(index: &str, queries: &str, repeat: usize) -> Result<()> {
    let store = Store::open(map(index)?)?;
    let mut searcher = search::Searcher::default();
    println!("ns\tgroups\tblocks\trows\tfinalists\tresults");
    for line in std::fs::read_to_string(queries)?.lines() {
        let q = query(line).ok_or_else(|| bad(line))?;
        let mut best = u128::MAX;
        let mut found = 0;
        for _ in 0..repeat {
            let start = std::time::Instant::now();
            found = searcher.near(&store, q.lat, q.lon, q.k, q.radius, q.word.as_bytes()).len();
            best = best.min(start.elapsed().as_nanos());
        }
        let w = searcher.work;
        println!("{best}\t{}\t{}\t{}\t{}\t{found}", w.groups, w.blocks, w.rows, w.finalists);
    }
    Ok(())
}

fn run(args: &[&str]) -> Result<()> {
    match args {
        ["build", points, index, flags @ ..] => {
            let mut options = Options::default();
            for flag in flags {
                match *flag {
                    "--address-boxes" => options.address_boxes = true,
                    "--hilbert" => options.hilbert = true,
                    _ => return Err(bad(format!("unknown option {flag}"))),
                }
            }
            if options.address_boxes && options.hilbert {
                return Err(bad("address boxes need address order"));
            }
            store::build(Path::new(points), Path::new(index), options)
        }
        ["query", index] => {
            let store = Store::open(map(index)?)?;
            let mut searcher = search::Searcher::default();
            serve(|line, out| {
                let q = query(line)?;
                put(searcher.near(&store, q.lat, q.lon, q.k, q.radius, q.word.as_bytes()).iter().map(|r| r.1), out);
                Some(())
            }, true)
        }
        ["encode"] => serve(encode, false),
        ["decode"] => serve(decode, false),
        ["within", index] => {
            let store = Store::open(map(index)?)?;
            serve(|line, out| {
                let (a, b) = store.prefix(line)?;
                let mut ids: Vec<u64> = (a..b).map(|r| store.id(r)).collect();
                ids.sort_unstable();
                put(ids.into_iter(), out);
                Some(())
            }, true)
        }
        ["stat", index] => {
            let store = Store::open(map(index)?)?;
            println!("rows\t{}\nwords\t{}", store.at.rows, store.at.words);
            store.anatomy().iter().for_each(|(name, bytes)| println!("{name}\t{bytes}"));
            Ok(())
        }
        ["bench", index, queries, repeat] => {
            bench(index, queries, repeat.parse().map_err(|_| bad("repeat"))?)
        }
        _ => Err(bad("usage: run build POINTS INDEX | query INDEX | encode | decode | within INDEX | stat INDEX | bench INDEX QUERIES REPEAT")),
    }
}

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let args: Vec<&str> = args.iter().map(String::as_str).collect();
    if let Err(e) = run(&args) {
        if e.kind() != std::io::ErrorKind::BrokenPipe {
            eprintln!("trie-opus: {e}");
        }
        std::process::exit(1);
    }
}
