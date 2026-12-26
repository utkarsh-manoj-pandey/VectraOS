use std::collections::{BTreeMap, BTreeSet, BinaryHeap, HashMap, HashSet, VecDeque};
use std::cmp::Reverse;
fn main() {
    let v: Vec<i32> = (1..=10).collect();
    let evens: Vec<i32> = v.iter().filter(|&&x| x % 2 == 0).cloned().collect();
    println!("{:?}", evens);
    println!("{} {} {:?} {:?}", v.iter().sum::<i32>(), v.iter().product::<i32>(), v.iter().max(), v.iter().min());
    println!("{:?}", v.iter().skip(2).step_by(3).collect::<Vec<_>>());
    println!("{:?}", v.chunks(3).map(|c| c.iter().sum::<i32>()).collect::<Vec<_>>());
    println!("{:?}", v.windows(2).map(|w| w[1] - w[0]).collect::<Vec<_>>());
    println!("{:?} {:?}", v.iter().position(|&x| x == 4), v.iter().find(|x| **x > 7));
    println!("{} {}", v.iter().any(|&x| x > 9), v.iter().all(|x| *x > 1));
    println!("{}", v.iter().fold(String::new(), |acc, x| acc + &x.to_string()));
    let (a, b): (Vec<i32>, Vec<i32>) = v.iter().partition(|&&x| x < 4);
    println!("{:?} {:?}", a, b);
    println!("{:?}", a.iter().zip(b.iter()).collect::<Vec<_>>());
    println!("{:?}", a.iter().chain(&b).rev().take(4).collect::<Vec<_>>());
    println!("{:?}", v.iter().enumerate().filter(|(i, _)| i % 4 == 0).map(|(i, x)| i as i32 * x).collect::<Vec<_>>());
    println!("{:?}", v.iter().scan(0, |s, &x| { *s += x; Some(*s) }).take_while(|&x| x < 30).collect::<Vec<_>>());
    println!("{:?}", vec![vec![1, 2], vec![], vec![3]].into_iter().flatten().collect::<Vec<i32>>());
    println!("{:?}", ["a b", "c d e"].iter().flat_map(|s| s.split(' ')).collect::<Vec<_>>());
    println!("{:?}", ["1", "x", "3"].iter().filter_map(|s| s.parse::<i32>().ok()).collect::<Vec<_>>());
    println!("{:?}", ["1", "2"].iter().map(|s| s.parse::<i32>()).collect::<Result<Vec<_>, _>>());
    println!("{:?}", ["1", "x"].iter().map(|s| s.parse::<i32>()).collect::<Result<Vec<_>, _>>());
    println!("{:?}", v.iter().max_by_key(|&&x| (x % 4, x)));
    println!("{:?}", [1.5, 0.3, 2.2].iter().cloned().fold(f64::NEG_INFINITY, f64::max));
    let mut s = vec![5, 3, 8, 1];
    s.sort();
    println!("{:?} {:?} {:?}", s, s.binary_search(&5), s.binary_search(&4));
    s.sort_by(|a, b| b.cmp(a));
    println!("{:?}", s);
    s.sort_by_key(|x| (x % 3, *x));
    println!("{:?}", s);
    s.insert(1, 9); s.remove(0); s.swap(0, 2); s.extend([7, 7, 1]); s.dedup(); s.retain(|x| x % 2 == 1);
    println!("{:?} {:?} {:?}", s, s.first(), s.last());
    s.truncate(2); s.reverse();
    println!("{:?} {} {:?}", s, s.contains(&9), s.iter().rev().collect::<Vec<_>>());
    let d: Vec<_> = v.clone().drain(2..5).collect();
    println!("{:?} {:?} {:?}", d, v.split_at(3), v.concat_check());
    let mut m: HashMap<&str, i32> = HashMap::new();
    for w in "the cat the dog the end".split_whitespace() { *m.entry(w).or_insert(0) += 1; }
    let mut ks: Vec<_> = m.iter().collect();
    ks.sort_by(|a, b| b.1.cmp(a.1).then(a.0.cmp(b.0)));
    println!("{:?}", ks);
    println!("{:?} {:?} {}", m.get("the"), m.get("zzz"), m.contains_key("cat"));
    if let Some(x) = m.get_mut("cat") { *x = 100; }
    println!("{:?} {:?} {}", m.remove("cat"), m.remove("cat"), m.len());
    let mut bt = BTreeMap::new();
    for (i, c) in "hello world".chars().enumerate() { bt.entry(c).or_insert_with(Vec::new).push(i); }
    println!("{:?}", bt);
    println!("{:?} {:?}", bt.first_key_value(), bt.range('l'..='o').map(|(k, v)| (*k, v.len())).collect::<Vec<_>>());
    let h1: BTreeSet<i32> = [1, 2, 3, 4].into(); let h2: BTreeSet<i32> = [3, 4, 5].into_iter().collect();
    println!("{:?} {:?} {:?} {:?}", h1.union(&h2).collect::<Vec<_>>(), h1.intersection(&h2).collect::<Vec<_>>(), &h1 - &h2, h1.symmetric_difference(&h2).count());
    let mut hs = HashSet::new();
    println!("{} {} {}", hs.insert(1), hs.insert(1), hs.len());
    let mut dq: VecDeque<i32> = VecDeque::from(vec![1, 2, 3]);
    dq.push_front(0); dq.push_back(4); dq.rotate_left(2);
    println!("{:?} {:?} {:?} {}", dq.clone(), dq.pop_front(), dq.back().copied(), dq[1]);
    let mut heap = BinaryHeap::from([3, 1, 4, 1, 5]);
    heap.push(9);
    println!("{:?} {:?} {}", heap.pop(), heap.peek(), heap.len());
    println!("{:?}", heap.into_sorted_vec());
    let mut mh = BinaryHeap::new();
    mh.push(Reverse((3, "c"))); mh.push(Reverse((1, "a"))); mh.push(Reverse((2, "b")));
    while let Some(Reverse((k, n))) = mh.pop() { print!("{k}{n} "); }
    println!();
    let nested: HashMap<String, Vec<(i32, f64)>> = [("a".to_string(), vec![(1, 2.0)])].into_iter().collect();
    println!("{:?} {:#?}", nested, nested);
    let mut it = v.iter().peekable();
    while let Some(x) = it.next() { if let Some(&&n) = it.peek() { if n % 5 == 0 { print!("{x}<{n} "); } } }
    println!();
    println!("{:?}", (1..4).flat_map(|x| (0..x).map(move |y| (x, y))).collect::<Vec<_>>());
    println!("{:?}", std::iter::successors(Some(1), |x| if *x < 100 { Some(x * 3) } else { None }).collect::<Vec<i32>>());
    println!("{:?} {:?}", v.iter().min_by(|a, b| (*a % 3).cmp(&(*b % 3))), (0..5).last());
    println!("{:?}", v.iter().copied().reduce(|a, b| a * 2 + b));
    let mut g = [[0u8; 3]; 3]; for (i, row) in g.iter_mut().enumerate() { for (j, c) in row.iter_mut().enumerate() { *c = (i * 3 + j) as u8; } }
    println!("{:?}", g);
    println!("{:?}", v.rchunks(4).collect::<Vec<_>>());
    println!("{:?} {:?}", vec!["x"; 3].concat(), [[1, 2], [3, 4]].concat());
}
trait CC { fn concat_check(&self) -> usize; }
impl CC for Vec<i32> { fn concat_check(&self) -> usize { self.len() } }
