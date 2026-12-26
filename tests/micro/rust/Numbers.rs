mod shapes {
    pub const UNIT: f64 = 1.0;
    pub static NAME: &str = "shapes";
    pub trait Area { fn area(&self) -> f64; fn scaled(&self, k: f64) -> f64 { self.area() * k } }
    #[derive(Debug, Clone)]
    pub struct Circle { pub r: f64, id: u32 }
    impl Circle { pub fn new(r: f64) -> Self { Self { r, id: next_id() } } pub fn id(&self) -> u32 { self.id } }
    impl Area for Circle { fn area(&self) -> f64 { std::f64::consts::PI * self.r * self.r * UNIT } }
    fn next_id() -> u32 { inner::BASE + 1 }
    pub mod inner { pub const BASE: u32 = 41; pub fn helper() -> &'static str { super::NAME } pub(crate) fn up() -> u32 { super::next_id() } }
    pub use self::inner::helper as help;
}
use shapes::{Area, Circle, inner::{self, BASE}};
macro_rules! square { ($x:expr) => { $x * $x }; }
macro_rules! maxm { ($x:expr) => { $x }; ($x:expr, $($r:expr),+) => {{ let a = $x; let b = maxm!($($r),+); if a > b { a } else { b } }}; }
macro_rules! hashmap { ($($k:expr => $v:expr),* $(,)?) => {{ let mut m = std::collections::BTreeMap::new(); $(m.insert($k, $v);)* m }}; }
macro_rules! make_struct { ($name:ident { $($f:ident : $t:ty),* }) => { #[derive(Debug)] struct $name { $($f: $t),* } impl $name { fn fields() -> Vec<&'static str> { vec![$(stringify!($f)),*] } } }; }
make_struct!(Config { host: String, port: u16 });
macro_rules! op { ($a:expr, plus, $b:expr) => { $a + $b }; ($a:expr, times, $b:expr) => { $a * $b }; }
static mut COUNTER: u32 = 0;
const PRIMES: [u32; 5] = [2, 3, 5, 7, 11];
const fn cube(x: i32) -> i32 { x * x * x }
const C27: i32 = cube(3);
type Pair<T> = (T, T);
fn swap<T>((a, b): Pair<T>) -> Pair<T> { (b, a) }
struct Temperature;
impl Temperature { const FREEZING: f64 = 32.0; fn c2f(c: f64) -> f64 { c * 9.0 / 5.0 + Self::FREEZING } }
#[derive(Debug, Clone, Copy, PartialEq, Eq, PartialOrd, Ord, Hash)]
#[repr(u8)]
enum Level { Low = 1, Mid = 5, High }
impl TryFrom<u8> for Level { type Error = String; fn try_from(n: u8) -> Result<Self, Self::Error> { match n { 1 => Ok(Level::Low), 5 => Ok(Level::Mid), 6 => Ok(Level::High), _ => Err(format!("bad level {n}")) } } }
fn gcd(a: u64, b: u64) -> u64 { if b == 0 { a } else { gcd(b, a % b) } }
fn sieve(n: usize) -> Vec<usize> { let mut p = vec![true; n + 1]; p[0] = false; p[1] = false; let mut i = 2; while i * i <= n { if p[i] { let mut j = i * i; while j <= n { p[j] = false; j += i; } } i += 1; } p.iter().enumerate().filter(|(_, b)| **b).map(|(i, _)| i).collect() }
fn main() {
    let c = Circle::new(2.0);
    println!("{:.3} {:.3} {} {}", c.area(), c.scaled(2.0), c.id(), shapes::NAME);
    println!("{} {} {} {}", inner::helper(), shapes::help(), BASE, inner::up());
    println!("{} {} {}", square!(3 + 1), maxm!(3, 9, 4), op!(2, plus, 3) + op!(2, times, 3));
    let m = hashmap! { "a" => 1, "b" => 2, };
    println!("{:?} {:?}", m, Config::fields());
    println!("{:?}", Config { host: "h".into(), port: 80 });
    unsafe { COUNTER += 5; let c = COUNTER; println!("{}", c); }
    println!("{} {} {}", PRIMES.iter().sum::<u32>(), C27, PRIMES[2..].len());
    println!("{:?} {}", swap((1, 2)), Temperature::c2f(100.0));
    println!("{:?} {:?} {} {}", Level::try_from(5), Level::try_from(9), Level::High as u8, Level::Low < Level::High);
    println!("{} {:?}", gcd(48, 18), sieve(30));
    let r: Result<Level, _> = 1u8.try_into(); println!("{:?}", r);
    println!("{:?} {:?}", u8::try_from(300i32).is_err(), i8::try_from(100u64));
    println!("{} {} {}", 300i32 as u8, -1i32 as u32, 3.99f64 as i32);
    println!("{} {} {}", f64::from(3), u64::from(7u32), i64::from(true));
    println!("{} {} {}", i32::MAX, u64::MAX, f32::EPSILON);
    println!("{:?} {:?}", 5i32.overflowing_add(i32::MAX), i32::MAX.saturating_add(1));
    println!("{} {} {} {}", 2i32.pow(10), 2f64.powi(-2), 2f64.powf(0.5), (10f64).ln());
    println!("{} {} {}", 17u32.leading_zeros(), 40u8.trailing_zeros(), 255u8.count_ones());
    println!("{:.4} {:.4} {}", 1f64.sin(), 0.5f64.atan2(1.0), 7.7f64.floor());
    println!("{} {} {}", 7.5f64.round(), -7.5f64.round(), 7.25f64.fract());
    println!("{} {}", 1u128 << 100, i128::MIN);
    println!("{} {}", std::mem::size_of::<u64>(), std::mem::size_of::<(u8, u32)>());
    let mut a = 1; let mut b = 2; std::mem::swap(&mut a, &mut b); println!("{a} {b}");
    let old = std::mem::replace(&mut a, 10); println!("{old} {a}");
    let mut s = String::from("take"); let t = std::mem::take(&mut s); println!("{t} {:?}", s);
    let tuple = ((1, 2), [3, 4]); let ((x, _), [_, y]) = tuple; println!("{x} {y} {}", tuple.0.1);
    let (mut p, q); p = 1; q = 2; p += q; println!("{p}");
    (p, _) = (9, 8); println!("{p}");
    let v = { let mut v = Vec::with_capacity(4); v.push(1u8); v }; println!("{:?} {}", v, v.capacity());
    println!("{}", if let 1..=9 = p { "digit" } else { "more" });
    println!("{} {}", line!(), module_path!());
    println!("{}", concat!("a", 1, 2.5, true));
}
