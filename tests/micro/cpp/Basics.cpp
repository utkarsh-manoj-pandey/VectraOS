// Types, loops, functions, references, pointers, arrays
#include <iostream>
#include <string>
#include <iomanip>
#include <cmath>
#include <climits>
using namespace std;

int factorial(int n) { return n <= 1 ? 1 : n * factorial(n - 1); }
long long power(long long b, int e) { long long r = 1; while (e-- > 0) r *= b; return r; }
void swapInts(int &a, int &b) { int t = a; a = b; b = t; }
void inc(int *p) { ++*p; }
int add(int a, int b = 10) { return a + b; }
double add(double a, double b) { return a + b; }
string add(const string &a, const string &b) { return a + b; }
enum Color { RED, GREEN = 5, BLUE };
enum class Dir { Up, Down, Left, Right };
const char *name(Dir d) {
    switch (d) {
    case Dir::Up: return "up";
    case Dir::Down: return "down";
    default: return "side";
    }
}
int counter() { static int n = 0; return ++n; }
int global = 7;
namespace geo { const double PI = 3.14159; double area(double r) { return PI * r * r; } namespace inner { int x = 3; } }
int main() {
    int a = 5, b = 3;
    cout << a + b << ' ' << a - b << ' ' << a * b << ' ' << a / b << ' ' << a % b << endl;
    cout << -7 / 2 << ' ' << -7 % 3 << ' ' << (7 >> 1) << ' ' << (1 << 10) << ' ' << (5 & 3) << ' ' << (5 | 3) << ' ' << (5 ^ 3) << ' ' << ~5 << endl;
    cout << 10.0 / 3 << ' ' << 1e10 << ' ' << 1e-5 << ' ' << 0.1f << ' ' << 100000.0 << ' ' << 1000000.0 << ' ' << 1.0 << endl;
    cout << fixed << setprecision(3) << 3.14159265 << ' ' << 2.0 << endl;
    cout.unsetf(ios::fixed);
    cout << setprecision(6);
    cout << setw(8) << 42 << '|' << left << setw(8) << 42 << '|' << right << setfill('*') << setw(8) << "abc" << '|' << setfill(' ') << endl;
    cout << hex << 255 << ' ' << oct << 8 << ' ' << dec << 255 << ' ' << showbase << hex << 255 << dec << noshowbase << endl;
    cout << boolalpha << true << ' ' << false << noboolalpha << ' ' << true << endl;
    cout << factorial(10) << ' ' << power(2, 40) << endl;
    swapInts(a, b);
    inc(&a);
    cout << a << ' ' << b << ' ' << add(1) << ' ' << add(1, 2) << ' ' << add(1.5, 2.25) << ' ' << add("x", "y") << endl;
    cout << RED << ' ' << GREEN << ' ' << BLUE << ' ' << name(Dir::Up) << name(Dir::Left) << ' ' << static_cast<int>(Dir::Right) << endl;
    counter(); counter();
    cout << counter() << ' ' << ::global << ' ' << geo::area(2) << ' ' << geo::inner::x << endl;
    unsigned u = 0; u--;
    cout << u << ' ' << INT_MAX << ' ' << INT_MIN << ' ' << LLONG_MAX << ' ' << sizeof(int) << sizeof(long) << sizeof(char) << sizeof(double) << endl;
    char c = 'A'; c++;
    cout << c << ' ' << (int)c << ' ' << char(c + 1) << ' ' << c + 1 << endl;
    int arr[5] = {1, 2, 3}, sum = 0;
    for (int i = 0; i < 5; i++) sum += arr[i];
    for (int &x : arr) x *= 2;
    cout << sum << ' ' << arr[2] << ' ' << sizeof(arr) / sizeof(arr[0]) << endl;
    int m[2][3] = {{1, 2, 3}, {4, 5, 6}};
    for (auto &row : m) { for (int x : row) cout << x << ' '; cout << '\n'; }
    int *p = arr; p += 2; cout << *p << ' ' << p[1] << ' ' << (p - arr) << ' ' << *(p - 1) << endl;
    int i = 0;
    do { if (i == 3) { i++; continue; } if (i > 5) break; cout << i++ << ','; } while (true);
    cout << endl;
    for (int x = 0, y = 10; x < y; x += 3, y--) cout << x << ':' << y << ' ';
    cout << endl;
    string s = "Hello"; s += ", World"; s[0] = 'J';
    cout << s << ' ' << s.length() << ' ' << s.substr(7) << ' ' << s.find("World") << ' ' << (s.find("xyz") == string::npos) << ' ' << s.substr(0, 4) + "!" << endl;
    cout << sqrt(2.0) << ' ' << pow(2, 10) << ' ' << abs(-5) << ' ' << fabs(-2.5) << ' ' << floor(2.7) << ' ' << ceil(2.1) << ' ' << round(2.5) << ' ' << max(3, 7) << ' ' << min(3, 7) << endl;
    auto f = [&](int x) { return x + a; };
    cout << f(10) << ' ' << [](int x, int y) { return x * y; }(6, 7) << endl;
    goto end;
    cout << "never" << endl;
end:
    cout << (a > b ? "a" : "b") << endl;
    int x = 5; x <<= 2; x |= 1; x ^= 3; x %= 13; cout << x << endl;
    long double ld = 1.5L; float fl = 2.5f; cout << ld + fl << ' ' << 7 / 2.0 << ' ' << (float)1 / 3 << ' ' << 1.0 / 3 << endl;
    return 0;
}
