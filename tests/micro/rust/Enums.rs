use std::collections::HashMap;
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, PartialOrd, Ord)]
enum Suit { Hearts, Spades }
#[derive(Debug, Clone, PartialEq)]
enum Expr { Num(f64), Add(Box<Expr>, Box<Expr>), Mul(Box<Expr>, Box<Expr>), Neg(Box<Expr>), Var(String) }
use Expr::*;
fn eval(e: &Expr, env: &HashMap<String, f64>) -> Result<f64, String> {
    match e {
        Num(n) => Ok(*n),
        Add(a, b) => Ok(eval(a, env)? + eval(b, env)?),
        Mul(a, b) => Ok(eval(a, env)? * eval(b, env)?),
        Neg(a) => eval(a, env).map(|x| -x),
        Var(name) => env.get(name).copied().ok_or_else(|| format!("unknown variable: {}", name)),
    }
}
fn classify(n: i32) -> &'static str {
    match n {
        i32::MIN..=-1 => "negative",
        0 => "zero",
        1 | 2 | 3 => "small",
        x if x % 2 == 0 => "even",
        _ => "odd",
    }
}
struct Rect { w: u32, h: u32 }
impl Rect {
    const SIDES: u32 = 4;
    fn new(w: u32, h: u32) -> Self { Rect { w, h } }
    fn square(s: u32) -> Self { Self::new(s, s) }
    fn area(&self) -> u32 { self.w * self.h }
    fn grow(&mut self, by: u32) -> &mut Self { self.w += by; self.h += by; self }
    fn into_tuple(self) -> (u32, u32) { (self.w, self.h) }
}
fn main() {
    let mut env = HashMap::new();
    env.insert("x".to_string(), 3.0);
    let e = Add(Box::new(Num(1.5)), Box::new(Mul(Box::new(Var("x".into())), Box::new(Neg(Box::new(Num(2.0)))))));
    println!("{:?} = {:?}", e, eval(&e, &env));
    println!("{:?}", eval(&Var("y".into()), &env));
    for n in [-5, 0, 2, 10, 11] { print!("{} ", classify(n)); }
    println!();
    let mut r = Rect::square(3);
    r.grow(1).grow(2);
    println!("{} {} {:?}", r.area(), Rect::SIDES, r.into_tuple());
    let s = Suit::Hearts;
    println!("{:?} {} {} {}", s, s as i32, Suit::Spades as u8, s < Suit::Spades);
    let mut opt = Some(3);
    if let Some(x) = opt { println!("x = {x}"); }
    while let Some(i) = opt { if i == 0 { opt = None; } else { print!("{i} "); opt = Some(i - 1); } }
    println!("{:?}", opt);
    let Some(z) = Some(5) else { panic!("no") };
    println!("{z}");
    let t = (1, (2.5, "three"), [4, 5, 6]);
    let (a, (b, c), [d, .., f]) = t;
    println!("{a} {b} {c} {d} {f}");
    let v = vec![1, 2, 3, 4, 5];
    match v.as_slice() {
        [first, middle @ .., last] => println!("{first} {middle:?} {last}"),
        [] => println!("empty"),
        [_] => println!("one"),
    }
    let msg = match t.0 { n @ 1..=5 => format!("small {n}"), n => format!("big {n}") };
    println!("{msg}");
    let x = loop { env.insert("k".into(), 1.0); if env.len() == 2 { break env["k"] + 1.0; } };
    println!("{x}");
    'outer: for i in 0..5 {
        for j in 0..5 {
            if j == 3 { continue 'outer; }
            if i == 2 { break 'outer; }
            print!("({i},{j}) ");
        }
    }
    println!();
    let label = 'blk: { if v.len() > 3 { break 'blk "long"; } "short" };
    println!("{label}");
    let r = &v[1..4];
    println!("{:?} {}", r, r.iter().map(|x| x * x).sum::<i32>());
    let mut arr = [[0; 3]; 2];
    arr[1][2] = 7;
    println!("{:?} {}", arr, arr.len());
    let num = -17i32;
    println!("{} {} {} {}", num / 5, num % 5, num.rem_euclid(5), num.div_euclid(5));
    println!("{}", if num < 0 { "neg" } else { "pos" });
    let bits = 0b1010_1100u8;
    println!("{} {} {} {}", bits >> 2, bits << 1, !bits, bits & 0x0f);
    println!("{:?} {:?}", 250u8.checked_add(10), 250u8.wrapping_add(10));
    println!("{}", (0..=10).rev().step_by(3).map(|x| x.to_string()).collect::<Vec<_>>().join(","));
}
