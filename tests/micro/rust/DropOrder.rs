// the order in which things end
struct N(String);
impl N { fn new(s: &str) -> N { println!("+{s}"); N(s.to_string()) } }
impl Drop for N { fn drop(&mut self) { println!("-{}", self.0); } }
struct Pair { a: N, b: N } struct Outer { p: Pair, n: N } impl Drop for Outer { fn drop(&mut self) { println!("outer {}", self.n.0); } }
enum E { One(N), Two { x: N, y: N }, Nil }
fn make(s: &str) -> N { let _l = N::new("local"); N::new(s) }
fn take(n: N) -> usize { println!("take {}", n.0); n.0.len() }
fn pass(n: N) -> N { n }
fn early(k: i32) -> Option<N> { let a = N::new("ea"); if k == 0 { return None; } let _b = N::new("eb"); if k == 1 { return Some(a); } let c = Some(N::new("ec")); c }
fn q(k: bool) -> Result<N, N> { let v = if k { Ok(N::new("ok")) } else { Err(N::new("err")) }; let g = v?; println!("got {}", g.0); Ok(g) }
fn main() {
    let _a = N::new("a"); let _ = N::new("ignored"); let _b = N::new("b");
    { let _c = N::new("c"); println!("block"); }
    let mut d = N::new("d1"); d = N::new("d2"); println!("assigned {}", d.0);
    let o = Outer { p: Pair { a: N::new("pa"), b: N::new("pb") }, n: N::new("on") }; drop(o);
    let p = Pair { b: N::new("2"), a: N::new("1") }; let Pair { a, .. } = p; println!("moved {}", a.0); drop(a); println!("--");
    println!("{}", take(make("m"))); println!("{}", take(N::new("tmp"))); let z = pass(pass(N::new("z"))); println!("z {}", z.0);
    for k in 0..3 { let r = early(k); println!("early {k} {}", r.is_some()); }
    for k in [true, false] { match q(k) { Ok(n) => println!("ok {}", n.0), Err(n) => println!("err {}", n.0) } }
    let mut v = vec![N::new("v0"), N::new("v1"), N::new("v2"), N::new("v3")]; v.remove(1); println!("removed"); v.truncate(2); println!("truncated"); let last = v.pop(); println!("popped {}", last.is_some()); v[0] = N::new("v0b"); v.push(N::new("v9")); v.swap(0, 1); println!("clear"); v.clear(); println!("cleared"); drop(last);
    let mut o = Some(N::new("opt")); if let Some(n) = &o { println!("see {}", n.0); } let t = o.take(); println!("taken {}", o.is_none()); o = Some(N::new("opt2")); let r = o.replace(N::new("opt3")); drop(r); println!("t {}", t.unwrap().0); println!("..");
    let e = [E::One(N::new("e1")), E::Two { x: N::new("x"), y: N::new("y") }, E::Nil]; for i in e { match i { E::One(n) => println!("one {}", n.0), E::Two { y, .. } => println!("two {}", y.0), E::Nil => println!("nil") } }
    let b: Box<dyn Fn()> = { let n = N::new("cap"); Box::new(move || println!("closure {}", n.0)) }; b(); drop(b);
    let s: String = { let n = N::new("scope"); n.0.clone() }; println!("{s}"); let t = (N::new("t0"), N::new("t1")); let (x, _) = t; println!("x {}", x.0); std::mem::forget(N::new("forgotten"));
    let m: std::collections::BTreeMap<i32, N> = [(2, "m2"), (1, "m1")].into_iter().map(|(k, s)| (k, N::new(s))).collect(); println!("{}", m.len()); drop(m); let mut w = N::new("w"); let old = std::mem::replace(&mut w, N::new("w2")); println!("old {}", old.0); let len = N::new("temp").0.len() + 1; println!("len {len}"); match N::new("matched").0.as_str() { "matched" => println!("arm"), _ => {} } println!("end");
}
