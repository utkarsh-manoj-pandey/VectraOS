use std::time::Duration;
use std::ops::*;
#[derive(Debug, Clone, Copy, PartialEq, Default)]
struct V2 { x: f64, y: f64 }
impl Add for V2 { type Output = V2; fn add(self, o: V2) -> V2 { V2 { x: self.x + o.x, y: self.y + o.y } } }
impl<'a> Add<&'a V2> for &'a V2 { type Output = V2; fn add(self, o: &V2) -> V2 { V2 { x: self.x + o.x, y: self.y + o.y } } }
impl Mul<f64> for V2 { type Output = V2; fn mul(self, k: f64) -> V2 { V2 { x: self.x * k, y: self.y * k } } }
impl Mul<V2> for f64 { type Output = V2; fn mul(self, v: V2) -> V2 { v * self } }
impl Neg for V2 { type Output = V2; fn neg(self) -> V2 { V2 { x: -self.x, y: -self.y } } }
impl AddAssign for V2 { fn add_assign(&mut self, o: V2) { self.x += o.x; self.y += o.y; } }
impl std::iter::Sum for V2 { fn sum<I: Iterator<Item = V2>>(i: I) -> V2 { i.fold(V2::default(), |a, b| a + b) } }
impl<'a> std::iter::Sum<&'a V2> for V2 { fn sum<I: Iterator<Item = &'a V2>>(i: I) -> V2 { i.fold(V2::default(), |a, b| &a + b) } }
#[derive(Debug, Clone, PartialEq)]
struct Matrix<const R: usize, const C: usize>([[i64; C]; R]);
impl<const R: usize, const C: usize, const K: usize> Mul<&Matrix<C, K>> for &Matrix<R, C> { type Output = Matrix<R, K>; fn mul(self, o: &Matrix<C, K>) -> Matrix<R, K> { let mut m = [[0; K]; R]; for i in 0..R { for j in 0..K { m[i][j] = (0..C).map(|k| self.0[i][k] * o.0[k][j]).sum(); } } Matrix(m) } }
impl<const R: usize, const C: usize> Index<(usize, usize)> for Matrix<R, C> { type Output = i64; fn index(&self, (r, c): (usize, usize)) -> &i64 { &self.0[r][c] } }
impl<const R: usize, const C: usize> IndexMut<(usize, usize)> for Matrix<R, C> { fn index_mut(&mut self, (r, c): (usize, usize)) -> &mut i64 { &mut self.0[r][c] } }
#[derive(Clone, Copy, PartialEq, Eq, Hash, PartialOrd, Ord)]
struct Flags(u8);
impl Flags { const A: Flags = Flags(1); const B: Flags = Flags(2); const ALL: Flags = Flags(Self::A.0 | Self::B.0); fn has(self, o: Flags) -> bool { self & o == o } }
impl BitOr for Flags { type Output = Self; fn bitor(self, o: Self) -> Self { Flags(self.0 | o.0) } }
impl BitAnd for Flags { type Output = Self; fn bitand(self, o: Self) -> Self { Flags(self.0 & o.0) } }
impl Not for Flags { type Output = Self; fn not(self) -> Self { Flags(!self.0 & 3) } }
impl BitOrAssign for Flags { fn bitor_assign(&mut self, o: Self) { self.0 |= o.0 } }
impl std::fmt::Debug for Flags { fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result { let mut v = vec![]; if self.has(Self::A) { v.push("A"); } if self.has(Self::B) { v.push("B"); } write!(f, "Flags({})", if v.is_empty() { "-".to_string() } else { v.join("|") }) } }
struct Stack<T> { v: Vec<T> }
impl<T> Deref for Stack<T> { type Target = Vec<T>; fn deref(&self) -> &Vec<T> { &self.v } }
impl<T> DerefMut for Stack<T> { fn deref_mut(&mut self) -> &mut Vec<T> { &mut self.v } }
fn gcd<T>(a: T, b: T) -> T where T: Copy + PartialEq + Rem<Output = T> + Default { if b == T::default() { a } else { gcd(b, a % b) } }
fn apply<F, G>(f: F, g: G) -> impl Fn(i32) -> i32 where F: Fn(i32) -> i32, G: Fn(i32) -> i32 { move |x| g(f(x)) }
fn main() {
    let (a, b) = (V2 { x: 1.0, y: 2.0 }, V2 { x: 0.5, y: -1.5 }); let mut c = a + b * 2.0; c += -a; println!("{c:?} {:?} {:?}", &a + &b, 2.0 * a);
    let vs = [a, b, c]; println!("{:?} {:?}", vs.iter().sum::<V2>(), vs.iter().copied().sum::<V2>());
    let m = Matrix([[1, 2, 3], [4, 5, 6]]); let n = Matrix([[1, 0], [0, 1], [2, 2]]); let mut p = &m * &n; p[(0, 0)] += 100; println!("{p:?} {}", p[(1, 1)]);
    let mut f = Flags::A; println!("{f:?} {:?} {:?} {}", !f, f | Flags::B, Flags::ALL.has(Flags::B)); f |= Flags::B; println!("{f:?} {:?} {}", f & Flags::B, f > Flags::A);
    let mut s = Stack { v: vec![3, 1, 2] }; s.push(9); s.sort(); println!("{} {:?} {:?} {}", s.len(), s.last(), s.iter().rev().collect::<Vec<_>>(), s[0]);
    println!("{} {}", gcd(48u32, 18), gcd(17i64, 5)); println!("{}", apply(|x| x + 1, |x| x * 10)(4));
    for d in [Duration::from_secs(5), Duration::from_millis(1500), Duration::from_micros(2_500), Duration::from_nanos(999), Duration::new(3, 1), Duration::from_secs_f64(0.25), Duration::ZERO, Duration::from_millis(100)] { print!("{d:?} {} {} | ", d.as_millis(), d.as_secs_f64()); } println!();
    let d = Duration::from_secs(90) + Duration::from_millis(250); println!("{:?} {:?} {:?} {:.1?} {:?} {}", d * 2, d / 4, d.checked_sub(Duration::from_secs(100)), Duration::from_micros(1234), d.saturating_sub(Duration::from_secs(200)), d > Duration::from_secs(90)); println!("{} {} {}", d.as_secs(), d.subsec_millis(), d.subsec_nanos());
    println!("{:?} {:?} {:?}", 1e15f64, 1e16f64, 1.5e300); println!("{:?} {:?} {:?} {:?}", 1e-4f64, 1e-5f64, 0.00012f64, 1.0e-7f32); println!("{} {} {}", 1e21f64, 1e-7f64, f64::MAX); println!("{:?} {:?} {:?} {}", f64::NAN, -f64::INFINITY, -0.0f64, 0.1 + 0.2); println!("{:e} {:E} {:.2e}", 1234.5f64, 0.00012f64, 123456.0f64);
    let e: [f64; 0] = []; println!("{} {} {:?}", e.iter().sum::<f64>(), e.iter().product::<f64>(), e.iter().cloned().fold(f64::NEG_INFINITY, f64::max)); println!("{} {}", Vec::<i32>::new().iter().sum::<i32>(), [1.5f32, 2.5].iter().sum::<f32>());
    println!("{:?} {:?}", i32::MAX.checked_add(1), 250u8.saturating_add(10)); println!("{:?} {} {}", 5i32.overflowing_sub(10), (-7i32).rem_euclid(3), (-7i32) / 2); println!("{} {} {}", 300i32 as u8, -1i32 as u32, 3.99f64 as i32); println!("{} {} {}", f64::NAN as i32, 1e20 as i32, -5.0 as u8); println!("{} {} {}", u8::MAX as char, 'a' as u32, 97u8 as char); println!("{} {}", i64::pow(2, 40), 2f64.powi(-2)); println!("{:.3} {:.3} {:.3}", 2f64.sqrt(), 1f64.exp(), std::f64::consts::LN_2); println!("{} {} {} {}", 2.5f64.round(), -2.5f64.round(), 2.5f64.round_ties_even(), 7.0f64.rem_euclid(-3.0)); println!("{:?} {:?}", 1.0f64.total_cmp(&2.0), f64::NAN.partial_cmp(&1.0)); println!("{} {}", 1u32.leading_zeros(), 40u64.trailing_zeros());
}
