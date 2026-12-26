// text adventure state machine + tokenizer + parser + bank, as in tutorials
use std::collections::HashMap;
use std::fmt;
use std::str::Chars;
use std::iter::Peekable;
#[derive(Debug, Clone, PartialEq)]
enum Token { Num(f64), Ident(String), Op(char), LParen, RParen, Comma, Eof }
struct Lexer<'a> { chars: Peekable<Chars<'a>>, line: usize }
impl<'a> Lexer<'a> {
    fn new(src: &'a str) -> Self { Lexer { chars: src.chars().peekable(), line: 1 } }
    fn next_token(&mut self) -> Result<Token, String> {
        while let Some(&c) = self.chars.peek() {
            match c {
                '\n' => { self.line += 1; self.chars.next(); }
                c if c.is_whitespace() => { self.chars.next(); }
                '0'..='9' | '.' => {
                    let mut s = String::new();
                    while let Some(&d) = self.chars.peek() { if d.is_ascii_digit() || d == '.' { s.push(d); self.chars.next(); } else { break; } }
                    return s.parse().map(Token::Num).map_err(|e| format!("line {}: {} ({})", self.line, e, s));
                }
                'a'..='z' | 'A'..='Z' | '_' => {
                    let mut s = String::new();
                    while let Some(&d) = self.chars.peek() { if d.is_alphanumeric() || d == '_' { s.push(d); self.chars.next(); } else { break; } }
                    return Ok(Token::Ident(s));
                }
                '+' | '-' | '*' | '/' | '^' | '=' => { self.chars.next(); return Ok(Token::Op(c)); }
                '(' => { self.chars.next(); return Ok(Token::LParen); }
                ')' => { self.chars.next(); return Ok(Token::RParen); }
                ',' => { self.chars.next(); return Ok(Token::Comma); }
                other => return Err(format!("line {}: unexpected character {:?}", self.line, other)),
            }
        }
        Ok(Token::Eof)
    }
}
#[derive(Debug, Clone)]
enum Ast { Num(f64), Var(String), Bin { op: char, l: Box<Ast>, r: Box<Ast> }, Neg(Box<Ast>), Call(String, Vec<Ast>), Assign(String, Box<Ast>) }
impl fmt::Display for Ast {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Ast::Num(n) => write!(f, "{n}"),
            Ast::Var(v) => f.write_str(v),
            Ast::Bin { op, l, r } => write!(f, "({l} {op} {r})"),
            Ast::Neg(x) => write!(f, "-{x}"),
            Ast::Call(n, args) => { write!(f, "{n}(")?; for (i, a) in args.iter().enumerate() { if i > 0 { write!(f, ", ")?; } write!(f, "{a}")?; } write!(f, ")") }
            Ast::Assign(n, v) => write!(f, "{n} = {v}"),
        }
    }
}
struct Parser { toks: Vec<Token>, pos: usize }
type PResult = Result<Ast, String>;
impl Parser {
    fn new(src: &str) -> Result<Self, String> {
        let mut lx = Lexer::new(src);
        let mut toks = Vec::new();
        loop { let t = lx.next_token()?; let end = t == Token::Eof; toks.push(t); if end { break; } }
        Ok(Parser { toks, pos: 0 })
    }
    fn peek(&self) -> &Token { &self.toks[self.pos] }
    fn advance(&mut self) -> Token { let t = self.toks[self.pos].clone(); if self.pos + 1 < self.toks.len() { self.pos += 1; } t }
    fn expect(&mut self, t: Token) -> Result<(), String> { if *self.peek() == t { self.advance(); Ok(()) } else { Err(format!("expected {:?}, found {:?}", t, self.peek())) } }
    fn parse(&mut self) -> PResult {
        if let (Token::Ident(name), Some(Token::Op('='))) = (self.peek().clone(), self.toks.get(self.pos + 1)) { self.advance(); self.advance(); return Ok(Ast::Assign(name, Box::new(self.parse()?))); }
        let e = self.expr(0)?;
        self.expect(Token::Eof)?;
        Ok(e)
    }
    fn prec(op: char) -> Option<(u8, u8)> { Some(match op { '+' | '-' => (1, 2), '*' | '/' => (3, 4), '^' => (6, 5), _ => return None }) }
    fn expr(&mut self, min: u8) -> PResult {
        let mut lhs = match self.advance() {
            Token::Num(n) => Ast::Num(n),
            Token::Ident(name) => if *self.peek() == Token::LParen {
                self.advance();
                let mut args = vec![];
                if *self.peek() != Token::RParen { loop { args.push(self.expr(0)?); if *self.peek() == Token::Comma { self.advance(); } else { break; } } }
                self.expect(Token::RParen)?;
                Ast::Call(name, args)
            } else { Ast::Var(name) },
            Token::Op('-') => Ast::Neg(Box::new(self.expr(5)?)),
            Token::LParen => { let e = self.expr(0)?; self.expect(Token::RParen)?; e }
            t => return Err(format!("unexpected token {:?}", t)),
        };
        while let Token::Op(op) = *self.peek() {
            let Some((lb, rb)) = Self::prec(op) else { break };
            if lb < min { break; }
            self.advance();
            let rhs = self.expr(rb)?;
            lhs = Ast::Bin { op, l: Box::new(lhs), r: Box::new(rhs) };
        }
        Ok(lhs)
    }
}
struct Interp { vars: HashMap<String, f64>, funcs: HashMap<&'static str, Box<dyn Fn(&[f64]) -> Result<f64, String>>> }
impl Interp {
    fn new() -> Self {
        let mut funcs: HashMap<&'static str, Box<dyn Fn(&[f64]) -> Result<f64, String>>> = HashMap::new();
        funcs.insert("sqrt", Box::new(|a| if a.len() == 1 { Ok(a[0].sqrt()) } else { Err(format!("sqrt takes 1 argument, got {}", a.len())) }));
        funcs.insert("max", Box::new(|a| a.iter().copied().reduce(f64::max).ok_or("max of nothing".to_string())));
        funcs.insert("sum", Box::new(|a| Ok(a.iter().sum())));
        Interp { vars: HashMap::from([("pi".to_string(), std::f64::consts::PI)]), funcs }
    }
    fn eval(&mut self, a: &Ast) -> Result<f64, String> {
        Ok(match a {
            Ast::Num(n) => *n,
            Ast::Var(v) => *self.vars.get(v).ok_or_else(|| format!("undefined variable '{}'", v))?,
            Ast::Neg(x) => -self.eval(x)?,
            Ast::Bin { op, l, r } => { let (x, y) = (self.eval(l)?, self.eval(r)?); match op { '+' => x + y, '-' => x - y, '*' => x * y, '/' if y == 0.0 => return Err("division by zero".into()), '/' => x / y, '^' => x.powf(y), _ => unreachable!() } }
            Ast::Call(n, args) => { let vals = args.iter().map(|a| self.eval(a)).collect::<Result<Vec<_>, _>>()?; self.funcs.get(n.as_str()).ok_or(format!("unknown function {n}"))?(&vals)? }
            Ast::Assign(n, v) => { let x = self.eval(v)?; self.vars.insert(n.clone(), x); x }
        })
    }
}
fn main() {
    let mut it = Interp::new();
    for src in ["1 + 2 * 3", "(1 + 2) * 3", "2 ^ 3 ^ 2", "x = 5", "x * -2 + 1", "sqrt(16) + max(1, x, 3)", "sum()", "1 / 0", "y + 1", "3 $ 4", "sqrt(1, 2)", "(1 + 2", "1.2.3", "foo(1)", "2 * pi", "-2 ^ 2", "max()", "a = b = 3", "a + b"] {
        match Parser::new(src).and_then(|mut p| p.parse()) {
            Ok(ast) => match it.eval(&ast) { Ok(v) => println!("{src:<26} => {ast} = {v}"), Err(e) => println!("{src:<26} => {ast} error: {e}") },
            Err(e) => println!("{src:<26} => parse error: {e}"),
        }
    }
    let mut names: Vec<_> = it.vars.iter().filter(|(k, _)| k.len() == 1).collect();
    names.sort_by(|a, b| a.0.cmp(b.0));
    println!("{names:?}");
}
