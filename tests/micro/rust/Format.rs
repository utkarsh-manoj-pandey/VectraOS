use std::fmt;
#[derive(Debug, Clone, PartialEq)]
struct Point { x: i32, y: i32 }
#[derive(Debug)]
struct Unit;
#[derive(Debug)]
struct Pair(i32, String);
#[derive(Debug)]
enum Shape { Circle { r: f64 }, Square(f64), Nothing }
#[derive(Debug, Default)]
struct Deep { name: String, points: Vec<Point>, opt: Option<Box<Deep>> }
struct Money(f64);
impl fmt::Display for Money {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(f, "${:.2}", self.0)
    }
}
struct Hex(u32);
impl fmt::LowerHex for Hex { fn fmt(&self, f: &mut fmt::Formatter) -> fmt::Result { fmt::LowerHex::fmt(&self.0, f) } }
impl fmt::Display for Point {
    fn fmt(&self, f: &mut fmt::Formatter) -> fmt::Result {
        if f.alternate() { write!(f, "[{}; {}]", self.x, self.y) } else { f.pad(&format!("({}, {})", self.x, self.y)) }
    }
}
fn main() {
    let p = Point { x: 1, y: -2 };
    println!("{} {:?} {:#?}", p, p, p);
    println!("[{:>12}] [{:<12}] [{:^12}] [{:*^12}] {:#}", p, p, p, p, p);
    println!("{:?} {:?}", Unit, Pair(3, "a\"b\n".to_string()));
    println!("{:?} {:?} {:?}", Shape::Circle { r: 1.5 }, Shape::Square(2.0), Shape::Nothing);
    println!("{:#?}", Shape::Circle { r: 1.5 });
    let d = Deep { name: "outer".into(), points: vec![p.clone(), Point { x: 3, y: 4 }], opt: Some(Box::new(Deep::default())) };
    println!("{:?}", d);
    println!("{:#?}", d);
    println!("{} {:>10} {:<10}|", Money(3.14159), Money(2.0), Money(1.0));
    println!("{:x} {:#x} {:08x} {:#010x}", Hex(255), Hex(255), Hex(255), Hex(255));
    println!("{:5}|{:<5}|{:^5}|{:>5}|{:05}|{:+}|{:+05}", 42, 42, 42, 42, 42, 42, 42);
    println!("{:5}|{:<5}|{:^5}|{:>5}|{:.2}|{:-^9}", "ab", "ab", "ab", "ab", "abcdef", "mid");
    println!("{:b} {:o} {:x} {:X} {:#b} {:#o} {:#x} {:#X} {:010b} {:#010b}", 10, 64, 255, 255, 5, 8, 255, 255, 5, 5);
    println!("{:b} {:x} {:o}", -1i8, -1i32, -8i16);
    println!("{:e} {:E} {:e} {:.2e}", 1234.5, 0.00012, 100u32, 123456.0);
    println!("{} {} {} {} {}", 1.0, 0.1, 1e21, 1e-7, 123456789.125);
    println!("{:?} {:?} {:?} {:?} {:?}", 1.0, 0.1, 1e21, 1e-7, 123456789.125);
    println!("{:?} {:?} {:?} {}", f64::NAN, f64::INFINITY, -f64::INFINITY, -0.0);
    println!("{:.0} {:.0} {:.0} {:.1} {:.3} {:8.2}| {:<8.2}| {:+.1} {:08.2}", 0.5, 1.5, 2.5, 0.25, 1.0005, 3.14159, 3.14159, 2.0, -3.14159);
    println!("{0} {1} {0} {name}", 1, 2, name = "n");
    let width = 7; let prec = 2; let val = 3.14159;
    println!("{:width$.prec$}|{:>1$}|{:.*}|{val:>width$.1}|{:>w2$}", val, 9, 3, 1.23456, 5, w2 = 4);
    println!("{{}} {{{}}}", 5);
    println!("{:?} {:?} {:?}", 'a', '\n', '\'');
    println!("{:?} {:?}", "tab\t quote\" back\\ nul\0 é \u{1F600} \u{200b}", "it's");
    println!("{:?} {:?} {:?}", Some(1), None::<i32>, Ok::<i32, String>(3));
    println!("{:?} {:?}", (1, "a", 2.5), ());
    println!("{:?} {:?}", [1, 2, 3], [Some("x"), None]);
    println!("{:#?}", (1, "a"));
    println!("{:#?}", vec![Some(1), None]);
    println!("{:02}:{:02}:{:02}", 1, 2, 3);
    println!("{:>8} {:>8}", true, 'c');
    println!("{:?}", String::from("hi"));
    println!("{:10}|{:<10}|{:^10}|", 1.5, 1.5, 1.5);
    println!("{:?} {:?}", 1u8 as char, 'z' as u32);
    eprintln!("to stderr {}", 1);
}
