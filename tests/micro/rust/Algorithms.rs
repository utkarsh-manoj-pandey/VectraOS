use std::collections::{BinaryHeap, HashMap, HashSet, VecDeque, BTreeMap};
use std::cmp::Ordering;
#[derive(Copy, Clone, Eq, PartialEq)]
struct State { cost: usize, pos: usize }
impl Ord for State { fn cmp(&self, other: &Self) -> Ordering { other.cost.cmp(&self.cost).then_with(|| self.pos.cmp(&other.pos)) } }
impl PartialOrd for State { fn partial_cmp(&self, other: &Self) -> Option<Ordering> { Some(self.cmp(other)) } }
struct Edge { node: usize, cost: usize }
fn dijkstra(adj: &Vec<Vec<Edge>>, start: usize, goal: usize) -> Option<(usize, Vec<usize>)> {
    let mut dist: Vec<_> = (0..adj.len()).map(|_| usize::MAX).collect();
    let mut prev = vec![None; adj.len()];
    let mut heap = BinaryHeap::new();
    dist[start] = 0;
    heap.push(State { cost: 0, pos: start });
    while let Some(State { cost, pos }) = heap.pop() {
        if pos == goal { let mut path = vec![goal]; let mut c = goal; while let Some(p) = prev[c] { path.push(p); c = p; } path.reverse(); return Some((cost, path)); }
        if cost > dist[pos] { continue; }
        for e in &adj[pos] {
            let next = State { cost: cost + e.cost, pos: e.node };
            if next.cost < dist[next.pos] { heap.push(next); dist[next.pos] = next.cost; prev[next.pos] = Some(pos); }
        }
    }
    None
}
fn bfs(grid: &[&str]) -> Option<usize> {
    let g: Vec<Vec<char>> = grid.iter().map(|r| r.chars().collect()).collect();
    let (h, w) = (g.len() as i32, g[0].len() as i32);
    let mut start = (0, 0);
    for (y, row) in g.iter().enumerate() { for (x, &c) in row.iter().enumerate() { if c == 'S' { start = (x as i32, y as i32); } } }
    let mut seen = HashSet::new(); let mut q = VecDeque::new();
    q.push_back((start, 0)); seen.insert(start);
    while let Some(((x, y), d)) = q.pop_front() {
        if g[y as usize][x as usize] == 'E' { return Some(d); }
        for (dx, dy) in [(0, 1), (1, 0), (0, -1), (-1, 0)] {
            let (nx, ny) = (x + dx, y + dy);
            if nx < 0 || ny < 0 || nx >= w || ny >= h || g[ny as usize][nx as usize] == '#' { continue; }
            if seen.insert((nx, ny)) { q.push_back(((nx, ny), d + 1)); }
        }
    }
    None
}
fn topo<'a>(deps: &[(&'a str, &'a str)]) -> Result<Vec<&'a str>, String> {
    let mut indeg: BTreeMap<&str, usize> = BTreeMap::new(); let mut out: HashMap<&str, Vec<&str>> = HashMap::new();
    for &(a, b) in deps { *indeg.entry(b).or_default() += 1; indeg.entry(a).or_insert(0); out.entry(a).or_default().push(b); }
    let mut ready: VecDeque<&str> = indeg.iter().filter(|(_, d)| **d == 0).map(|(n, _)| *n).collect();
    let mut order = vec![];
    while let Some(n) = ready.pop_front() { order.push(n); if let Some(v) = out.get(n) { for m in v { let d = indeg.get_mut(m).unwrap(); *d -= 1; if *d == 0 { ready.push_back(m); } } } }
    if order.len() == indeg.len() { Ok(order) } else { Err(format!("cycle after {:?}", order)) }
}
fn quicksort<T: PartialOrd + Clone>(v: &mut [T]) { if v.len() <= 1 { return; } let p = v.len() - 1; let mut s = 0; for i in 0..p { if v[i] < v[p] { v.swap(i, s); s += 1; } } v.swap(s, p); let (l, r) = v.split_at_mut(s); quicksort(l); quicksort(&mut r[1..]); }
fn merge_sort(v: Vec<i32>) -> Vec<i32> { if v.len() < 2 { return v; } let mid = v.len() / 2; let r = merge_sort(v[mid..].to_vec()); let l = merge_sort(v[..mid].to_vec()); let (mut i, mut j) = (0, 0); let mut o = Vec::with_capacity(v.len()); while i < l.len() && j < r.len() { if l[i] <= r[j] { o.push(l[i]); i += 1; } else { o.push(r[j]); j += 1; } } o.extend_from_slice(&l[i..]); o.extend_from_slice(&r[j..]); o }
fn permutations(items: &mut Vec<i32>, k: usize, out: &mut Vec<Vec<i32>>) { if k == items.len() { out.push(items.clone()); return; } for i in k..items.len() { items.swap(k, i); permutations(items, k + 1, out); items.swap(k, i); } }
fn queens(n: usize, row: usize, cols: &mut Vec<usize>, count: &mut usize) { if row == n { *count += 1; return; } for c in 0..n { if cols.iter().enumerate().all(|(r, &cc)| cc != c && (row - r) as isize != (c as isize - cc as isize).abs()) { cols.push(c); queens(n, row + 1, cols, count); cols.pop(); } } }
fn lcs(a: &str, b: &str) -> String { let (a, b): (Vec<char>, Vec<char>) = (a.chars().collect(), b.chars().collect()); let mut dp = vec![vec![0; b.len() + 1]; a.len() + 1]; for i in 1..=a.len() { for j in 1..=b.len() { dp[i][j] = if a[i - 1] == b[j - 1] { dp[i - 1][j - 1] + 1 } else { dp[i - 1][j].max(dp[i][j - 1]) }; } } let (mut i, mut j) = (a.len(), b.len()); let mut r = Vec::new(); while i > 0 && j > 0 { if a[i - 1] == b[j - 1] { r.push(a[i - 1]); i -= 1; j -= 1; } else if dp[i - 1][j] >= dp[i][j - 1] { i -= 1; } else { j -= 1; } } r.iter().rev().collect() }
struct Lfsr(u32);
impl Lfsr { fn next(&mut self) -> u32 { self.0 ^= self.0 << 13; self.0 ^= self.0 >> 17; self.0 ^= self.0 << 5; self.0 } }
fn main() {
    let g = vec![vec![Edge { node: 2, cost: 10 }, Edge { node: 1, cost: 1 }], vec![Edge { node: 3, cost: 2 }], vec![Edge { node: 1, cost: 1 }, Edge { node: 3, cost: 3 }, Edge { node: 4, cost: 1 }], vec![Edge { node: 0, cost: 7 }, Edge { node: 4, cost: 2 }], vec![]];
    println!("{:?} {:?} {:?}", dijkstra(&g, 0, 4), dijkstra(&g, 0, 2), dijkstra(&g, 4, 0));
    println!("{:?} {:?}", bfs(&["S.#.", "..#E", "...."]), bfs(&["S#E"]));
    println!("{:?} {:?}", topo(&[("a", "b"), ("b", "c"), ("a", "c"), ("d", "c")]), topo(&[("x", "y"), ("y", "x")]));
    let mut v = vec![5, 2, 9, 1, 5, 6]; quicksort(&mut v); println!("{:?}", v);
    let mut w = vec!["pear", "apple", "fig"]; quicksort(&mut w); println!("{:?}", w);
    println!("{:?}", merge_sort(vec![3, 1, 2, 9, -4, 0]));
    let mut out = vec![]; permutations(&mut vec![1, 2, 3], 0, &mut out); println!("{:?}", out);
    let mut n = 0; queens(6, 0, &mut vec![], &mut n); println!("{n}");
    println!("{}", lcs("AGGTABQ", "GXTXAYBQ"));
    let mut r = Lfsr(2463534242); println!("{:?}", (0..4).map(|_| r.next() % 100).collect::<Vec<_>>());
    let text = "it was the best of times it was the worst of times";
    let mut freq: Vec<(String, usize)> = text.split(' ').fold(HashMap::new(), |mut m: HashMap<String, usize>, w| { *m.entry(w.to_string()).or_insert(0) += 1; m }).into_iter().collect();
    freq.sort_by(|a, b| b.1.cmp(&a.1).then_with(|| a.0.cmp(&b.0)));
    for (w, c) in freq.iter().take(4) { println!("{w:>6}: {}", "*".repeat(*c)); }
    let mut memo = vec![None; 50]; fn f(n: usize, m: &mut Vec<Option<u64>>) -> u64 { if n < 2 { return n as u64; } if let Some(x) = m[n] { return x; } let r = f(n - 1, m) + f(n - 2, m); m[n] = Some(r); r } println!("{}", f(49, &mut memo));
    let mut hanoi = 0; fn h(n: u32, a: char, b: char, c: char, k: &mut u32) { if n == 0 { return; } h(n - 1, a, c, b, k); *k += 1; if *k <= 3 { print!("{a}->{c} "); } h(n - 1, b, a, c, k); } h(5, 'A', 'B', 'C', &mut hanoi); println!("{hanoi}");
}
