use std::sync::{Arc, Mutex, RwLock}; use std::thread;
fn main() {
    let m = Mutex::new(1); let r = thread::scope(|s| s.spawn(|| { let _g = m.lock().unwrap(); panic!("p"); }).join().is_err()); println!("{r} {}", m.is_poisoned()); match m.lock() { Ok(g) => println!("ok {}", *g), Err(e) => { println!("{e}"); println!("{}", *e.into_inner()) } }
    let a = Arc::new(Mutex::new(vec![1])); let b = a.clone(); let h = thread::spawn(move || { let mut g = b.lock().unwrap(); g.push(2); if g.len() > 1 { panic!("q"); } }); println!("{} {}", h.join().is_err(), a.is_poisoned()); let g = a.lock().unwrap_or_else(|e| e.into_inner()); println!("{:?}", *g); drop(g); a.clear_poison(); println!("{:?} {}", a.lock().unwrap(), a.try_lock().is_ok());
    let rw = RwLock::new(5); { let r1 = rw.read().unwrap(); let r2 = rw.read().unwrap(); println!("{} {}", *r1 + *r2, rw.try_write().is_err()); } *rw.write().unwrap() += 1; println!("{:?}", rw); let mut n = 0; let c = Mutex::new(&mut n); thread::scope(|s| { for _ in 0..4 { s.spawn(|| { for _ in 0..10 { **c.lock().unwrap() += 1; } }); } }); println!("{n}");
    let _g = m.lock(); println!("{}", m.try_lock().is_err());
}
