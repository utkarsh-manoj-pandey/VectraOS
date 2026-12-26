use std::fmt::{self, Debug, Display};
use std::ops::{Add, AddAssign, Index, IndexMut, Mul, Neg, Sub};
trait Animal {
    fn name(&self) -> String;
    fn sound(&self) -> String { "...".to_string() }
    fn speak(&self) -> String { format!("{} says {}", self.name(), self.sound()) }
}
struct Dog { name: String }
struct Cat;
impl Animal for Dog { fn name(&self) -> String { self.name.clone() } fn sound(&self) -> String { "woof".into() } }
impl Animal for Cat { fn name(&self) -> String { "Cat".into() } }
#[derive(Debug, Clone, Copy, PartialEq, Default)]
struct V2 { x: f64, y: f64 }
impl Add for V2 { type Output = V2; fn add(self, o: V2) -> V2 { V2 { x: self.x + o.x, y: self.y + o.y } } }
impl Sub for V2 { type Output = V2; fn sub(self, o: V2) -> V2 { V2 { x: self.x - o.x, y: self.y - o.y } } }
impl Mul<f64> for V2 { type Output = V2; fn mul(self, k: f64) -> V2 { V2 { x: self.x * k, y: self.y * k } } }
impl Mul<V2> for f64 { type Output = V2; fn mul(self, v: V2) -> V2 { v * self } }
impl Neg for V2 { type Output = V2; fn neg(self) -> V2 { V2 { x: -self.x, y: -self.y } } }
impl AddAssign for V2 { fn add_assign(&mut self, o: V2) { self.x += o.x; self.y += o.y; } }
struct Matrix<const R: usize, const C: usize> { d: [[i64; C]; R] }
impl<const R: usize, const C: usize> Matrix<R, C> {
    fn new() -> Self { Matrix { d: [[0; C]; R] } }
    fn transpose(&self) -> Matrix<C, R> { let mut m = Matrix::<C, R>::new(); for i in 0..R { for j in 0..C { m[(j, i)] = self[(i, j)]; } } m }
}
impl<const R: usize, const C: usize> Index<(usize, usize)> for Matrix<R, C> { type Output = i64; fn index(&self, i: (usize, usize)) -> &i64 { &self.d[i.0][i.1] } }
impl<const R: usize, const C: usize> IndexMut<(usize, usize)> for Matrix<R, C> { fn index_mut(&mut self, i: (usize, usize)) -> &mut i64 { &mut self.d[i.0][i.1] } }
#[derive(Debug)]
struct Stack<T> { items: Vec<T> }
impl<T: Clone + Debug> Stack<T> {
    fn new() -> Self { Stack { items: Vec::new() } }
    fn push(&mut self, t: T) { self.items.push(t); }
    fn pop(&mut self) -> Option<T> { self.items.pop() }
    fn peek(&self) -> Option<&T> { self.items.last() }
    fn len(&self) -> usize { self.items.len() }
    fn is_empty(&self) -> bool { self.items.is_empty() }
}
fn largest<T: PartialOrd + Copy>(xs: &[T]) -> T { let mut m = xs[0]; for &x in xs { if x > m { m = x; } } m }
fn show_all(items: &[Box<dyn Animal>]) { for a in items { println!("{}", a.speak()); } }
fn describe(x: &impl Display) -> String { format!("<{}>", x) }
fn make_adder(n: i32) -> impl Fn(i32) -> i32 { move |x| x + n }
fn make_boxed(n: i32) -> Box<dyn Fn(i32) -> i32> { if n > 0 { Box::new(move |x| x * n) } else { Box::new(|x| x) } }
fn apply<F: FnMut()>(mut f: F, times: usize) { for _ in 0..times { f(); } }
trait Zero { const ZERO: Self; fn is_zero(&self) -> bool; }
impl Zero for i32 { const ZERO: i32 = 0; fn is_zero(&self) -> bool { *self == 0 } }
impl Zero for f64 { const ZERO: f64 = 0.0; fn is_zero(&self) -> bool { *self == 0.0 } }
fn count_zero<T: Zero>(xs: &[T]) -> usize { xs.iter().filter(|x| x.is_zero()).count() }
trait Describe { fn describe(&self) -> String; }
impl<T: Debug> Describe for T { fn describe(&self) -> String { format!("«{:?}»", self) } }
struct Counter { n: u32 }
impl Iterator for Counter { type Item = u32; fn next(&mut self) -> Option<u32> { if self.n < 5 { self.n += 1; Some(self.n) } else { None } } }
struct Temp(f64);
impl From<Temp> for f64 { fn from(t: Temp) -> f64 { t.0 } }
impl From<i32> for Temp { fn from(t: i32) -> Temp { Temp(t as f64) } }
impl fmt::Display for Temp { fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result { write!(f, "{:.1}°C", self.0) } }
fn main() {
    show_all(&[Box::new(Dog { name: "Rex".into() }), Box::new(Cat)]);
    let a = V2 { x: 1.0, y: 2.0 };
    let mut b = a + V2 { x: 0.5, y: 0.5 } * 2.0 - -a;
    b += a;
    println!("{:?} {:?} {}", b, 2.0 * a, a == V2 { x: 1.0, y: 2.0 });
    let mut m = Matrix::<2, 3>::new();
    m[(0, 1)] = 5; m[(1, 2)] = 7;
    let t = m.transpose();
    println!("{:?} {:?} {}", m.d, t.d, t[(2, 1)]);
    let mut s: Stack<i32> = Stack::new();
    for i in 1..=3 { s.push(i * 10); }
    println!("{:?} {:?} {:?} {} {}", s.peek().cloned(), s.pop(), s.items.clone(), s.len(), s.is_empty());
    println!("{} {} {}", largest(&[3, 9, 2]), largest(&[1.5, 0.2]), largest(&['a', 'z', 'c']));
    println!("{} {}", describe(&5), describe(&"x"));
    println!("{} {} {}", make_adder(3)(4), make_boxed(3)(5), make_boxed(0)(5));
    let mut count = 0;
    apply(|| count += 2, 4);
    println!("{count}");
    println!("{} {} {} {}", count_zero(&[0, 1, 0]), count_zero(&[0.0, 1.0]), <i32 as Zero>::ZERO, f64::ZERO);
    println!("{} {}", 5.describe(), "x".describe());
    println!("{:?} {}", Counter { n: 0 }.zip(Counter { n: 2 }).map(|(a, b)| a * b).collect::<Vec<_>>(), Counter { n: 0 }.sum::<u32>());
    let f: f64 = Temp(36.6).into();
    let t: Temp = 20.into();
    println!("{} {} {}", f, t, Temp::from(5));
    let mut fns: Vec<(&str, fn(f64) -> f64)> = vec![("sqrt", f64::sqrt), ("abs", f64::abs)];
    fns.push(("dbl", |x| x * 2.0));
    for (n, f) in &fns { print!("{}={} ", n, f(16.0)); }
    println!();
    let words = vec!["apple", "bob", "cat"];
    let lens: Vec<usize> = words.iter().map(|w| w.len()).collect();
    println!("{:?}", lens);
    let compose = |f: fn(i32) -> i32, g: fn(i32) -> i32| move |x| g(f(x));
    println!("{}", compose(|x| x + 1, |x| x * 10)(4));
}
