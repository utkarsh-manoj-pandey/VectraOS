use std::io::{self, BufRead, Read, Write};
use std::collections::BTreeMap;
#[derive(Debug)]
enum Cmd { Add(String, i64), Del(String), List, Quit, Bad(String) }
fn parse(l: &str) -> Cmd {
    let mut it = l.split_whitespace();
    match (it.next(), it.next(), it.next()) {
        (Some("add"), Some(n), Some(v)) => match v.parse() { Ok(v) => Cmd::Add(n.to_string(), v), Err(e) => Cmd::Bad(format!("{v}: {e}")) },
        (Some("del"), Some(n), None) => Cmd::Del(n.into()),
        (Some("list"), ..) => Cmd::List,
        (Some("quit") | Some("exit"), None, _) => Cmd::Quit,
        (None, ..) => Cmd::Bad("empty".into()),
        (Some(x), ..) => Cmd::Bad(format!("unknown command: {x}")),
    }
}
fn main() -> io::Result<()> {
    let stdin = io::stdin(); let mut out = io::stdout().lock();
    let mut first = String::new(); let n = stdin.read_line(&mut first)?; writeln!(out, "{n} {:?}", first.trim_end())?;
    let nums: Vec<i32> = first.split_whitespace().filter_map(|x| x.parse().ok()).collect(); writeln!(out, "{}", nums.iter().sum::<i32>())?;
    let mut db: BTreeMap<String, i64> = BTreeMap::new();
    for (i, line) in stdin.lock().lines().enumerate() {
        let line = line?; write!(out, "{}> ", i + 1)?; out.flush()?;
        match parse(&line) {
            Cmd::Add(n, v) => { let e = db.entry(n).or_insert(0); *e += v; writeln!(out, "ok {e}")?; }
            Cmd::Del(n) => writeln!(out, "{}", if db.remove(&n).is_some() { "gone" } else { "no such name" })?,
            Cmd::List => { writeln!(out)?; for (k, v) in &db { writeln!(out, "  {k:<8}|{v:>6}")?; } }
            Cmd::Quit => { writeln!(out, "bye")?; break; }
            c @ Cmd::Bad(_) => writeln!(out, "{c:?}")?,
        }
    }
    let mut rest = String::new(); io::stdin().read_to_string(&mut rest)?; writeln!(out, "rest {:?}", rest)?; writeln!(out, "{:?}", rest.lines().map(|l| l.len()).collect::<Vec<_>>())?;
    let e = io::Error::new(io::ErrorKind::Other, "custom"); writeln!(out, "{e} {e:?} {:?}", e.kind())?; eprintln!("to stderr");
    let r: Result<i32, Box<dyn std::error::Error>> = "12x".parse::<i32>().map_err(|e| e.into()); if let Err(e) = &r { writeln!(out, "{e} | {e:?}")?; }
    match std::fs::read_to_string("/nonexistent/file") { Ok(_) => {} Err(e) => writeln!(out, "{e} {:?}", e.kind())? }
    std::process::exit(if db.len() == 2 { 3 } else { 4 })
}
