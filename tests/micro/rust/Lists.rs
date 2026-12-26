// linked list, stack, queue, binary tree, trie, arena: the owned pointers of the text books
use std::collections::{BTreeMap, HashMap, VecDeque};
use std::fmt::{self, Display};
use std::rc::{Rc, Weak};
use std::cell::{Cell, RefCell};
#[derive(Debug)]
struct Node<T> { elem: T, next: Option<Box<Node<T>>> }
#[derive(Debug)]
struct List<T> { head: Option<Box<Node<T>>>, len: usize }
struct IntoIter<T>(List<T>);
struct Iter<'a, T> { next: Option<&'a Node<T>> }
struct IterMut<'a, T> { next: Option<&'a mut Node<T>> }
impl<T> List<T> {
    fn new() -> Self { List { head: None, len: 0 } }
    fn push(&mut self, elem: T) { let old = self.head.take(); self.head = Some(Box::new(Node { elem, next: old })); self.len += 1; }
    fn pop(&mut self) -> Option<T> { self.head.take().map(|n| { self.head = n.next; self.len -= 1; n.elem }) }
    fn peek(&self) -> Option<&T> { self.head.as_ref().map(|n| &n.elem) }
    fn peek_mut(&mut self) -> Option<&mut T> { self.head.as_mut().map(|n| &mut n.elem) }
    fn iter(&self) -> Iter<'_, T> { Iter { next: self.head.as_deref() } }
    fn iter_mut(&mut self) -> IterMut<'_, T> { IterMut { next: self.head.as_deref_mut() } }
    fn reverse(&mut self) { let mut prev = None; let mut cur = self.head.take(); while let Some(mut n) = cur { cur = n.next.take(); n.next = prev; prev = Some(n); } self.head = prev; }
    fn push_back(&mut self, elem: T) { let mut cur = &mut self.head; while let Some(n) = cur { cur = &mut n.next; } *cur = Some(Box::new(Node { elem, next: None })); self.len += 1; }
}
impl<T> Drop for List<T> { fn drop(&mut self) { let mut c = self.head.take(); let mut n = 0; while let Some(mut b) = c { c = b.next.take(); n += 1; } if n > 0 { println!("dropped {n} nodes"); } } }
impl<T> IntoIterator for List<T> { type Item = T; type IntoIter = IntoIter<T>; fn into_iter(self) -> IntoIter<T> { IntoIter(self) } }
impl<T> Iterator for IntoIter<T> { type Item = T; fn next(&mut self) -> Option<T> { self.0.pop() } }
impl<'a, T> Iterator for Iter<'a, T> { type Item = &'a T; fn next(&mut self) -> Option<Self::Item> { self.next.map(|n| { self.next = n.next.as_deref(); &n.elem }) } }
impl<'a, T> Iterator for IterMut<'a, T> { type Item = &'a mut T; fn next(&mut self) -> Option<Self::Item> { self.next.take().map(|n| { self.next = n.next.as_deref_mut(); &mut n.elem }) } }
impl<T: Display> Display for List<T> { fn fmt(&self, f: &mut fmt::Formatter) -> fmt::Result { write!(f, "[")?; for (i, x) in self.iter().enumerate() { if i != 0 { write!(f, " -> ")?; } write!(f, "{x}")?; } write!(f, "]") } }
impl<T> FromIterator<T> for List<T> { fn from_iter<I: IntoIterator<Item = T>>(it: I) -> Self { let mut l = List::new(); for x in it { l.push_back(x); } l } }

#[derive(Debug, Default)]
struct Tree<K: Ord, V> { root: Option<Box<TNode<K, V>>>, size: usize }
#[derive(Debug)]
struct TNode<K: Ord, V> { k: K, v: V, l: Option<Box<TNode<K, V>>>, r: Option<Box<TNode<K, V>>> }
impl<K: Ord + Clone, V> Tree<K, V> {
    fn insert(&mut self, k: K, v: V) -> Option<V> {
        let mut cur = &mut self.root;
        while let Some(n) = cur { match k.cmp(&n.k) { std::cmp::Ordering::Less => cur = &mut n.l, std::cmp::Ordering::Greater => cur = &mut n.r, std::cmp::Ordering::Equal => return Some(std::mem::replace(&mut n.v, v)) } }
        *cur = Some(Box::new(TNode { k, v, l: None, r: None })); self.size += 1; None
    }
    fn get(&self, k: &K) -> Option<&V> { let mut c = self.root.as_ref(); while let Some(n) = c { if *k == n.k { return Some(&n.v); } c = if *k < n.k { n.l.as_ref() } else { n.r.as_ref() }; } None }
    fn height(n: &Option<Box<TNode<K, V>>>) -> usize { match n { None => 0, Some(b) => 1 + Self::height(&b.l).max(Self::height(&b.r)) } }
    fn walk<F: FnMut(&K, &V)>(n: &Option<Box<TNode<K, V>>>, f: &mut F) { if let Some(b) = n { Self::walk(&b.l, f); f(&b.k, &b.v); Self::walk(&b.r, f); } }
    fn remove_min(n: &mut Option<Box<TNode<K, V>>>) -> Option<(K, V)> { if n.as_ref()?.l.is_some() { Self::remove_min(&mut n.as_mut().unwrap().l) } else { let b = n.take()?; let TNode { k, v, r, .. } = *b; *n = r; Some((k, v)) } }
}
#[derive(Default, Debug)]
struct Trie { kids: BTreeMap<char, Trie>, end: bool }
impl Trie {
    fn insert(&mut self, w: &str) { let mut n = self; for c in w.chars() { n = n.kids.entry(c).or_default(); } n.end = true; }
    fn words(&self, pre: &str) -> Vec<String> { let mut n = self; for c in pre.chars() { match n.kids.get(&c) { Some(k) => n = k, None => return vec![] } } let mut out = vec![]; n.collect(&mut pre.to_string(), &mut out); out }
    fn collect(&self, cur: &mut String, out: &mut Vec<String>) { if self.end { out.push(cur.clone()); } for (c, k) in &self.kids { cur.push(*c); k.collect(cur, out); cur.pop(); } }
}
#[derive(Debug)]
struct Emp { name: String, boss: RefCell<Weak<Emp>>, team: RefCell<Vec<Rc<Emp>>>, seen: Cell<u32> }
impl Emp { fn new(n: &str) -> Rc<Emp> { Rc::new(Emp { name: n.into(), boss: RefCell::new(Weak::new()), team: RefCell::default(), seen: Cell::new(0) }) } fn add(b: &Rc<Emp>, e: Rc<Emp>) { *e.boss.borrow_mut() = Rc::downgrade(b); b.team.borrow_mut().push(e); } fn chain(&self) -> String { self.seen.set(self.seen.get() + 1); match self.boss.borrow().upgrade() { Some(b) => format!("{} < {}", self.name, b.chain()), None => self.name.clone() } } }
struct Arena { nodes: Vec<ANode> } struct ANode { val: i32, kids: Vec<usize>, parent: Option<usize> }
impl Arena { fn add(&mut self, val: i32, parent: Option<usize>) -> usize { let id = self.nodes.len(); self.nodes.push(ANode { val, kids: vec![], parent }); if let Some(p) = parent { self.nodes[p].kids.push(id); } id } fn sum(&self, i: usize) -> i32 { self.nodes[i].val + self.nodes[i].kids.iter().map(|&k| self.sum(k)).sum::<i32>() } fn depth(&self, mut i: usize) -> usize { let mut d = 0; while let Some(p) = self.nodes[i].parent { d += 1; i = p; } d } }
struct Lru { cap: usize, map: HashMap<i32, i32>, order: VecDeque<i32> }
impl Lru { fn get(&mut self, k: i32) -> Option<i32> { let v = *self.map.get(&k)?; self.touch(k); Some(v) } fn touch(&mut self, k: i32) { if let Some(p) = self.order.iter().position(|&x| x == k) { self.order.remove(p); } self.order.push_back(k); } fn put(&mut self, k: i32, v: i32) { if self.map.len() == self.cap && !self.map.contains_key(&k) { if let Some(o) = self.order.pop_front() { self.map.remove(&o); } } self.map.insert(k, v); self.touch(k); } }
fn main() {
    let mut l = List::new(); for i in 1..=4 { l.push(i * 10); } println!("{l} {} {:?}", l.len, l.peek());
    if let Some(x) = l.peek_mut() { *x += 1; } l.reverse(); println!("{l}"); for x in l.iter_mut() { *x /= 10; } l.push_back(99); println!("{l} {:?}", l.pop()); println!("{:?}", l);
    let v: Vec<i32> = l.into_iter().map(|x| x + 1).collect(); println!("{v:?}");
    let w: List<String> = "a b c".split(' ').map(String::from).collect(); println!("{} {}", w, w.iter().map(|s| s.len()).sum::<usize>());
    let mut t = Tree { root: None, size: 0 }; for (k, v) in [(5, "five"), (2, "two"), (8, "eight"), (1, "one"), (9, "nine"), (2, "TWO")] { if let Some(o) = t.insert(k, v) { println!("replaced {o}"); } }
    println!("{:?} {:?} {} {}", t.get(&2), t.get(&7), t.size, Tree::<i32, &str>::height(&t.root)); let mut ks = vec![]; Tree::walk(&t.root, &mut |k, v| ks.push(format!("{k}={v}"))); println!("{}", ks.join(","));
    while let Some((k, v)) = Tree::remove_min(&mut t.root) { print!("{k}:{v} "); } println!("{:?}", t.root);
    let mut tr = Trie::default(); for w in ["car", "cart", "care", "dog", "ca"] { tr.insert(w); } println!("{:?} {:?} {:?}", tr.words("car"), tr.words("x"), tr.words("")); println!("{:?}", tr.kids[&'d']);
    let (a, b, c) = (Emp::new("Ann"), Emp::new("Bob"), Emp::new("Cy")); Emp::add(&a, b.clone()); Emp::add(&b, c.clone()); println!("{} | {} | {}", c.chain(), a.chain(), a.seen.get()); println!("{} {} {}", Rc::strong_count(&b), Rc::weak_count(&b), a.team.borrow()[0].team.borrow()[0].name); drop(a); println!("{}", b.chain()); println!("{:?}", c);
    let mut ar = Arena { nodes: vec![] }; let r = ar.add(1, None); let x = ar.add(2, Some(r)); ar.add(3, Some(r)); let y = ar.add(4, Some(x)); println!("{} {} {}", ar.sum(r), ar.sum(x), ar.depth(y));
    let mut c = Lru { cap: 2, map: HashMap::new(), order: VecDeque::new() }; c.put(1, 1); c.put(2, 2); print!("{:?} ", c.get(1)); c.put(3, 3); println!("{:?} {:?} {:?}", c.get(2), c.get(3), c.order);
}
