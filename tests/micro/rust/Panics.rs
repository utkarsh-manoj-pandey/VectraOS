// what happens when things go wrong: texts of panics as seen by catch_unwind, ranges, slices, RefCell, integers
use std::panic;
use std::cell::RefCell;
use std::collections::{HashMap, VecDeque, BTreeMap};
fn msg<F: FnOnce() -> R + panic::UnwindSafe, R>(name: &str, f: F) {
    match panic::catch_unwind(f) {
        Ok(_) => println!("{name}: fine"),
        Err(e) => { let s = if let Some(s) = e.downcast_ref::<&str>() { format!("&str {s}") } else if let Some(s) = e.downcast_ref::<String>() { format!("String {s}") } else { "?".into() }; println!("{name}: {s}"); }
    }
}
struct D(&'static str);
impl Drop for D { fn drop(&mut self) { println!("  drop {}{}", self.0, if std::thread::panicking() { " (panicking)" } else { "" }); } }
fn id<T>(x: T) -> T { std::hint::black_box(x) }
fn main() {
    panic::set_hook(Box::new(|i| { let l = i.location().unwrap(); let _ = l; println!("[hook] {}", i.payload().downcast_ref::<&str>().map(|s| s.to_string()).or_else(|| i.payload().downcast_ref::<String>().cloned()).unwrap_or_default()); }));
    let v = vec![1, 2, 3]; let e: Vec<i32> = vec![]; let s = String::from("héllo wörld");
    msg("index", || id(&v)[id(7)]);
    msg("range1", || id(&v)[id(2)..id(9)].len());
    msg("range2", || id(&v)[id(3)..id(1)].len());
    msg("range3", || id(&v)[id(5)..].len());
    msg("range4", || id(&v)[..=id(3)].len());
    msg("str1", || s[id(0)..id(2)].len());
    msg("str2", || s[id(0)..id(50)].len());
    msg("str3", || s[id(9)..id(3)].len());
    msg("str4", || s[id(20)..].len());
    msg("div", || id(1) / id(0)); msg("rem", || id(1) % id(0)); msg("add", || id(i32::MAX) + id(1)); msg("sub", || id(0usize) - id(1)); msg("mul", || id(i64::MAX) * id(2)); msg("neg", || -id(i8::MIN)); msg("shl", || id(1u8) << id(8)); msg("minover", || id(i32::MIN) / id(-1)); msg("abs", || id(i32::MIN).abs()); msg("pow", || id(10i32).pow(id(10)));
    msg("unwrap", || id(None::<i32>).unwrap()); msg("expect", || id(None::<i32>).expect("need it")); msg("unwraperr", || "x".parse::<i32>().unwrap()); msg("expecterr", || "".parse::<u8>().expect("number")); msg("unwrap_err", || Ok::<i32, String>(3).unwrap_err());
    msg("assert", || assert!(id(1) == 2)); msg("assert2", || assert!(id(1) == 2, "one is {}", 1)); msg("asserteq", || assert_eq!(id(1), 2)); msg("asserteq2", || assert_eq!(id("a"), "b", "texts {}", "differ")); msg("assertne", || assert_ne!(id(3), 3)); msg("debug", || debug_assert!(id(false), "dbg"));
    msg("panic", || panic!()); msg("todo", || todo!()); msg("unimpl", || unimplemented!("later")); msg("unreach", || unreachable!()); msg("unreach2", || unreachable!("state {}", 5));
    let c = RefCell::new(5); msg("borrow", panic::AssertUnwindSafe(|| { let _a = c.borrow_mut(); let _b = c.borrow(); })); msg("borrowmut", panic::AssertUnwindSafe(|| { let _a = c.borrow(); let _b = c.borrow_mut(); }));
    let m: HashMap<&str, i32> = HashMap::new(); let bm: BTreeMap<i32, i32> = BTreeMap::new(); let dq: VecDeque<i32> = VecDeque::new(); msg("map", || m["x"]); msg("bmap", || bm[&1]); msg("deque", || dq[id(1)]);
    msg("remove", || { let mut v = v.clone(); v.remove(id(5)) }); msg("insert", || { let mut v = v.clone(); v.insert(id(5), 1) }); msg("swap_remove", || { let mut v = e.clone(); v.swap_remove(id(0)) }); msg("split_at", || id(&v).split_at(id(9)).0.len()); msg("drain", || { let mut v = v.clone(); v.drain(id(1)..id(7)).count() }); msg("swap", || { let mut v = v.clone(); v.swap(id(0), id(3)) }); msg("copy", || { let mut a = [0; 2]; a.copy_from_slice(&id(&v)[..]); }); msg("chunks", || id(&v).chunks(id(0)).count()); msg("step", || (0..3).step_by(id(0)).count()); msg("truncate", || { let mut s = s.clone(); s.truncate(id(2)) }); msg("sremove", || { let mut s = s.clone(); s.remove(id(50)) }); msg("sinsert", || { let mut s = s.clone(); s.insert(id(2), 'x') }); msg("rotate", || { let mut v = v.clone(); v.rotate_left(id(4)) }); msg("clamp", || id(1).clamp(id(5), id(2))); msg("split_off", || { let mut v = v.clone(); v.split_off(id(4)) }); msg("digit", || char::from_digit(1, id(40))); msg("radix", || i32::from_str_radix("1", id(40)));
    msg("nested", || { let _a = D("a"); let _b = D("b"); if id(true) { panic!("inside"); } });
    let r = panic::catch_unwind(|| { let _x = D("x"); 5 }); println!("{r:?}"); let _ = panic::take_hook(); println!("end");
}
