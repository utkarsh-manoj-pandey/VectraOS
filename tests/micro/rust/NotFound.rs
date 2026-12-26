fn find(v: &[i32], x: i32) -> usize { for (i, y) in v.iter().enumerate() { if *y == x { return i; } } panic!("{x} not in {v:?}"); }
struct Guard; impl Drop for Guard { fn drop(&mut self) { println!("guard gone"); } }
fn main() { let _g = Guard; println!("{}", find(&[1, 2, 3], 2)); let r: Result<u8, _> = "300".parse::<u8>(); println!("{r:?}"); println!("{}", find(&[1, 2, 3], 9)); }
