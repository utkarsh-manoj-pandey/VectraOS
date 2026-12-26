// Matrices of numbers: products, inverse, determinants
#include <array>
#include <cmath>
#include <complex>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <random>
#include <type_traits>
#include <vector>
using namespace std;

template <typename T, size_t R, size_t C>
class Matrix {
    array<array<T, C>, R> m{};
public:
    constexpr Matrix() = default;
    constexpr Matrix(initializer_list<initializer_list<T>> l) {
        size_t i = 0;
        for (auto& row : l) { size_t j = 0; for (auto& x : row) m[i][j++] = x; ++i; }
    }
    static constexpr Matrix identity() requires (R == C) { Matrix r; for (size_t i = 0; i < R; ++i) r(i, i) = T{1}; return r; }
    constexpr T& operator()(size_t i, size_t j) { return m[i][j]; }
    constexpr const T& operator()(size_t i, size_t j) const { return m[i][j]; }
    template <size_t K>
    constexpr Matrix<T, R, K> operator*(const Matrix<T, C, K>& o) const {
        Matrix<T, R, K> r;
        for (size_t i = 0; i < R; ++i) for (size_t j = 0; j < K; ++j) for (size_t k = 0; k < C; ++k) r(i, j) += (*this)(i, k) * o(k, j);
        return r;
    }
    constexpr Matrix operator+(const Matrix& o) const { Matrix r = *this; for (size_t i = 0; i < R; ++i) for (size_t j = 0; j < C; ++j) r(i, j) += o(i, j); return r; }
    constexpr Matrix& operator*=(T k) { for (auto& r : m) for (auto& x : r) x *= k; return *this; }
    constexpr Matrix<T, C, R> transposed() const { Matrix<T, C, R> r; for (size_t i = 0; i < R; ++i) for (size_t j = 0; j < C; ++j) r(j, i) = m[i][j]; return r; }
    constexpr T trace() const { static_assert(R == C, "square only"); T s{}; for (size_t i = 0; i < R; ++i) s += m[i][i]; return s; }
    constexpr bool operator==(const Matrix&) const = default;
    friend ostream& operator<<(ostream& os, const Matrix& a) {
        for (const auto& r : a.m) { os << '['; for (size_t j = 0; j < C; ++j) os << setw(6) << r[j] << (j + 1 < C ? "," : ""); os << " ]\n"; }
        return os;
    }
};
template <typename T, size_t N>
constexpr Matrix<T, N, N> pow(Matrix<T, N, N> b, unsigned e) {
    auto r = Matrix<T, N, N>::identity();
    for (; e; e >>= 1, b = b * b) if (e & 1) r = r * b;
    return r;
}
vector<vector<double>> inverse(vector<vector<double>> a) {
    const int n = a.size();
    for (int i = 0; i < n; ++i) { a[i].resize(2 * n); a[i][n + i] = 1; }
    for (int c = 0; c < n; ++c) {
        int p = c;
        for (int r = c + 1; r < n; ++r) if (abs(a[r][c]) > abs(a[p][c])) p = r;
        if (abs(a[p][c]) < 1e-12) throw runtime_error("singular");
        swap(a[p], a[c]);
        double d = a[c][c];
        for (double& x : a[c]) x /= d;
        for (int r = 0; r < n; ++r) if (r != c) { double f = a[r][c]; for (int k = 0; k < 2 * n; ++k) a[r][k] -= f * a[c][k]; }
    }
    for (auto& r : a) r.erase(r.begin(), r.begin() + n);
    return a;
}
template <class T> concept Number = is_arithmetic_v<T>;
template <Number T> struct Vec3 {
    T x, y, z;
    auto operator<=>(const Vec3&) const = default;
    template <Number U> auto operator+(const Vec3<U>& o) const -> Vec3<common_type_t<T, U>> { return {x + o.x, y + o.y, z + o.z}; }
    friend Vec3 operator*(T k, const Vec3& v) { return {k * v.x, k * v.y, k * v.z}; }
    T dot(const Vec3& o) const { return x * o.x + y * o.y + z * o.z; }
    Vec3 cross(const Vec3& o) const { return {y * o.z - z * o.y, z * o.x - x * o.z, x * o.y - y * o.x}; }
    double length() const { return sqrt(static_cast<double>(dot(*this))); }
};
template <Number T> ostream& operator<<(ostream& os, const Vec3<T>& v) { return os << '<' << v.x << ' ' << v.y << ' ' << v.z << '>'; }

int main() {
    constexpr Matrix<int, 2, 3> a{{1, 2, 3}, {4, 5, 6}};
    constexpr auto b = a.transposed();
    static_assert(b(2, 1) == 6);
    cout << a * b << b * a << (a * b).trace() << '\n';
    constexpr auto fib = pow(Matrix<long long, 2, 2>{{1, 1}, {1, 0}}, 40);
    cout << fib(0, 1) << '\n';
    Matrix<double, 2, 2> d{{1.5, 2}, {0, -1}};
    d *= 2;
    cout << fixed << setprecision(2) << d + d << defaultfloat << (d == d) << '\n';
    try {
        for (auto& r : inverse({{4, 7, 2}, {2, 6, 1}, {1, 1, 9}})) { for (double x : r) cout << fixed << setprecision(4) << setw(9) << x; cout << '\n'; }
        inverse({{1, 2}, {2, 4}});
    } catch (const runtime_error& e) { cout << e.what() << '\n'; }
    cout << defaultfloat << setprecision(6);
    Vec3<int> u{1, 2, 3}, v{4, 5, 6};
    cout << u + v << u.cross(v) << u.dot(v) << ' ' << u.length() << ' ' << u + Vec3<double>{.5, .5, .5} << 3 * u << (u < v) << '\n';
    complex<double> z(3, 4), w = polar(2.0, M_PI / 2);
    cout << z << ' ' << abs(z) << ' ' << norm(z) << ' ' << conj(z) << ' ' << z * z << ' ' << z / complex<double>(1, 1) << ' ' << z + 1.0 << ' ' << real(w) + 0 << ' ' << w.imag() << ' ' << arg(complex<double>(0, 1)) << '\n';
    cout << exp(complex<double>(0, M_PI)).real() << ' ' << sqrt(complex<double>(-4, 0)) << ' ' << (z == conj(conj(z))) << ' ' << pow(complex<double>(1, 1), 2).imag() << '\n';
    vector<double> xs(10); iota(xs.begin(), xs.end(), 1);
    double mean = accumulate(xs.begin(), xs.end(), 0.0) / xs.size();
    double var = transform_reduce(xs.begin(), xs.end(), 0.0, plus<>{}, [&](double x) { return (x - mean) * (x - mean); }) / (xs.size() - 1);
    cout << mean << ' ' << var << ' ' << sqrt(var) << ' ' << inner_product(xs.begin(), xs.end(), xs.rbegin(), 0.0) << ' ' << hypot(3, 4) << ' ' << gcd(84, 36) << ' ' << lcm(4, 6) << ' ' << midpoint(3, 8) << ' ' << lerp(1.0, 5.0, 0.25) << '\n';
}
