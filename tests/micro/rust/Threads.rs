use std::sync::{Arc, Mutex, RwLock, mpsc, Condvar, atomic::{AtomicUsize, AtomicBool, Ordering}};
use std::thread;
use std::time::Duration;
fn main() {
    let counter = Arc::new(Mutex::new(0));
    let mut hs = vec![];
    for i in 0..8 {
        let c = Arc::clone(&counter);
        hs.push(thread::spawn(move || { for _ in 0..100 { *c.lock().unwrap() += 1; } i * 2 }));
    }
    let rs: Vec<i32> = hs.into_iter().map(|h| h.join().unwrap()).collect();
    println!("{} {:?}", *counter.lock().unwrap(), rs);
    let (tx, rx) = mpsc::channel();
    for id in 0..3 { let tx = tx.clone(); thread::spawn(move || { for j in 0..3 { tx.send(id * 10 + j).unwrap(); } }); }
    drop(tx);
    let mut got: Vec<i32> = rx.iter().collect();
    got.sort();
    println!("{:?}", got);
    let data = Arc::new(RwLock::new(vec![1, 2, 3]));
    { let r1 = data.read().unwrap(); let r2 = data.read().unwrap(); println!("{} {}", r1.len(), r2[0]); }
    data.write().unwrap().push(4);
    println!("{:?}", data.read().unwrap());
    let hits = Arc::new(AtomicUsize::new(0));
    let ts: Vec<_> = (0..4).map(|_| { let h = hits.clone(); thread::spawn(move || { for _ in 0..50 { h.fetch_add(1, Ordering::SeqCst); } }) }).collect();
    for t in ts { t.join().unwrap(); }
    println!("{}", hits.load(Ordering::SeqCst));
    let mut arr = vec![1, 2, 3, 4];
    thread::scope(|s| { let (a, b) = arr.split_at_mut(2); s.spawn(|| for x in a.iter_mut() { *x *= 10; }); s.spawn(|| for x in b.iter_mut() { *x += 1; }); });
    println!("{:?}", arr);
    let r = thread::spawn(|| { if true { panic!("oops {}", 1); } 5 }).join();
    match r { Ok(v) => println!("ok {v}"), Err(e) => println!("panicked: {:?}", e.downcast_ref::<String>()) }
    let pair = Arc::new((Mutex::new(false), Condvar::new()));
    let p2 = Arc::clone(&pair);
    let h = thread::spawn(move || { thread::sleep(Duration::from_millis(5)); let (l, c) = &*p2; *l.lock().unwrap() = true; c.notify_one(); });
    let (l, c) = &*pair;
    let mut ready = l.lock().unwrap();
    while !*ready { ready = c.wait(ready).unwrap(); }
    println!("ready {}", *ready);
    drop(ready);
    h.join().unwrap();
    let stop = Arc::new(AtomicBool::new(false));
    let s2 = stop.clone();
    let w = thread::Builder::new().name("worker".into()).spawn(move || { while !s2.load(Ordering::Relaxed) { thread::yield_now(); } thread::current().name().map(|s| s.to_string()) }).unwrap();
    stop.store(true, Ordering::Relaxed);
    println!("{:?}", w.join().unwrap());
    let total: i32 = thread::scope(|s| { let hs: Vec<_> = (0..3).map(|i| s.spawn(move || i * i)).collect(); hs.into_iter().map(|h| h.join().unwrap()).sum() });
    println!("{total}");
    let m = Arc::new(Mutex::new(String::from("x")));
    { let mut g = m.lock().unwrap(); g.push('y'); println!("{} {}", g, g.len()); }
    println!("{:?} {}", m.lock().unwrap(), Arc::strong_count(&m));
    let v = Arc::try_unwrap(m).unwrap().into_inner().unwrap();
    println!("{v}");
    let (stx, srx) = mpsc::sync_channel::<i32>(1);
    let p = thread::spawn(move || { for i in 0..4 { stx.send(i).unwrap(); } });
    while let Ok(x) = srx.recv() { print!("{x} "); }
    println!();
    p.join().unwrap();
    println!("{:?}", srx.try_recv());
}
