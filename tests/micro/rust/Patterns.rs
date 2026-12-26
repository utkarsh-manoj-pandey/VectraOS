use std::collections::HashMap;
use std::fmt::{Debug, Display};
use std::marker::PhantomData;
use std::rc::Rc;
use std::cell::RefCell;
use std::borrow::Cow;
use std::any::Any;
trait Shape { fn area(&self) -> f64; fn name(&self) -> &str { "shape" } fn as_any(&self) -> &dyn Any; }
struct Sq(f64); struct Ci(f64);
impl Shape for Sq { fn area(&self) -> f64 { self.0 * self.0 } fn name(&self) -> &str { "square" } fn as_any(&self) -> &dyn Any { self } }
impl Shape for Ci { fn area(&self) -> f64 { 3.0 * self.0 * self.0 } fn as_any(&self) -> &dyn Any { self } }
trait Visitor { type Out; fn visit(&mut self, n: &Item) -> Self::Out; }
enum Item { Leaf(i32), Group(Vec<Item>) }
struct Sum; struct Depth(usize);
impl Visitor for Sum { type Out = i32; fn visit(&mut self, n: &Item) -> i32 { match n { Item::Leaf(x) => *x, Item::Group(v) => v.iter().map(|i| self.visit(i)).sum() } } }
impl Visitor for Depth { type Out = usize; fn visit(&mut self, n: &Item) -> usize { match n { Item::Leaf(_) => 0, Item::Group(v) => { self.0 += 1; 1 + v.iter().map(|i| self.visit(i)).max().unwrap_or(0) } } } }
struct Observer { log: Rc<RefCell<Vec<String>>> }
struct Subject<'a> { obs: Vec<Box<dyn Fn(&str) + 'a>> }
impl<'a> Subject<'a> { fn on(&mut self, f: impl Fn(&str) + 'a) { self.obs.push(Box::new(f)); } fn emit(&self, e: &str) { for o in &self.obs { o(e); } } }
#[derive(Debug, Clone, Default)]
struct Req { url: String, headers: Vec<(String, String)>, body: Option<String>, retries: u32 }
#[derive(Default)]
struct ReqBuilder { r: Req }
impl ReqBuilder { fn new(u: &str) -> Self { ReqBuilder { r: Req { url: u.to_owned(), retries: 3, ..Default::default() } } } fn header(mut self, k: &str, v: &str) -> Self { self.r.headers.push((k.into(), v.into())); self } fn body(mut self, b: impl Into<String>) -> Self { self.r.body = Some(b.into()); self } fn build(self) -> Req { self.r } }
struct Meters<T> { v: f64, _p: PhantomData<T> }
struct Typed; impl<T> Meters<T> { fn new(v: f64) -> Self { Self { v, _p: PhantomData } } }
fn print_all<T>(xs: &[T]) where T: Display { let s: Vec<String> = xs.iter().map(|x| format!("<{x}>")).collect(); println!("{}", s.join("")); }
fn pair_max<A, B>(a: A, b: B) -> String where A: Into<f64> + Copy, B: Into<f64> + Copy { let (x, y): (f64, f64) = (a.into(), b.into()); if x > y { format!("first {x}") } else { format!("second {y}") } }
fn norm(s: &str) -> Cow<str> { if s.contains(' ') { Cow::Owned(s.replace(' ', "_")) } else { Cow::Borrowed(s) } }
struct Fib { a: u64, b: u64 }
impl Iterator for Fib { type Item = u64; fn next(&mut self) -> Option<u64> { let r = self.a; self.a = self.b; self.b += r; Some(r) } }
fn evens() -> impl Iterator<Item = u64> { Fib { a: 0, b: 1 }.filter(|x| x % 2 == 0) }
fn dynit<'a>(v: &'a [i32], rev: bool) -> Box<dyn Iterator<Item = &'a i32> + 'a> { if rev { Box::new(v.iter().rev()) } else { Box::new(v.iter()) } }
struct Grid { w: usize, cells: Vec<u8> }
impl Grid { fn rows(&self) -> impl Iterator<Item = &[u8]> + '_ { self.cells.chunks(self.w) } fn step(&self) -> Grid { let h = self.cells.len() / self.w; let mut n = vec![0; self.cells.len()]; for y in 0..h { for x in 0..self.w { let mut c = 0; for dy in [h - 1, 0, 1] { for dx in [self.w - 1, 0, 1] { if dy != 0 || dx != 0 { c += self.cells[(y + dy) % h * self.w + (x + dx) % self.w]; } } } n[y * self.w + x] = match (self.cells[y * self.w + x], c) { (1, 2) | (1, 3) | (0, 3) => 1, _ => 0 }; } } Grid { w: self.w, cells: n } } }
impl IntoIterator for Grid { type Item = u8; type IntoIter = std::vec::IntoIter<u8>; fn into_iter(self) -> Self::IntoIter { self.cells.into_iter() } }
impl<'a> IntoIterator for &'a Req { type Item = &'a (String, String); type IntoIter = std::slice::Iter<'a, (String, String)>; fn into_iter(self) -> Self::IntoIter { self.headers.iter() } }
fn debug_it<T: Debug + ?Sized>(t: &T) -> String { format!("{:?}", t) }
fn main() {
    let shapes: Vec<Box<dyn Shape>> = vec![Box::new(Sq(2.0)), Box::new(Ci(1.0))];
    println!("{:?}", shapes.iter().map(|s| (s.name().to_string(), s.area())).collect::<Vec<_>>());
    println!("{}", shapes.iter().filter(|s| s.as_any().downcast_ref::<Sq>().is_some()).count());
    let best = shapes.iter().max_by(|a, b| a.area().partial_cmp(&b.area()).unwrap()).unwrap(); println!("{}", best.name());
    let t = Item::Group(vec![Item::Leaf(1), Item::Group(vec![Item::Leaf(2), Item::Leaf(3)]), Item::Group(vec![])]);
    let mut d = Depth(0); println!("{} {} {}", Sum.visit(&t), d.visit(&t), d.0);
    let o = Observer { log: Rc::new(RefCell::new(vec![])) };
    { let mut s = Subject { obs: vec![] }; let l = o.log.clone(); s.on(move |e| l.borrow_mut().push(format!("A:{e}"))); let l2 = &o.log; s.on(move |e| l2.borrow_mut().push(format!("B:{}", e.len()))); s.emit("start"); s.emit("end!"); }
    println!("{:?} {}", o.log.borrow(), Rc::strong_count(&o.log));
    let r = ReqBuilder::new("http://x").header("a", "1").header("b", "2").body("data").build();
    println!("{r:?}"); for (k, v) in &r { print!("{k}={v};"); } println!();
    let r2 = Req { retries: 9, ..r.clone() }; println!("{} {} {:?}", r2.retries, r2.url, r2.body.as_deref());
    println!("{}", Meters::<Typed>::new(2.5).v);
    print_all(&[1, 2]); print_all(&["a", "b"]); println!("{} {}", pair_max(1.5f32, 2), pair_max(7u8, 3.0));
    for s in ["a b", "ab"] { match norm(s) { Cow::Owned(o) => println!("owned {o}"), Cow::Borrowed(b) => println!("borrowed {b}") } }
    println!("{:?} {}", evens().take(6).collect::<Vec<_>>(), Fib { a: 0, b: 1 }.skip(10).next().unwrap());
    println!("{:?} {:?}", dynit(&[1, 2, 3], true).collect::<Vec<_>>(), dynit(&[1, 2, 3], false).map(|x| x * 2).collect::<Vec<_>>());
    let mut g = Grid { w: 5, cells: vec![0; 25] }; for i in [7, 12, 17] { g.cells[i] = 1; } let g2 = g.step(); for r in g2.rows() { println!("{}", r.iter().map(|&c| if c == 1 { '#' } else { '.' }).collect::<String>()); } println!("{}", g2.into_iter().map(u32::from).sum::<u32>());
    println!("{} {} {}", debug_it("x"), debug_it(&[1, 2][..]), debug_it(&Some('c')));
    let mut reg: HashMap<String, Box<dyn FnMut(i32) -> i32>> = HashMap::new(); let mut total = 0; reg.insert("acc".into(), Box::new(move |x| { total += x; total })); reg.insert("dbl".into(), Box::new(|x| x * 2));
    for i in 1..=3 { if let Some(f) = reg.get_mut("acc") { print!("{} ", f(i)); } } println!("{}", reg.get_mut("dbl").unwrap()(21));
    let words = ["one", "two", "three", "four"]; let by_len = words.iter().fold(std::collections::BTreeMap::new(), |mut m, w| { m.entry(w.len()).or_insert_with(Vec::new).push(*w); m }); println!("{by_len:?}");
    let v: Vec<Box<dyn Any>> = vec![Box::new(5i32), Box::new("str"), Box::new(String::from("own"))]; for a in &v { if let Some(i) = a.downcast_ref::<i32>() { print!("i32 {i} "); } else if let Some(s) = a.downcast_ref::<&str>() { print!("str {s} "); } else { print!("other "); } } println!();
}
