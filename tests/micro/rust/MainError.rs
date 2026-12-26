use std::fmt; #[derive(Debug)] struct E1 { code: i32, why: String } impl fmt::Display for E1 { fn fmt(&self, f: &mut fmt::Formatter) -> fmt::Result { write!(f, "{}:{}", self.code, self.why) } } impl std::error::Error for E1 {}
fn main() -> Result<(), Box<dyn std::error::Error>> { println!("start"); let n: i32 = "5".parse()?; println!("{n}"); Err(E1 { code: n, why: "no \"way\"".to_string() })? }
