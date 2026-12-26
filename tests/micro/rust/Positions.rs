use std::panic::{self, AssertUnwindSafe as A};
use std::collections::{HashMap, VecDeque};
use std::cell::RefCell;
struct S { v: Vec<i32>, a: [i32; 3], n: Vec<Vec<i32>>, m: HashMap<i32, i32> }
fn t<R>(f: impl FnOnce() -> R) { let _ = panic::catch_unwind(A(f)); }
fn main() {
    panic::set_hook(Box::new(|i| { let l = i.location().unwrap(); println!("{}:{}", l.line(), l.column()); }));
    let k = std::env::args().count() + 8;
    let mut s = S { v: vec![1], a: [1, 2, 3], n: vec![vec![1], vec![2]], m: HashMap::new() };
    let (mut v, mut a) = (vec![1, 2], [1, 2]);
    let sl = &v.clone()[..];
    let mut dq: VecDeque<i32> = VecDeque::new();
    t(|| v[k]);
    t(|| a[k]);
    t(|| sl[k]);
    t(|| s.v[k]);
    t(|| s.a[k]);
    t(|| s.n[0][k]);
    t(|| s.n[k][0]);
    t(|| s.m[&3]);
    t(|| dq[k]);
    t(|| v[k] = 5);
    t(|| a[k] = 5);
    t(|| v[k] += 5);
    t(|| s.n[1][k] += 5);
    t(|| dq[k] = 1);
    t(|| 1 + v[k]);
    t(|| (&v)[k]);
    t(|| v[1..k].len());
    t(|| a[1..k].len());
    t(|| sl[k..].len());
    t(|| &v[k]);
    t(|| { let r = &mut v; r[k] = 1; });
    t(|| v.iter().map(|x| sl[*x as usize + k]).sum::<i32>());
    let c = RefCell::new(5);
    t(|| { let _a = c.borrow_mut(); let _b = c.borrow(); });
    t(|| { let mut a = c.borrow_mut(); *a += 1; *c.borrow_mut() = 2; });
    println!("{:?}", c.try_borrow().is_ok());
}
