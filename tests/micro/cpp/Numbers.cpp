// Numbers: conversions, overflow of unsigned types, bits, limits, literals, integer division, printing
#include <bit>
#include <cfloat>
#include <climits>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <limits>
#include <numeric>
#include <typeinfo>
#include <vector>
using namespace std;
template <typename T> void lim(const char* n) { cout << n << ' ' << +numeric_limits<T>::min() << ' ' << +numeric_limits<T>::max() << ' ' << sizeof(T) << ' ' << numeric_limits<T>::digits << '\n'; }
uint64_t isqrt(uint64_t n) { uint64_t r = 0, b = 1ull << 62; while (b > n) b >>= 2; while (b) { if (n >= r + b) { n -= r + b; r = (r >> 1) + b; } else r >>= 1; b >>= 2; } return r; }
bool prime(long long n) { if (n < 2) return false; for (long long i = 2; i * i <= n; ++i) if (n % i == 0) return false; return true; }
unsigned long long powmod(unsigned long long b, unsigned long long e, unsigned long long m) { unsigned long long r = 1; for (b %= m; e; e >>= 1) { if (e & 1) r = (__uint128_t)r * b % m; b = (__uint128_t)b * b % m; } return r; }
struct Fraction {
    long long n, d;
    Fraction(long long n = 0, long long d = 1) : n(n), d(d) { if (d < 0) this->n = -n, this->d = -d; long long g = gcd(this->n, this->d); if (g) this->n /= g, this->d /= g; }
    friend Fraction operator+(const Fraction& a, const Fraction& b) { return {a.n * b.d + b.n * a.d, a.d * b.d}; }
    friend Fraction operator*(Fraction a, Fraction b) { return Fraction(a.n * b.n, a.d * b.d); }
    Fraction operator-() const { return {-n, d}; }
    auto operator<=>(const Fraction& o) const { return n * o.d <=> o.n * d; }
    bool operator==(const Fraction& o) const { return n == o.n && d == o.d; }
    explicit operator double() const { return double(n) / d; }
    Fraction& operator+=(const Fraction& o) { return *this = *this + o; }
    friend ostream& operator<<(ostream& os, const Fraction& f) { return f.d == 1 ? os << f.n : os << f.n << '/' << f.d; }
};
int main() {
    lim<signed char>("i8"); lim<unsigned char>("u8"); lim<short>("i16"); lim<unsigned short>("u16"); lim<int>("i32"); lim<unsigned>("u32"); lim<long>("i64"); lim<unsigned long long>("u64");
    uint8_t a = 250; a += 10; int8_t b = 127; b++; unsigned u = 0; u--; short s = 40000; char c = 200;
    cout << (int)a << ' ' << (int)b << ' ' << u << ' ' << s << ' ' << (int)c << ' ' << (u > 0) << ' ' << (-1 < 0u) << ' ' << int(3.99) << ' ' << int(-3.99) << ' ' << (long)1e15 << '\n';
    cout << 7 / 2 << ' ' << -7 / 2 << ' ' << 7 % 3 << ' ' << -7 % 3 << ' ' << 7 / 2.0 << ' ' << 1 / 3.f << ' ' << 5 / 9 * 9 << ' ' << 'a' + 1 << ' ' << char('a' + 1) << ' ' << true + true << '\n';
    cout << (1 << 10) << ' ' << (0xFF & ~0x0F) << ' ' << (5 ^ 3) << ' ' << (-16 >> 2) << ' ' << (0x80000000u >> 4) << ' ' << popcount(0xF0F0u) << ' ' << countl_zero(1u) << ' ' << countr_zero(8u) << ' ' << bit_width(1000u) << ' ' << has_single_bit(64u) << ' ' << rotl(uint8_t(0x81), 1) + 0 << '\n';
    cout << 0b1011 << ' ' << 017 << ' ' << 0xBEEF << ' ' << 1'000'000 << ' ' << 1e3 << ' ' << 0x1p4 << ' ' << 10'000'000'000 << ' ' << 'A' << ' ' << sizeof(1L) << sizeof(1.f) << sizeof('a') << '\n';
    cout << isqrt(1000000007ull * 1000000007ull) << ' ' << prime(1000003) << prime(1000001) << ' ' << powmod(3, 1000000005, 1000000007) << ' ' << gcd(48, 36) << ' ' << lcm(21, 6) << '\n';
    Fraction h; for (int i = 1; i <= 10; ++i) h += Fraction(1, i);
    cout << h << ' ' << double(h) << ' ' << Fraction(6, -4) << ' ' << -Fraction(1, 2) * 4 << ' ' << (Fraction(1, 3) < Fraction(1, 2)) << (Fraction(2, 4) == Fraction(1, 2)) << '\n';
    double z = 0; cout << 1 / z << ' ' << -1 / z << ' ' << isnan(z / z) << ' ' << DBL_EPSILON << ' ' << FLT_MAX << ' ' << numeric_limits<double>::lowest() << ' ' << INT_MIN << '\n';
    cout << 0.1 + 0.2 << ' ' << (0.1 + 0.2 == 0.3) << ' ' << setprecision(17) << 0.1 + 0.2 << ' ' << 0.1f << ' ' << setprecision(6) << 1e-5 << ' ' << 100000.0 << ' ' << 1000000.0 << ' ' << 1234567.8 << ' ' << 3.0 << ' ' << 1e100 << '\n';
    cout << fixed << setprecision(1) << 0.25 << ' ' << 0.35 << ' ' << -0.04 << ' ' << 1e6 << ' ' << setprecision(0) << 2.5 << ' ' << 3.5 << ' ' << defaultfloat << setprecision(6) << round(2.5) << ' ' << nearbyint(2.5) << ' ' << lround(-2.5) << ' ' << ceil(1.2) << ' ' << abs(-7) << ' ' << fabs(-7.5) << ' ' << llabs(-8LL) << '\n';
    cout << typeid(1 + 1L).name() << typeid(1 + 1u).name() << typeid('a' + 'b').name() << typeid(1.f * 1).name() << typeid(1.f * 1.0).name() << typeid(short(1) + short(1)).name() << ' ' << sizeof(int[10]) << ' ' << sizeof(vector<int>) << '\n';
    double e = 1, t = 1; for (int i = 1; i < 20; ++i) t /= i, e += t; cout << setprecision(15) << e << ' ' << M_E << ' ' << exp(1) << ' ' << atan2(1, 1) * 4 << ' ' << sin(1) << ' ' << log(10) << ' ' << log10(1000) << ' ' << tgamma(5) << ' ' << erf(0.5) << '\n';
    float f = 16777216.f; f += 1; cout << setprecision(9) << f << ' ' << 1.1f * 1.1f << ' ' << (float)0.1 << ' ' << 1.0f / 3 << ' ' << static_cast<float>(1) / 7 << '\n';
    int x = 5; x += x++ * 2; cout << x << ' '; x = x-- - --x; cout << (x == 2 || x == 1 || x == 0) << ' ' << (x, 7) << ' ' << (3 > 2 > 1) << ' ' << !!5 << '\n';
    long long fact = 1; for (int i = 2; i <= 20; ++i) fact *= i; cout << fact << ' ' << (unsigned long long)-1 << ' ' << LLONG_MAX << ' ' << (int)3000000000u << ' ' << (short)70000 << ' ' << (unsigned char)300 + 0 << '\n';
}
