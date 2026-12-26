// Operators outside of a class template
#include <array>
#include <iostream>
using namespace std;
template <typename T, size_t R, size_t C>
struct Matrix {
    array<array<T, C>, R> m{};
    constexpr T& operator()(size_t i, size_t j) { return m[i][j]; }
    constexpr const T& operator()(size_t i, size_t j) const { return m[i][j]; }
    constexpr Matrix<T, C, R> transposed() const { Matrix<T, C, R> r; for (size_t i = 0; i < R; ++i) for (size_t j = 0; j < C; ++j) r(j, i) = m[i][j]; return r; }
    constexpr T trace() const { static_assert(R == C, "square only"); T s{}; for (size_t i = 0; i < R; ++i) s += m[i][i]; return s; }
};
int main() {
    Matrix<int, 2, 3> a; a(0, 1) = 5;
    auto b = a.transposed();
    cout << b(1, 0) << endl;
    Matrix<int, 2, 2> c; c(0, 0) = 5; c(1, 1) = 6;
    cout << c.trace() << endl;
}
