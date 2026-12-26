// SPDX-License-Identifier: GPL-3.0-or-later
// The part of Micro Rust's library that is written in Rust: errors, time, small types. It is read before every program; "crate" is std here.
// What stands outside of a module can be found in every module of std (std::num::ParseIntError, std::time::Duration, …).

mod error {
    trait Error: Debug + Display {
        fn source(&self) -> Option<&dyn Error> { None }
        fn description(&self) -> &str { "description() is deprecated; use Display" }
        fn cause(&self) -> Option<&dyn Error> { self.source() }
    }
}

mod fmt {
    #[derive(Clone, Copy, Default)]
    struct Error;
    type Result = crate::Result<(), Error>;
    #[derive(Clone, Copy)]
    enum Alignment { Left, Right, Center }
    impl Display for Error {
        fn fmt(&self, f: &mut Formatter) -> Result { f.pad("an error occurred when formatting an argument") }
    }
    impl crate::error::Error for Error {}
}

mod io {
    type Result<T> = crate::Result<T, Error>;
    // code: the number of the system; 0 made by the program, -1 a text of the library, -2 only a kind
    struct Error { code: i32, kind: ErrorKind, error: String }
    #[derive(Clone, Copy)]
    enum ErrorKind {
        NotFound, PermissionDenied, ConnectionRefused, ConnectionReset, ConnectionAborted, NotConnected, AddrInUse, AddrNotAvailable, BrokenPipe, AlreadyExists, WouldBlock,
        NotADirectory, IsADirectory, DirectoryNotEmpty, ReadOnlyFilesystem, StorageFull, InvalidInput, InvalidData, TimedOut, WriteZero, Interrupted, Unsupported, UnexpectedEof,
        OutOfMemory, Other, Uncategorized,
    }
    impl Display for ErrorKind {
        fn fmt(&self, f: &mut Formatter) -> crate::fmt::Result {
            f.pad(match self {
                ErrorKind::NotFound => "entity not found",
                ErrorKind::PermissionDenied => "permission denied",
                ErrorKind::ConnectionRefused => "connection refused",
                ErrorKind::ConnectionReset => "connection reset",
                ErrorKind::ConnectionAborted => "connection aborted",
                ErrorKind::NotConnected => "not connected",
                ErrorKind::AddrInUse => "address in use",
                ErrorKind::AddrNotAvailable => "address not available",
                ErrorKind::BrokenPipe => "broken pipe",
                ErrorKind::AlreadyExists => "entity already exists",
                ErrorKind::WouldBlock => "operation would block",
                ErrorKind::NotADirectory => "not a directory",
                ErrorKind::IsADirectory => "is a directory",
                ErrorKind::DirectoryNotEmpty => "directory not empty",
                ErrorKind::ReadOnlyFilesystem => "read-only filesystem or storage medium",
                ErrorKind::StorageFull => "no storage space",
                ErrorKind::InvalidInput => "invalid input parameter",
                ErrorKind::InvalidData => "invalid data",
                ErrorKind::TimedOut => "timed out",
                ErrorKind::WriteZero => "write zero",
                ErrorKind::Interrupted => "operation interrupted",
                ErrorKind::Unsupported => "unsupported",
                ErrorKind::UnexpectedEof => "unexpected end of file",
                ErrorKind::OutOfMemory => "out of memory",
                ErrorKind::Other => "other error",
                ErrorKind::Uncategorized => "uncategorized error",
            })
        }
    }
    impl Error {
        fn new(kind: ErrorKind, error: String) -> Error { Error { code: 0, kind, error } }
        fn other(error: String) -> Error { Error { code: 0, kind: ErrorKind::Other, error } }
        fn kind(&self) -> ErrorKind { self.kind }
        fn raw_os_error(&self) -> Option<i32> { if self.code > 0 { Some(self.code) } else { None } }
        fn get_ref(&self) -> Option<&String> { if self.code == 0 { Some(&self.error) } else { None } }
        fn into_inner(self) -> Option<String> { if self.code == 0 { Some(self.error) } else { None } }
    }
    impl From<ErrorKind> for Error {
        fn from(kind: ErrorKind) -> Error { Error { code: -2, kind, error: String::new() } }
    }
    impl Display for Error {
        fn fmt(&self, f: &mut Formatter) -> crate::fmt::Result {
            if self.code > 0 {
                write!(f, "{} (os error {})", self.error, self.code)
            } else if self.code == -2 {
                write!(f, "{}", self.kind)
            } else {
                write!(f, "{}", self.error)
            }
        }
    }
    impl Debug for Error {
        fn fmt(&self, f: &mut Formatter) -> crate::fmt::Result {
            if self.code > 0 {
                f.debug_struct("Os").field("code", &self.code).field("kind", &self.kind).field("message", &self.error).finish()
            } else if self.code == -2 {
                f.debug_tuple("Kind").field(&self.kind).finish()
            } else if self.code == -1 {
                f.debug_struct("Error").field("kind", &self.kind).field("message", &self.error).finish()
            } else {
                f.debug_struct("Custom").field("kind", &self.kind).field("error", &self.error).finish()
            }
        }
    }
    impl crate::error::Error for Error {}
    enum SeekFrom { Start(u64), End(i64), Current(i64) }
}

// ---- numbers and characters out of text --------------------------------------------------------------------------------------------------
struct ParseIntError { kind: IntErrorKind }
#[derive(Clone, Copy)]
enum IntErrorKind { Empty, InvalidDigit, PosOverflow, NegOverflow, Zero }
impl ParseIntError {
    fn kind(&self) -> &IntErrorKind { &self.kind }
}
impl Display for ParseIntError {
    fn fmt(&self, f: &mut Formatter) -> fmt::Result {
        f.pad(match self.kind {
            IntErrorKind::Empty => "cannot parse integer from empty string",
            IntErrorKind::InvalidDigit => "invalid digit found in string",
            IntErrorKind::PosOverflow => "number too large to fit in target type",
            IntErrorKind::NegOverflow => "number too small to fit in target type",
            IntErrorKind::Zero => "number would be zero for non-zero type",
        })
    }
}
impl error::Error for ParseIntError {}

struct ParseFloatError { kind: FloatErrorKind }
#[derive(Clone, Copy)]
enum FloatErrorKind { Empty, Invalid }
impl Display for ParseFloatError {
    fn fmt(&self, f: &mut Formatter) -> fmt::Result {
        f.pad(match self.kind {
            FloatErrorKind::Empty => "cannot parse float from empty string",
            FloatErrorKind::Invalid => "invalid float literal",
        })
    }
}
impl error::Error for ParseFloatError {}

struct ParseBoolError;
impl Display for ParseBoolError {
    fn fmt(&self, f: &mut Formatter) -> fmt::Result { f.pad("provided string was not `true` or `false`") }
}
impl error::Error for ParseBoolError {}

struct ParseCharError { kind: CharErrorKind }
#[derive(Clone, Copy)]
enum CharErrorKind { EmptyString, TooManyChars }
impl Display for ParseCharError {
    fn fmt(&self, f: &mut Formatter) -> fmt::Result {
        f.pad(match self.kind {
            CharErrorKind::EmptyString => "cannot parse char from empty string",
            CharErrorKind::TooManyChars => "too many characters in string",
        })
    }
}
impl error::Error for ParseCharError {}

struct TryFromIntError(());
impl Display for TryFromIntError {
    fn fmt(&self, f: &mut Formatter) -> fmt::Result { f.pad("out of range integral type conversion attempted") }
}
impl error::Error for TryFromIntError {}
struct CharTryFromError(());
impl Display for CharTryFromError {
    fn fmt(&self, f: &mut Formatter) -> fmt::Result { f.pad("converted integer out of range for `char`") }
}
impl error::Error for CharTryFromError {}
struct TryFromCharError(());
impl Display for TryFromCharError {
    fn fmt(&self, f: &mut Formatter) -> fmt::Result { f.pad("unicode code point out of range") }
}
impl error::Error for TryFromCharError {}
struct TryFromSliceError(());
impl Display for TryFromSliceError {
    fn fmt(&self, f: &mut Formatter) -> fmt::Result { f.pad("could not convert slice to array") }
}
impl error::Error for TryFromSliceError {}

struct Utf8Error { valid_up_to: usize, error_len: Option<u8> }
impl Utf8Error {
    fn valid_up_to(&self) -> usize { self.valid_up_to }
    fn error_len(&self) -> Option<usize> { self.error_len.map(|n| n as usize) }
}
impl Display for Utf8Error {
    fn fmt(&self, f: &mut Formatter) -> fmt::Result {
        match self.error_len {
            Some(n) => write!(f, "invalid utf-8 sequence of {} bytes from index {}", n, self.valid_up_to),
            None => write!(f, "incomplete utf-8 byte sequence from index {}", self.valid_up_to),
        }
    }
}
impl error::Error for Utf8Error {}
struct FromUtf8Error { bytes: Vec<u8>, error: Utf8Error }
impl FromUtf8Error {
    fn into_bytes(self) -> Vec<u8> { self.bytes }
    fn as_bytes(&self) -> &[u8] { &self.bytes }
    fn utf8_error(&self) -> Utf8Error { self.error }
}
impl Display for FromUtf8Error {
    fn fmt(&self, f: &mut Formatter) -> fmt::Result { write!(f, "{}", self.error) }
}
impl error::Error for FromUtf8Error {}

// ---- small types ----------------------------------------------------------------------------------------------------------------------------
#[derive(Clone, Copy, Default)]
struct Reverse<T>(T);
#[derive(Clone, Copy, Default)]
struct PhantomData<T>;
struct Discriminant(i64);
struct TypeError;

enum Cow<T> { Borrowed(T), Owned(T) }
impl<T> Cow<T> {
    fn into_owned(self) -> T { match self { Cow::Borrowed(b) => b.to_owned(), Cow::Owned(o) => o } }
    fn is_borrowed(&self) -> bool { matches!(self, Cow::Borrowed(_)) }
    fn is_owned(&self) -> bool { matches!(self, Cow::Owned(_)) }
    fn to_mut(&mut self) -> &mut T {
        if let Cow::Borrowed(b) = self {
            *self = Cow::Owned(b.to_owned());
        }
        match self { Cow::Owned(o) => o, Cow::Borrowed(b) => b }
    }
}
impl<T> Deref for Cow<T> {
    type Target = T;
    fn deref(&self) -> &T { match self { Cow::Borrowed(b) => b, Cow::Owned(o) => o } }
}

#[derive(Clone, Copy, Default)]
struct Wrapping<T>(T);
impl<T> Display for Wrapping<T> { fn fmt(&self, f: &mut Formatter) -> fmt::Result { self.0.fmt(f) } }
impl<T> Add for Wrapping<T> { type Output = Wrapping<T>; fn add(self, o: Wrapping<T>) -> Wrapping<T> { Wrapping(self.0.wrapping_add(o.0)) } }
impl<T> Sub for Wrapping<T> { type Output = Wrapping<T>; fn sub(self, o: Wrapping<T>) -> Wrapping<T> { Wrapping(self.0.wrapping_sub(o.0)) } }
impl<T> Mul for Wrapping<T> { type Output = Wrapping<T>; fn mul(self, o: Wrapping<T>) -> Wrapping<T> { Wrapping(self.0.wrapping_mul(o.0)) } }
impl<T> Div for Wrapping<T> { type Output = Wrapping<T>; fn div(self, o: Wrapping<T>) -> Wrapping<T> { Wrapping(self.0.wrapping_div(o.0)) } }
impl<T> Rem for Wrapping<T> { type Output = Wrapping<T>; fn rem(self, o: Wrapping<T>) -> Wrapping<T> { Wrapping(self.0.wrapping_rem(o.0)) } }
impl<T> BitAnd for Wrapping<T> { type Output = Wrapping<T>; fn bitand(self, o: Wrapping<T>) -> Wrapping<T> { Wrapping(self.0 & o.0) } }
impl<T> BitOr for Wrapping<T> { type Output = Wrapping<T>; fn bitor(self, o: Wrapping<T>) -> Wrapping<T> { Wrapping(self.0 | o.0) } }
impl<T> BitXor for Wrapping<T> { type Output = Wrapping<T>; fn bitxor(self, o: Wrapping<T>) -> Wrapping<T> { Wrapping(self.0 ^ o.0) } }
impl<T> Shl<usize> for Wrapping<T> { type Output = Wrapping<T>; fn shl(self, n: usize) -> Wrapping<T> { Wrapping(self.0.wrapping_shl(n as u32)) } }
impl<T> Shr<usize> for Wrapping<T> { type Output = Wrapping<T>; fn shr(self, n: usize) -> Wrapping<T> { Wrapping(self.0.wrapping_shr(n as u32)) } }
impl<T> AddAssign for Wrapping<T> { fn add_assign(&mut self, o: Wrapping<T>) { self.0 = self.0.wrapping_add(o.0); } }
impl<T> SubAssign for Wrapping<T> { fn sub_assign(&mut self, o: Wrapping<T>) { self.0 = self.0.wrapping_sub(o.0); } }
impl<T> MulAssign for Wrapping<T> { fn mul_assign(&mut self, o: Wrapping<T>) { self.0 = self.0.wrapping_mul(o.0); } }
impl<T> BitXorAssign for Wrapping<T> { fn bitxor_assign(&mut self, o: Wrapping<T>) { self.0 = self.0 ^ o.0; } }

#[derive(Clone, Copy, Default)]
struct Saturating<T>(T);
impl<T> Display for Saturating<T> { fn fmt(&self, f: &mut Formatter) -> fmt::Result { self.0.fmt(f) } }
impl<T> Add for Saturating<T> { type Output = Saturating<T>; fn add(self, o: Saturating<T>) -> Saturating<T> { Saturating(self.0.saturating_add(o.0)) } }
impl<T> Sub for Saturating<T> { type Output = Saturating<T>; fn sub(self, o: Saturating<T>) -> Saturating<T> { Saturating(self.0.saturating_sub(o.0)) } }
impl<T> Mul for Saturating<T> { type Output = Saturating<T>; fn mul(self, o: Saturating<T>) -> Saturating<T> { Saturating(self.0.saturating_mul(o.0)) } }
impl<T> AddAssign for Saturating<T> { fn add_assign(&mut self, o: Saturating<T>) { self.0 = self.0.saturating_add(o.0); } }
impl<T> SubAssign for Saturating<T> { fn sub_assign(&mut self, o: Saturating<T>) { self.0 = self.0.saturating_sub(o.0); } }

#[derive(Clone, Copy)]
struct NonZero<T>(T);
impl<T> NonZero<T> {
    fn new(n: T) -> Option<NonZero<T>> { if n == 0 { None } else { Some(NonZero(n)) } }
    fn get(self) -> T { self.0 }
}
impl<T> Display for NonZero<T> { fn fmt(&self, f: &mut Formatter) -> fmt::Result { self.0.fmt(f) } }
impl<T> Debug for NonZero<T> { fn fmt(&self, f: &mut Formatter) -> fmt::Result { self.0.fmt(f) } }

enum Bound<T> { Included(T), Excluded(T), Unbounded }
enum ControlFlow<B, C> { Continue(C), Break(B) }
impl<B, C> ControlFlow<B, C> {
    fn is_break(&self) -> bool { matches!(self, ControlFlow::Break(_)) }
    fn is_continue(&self) -> bool { matches!(self, ControlFlow::Continue(_)) }
    fn break_value(self) -> Option<B> { match self { ControlFlow::Break(b) => Some(b), ControlFlow::Continue(_) => None } }
    fn continue_value(self) -> Option<C> { match self { ControlFlow::Continue(c) => Some(c), ControlFlow::Break(_) => None } }
}
enum Entry { Occupied(TypeError), Vacant(TypeError) }

#[derive(Clone, Copy)]
struct ExitCode(u8);
impl ExitCode {
    const SUCCESS: ExitCode = ExitCode(0);
    const FAILURE: ExitCode = ExitCode(1);
}
impl From<u8> for ExitCode { fn from(n: u8) -> ExitCode { ExitCode(n) } }

enum VarError { NotPresent, NotUnicode(String) }
impl Display for VarError {
    fn fmt(&self, f: &mut Formatter) -> fmt::Result {
        match self {
            VarError::NotPresent => f.pad("environment variable not found"),
            VarError::NotUnicode(s) => write!(f, "environment variable was not valid unicode: {:?}", s),
        }
    }
}
impl error::Error for VarError {}

// ---- time ---------------------------------------------------------------------------------------------------------------------------------------
mod time {
    #[derive(Clone, Copy, Default)]
    struct Duration { secs: u64, nanos: u32 }
    impl Duration {
        const ZERO: Duration = Duration { secs: 0, nanos: 0 };
        const MAX: Duration = Duration { secs: u64::MAX, nanos: 999_999_999 };
        const SECOND: Duration = Duration { secs: 1, nanos: 0 };
        const MILLISECOND: Duration = Duration { secs: 0, nanos: 1_000_000 };
        fn new(secs: u64, nanos: u32) -> Duration { Duration { secs: secs + (nanos / 1_000_000_000) as u64, nanos: nanos % 1_000_000_000 } }
        fn from_secs(n: u64) -> Duration { Duration { secs: n, nanos: 0 } }
        fn from_mins(n: u64) -> Duration { Duration { secs: n * 60, nanos: 0 } }
        fn from_hours(n: u64) -> Duration { Duration { secs: n * 3600, nanos: 0 } }
        fn from_millis(n: u64) -> Duration { Duration { secs: n / 1000, nanos: (n % 1000) as u32 * 1_000_000 } }
        fn from_micros(n: u64) -> Duration { Duration { secs: n / 1_000_000, nanos: (n % 1_000_000) as u32 * 1000 } }
        fn from_nanos(n: u64) -> Duration { Duration { secs: n / 1_000_000_000, nanos: (n % 1_000_000_000) as u32 } }
        fn from_secs_f64(s: f64) -> Duration {
            if s < 0.0 { let e = "cannot convert float seconds to Duration: value is negative"; panic!("{e}"); }
            let n = (s * 1e9).round() as u64;
            Duration::from_nanos(n)
        }
        fn from_secs_f32(s: f32) -> Duration { Duration::from_secs_f64(s as f64) }
        fn as_secs(&self) -> u64 { self.secs }
        fn as_millis(&self) -> u128 { self.secs as u128 * 1000 + (self.nanos / 1_000_000) as u128 }
        fn as_micros(&self) -> u128 { self.secs as u128 * 1_000_000 + (self.nanos / 1000) as u128 }
        fn as_nanos(&self) -> u128 { self.secs as u128 * 1_000_000_000 + self.nanos as u128 }
        fn as_secs_f64(&self) -> f64 { self.secs as f64 + self.nanos as f64 / 1e9 }
        fn as_secs_f32(&self) -> f32 { self.secs as f32 + self.nanos as f32 / 1e9f32 }
        fn as_millis_f64(&self) -> f64 { self.secs as f64 * 1000.0 + self.nanos as f64 / 1e6 }
        fn subsec_millis(&self) -> u32 { self.nanos / 1_000_000 }
        fn subsec_micros(&self) -> u32 { self.nanos / 1000 }
        fn subsec_nanos(&self) -> u32 { self.nanos }
        fn is_zero(&self) -> bool { self.secs == 0 && self.nanos == 0 }
        fn checked_add(self, o: Duration) -> Option<Duration> {
            let n = self.nanos + o.nanos;
            match self.secs.checked_add(o.secs) {
                Some(s) => if n >= 1_000_000_000 { s.checked_add(1).map(|s| Duration { secs: s, nanos: n - 1_000_000_000 }) } else { Some(Duration { secs: s, nanos: n }) },
                None => None,
            }
        }
        fn checked_sub(self, o: Duration) -> Option<Duration> {
            if self < o { return None; }
            if self.nanos >= o.nanos { Some(Duration { secs: self.secs - o.secs, nanos: self.nanos - o.nanos }) } else { Some(Duration { secs: self.secs - o.secs - 1, nanos: self.nanos + 1_000_000_000 - o.nanos }) }
        }
        fn saturating_sub(self, o: Duration) -> Duration { self.checked_sub(o).unwrap_or(Duration::ZERO) }
        fn saturating_add(self, o: Duration) -> Duration { self.checked_add(o).unwrap_or(Duration::MAX) }
        fn abs_diff(self, o: Duration) -> Duration { if self < o { o - self } else { self - o } }
        fn mul_f64(self, k: f64) -> Duration { Duration::from_secs_f64(self.as_secs_f64() * k) }
        fn mul_f32(self, k: f32) -> Duration { Duration::from_secs_f64(self.as_secs_f64() * k as f64) }
        fn div_f64(self, k: f64) -> Duration { Duration::from_secs_f64(self.as_secs_f64() / k) }
        fn div_duration_f64(self, o: Duration) -> f64 { self.as_secs_f64() / o.as_secs_f64() }
        fn times(self, k: u64) -> Duration {
            let n = self.nanos as u64 * k;
            match self.secs.checked_mul(k) {
                Some(s) => Duration { secs: s + n / 1_000_000_000, nanos: (n % 1_000_000_000) as u32 },
                None => panic!("overflow when multiplying duration by scalar"),
            }
        }
    }
    impl Add for Duration { type Output = Duration; fn add(self, o: Duration) -> Duration { self.checked_add(o).expect("overflow when adding durations") } }
    impl Sub for Duration { type Output = Duration; fn sub(self, o: Duration) -> Duration { self.checked_sub(o).expect("overflow when subtracting durations") } }
    impl Mul<u32> for Duration { type Output = Duration; fn mul(self, k: u32) -> Duration { self.times(k as u64) } }
    impl Div<u32> for Duration {
        type Output = Duration;
        fn div(self, k: u32) -> Duration {
            if k == 0 { panic!("divide by zero error when dividing duration by scalar"); }
            let rest = (self.secs % k as u64) * 1_000_000_000 + self.nanos as u64;
            Duration { secs: self.secs / k as u64, nanos: (rest / k as u64) as u32 }
        }
    }
    impl AddAssign for Duration { fn add_assign(&mut self, o: Duration) { *self = *self + o; } }
    impl SubAssign for Duration { fn sub_assign(&mut self, o: Duration) { *self = *self - o; } }
    impl MulAssign<u32> for Duration { fn mul_assign(&mut self, k: u32) { *self = *self * k; } }
    impl DivAssign<u32> for Duration { fn div_assign(&mut self, k: u32) { *self = *self / k; } }
    impl Sum for Duration {
        fn sum(items: impl Iterator<Item = Duration>) -> Duration {
            let mut all = Duration::ZERO;
            for d in items { all = all + d; }
            all
        }
    }
    impl Debug for Duration {
        fn fmt(&self, f: &mut Formatter) -> crate::fmt::Result {
            let (mut whole, mut rest, mut unit, name) = if self.secs > 0 {
                (self.secs, self.nanos, 100_000_000u32, "s")
            } else if self.nanos >= 1_000_000 {
                ((self.nanos / 1_000_000) as u64, self.nanos % 1_000_000, 100_000u32, "ms")
            } else if self.nanos >= 1000 {
                ((self.nanos / 1000) as u64, self.nanos % 1000, 100u32, "µs")
            } else {
                (self.nanos as u64, 0u32, 1u32, "ns")
            };
            let places = f.precision().map(|p| p.min(9));
            let end = places.unwrap_or(9);
            let mut digits: Vec<u32> = Vec::new();
            while rest > 0 && digits.len() < end {
                digits.push(rest / unit);
                rest %= unit;
                unit /= 10;
            }
            if rest > 0 && rest >= unit * 5 {
                let even = if let Some(d) = digits.last() { d % 2 == 0 } else { whole % 2 == 0 };
                if !(rest == unit * 5 && even) {
                    let mut i = digits.len();
                    let mut carry = true;
                    while carry && i > 0 {
                        i -= 1;
                        if digits[i] < 9 { digits[i] += 1; carry = false; } else { digits[i] = 0; }
                    }
                    if carry { whole += 1; }
                }
            }
            let mut s = format!("{}{}", if f.sign_plus() { "+" } else { "" }, whole);
            let n = places.unwrap_or(digits.len());
            if n > 0 {
                s.push('.');
                for i in 0..n { s.push(if i < digits.len() { char::from_digit(digits[i], 10).unwrap() } else { '0' }); }
            }
            s.push_str(name);
            f.pad_text(&s)
        }
    }

    #[derive(Clone, Copy)]
    struct Instant { ns: u64 }
    impl Instant {
        fn now() -> Instant { Instant { ns: crate::time::clock(0) } }
        fn elapsed(&self) -> Duration { Duration::from_nanos(crate::time::clock(0) - self.ns) }
        fn duration_since(&self, o: Instant) -> Duration { Duration::from_nanos(self.ns.saturating_sub(o.ns)) }
        fn saturating_duration_since(&self, o: Instant) -> Duration { Duration::from_nanos(self.ns.saturating_sub(o.ns)) }
        fn checked_duration_since(&self, o: Instant) -> Option<Duration> { self.ns.checked_sub(o.ns).map(|n| Duration::from_nanos(n)) }
        fn checked_add(&self, d: Duration) -> Option<Instant> { self.ns.checked_add(d.as_nanos() as u64).map(|n| Instant { ns: n }) }
        fn checked_sub(&self, d: Duration) -> Option<Instant> { self.ns.checked_sub(d.as_nanos() as u64).map(|n| Instant { ns: n }) }
    }
    impl Add<Duration> for Instant { type Output = Instant; fn add(self, d: Duration) -> Instant { Instant { ns: self.ns + d.as_nanos() as u64 } } }
    impl Sub<Duration> for Instant { type Output = Instant; fn sub(self, d: Duration) -> Instant { Instant { ns: self.ns - d.as_nanos() as u64 } } }
    impl Sub<Instant> for Instant { type Output = Duration; fn sub(self, o: Instant) -> Duration { self.duration_since(o) } }
    impl AddAssign<Duration> for Instant { fn add_assign(&mut self, d: Duration) { self.ns += d.as_nanos() as u64; } }
    impl Debug for Instant {
        fn fmt(&self, f: &mut Formatter) -> crate::fmt::Result { f.debug_struct("Instant").field("tv_sec", &(self.ns / 1_000_000_000)).field("tv_nsec", &(self.ns % 1_000_000_000)).finish() }
    }

    #[derive(Clone, Copy)]
    struct SystemTime { ns: u64 }
    const UNIX_EPOCH: SystemTime = SystemTime { ns: 0 };
    impl SystemTime {
        const UNIX_EPOCH: SystemTime = SystemTime { ns: 0 };
        fn now() -> SystemTime { SystemTime { ns: crate::time::clock(1) } }
        fn duration_since(&self, o: SystemTime) -> Result<Duration, SystemTimeError> {
            if self.ns >= o.ns { Ok(Duration::from_nanos(self.ns - o.ns)) } else { Err(SystemTimeError(Duration::from_nanos(o.ns - self.ns))) }
        }
        fn elapsed(&self) -> Result<Duration, SystemTimeError> { SystemTime::now().duration_since(*self) }
    }
    impl Add<Duration> for SystemTime { type Output = SystemTime; fn add(self, d: Duration) -> SystemTime { SystemTime { ns: self.ns + d.as_nanos() as u64 } } }
    impl Sub<Duration> for SystemTime { type Output = SystemTime; fn sub(self, d: Duration) -> SystemTime { SystemTime { ns: self.ns - d.as_nanos() as u64 } } }
    impl Debug for SystemTime {
        fn fmt(&self, f: &mut Formatter) -> crate::fmt::Result { f.debug_struct("SystemTime").field("tv_sec", &(self.ns / 1_000_000_000)).field("tv_nsec", &(self.ns % 1_000_000_000)).finish() }
    }
    struct SystemTimeError(Duration);
    impl SystemTimeError { fn duration(&self) -> Duration { self.0 } }
    impl Display for SystemTimeError {
        fn fmt(&self, f: &mut Formatter) -> crate::fmt::Result { f.pad("second time provided was later than self") }
    }
    impl crate::error::Error for SystemTimeError {}
}

// ---- cells, locks, threads, channels ------------------------------------------------------------------------------------------------------------------
mod sync {
    mod atomic {
        #[derive(Clone, Copy)]
        enum Ordering { Relaxed, Release, Acquire, AcqRel, SeqCst }
    }
}
struct BorrowError;
impl Display for BorrowError { fn fmt(&self, f: &mut Formatter) -> fmt::Result { f.pad("already mutably borrowed") } }
impl error::Error for BorrowError {}
struct BorrowMutError;
impl Display for BorrowMutError { fn fmt(&self, f: &mut Formatter) -> fmt::Result { f.pad("already borrowed") } }
impl error::Error for BorrowMutError {}

struct PoisonError<T>(T);
impl<T> PoisonError<T> {
    fn into_inner(self) -> T { self.0 }
    fn get_ref(&self) -> &T { &self.0 }
    fn get_mut(&mut self) -> &mut T { &mut self.0 }
}
impl<T> Debug for PoisonError<T> { fn fmt(&self, f: &mut Formatter) -> fmt::Result { f.pad("PoisonError { .. }") } }
impl<T> Display for PoisonError<T> { fn fmt(&self, f: &mut Formatter) -> fmt::Result { f.pad("poisoned lock: another task failed inside") } }
impl<T> error::Error for PoisonError<T> {}
enum TryLockError<T> { Poisoned(PoisonError<T>), WouldBlock }
impl<T> Debug for TryLockError<T> { fn fmt(&self, f: &mut Formatter) -> fmt::Result { f.pad(if let TryLockError::WouldBlock = self { "WouldBlock" } else { "Poisoned(..)" }) } }
impl<T> Display for TryLockError<T> {
    fn fmt(&self, f: &mut Formatter) -> fmt::Result { f.pad(if let TryLockError::WouldBlock = self { "try_lock failed because the operation would block" } else { "poisoned lock: another task failed inside" }) }
}
impl<T> error::Error for TryLockError<T> {}

struct WaitTimeoutResult(bool);
impl WaitTimeoutResult { fn timed_out(&self) -> bool { self.0 } }
struct BarrierWaitResult(bool);
impl BarrierWaitResult { fn is_leader(&self) -> bool { self.0 } }

struct SendError<T>(T);
impl<T> Debug for SendError<T> { fn fmt(&self, f: &mut Formatter) -> fmt::Result { f.pad("SendError { .. }") } }
impl<T> Display for SendError<T> { fn fmt(&self, f: &mut Formatter) -> fmt::Result { f.pad("sending on a closed channel") } }
impl<T> error::Error for SendError<T> {}
enum TrySendError<T> { Full(T), Disconnected(T) }
impl<T> Debug for TrySendError<T> { fn fmt(&self, f: &mut Formatter) -> fmt::Result { f.pad(if let TrySendError::Full(_) = self { "Full(..)" } else { "Disconnected(..)" }) } }
impl<T> Display for TrySendError<T> { fn fmt(&self, f: &mut Formatter) -> fmt::Result { f.pad(if let TrySendError::Full(_) = self { "sending on a full channel" } else { "sending on a closed channel" }) } }
impl<T> error::Error for TrySendError<T> {}
#[derive(Clone, Copy)]
struct RecvError;
impl Display for RecvError { fn fmt(&self, f: &mut Formatter) -> fmt::Result { f.pad("receiving on a closed channel") } }
impl error::Error for RecvError {}
#[derive(Clone, Copy)]
enum TryRecvError { Empty, Disconnected }
impl Display for TryRecvError {
    fn fmt(&self, f: &mut Formatter) -> fmt::Result { f.pad(match self { TryRecvError::Empty => "receiving on an empty channel", TryRecvError::Disconnected => "receiving on a closed channel" }) }
}
impl error::Error for TryRecvError {}
#[derive(Clone, Copy)]
enum RecvTimeoutError { Timeout, Disconnected }
impl Display for RecvTimeoutError {
    fn fmt(&self, f: &mut Formatter) -> fmt::Result { f.pad(match self { RecvTimeoutError::Timeout => "timed out waiting on channel", RecvTimeoutError::Disconnected => "channel is empty and sending half is closed" }) }
}
impl error::Error for RecvTimeoutError {}

struct Builder { name: Option<String> }
impl Builder {
    fn new() -> Builder { Builder { name: None } }
    fn name(self, name: String) -> Builder { Builder { name: Some(name) } }
    fn stack_size(self, size: usize) -> Builder { self }
    fn spawn<F>(self, f: F) -> io::Result<JoinHandle<()>> { crate::thread::spawn_named(self.name, f) }
}

// ---- panics ------------------------------------------------------------------------------------------------------------------------------------------------
struct PanicHookInfo { message: String, what: String, file: String, line: u32, col: u32 }
#[derive(Clone, Copy)]
struct Location { file: String, line: u32, col: u32 }
impl PanicHookInfo {
    fn payload(&self) -> &dyn Any { &self.what }
    fn payload_as_str(&self) -> Option<&str> { Some(&self.message) }
    fn message(&self) -> &str { &self.message }
    fn location(&self) -> Option<Location> { Some(Location { file: self.file, line: self.line, col: self.col }) }
}
impl Display for PanicHookInfo {
    fn fmt(&self, f: &mut Formatter) -> fmt::Result { write!(f, "panicked at {}:{}:{}:\n{}", self.file, self.line, self.col, self.message) }
}
impl Location {
    fn file(&self) -> &str { &self.file }
    fn line(&self) -> u32 { self.line }
    fn column(&self) -> u32 { self.col }
}
impl Display for Location {
    fn fmt(&self, f: &mut Formatter) -> fmt::Result { write!(f, "{}:{}:{}", self.file, self.line, self.col) }
}

// ---- files -----------------------------------------------------------------------------------------------------------------------------------------------------
struct Metadata { len: u64, dir: bool, file: bool }
impl Metadata {
    fn len(&self) -> u64 { self.len }
    fn is_dir(&self) -> bool { self.dir }
    fn is_file(&self) -> bool { self.file }
    fn is_symlink(&self) -> bool { false }
    fn file_type(&self) -> Metadata { Metadata { len: self.len, dir: self.dir, file: self.file } }
}
struct DirEntry { dir: String, name: String }
impl DirEntry {
    fn path(&self) -> PathBuf { self.dir.join(&self.name) }
    fn file_name(&self) -> String { self.name.clone() }
    fn metadata(&self) -> io::Result<Metadata> { crate::fs::metadata(self.path()) }
    fn file_type(&self) -> io::Result<Metadata> { crate::fs::metadata(self.path()) }
}
struct OpenOptions { read: bool, write: bool, append: bool, truncate: bool, create: bool, create_new: bool }
impl OpenOptions {
    fn new() -> OpenOptions { OpenOptions { read: false, write: false, append: false, truncate: false, create: false, create_new: false } }
    fn read(&mut self, on: bool) -> &mut OpenOptions { self.read = on; self }
    fn write(&mut self, on: bool) -> &mut OpenOptions { self.write = on; self }
    fn append(&mut self, on: bool) -> &mut OpenOptions { self.append = on; self }
    fn truncate(&mut self, on: bool) -> &mut OpenOptions { self.truncate = on; self }
    fn create(&mut self, on: bool) -> &mut OpenOptions { self.create = on; self }
    fn create_new(&mut self, on: bool) -> &mut OpenOptions { self.create_new = on; self }
    fn open(&self, path: String) -> io::Result<File> { crate::fs::File::open_as(path, self.read, self.write, self.append, self.truncate, self.create, self.create_new) }
}
