use std::cell::{Cell, RefCell};
use std::collections::HashMap;
use std::rc::{Rc, Weak};
struct Noisy(&'static str);
impl Drop for Noisy { fn drop(&mut self) { println!("drop {}", self.0); } }
#[derive(Debug)]
struct Node { val: i32, children: RefCell<Vec<Rc<Node>>>, parent: RefCell<Weak<Node>> }
#[derive(Debug)]
enum List { Cons(i32, Rc<List>), Nil }
use List::{Cons, Nil};
struct Account { balance: Cell<i64>, log: RefCell<Vec<String>> }
impl Account {
    fn deposit(&self, n: i64) { self.balance.set(self.balance.get() + n); self.log.borrow_mut().push(format!("+{n}")); }
}
#[derive(Debug)]
struct Tree { root: Option<Box<TNode>>, size: usize }
#[derive(Debug)]
struct TNode { key: i32, left: Option<Box<TNode>>, right: Option<Box<TNode>> }
impl Tree {
    fn new() -> Self { Tree { root: None, size: 0 } }
    fn insert(&mut self, key: i32) -> bool {
        let mut cur = &mut self.root;
        while let Some(node) = cur {
            if key == node.key { return false; }
            cur = if key < node.key { &mut node.left } else { &mut node.right };
        }
        *cur = Some(Box::new(TNode { key, left: None, right: None }));
        self.size += 1;
        true
    }
    fn walk(n: &Option<Box<TNode>>, out: &mut Vec<i32>) { if let Some(b) = n { Self::walk(&b.left, out); out.push(b.key); Self::walk(&b.right, out); } }
    fn depth(n: &Option<Box<TNode>>) -> usize { match n { None => 0, Some(b) => 1 + Self::depth(&b.left).max(Self::depth(&b.right)) } }
}
fn make() -> Noisy { let _t = Noisy("temp"); Noisy("made") }
fn take(n: Noisy) { println!("took {}", n.0); }
fn main() {
    let a = Noisy("a");
    {
        let _b = Noisy("b");
        println!("inner");
    }
    let m = make();
    take(m);
    let v = vec![Noisy("v1"), Noisy("v2")];
    drop(v);
    let mut x = Noisy("x1");
    x = Noisy("x2");
    println!("assigned {}", x.0);
    let _ = Noisy("ignored");
    let boxed: Box<Noisy> = Box::new(Noisy("boxed"));
    std::mem::drop(boxed);
    let opt = Some(Noisy("opt"));
    if let Some(ref n) = opt { println!("has {}", n.0); }
    let five = Rc::new(5);
    let c = Rc::clone(&five);
    println!("{} {} {}", Rc::strong_count(&five), *c + 1, Rc::ptr_eq(&five, &c));
    drop(c);
    println!("{}", Rc::strong_count(&five));
    let leaf = Rc::new(Node { val: 3, children: RefCell::new(vec![]), parent: RefCell::new(Weak::new()) });
    println!("leaf parent = {:?}", leaf.parent.borrow().upgrade().map(|p| p.val));
    {
        let branch = Rc::new(Node { val: 5, children: RefCell::new(vec![Rc::clone(&leaf)]), parent: RefCell::new(Weak::new()) });
        *leaf.parent.borrow_mut() = Rc::downgrade(&branch);
        println!("leaf parent = {:?}", leaf.parent.borrow().upgrade().map(|p| p.val));
        println!("branch strong = {}, weak = {}", Rc::strong_count(&branch), Rc::weak_count(&branch));
        println!("{}", branch.children.borrow().iter().map(|c| c.val).sum::<i32>());
    }
    println!("leaf parent = {:?} strong = {}", leaf.parent.borrow().upgrade().map(|p| p.val), Rc::strong_count(&leaf));
    let l = Rc::new(Cons(5, Rc::new(Cons(10, Rc::new(Nil)))));
    let l2 = Cons(3, Rc::clone(&l));
    println!("{:?} {}", l2, Rc::strong_count(&l));
    let acc = Account { balance: Cell::new(0), log: RefCell::new(vec![]) };
    acc.deposit(5); acc.deposit(7);
    println!("{} {:?} {}", acc.balance.get(), acc.log.borrow(), acc.log.borrow().len());
    let shared = Rc::new(RefCell::new(vec![1, 2]));
    let s2 = shared.clone();
    s2.borrow_mut().push(3);
    println!("{:?} {:?}", shared, shared.borrow().iter().max());
    println!("{:?}", shared.try_borrow_mut().is_ok());
    {
        let _g = shared.borrow();
        println!("{:?}", shared.try_borrow_mut().is_err());
    }
    let mut t = Tree::new();
    for k in [5, 2, 8, 1, 9, 2] { print!("{} ", t.insert(k)); }
    let mut out = vec![]; Tree::walk(&t.root, &mut out);
    println!("{:?} {} {}", out, t.size, Tree::depth(&t.root));
    let cache: RefCell<HashMap<u64, u64>> = RefCell::new(HashMap::new());
    fn fib(n: u64, c: &RefCell<HashMap<u64, u64>>) -> u64 { if n < 2 { return n; } if let Some(&v) = c.borrow().get(&n) { return v; } let r = fib(n - 1, c) + fib(n - 2, c); c.borrow_mut().insert(n, r); r }
    println!("{}", fib(80, &cache));
    println!("end {}", a.0);
}
