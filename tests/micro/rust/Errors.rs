use std::fmt;
use std::error::Error;
use std::num::ParseIntError;
#[derive(Debug)]
enum AppError { Parse(ParseIntError), Neg(i64), Io(std::io::Error) }
impl fmt::Display for AppError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self { AppError::Parse(e) => write!(f, "parse error: {}", e), AppError::Neg(n) => write!(f, "negative: {n}"), AppError::Io(e) => write!(f, "io: {e}") }
    }
}
impl Error for AppError { fn source(&self) -> Option<&(dyn Error + 'static)> { match self { AppError::Parse(e) => Some(e), _ => None } } }
impl From<ParseIntError> for AppError { fn from(e: ParseIntError) -> Self { AppError::Parse(e) } }
impl From<std::io::Error> for AppError { fn from(e: std::io::Error) -> Self { AppError::Io(e) } }
fn parse(s: &str) -> Result<i64, AppError> { let n: i64 = s.trim().parse()?; if n < 0 { return Err(AppError::Neg(n)); } Ok(n * 2) }
fn read(p: &str) -> Result<String, AppError> { let s = std::fs::read_to_string(p)?; Ok(s) }
fn boxed(s: &str) -> Result<i32, Box<dyn Error>> { if s == "bad" { return Err("custom message".into()); } let n = s.parse::<i32>()?; if n > 100 { Err(Box::new(AppError::Neg(n as i64)))? } Ok(n) }
fn first_even(v: &[i32]) -> Option<i32> { let f = v.first()?; if f % 2 == 0 { Some(*f) } else { None } }
#[derive(Debug, PartialEq, Clone, Copy)]
enum MathError { DivZero, Overflow }
fn div(a: i32, b: i32) -> Result<i32, MathError> { if b == 0 { Err(MathError::DivZero) } else { a.checked_div(b).ok_or(MathError::Overflow) } }
fn main() -> Result<(), Box<dyn Error>> {
    println!("{:?} {:?}", parse(" 21 "), parse("-4"));
    match parse("abc") { Err(e) => println!("{} / {:?} / {:?}", e, e, e.source().map(|s| s.to_string())), Ok(_) => {} }
    if let Err(e) = read("/no/such/file") { println!("{e}"); println!("{e:?}"); }
    for s in ["7", "bad", "x1", "500"] { match boxed(s) { Ok(n) => println!("ok {n}"), Err(e) => println!("err {e}") } }
    println!("{:?} {:?} {:?}", first_even(&[4, 1]), first_even(&[3]), first_even(&[]));
    println!("{:?} {:?} {:?}", div(7, 2), div(1, 0), div(i32::MIN, -1));
    let r: Result<i32, String> = Ok(3);
    println!("{:?} {:?} {}", r.as_ref().map(|x| x + 1), r.as_ref().map_err(|e| e.len()), r.clone().unwrap_or(0));
    println!("{:?} {:?}", r.clone().and_then(|x| if x > 5 { Ok(x) } else { Err(format!("{x} too small")) }), r.is_ok());
    let o: Option<&str> = None;
    println!("{} {} {:?} {:?}", o.unwrap_or("def"), o.map_or(0, |s| s.len()), o.or(Some("alt")), o.xor(Some("z")));
    println!("{:?} {:?}", Some(4).filter(|x| x % 2 == 1), Some(2).zip(Some('c')));
    let mut o2 = Some(5);
    println!("{:?} {:?}", o2.take(), o2);
    println!("{:?}", o2.get_or_insert(9)); println!("{:?}", o2.replace(1));
    println!("{:?}", o2.insert(3));
    if let Some(x) = o2.as_mut() { *x += 10; }
    println!("{:?} {:?}", o2, o2.is_some_and(|x| x > 12));
    println!("{:?}", Some(Some(3)).flatten());
    println!("{:?}", Some("5").map(|s| s.parse::<i32>()).transpose());
    println!("{:?}", vec![Some(1), None, Some(3)].into_iter().collect::<Option<Vec<_>>>());
    println!("{:?}", vec![Ok(1), Err("e1"), Err("e2")].into_iter().collect::<Result<Vec<i32>, _>>());
    let (oks, errs): (Vec<_>, Vec<_>) = ["1", "a", "2"].iter().map(|s| s.parse::<i32>()).partition(|r| r.is_ok());
    println!("{:?} {}", oks.into_iter().map(Result::unwrap).collect::<Vec<_>>(), errs.len());
    let e: Box<dyn Error> = From::from("text");
    println!("{} {:?}", e, e);
    let e2: Box<dyn Error + Send + Sync> = "more".into();
    println!("{}", e2.to_string());
    let e3 = Box::<dyn Error>::from(AppError::Neg(3));
    println!("{:?}", e3.downcast_ref::<AppError>().map(|x| matches!(x, AppError::Neg(3))));
    let n = "12".parse::<u8>().expect("number");
    assert_eq!(n, 12, "n was {}", n);
    assert!(n > 5);
    let bad: Result<u8, _> = "999".parse::<u8>();
    println!("{}", bad.unwrap_err());
    let v: Vec<i32> = Vec::new();
    let r = std::panic::catch_unwind(|| { let x: Option<i32> = None; x.expect("nothing here") });
    println!("{}", r.is_err());
    boxed("zz")?;
    println!("not reached {:?}", v);
    Ok(())
}
