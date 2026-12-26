// Numbers with 128 bits
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>
using u128 = unsigned __int128;
typedef __int128 lll;
std::string str(__int128 x) { if (x < 0) return "-" + str(-x); std::string s; do s = char('0' + int(x % 10)) + s, x /= 10; while (x); return s; }
uint64_t mulmod(uint64_t a, uint64_t b, uint64_t m) { return (__uint128_t)a * b % m; }
uint64_t pw(uint64_t a, uint64_t e, uint64_t m) { uint64_t r = 1; while (e) { if (e & 1) r = mulmod(r, a, m); a = mulmod(a, a, m); e >>= 1; } return r; }
bool mr(uint64_t n) { if (n < 2) return false; for (uint64_t p : {2, 3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37}) { if (n % p == 0) return n == p; } uint64_t d = n - 1; int s = 0; while (!(d & 1)) d >>= 1, s++; for (uint64_t a : {2, 3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37}) { uint64_t x = pw(a, d, n); if (x == 1 || x == n - 1) continue; bool c = true; for (int i = 1; i < s && c; i++) { x = mulmod(x, x, n); if (x == n - 1) c = false; } if (c) return false; } return true; }
int main() {
    lll f = 1; for (int i = 1; i <= 30; i++) f *= i;
    std::cout << str(f) << ' ' << str(-f / 7) << ' ' << (f > 5) << (f == f) << (f < 0) << ' ' << (int)(f % 1000007) << ' ' << (double)f << '\n';
    u128 a = ~(u128)0; std::cout << (uint64_t)(a >> 64) << ' ' << (uint64_t)a << ' ' << str((lll)(a >> 1)) << ' ' << sizeof(a) << '\n';
    a = 5; a++; ++a; a += 10; a <<= 70; std::cout << str((lll)a) << ' ' << (long long)(a >> 68) << ' ' << bool(a) << !a << '\n';
    std::vector<__int128> v{1, 2, 3}; v.push_back((__int128)1 << 100); __int128 s = 0; for (auto x : v) s += x; std::cout << str(s) << ' ' << str(v[3] - 1) << '\n';
    std::cout << mr(1000000007) << mr(18446744073709551557ull) << mr(1000000007ull * 998244353) << mr(561) << '\n';
    struct P { __int128 x = 7; int y; } p{}; auto q = p; q.x *= 3; std::cout << (int)p.x << ' ' << (int)q.x << ' ' << (int)(p.x * 2 + q.x * 2.5) << '\n';
}
