// SPDX-License-Identifier: GPL-3.0-or-later
// The part of the library of Micro C++ that is written in C++. Everything here lies in the namespace std. A line "//: a b" starts a
// part that is only read when the program uses one of the names a and b.
class exception {
public:
    virtual ~exception() = default;
    virtual const char *what() const noexcept { return "std::exception"; }
};
class logic_error : public exception {
    string _M_msg;
public:
    explicit logic_error(const string &s) : _M_msg(s) {}
    const char *what() const noexcept override { return _M_msg.c_str(); }
};
class runtime_error : public exception {
    string _M_msg;
public:
    explicit runtime_error(const string &s) : _M_msg(s) {}
    const char *what() const noexcept override { return _M_msg.c_str(); }
};
struct invalid_argument : public logic_error { explicit invalid_argument(const string &s) : logic_error(s) {} };
struct domain_error : public logic_error { explicit domain_error(const string &s) : logic_error(s) {} };
struct length_error : public logic_error { explicit length_error(const string &s) : logic_error(s) {} };
struct out_of_range : public logic_error { explicit out_of_range(const string &s) : logic_error(s) {} };
struct range_error : public runtime_error { explicit range_error(const string &s) : runtime_error(s) {} };
struct overflow_error : public runtime_error { explicit overflow_error(const string &s) : runtime_error(s) {} };
struct underflow_error : public runtime_error { explicit underflow_error(const string &s) : runtime_error(s) {} };
struct format_error : public runtime_error { explicit format_error(const string &s) : runtime_error(s) {} };
struct bad_exception : public exception { const char *what() const noexcept override { return "std::bad_exception"; } };
struct bad_alloc : public exception { const char *what() const noexcept override { return "std::bad_alloc"; } };
struct bad_array_new_length : public bad_alloc { const char *what() const noexcept override { return "std::bad_array_new_length"; } };
struct bad_cast : public exception { const char *what() const noexcept override { return "std::bad_cast"; } };
struct bad_typeid : public exception { const char *what() const noexcept override { return "std::bad_typeid"; } };
struct bad_function_call : public exception { const char *what() const noexcept override { return "bad_function_call"; } };
struct bad_weak_ptr : public exception { const char *what() const noexcept override { return "bad_weak_ptr"; } };
struct bad_optional_access : public exception { const char *what() const noexcept override { return "bad optional access"; } };
struct bad_any_cast : public bad_cast { const char *what() const noexcept override { return "bad any_cast"; } };
class bad_variant_access : public exception {
    string _M_why = "bad variant access";
public:
    bad_variant_access() = default;
    bad_variant_access(const string &s) : _M_why(s) {}
    const char *what() const noexcept override { return _M_why.c_str(); }
};
template<class E> class bad_expected_access;
template<> class bad_expected_access<void> : public exception {
public:
    const char *what() const noexcept override { return "bad access to std::expected without expected value"; }
};
template<class E> class bad_expected_access : public bad_expected_access<void> {
    E _M_error;
public:
    explicit bad_expected_access(E e) : _M_error(e) {}
    E &error() { return _M_error; }
    const E &error() const { return _M_error; }
};
template<class T, T v> struct integral_constant {
    static constexpr T value = v;
    using value_type = T;
    using type = integral_constant<T, v>;
    constexpr operator T() const noexcept { return v; }
    constexpr T operator()() const noexcept { return v; }
};
template<bool b> using bool_constant = integral_constant<bool, b>;
using true_type = integral_constant<bool, true>;
using false_type = integral_constant<bool, false>;
enum class future_status { ready, timeout, deferred };
enum class cv_status { no_timeout, timeout };
enum class launch { async = 1, deferred = 2 };
constexpr launch operator|(launch a, launch b) { return static_cast<launch>(static_cast<int>(a) | static_cast<int>(b)); }
struct div_t { int quot, rem; };
struct ldiv_t { long quot, rem; };
using lldiv_t = ldiv_t;

//: tm localtime gmtime mktime strftime put_time get_time asctime
struct tm { int tm_sec, tm_min, tm_hour, tm_mday, tm_mon, tm_year, tm_wday, tm_yday, tm_isdst; };

//: enable_shared_from_this
template<class T> class enable_shared_from_this {
    mutable weak_ptr<T> _M_weak_this;
public:
    enable_shared_from_this() {}
    enable_shared_from_this(const enable_shared_from_this &) {}
    enable_shared_from_this &operator=(const enable_shared_from_this &) { return *this; }
    shared_ptr<T> shared_from_this() { return shared_ptr<T>(_M_weak_this); }
    shared_ptr<const T> shared_from_this() const { return shared_ptr<const T>(_M_weak_this); }
    weak_ptr<T> weak_from_this() { return _M_weak_this; }
    weak_ptr<const T> weak_from_this() const { return _M_weak_this; }
};

//: ios_base thread jthread unique_lock errc error_code error_condition error_category system_error from_chars to_chars filesystem filesystem_error ios_errc generic_category system_category make_error_code
enum class errc {
    operation_not_permitted = 1, no_such_file_or_directory = 2, no_such_process = 3, interrupted = 4, io_error = 5, no_such_device_or_address = 6, argument_list_too_long = 7, executable_format_error = 8, bad_file_descriptor = 9,
    no_child_process = 10, resource_unavailable_try_again = 11, operation_would_block = 11, not_enough_memory = 12, permission_denied = 13, bad_address = 14, device_or_resource_busy = 16, file_exists = 17, cross_device_link = 18,
    no_such_device = 19, not_a_directory = 20, is_a_directory = 21, invalid_argument = 22, too_many_files_open_in_system = 23, too_many_files_open = 24, inappropriate_io_control_operation = 25, text_file_busy = 26, file_too_large = 27,
    no_space_on_device = 28, invalid_seek = 29, read_only_file_system = 30, too_many_links = 31, broken_pipe = 32, argument_out_of_domain = 33, result_out_of_range = 34, resource_deadlock_would_occur = 35, filename_too_long = 36,
    function_not_supported = 38, directory_not_empty = 39, value_too_large = 75, not_supported = 95, address_in_use = 98, network_unreachable = 101, connection_aborted = 103, connection_reset = 104, timed_out = 110, connection_refused = 111,
    host_unreachable = 113, operation_canceled = 125
};
class error_category {
public:
    virtual ~error_category() = default;
    virtual const char *name() const noexcept { return "generic"; }
    virtual string message(int e) const { return strerror(e); }
    bool operator==(const error_category &o) const { return this == &o; }
    bool operator!=(const error_category &o) const { return this != &o; }
};
class _System_category : public error_category {
public:
    const char *name() const noexcept override { return "system"; }
};
inline error_category _Generic_cat;
inline _System_category _System_cat;
const error_category &generic_category() noexcept { return _Generic_cat; }
const error_category &system_category() noexcept { return _System_cat; }
class error_condition {
    int _M_value = 0;
    const error_category *_M_cat = &_Generic_cat;
public:
    error_condition() = default;
    error_condition(int v, const error_category &c) : _M_value(v), _M_cat(&c) {}
    error_condition(errc e) : _M_value(static_cast<int>(e)) {}
    int value() const { return _M_value; }
    const error_category &category() const { return *_M_cat; }
    string message() const { return _M_cat->message(_M_value); }
    explicit operator bool() const { return _M_value != 0; }
};
class error_code {
    int _M_value = 0;
    const error_category *_M_cat = &_System_cat;
public:
    error_code() = default;
    error_code(int v, const error_category &c) : _M_value(v), _M_cat(&c) {}
    error_code(errc e) : _M_value(static_cast<int>(e)), _M_cat(&_Generic_cat) {}
    int value() const { return _M_value; }
    const error_category &category() const { return *_M_cat; }
    string message() const { return _M_cat->message(_M_value); }
    error_condition default_error_condition() const { return error_condition(_M_value, *_M_cat); }
    void assign(int v, const error_category &c) { _M_value = v; _M_cat = &c; }
    void clear() { _M_value = 0; _M_cat = &_System_cat; }
    explicit operator bool() const { return _M_value != 0; }
};
bool operator==(const error_code &a, const error_code &b) { return a.value() == b.value() && a.category() == b.category(); }
bool operator==(const error_condition &a, const error_condition &b) { return a.value() == b.value() && a.category() == b.category(); }
bool operator==(const error_code &a, errc b) { return a.value() == static_cast<int>(b); }
bool operator==(errc b, const error_code &a) { return a.value() == static_cast<int>(b); }
bool operator!=(const error_code &a, errc b) { return a.value() != static_cast<int>(b); }
bool operator==(const error_condition &a, errc b) { return a.value() == static_cast<int>(b); }
ostream &operator<<(ostream &o, const error_code &e) { return o << e.category().name() << ':' << e.value(); }
error_code make_error_code(errc e) { return error_code(static_cast<int>(e), _Generic_cat); }
error_condition make_error_condition(errc e) { return error_condition(static_cast<int>(e), _Generic_cat); }
class system_error : public runtime_error {
    error_code _M_code;
public:
    system_error(error_code e, const string &s) : runtime_error(s + ": " + e.message()), _M_code(e) {}
    explicit system_error(error_code e) : runtime_error(e.message()), _M_code(e) {}
    system_error(int v, const error_category &c, const string &s) : runtime_error(s + ": " + c.message(v)), _M_code(v, c) {}
    system_error(int v, const error_category &c) : runtime_error(c.message(v)), _M_code(v, c) {}
    const error_code &code() const noexcept { return _M_code; }
};
enum class chars_format { scientific = 1, fixed = 2, hex = 4, general = 3 };
struct to_chars_result {
    char *ptr;
    errc ec;
    explicit operator bool() const { return ec == errc(); }
};
struct from_chars_result {
    const char *ptr;
    errc ec;
    explicit operator bool() const { return ec == errc(); }
};
namespace filesystem {
class filesystem_error : public system_error {
    path _M_path1, _M_path2;
    string _M_text;
public:
    filesystem_error(const string &s, error_code e) : system_error(e, s), _M_text("filesystem error: " + s + ": " + e.message()) {}
    filesystem_error(const string &s, const path &p, error_code e) : system_error(e, s), _M_path1(p), _M_text("filesystem error: " + s + ": " + e.message() + " [" + p.string() + "]") {}
    filesystem_error(const string &s, const path &p, const path &q, error_code e) : system_error(e, s), _M_path1(p), _M_path2(q), _M_text("filesystem error: " + s + ": " + e.message() + " [" + p.string() + "] [" + q.string() + "]") {}
    const char *what() const noexcept override { return _M_text.c_str(); }
    const path &path1() const { return _M_path1; }
    const path &path2() const { return _M_path2; }
};
enum class file_type { none = 0, not_found = -1, regular = 1, directory = 2, symlink = 3, block = 4, character = 5, fifo = 6, socket = 7, unknown = 8 };
enum class copy_options { none = 0, skip_existing = 1, overwrite_existing = 2, update_existing = 4, recursive = 8 };
constexpr copy_options operator|(copy_options a, copy_options b) { return static_cast<copy_options>(static_cast<int>(a) | static_cast<int>(b)); }
struct space_info { uintmax_t capacity, free, available; };
}

//: ios_base failure
class ios_failure : public system_error {
public:
    explicit ios_failure(const string &s) : system_error(5, _Generic_cat, s) {}
};

//: future promise packaged_task async shared_future future_error
enum class future_errc { future_already_retrieved = 1, promise_already_satisfied, no_state, broken_promise };
struct future_error : public logic_error { explicit future_error(const string &s) : logic_error(s) {} };

//: regex regex_error wregex
namespace regex_constants {
enum error_type { error_collate, error_ctype, error_escape, error_backref, error_brack, error_paren, error_brace, error_badbrace, error_range, error_space, error_badrepeat, error_complexity, error_stack };
}
class regex_error : public runtime_error {
    regex_constants::error_type _M_code;
public:
    regex_error(const string &s, int c) : runtime_error(s), _M_code(static_cast<regex_constants::error_type>(c)) {}
    regex_constants::error_type code() const { return _M_code; }
};

//: byte
enum class byte : unsigned char {};
template<class I> constexpr I to_integer(byte b) { return static_cast<I>(b); }
constexpr byte operator|(byte a, byte b) { return static_cast<byte>(static_cast<unsigned>(a) | static_cast<unsigned>(b)); }
constexpr byte operator&(byte a, byte b) { return static_cast<byte>(static_cast<unsigned>(a) & static_cast<unsigned>(b)); }
constexpr byte operator^(byte a, byte b) { return static_cast<byte>(static_cast<unsigned>(a) ^ static_cast<unsigned>(b)); }
constexpr byte operator~(byte a) { return static_cast<byte>(~static_cast<unsigned>(a) & 255u); }
template<class I> constexpr byte operator<<(byte a, I n) { return static_cast<byte>((static_cast<unsigned>(a) << n) & 255u); }
template<class I> constexpr byte operator>>(byte a, I n) { return static_cast<byte>(static_cast<unsigned>(a) >> n); }
constexpr byte &operator|=(byte &a, byte b) { return a = a | b; }
constexpr byte &operator&=(byte &a, byte b) { return a = a & b; }
constexpr byte &operator^=(byte &a, byte b) { return a = a ^ b; }

//: formatter
template<class T, class C = char> struct formatter {
    string _M_spec;
    constexpr auto parse(format_parse_context &ctx) {
        auto i = ctx.begin();
        int depth = 0;
        for (; i != ctx.end() && (*i != '}' || depth); ++i) {
            if (*i == '{') depth++;
            if (*i == '}') depth--;
            _M_spec += *i;
        }
        return i;
    }
    template<class U, class X> auto format(const U &v, X &ctx) const { return vformat_to(ctx.out(), "{:" + _M_spec + "}", make_format_args(v)); }
};

//: complex
template<class T> class complex {
    T _M_re, _M_im;
public:
    using value_type = T;
    constexpr complex(T r = T(), T i = T()) : _M_re(r), _M_im(i) {}
    template<class U> constexpr complex(const complex<U> &o) : _M_re(static_cast<T>(o.real())), _M_im(static_cast<T>(o.imag())) {}
    constexpr T real() const { return _M_re; }
    constexpr T imag() const { return _M_im; }
    void real(T r) { _M_re = r; }
    void imag(T i) { _M_im = i; }
    complex &operator=(T r) { _M_re = r; _M_im = T(); return *this; }
    complex &operator+=(T r) { _M_re += r; return *this; }
    complex &operator-=(T r) { _M_re -= r; return *this; }
    complex &operator*=(T r) { _M_re *= r; _M_im *= r; return *this; }
    complex &operator/=(T r) { _M_re /= r; _M_im /= r; return *this; }
    complex &operator+=(const complex &o) { _M_re += o._M_re; _M_im += o._M_im; return *this; }
    complex &operator-=(const complex &o) { _M_re -= o._M_re; _M_im -= o._M_im; return *this; }
    complex &operator*=(const complex &o) { *this = *this * o; return *this; }
    complex &operator/=(const complex &o) { *this = *this / o; return *this; }
    friend complex operator+(const complex &a) { return a; }
    friend complex operator-(const complex &a) { return complex(-a._M_re, -a._M_im); }
    friend complex operator+(const complex &a, const complex &b) { return complex(a._M_re + b._M_re, a._M_im + b._M_im); }
    friend complex operator-(const complex &a, const complex &b) { return complex(a._M_re - b._M_re, a._M_im - b._M_im); }
    friend complex operator*(const complex &a, const complex &b) { return complex(a._M_re * b._M_re - a._M_im * b._M_im, a._M_re * b._M_im + a._M_im * b._M_re); }
    friend complex operator/(const complex &a, const complex &b) {
        T c = b._M_re, d = b._M_im, r, n;                       // as __divdc3 of libgcc does it
        if (std::fabs(c) < std::fabs(d)) {
            r = c / d, n = c * r + d;
            return complex((a._M_re * r + a._M_im) / n, (a._M_im * r - a._M_re) / n);
        }
        r = d / c, n = d * r + c;
        return complex((a._M_im * r + a._M_re) / n, (a._M_im - a._M_re * r) / n);
    }
    friend complex operator+(const complex &a, T b) { return complex(a._M_re + b, a._M_im); }
    friend complex operator-(const complex &a, T b) { return complex(a._M_re - b, a._M_im); }
    friend complex operator*(const complex &a, T b) { return complex(a._M_re * b, a._M_im * b); }
    friend complex operator/(const complex &a, T b) { return complex(a._M_re / b, a._M_im / b); }
    friend complex operator+(T a, const complex &b) { return complex(a + b._M_re, b._M_im); }
    friend complex operator-(T a, const complex &b) { return complex(a - b._M_re, -b._M_im); }
    friend complex operator*(T a, const complex &b) { return complex(a * b._M_re, a * b._M_im); }
    friend complex operator/(T a, const complex &b) { return complex(a) / b; }
    friend bool operator==(const complex &a, const complex &b) { return a._M_re == b._M_re && a._M_im == b._M_im; }
    friend bool operator!=(const complex &a, const complex &b) { return !(a == b); }
    friend bool operator==(const complex &a, T b) { return a._M_re == b && a._M_im == T(); }
    friend ostream &operator<<(ostream &o, const complex &z) {
        ostringstream s;
        s.flags(o.flags());
        s.precision(o.precision());
        s << '(' << z._M_re << ',' << z._M_im << ')';
        return o << s.str();
    }
    friend istream &operator>>(istream &in, complex &z) {
        T r = T(), i = T();
        char c = 0;
        in >> c;
        if (c == '(') {
            in >> r >> c;
            if (c == ',') in >> i >> c;
        } else {
            in.putback(c);
            in >> r;
        }
        if (in) z = complex(r, i);
        return in;
    }
};
template<class T> T real(const complex<T> &z) { return z.real(); }
template<class T> T imag(const complex<T> &z) { return z.imag(); }
template<class T> T abs(const complex<T> &z) { return hypot(z.real(), z.imag()); }
template<class T> T arg(const complex<T> &z) { return atan2(z.imag(), z.real()); }
template<class T> T norm(const complex<T> &z) { return z.real() * z.real() + z.imag() * z.imag(); }
template<class T> complex<T> conj(const complex<T> &z) { return complex<T>(z.real(), -z.imag()); }
template<class T> complex<T> polar(T r, T t = T()) { return complex<T>(r * cos(t), r * sin(t)); }
template<class T> complex<T> exp(const complex<T> &z) { return polar<T>(exp(z.real()), z.imag()); }
template<class T> complex<T> log(const complex<T> &z) { return complex<T>(log(abs(z)), arg(z)); }
template<class T> complex<T> log10(const complex<T> &z) { return log(z) / log(T(10)); }
template<class T> complex<T> sin(const complex<T> &z) { return complex<T>(sin(z.real()) * cosh(z.imag()), cos(z.real()) * sinh(z.imag())); }
template<class T> complex<T> cos(const complex<T> &z) { return complex<T>(cos(z.real()) * cosh(z.imag()), -(sin(z.real()) * sinh(z.imag()))); }
template<class T> complex<T> sinh(const complex<T> &z) { return complex<T>(sinh(z.real()) * cos(z.imag()), cosh(z.real()) * sin(z.imag())); }
template<class T> complex<T> cosh(const complex<T> &z) { return complex<T>(cosh(z.real()) * cos(z.imag()), sinh(z.real()) * sin(z.imag())); }
template<class T> complex<T> tan(const complex<T> &z) { return sin(z) / cos(z); }
template<class T> complex<T> tanh(const complex<T> &z) { return sinh(z) / cosh(z); }
template<class T> complex<T> sqrt(const complex<T> &z) {
    T x = z.real(), y = z.imag();
    if (x == T()) {
        T t = sqrt(fabs(y) / 2);
        return complex<T>(t, y < T() ? -t : t);
    }
    T t = sqrt(2 * (abs(z) + fabs(x))), u = t / 2;
    return x > T() ? complex<T>(u, y / t) : complex<T>(fabs(y) / t, y < T() ? -u : u);
}
template<class T> complex<T> pow(const complex<T> &z, int n) {
    unsigned m = n < 0 ? 0u - n : n;
    complex<T> x = z, y = m % 2 ? z : complex<T>(1);
    while (m >>= 1) {
        x *= x;
        if (m % 2) y *= x;
    }
    return n < 0 ? complex<T>(1) / y : y;
}
template<class T> complex<T> pow(const complex<T> &z, T p) {
    if (z.imag() == T() && z.real() > T()) return complex<T>(pow(z.real(), p));
    complex<T> t = log(z);
    return polar<T>(exp(p * t.real()), p * t.imag());
}
template<class T> complex<T> pow(const complex<T> &z, const complex<T> &p) { return z == complex<T>() ? complex<T>() : exp(p * log(z)); }
template<class T> complex<T> pow(T z, const complex<T> &p) { return z > T() ? polar<T>(pow(z, p.real()), p.imag() * log(z)) : pow(complex<T>(z), p); }
constexpr complex<double> operator""i(long double x) { return complex<double>(0, x); }
constexpr complex<double> operator""i(unsigned long long x) { return complex<double>(0, x); }

//: year_month_day year month day weekday sys_days hh_mm_ss January February March April May June July August September October November December year_month last local_days Monday Sunday
namespace chrono {
class day {
    unsigned _M_d = 0;
public:
    day() = default;
    explicit constexpr day(unsigned d) : _M_d(d) {}
    explicit constexpr operator unsigned() const { return _M_d; }
    day &operator++() { ++_M_d; return *this; }
    day &operator+=(const days &d) { _M_d += d.count(); return *this; }
    constexpr bool ok() const { return _M_d >= 1 && _M_d <= 31; }
    constexpr auto operator<=>(const day &) const = default;
    friend day operator+(const day &a, const days &b) { return day(unsigned(a) + unsigned(b.count())); }
    friend day operator-(const day &a, const days &b) { return day(unsigned(a) - unsigned(b.count())); }
    friend ostream &operator<<(ostream &o, const day &d) { return o << format("{:02}", unsigned(d)); }
};
class month {
    unsigned _M_m = 0;
public:
    month() = default;
    explicit constexpr month(unsigned m) : _M_m(m) {}
    explicit constexpr operator unsigned() const { return _M_m; }
    month &operator++() { _M_m = _M_m % 12 + 1; return *this; }
    constexpr bool ok() const { return _M_m >= 1 && _M_m <= 12; }
    constexpr auto operator<=>(const month &) const = default;
    friend month operator+(const month &a, const months &b) { long long m = (long long)unsigned(a) - 1 + b.count(); return month(unsigned((m % 12 + 12) % 12) + 1); }
    friend month operator-(const month &a, const months &b) { return a + months(-b.count()); }
    friend ostream &operator<<(ostream &o, const month &m) {
        static const char *const n[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
        return m.ok() ? o << n[unsigned(m) - 1] : o << unsigned(m) << " is not a valid month";
    }
};
class year {
    int _M_y = 0;
public:
    year() = default;
    explicit constexpr year(int y) : _M_y(y) {}
    explicit constexpr operator int() const { return _M_y; }
    year &operator++() { ++_M_y; return *this; }
    constexpr bool is_leap() const { return (_M_y % 4 == 0 && _M_y % 100 != 0) || _M_y % 400 == 0; }
    constexpr bool ok() const { return true; }
    constexpr auto operator<=>(const year &) const = default;
    friend year operator+(const year &a, const years &b) { return year(int(a) + int(b.count())); }
    friend year operator-(const year &a, const years &b) { return year(int(a) - int(b.count())); }
    friend years operator-(const year &a, const year &b) { return years(int(a) - int(b)); }
    friend ostream &operator<<(ostream &o, const year &y) { return o << format("{:04}", int(y)); }
};
struct last_spec {};
inline constexpr last_spec last{};
using sys_days = time_point<system_clock, days>;
using local_days = sys_days;
class weekday {
    unsigned _M_w = 0;
public:
    weekday() = default;
    explicit constexpr weekday(unsigned w) : _M_w(w == 7 ? 0 : w) {}
    constexpr weekday(const sys_days &d) { long long n = d.time_since_epoch().count(); _M_w = unsigned(((n + 4) % 7 + 7) % 7); }
    constexpr unsigned c_encoding() const { return _M_w; }
    constexpr unsigned iso_encoding() const { return _M_w ? _M_w : 7; }
    constexpr bool ok() const { return _M_w <= 6; }
    constexpr bool operator==(const weekday &) const = default;
    weekday &operator++() { _M_w = (_M_w + 1) % 7; return *this; }
    friend weekday operator+(const weekday &a, const days &b) { return weekday(unsigned(((a._M_w + b.count()) % 7 + 7) % 7)); }
    friend days operator-(const weekday &a, const weekday &b) { return days((int(a._M_w) - int(b._M_w) + 7) % 7); }
    friend ostream &operator<<(ostream &o, const weekday &w) {
        static const char *const n[] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
        return o << n[w._M_w];
    }
};
class month_day {
    chrono::month _M_m;
    chrono::day _M_d;
public:
    constexpr month_day(const chrono::month &m, const chrono::day &d) : _M_m(m), _M_d(d) {}
    constexpr chrono::month month() const { return _M_m; }
    constexpr chrono::day day() const { return _M_d; }
    constexpr auto operator<=>(const month_day &) const = default;
};
struct month_day_last { chrono::month m; };
class year_month {
    chrono::year _M_y;
    chrono::month _M_m;
public:
    year_month() = default;
    constexpr year_month(const chrono::year &y, const chrono::month &m) : _M_y(y), _M_m(m) {}
    constexpr chrono::year year() const { return _M_y; }
    constexpr chrono::month month() const { return _M_m; }
    constexpr bool ok() const { return _M_m.ok(); }
    constexpr auto operator<=>(const year_month &) const = default;
    friend year_month operator+(const year_month &a, const months &b) {
        long long n = (long long)int(a._M_y) * 12 + unsigned(a._M_m) - 1 + b.count(), y = n / 12 - (n % 12 < 0);
        return year_month(chrono::year(int(y)), chrono::month(unsigned(n - y * 12) + 1));
    }
    friend ostream &operator<<(ostream &o, const year_month &v) { return o << v._M_y << '/' << v._M_m; }
};
constexpr unsigned _Days_in(int y, unsigned m) { return m == 2 ? (year(y).is_leap() ? 29 : 28) : m == 4 || m == 6 || m == 9 || m == 11 ? 30 : 31; }
class year_month_day {
    chrono::year _M_y;
    chrono::month _M_m;
    chrono::day _M_d;
public:
    year_month_day() = default;
    constexpr year_month_day(const chrono::year &y, const chrono::month &m, const chrono::day &d) : _M_y(y), _M_m(m), _M_d(d) {}
    constexpr year_month_day(const sys_days &t) {
        long long z = t.time_since_epoch().count() + 719468, era = (z >= 0 ? z : z - 146096) / 146097;
        unsigned doe = unsigned(z - era * 146097), yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
        unsigned m = mp < 10 ? mp + 3 : mp - 9;
        _M_y = chrono::year(int(yoe + era * 400) + (m <= 2)), _M_m = chrono::month(m), _M_d = chrono::day(doy - (153 * mp + 2) / 5 + 1);
    }
    constexpr chrono::year year() const { return _M_y; }
    constexpr chrono::month month() const { return _M_m; }
    constexpr chrono::day day() const { return _M_d; }
    constexpr bool ok() const { return _M_m.ok() && _M_d.ok() && unsigned(_M_d) <= _Days_in(int(_M_y), unsigned(_M_m)); }
    constexpr operator sys_days() const {
        int y = int(_M_y) - (unsigned(_M_m) <= 2), era = (y >= 0 ? y : y - 399) / 400;
        unsigned m = unsigned(_M_m), yoe = unsigned(y - era * 400), doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + unsigned(_M_d) - 1, doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
        return sys_days(days(era * 146097LL + (long long)doe - 719468));
    }
    constexpr auto operator<=>(const year_month_day &) const = default;
    friend year_month_day operator+(const year_month_day &a, const months &b) { year_month t = year_month(a._M_y, a._M_m) + b; return year_month_day(t.year(), t.month(), a._M_d); }
    friend year_month_day operator+(const year_month_day &a, const years &b) { return year_month_day(a._M_y + b, a._M_m, a._M_d); }
    friend ostream &operator<<(ostream &o, const year_month_day &v) { return o << format("{:04}-{:02}-{:02}", int(v._M_y), unsigned(v._M_m), unsigned(v._M_d)); }
};
inline constexpr month January(1), February(2), March(3), April(4), May(5), June(6), July(7), August(8), September(9), October(10), November(11), December(12);
inline constexpr weekday Sunday(0), Monday(1), Tuesday(2), Wednesday(3), Thursday(4), Friday(5), Saturday(6);
constexpr year_month operator/(const year &y, const month &m) { return year_month(y, m); }
constexpr year_month operator/(const year &y, int m) { return year_month(y, month(m)); }
constexpr year_month_day operator/(const year_month &a, const day &d) { return year_month_day(a.year(), a.month(), d); }
constexpr year_month_day operator/(const year_month &a, int d) { return year_month_day(a.year(), a.month(), day(d)); }
constexpr year_month_day operator/(const year_month &a, last_spec) { return year_month_day(a.year(), a.month(), day(_Days_in(int(a.year()), unsigned(a.month())))); }
constexpr month_day operator/(const month &m, const day &d) { return month_day(m, d); }
constexpr month_day operator/(const month &m, int d) { return month_day(m, day(d)); }
constexpr month_day operator/(const day &d, const month &m) { return month_day(m, d); }
constexpr month_day_last operator/(const month &m, last_spec) { return month_day_last{m}; }
constexpr year_month_day operator/(const month_day &a, const year &y) { return year_month_day(y, a.month(), a.day()); }
constexpr year_month_day operator/(const month_day &a, int y) { return year_month_day(year(y), a.month(), a.day()); }
constexpr year_month_day operator/(const month_day_last &a, const year &y) { return year_month(y, a.m) / last; }
template<class D> class hh_mm_ss {
    D _M_all;
public:
    hh_mm_ss() = default;
    explicit constexpr hh_mm_ss(D d) : _M_all(d) {}
    constexpr bool is_negative() const { return _M_all < D::zero(); }
    constexpr chrono::hours hours() const { return duration_cast<chrono::hours>(chrono::abs(_M_all)); }
    constexpr chrono::minutes minutes() const { return duration_cast<chrono::minutes>(chrono::abs(_M_all) - hours()); }
    constexpr chrono::seconds seconds() const { return duration_cast<chrono::seconds>(chrono::abs(_M_all) - hours() - minutes()); }
    constexpr D subseconds() const { return duration_cast<D>(chrono::abs(_M_all) - hours() - minutes() - seconds()); }
    constexpr D to_duration() const { return _M_all; }
    friend ostream &operator<<(ostream &o, const hh_mm_ss &t) { return o << format("{:%T}", t._M_all); }
};
}
