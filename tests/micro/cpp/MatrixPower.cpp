// A constexpr matrix with a call operator
#include <iostream>
#include <array>
using namespace std;
template <typename T, size_t N> struct M {
    array<array<T, N>, N> m{};
    constexpr M() = default;
    constexpr T& operator()(size_t i, size_t j) { return m[i][j]; }
    constexpr const T& operator()(size_t i, size_t j) const { return m[i][j]; }
    constexpr M operator*(const M &o) const { M r; for (size_t i = 0; i < N; ++i) for (size_t j = 0; j < N; ++j) for (size_t k = 0; k < N; ++k) r(i, j) += (*this)(i, k) * o(k, j); return r; }
};
template <typename T, size_t N>
constexpr M<T, N> pow(M<T, N> b, unsigned e) {
    M<T, N> r; r(0, 0) = r(1, 1) = 1;
    for (; e; e >>= 1, b = b * b) { cout << e << ' '; if (e > 100) break; if (e & 1) r = r * b; }
    return r;
}
int main() {
    M<int, 2> a; a(0, 0) = a(0, 1) = a(1, 0) = 1;
    cout << pow(a, 10)(0, 1) << endl;
}
