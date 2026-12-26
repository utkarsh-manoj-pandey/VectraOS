// const and constexpr members of a matrix
#include <iostream>
#include <array>
using namespace std;
template <typename T, size_t R, size_t C>
struct Matrix {
    array<array<T, C>, R> m{};
    constexpr T& operator()(size_t i, size_t j) { return m[i][j]; }
    constexpr const T& operator()(size_t i, size_t j) const { return m[i][j]; }
    constexpr bool operator==(const Matrix&) const = default;
    constexpr Matrix& operator*=(T k) { for (auto& r : m) for (auto& x : r) x *= k; return *this; }
    template <size_t K>
    constexpr Matrix<T, R, K> operator*(const Matrix<T, C, K>& o) const {
        Matrix<T, R, K> r;
        for (size_t i = 0; i < R; ++i) for (size_t j = 0; j < K; ++j) for (size_t k = 0; k < C; ++k) r(i, j) += (*this)(i, k) * o(k, j);
        return r;
    }
    friend ostream& operator<<(ostream& os, const Matrix& a) {
        for (const auto& r : a.m) { os << '['; for (size_t j = 0; j < C; ++j) os << r[j] << (j + 1 < C ? "," : ""); os << " ]\n"; }
        return os;
    }
};
int main() {
    Matrix<int, 2, 3> a; a(0, 1) = 5;
    Matrix<int, 3, 2> b; b(1, 1) = 5;
    cout << a << endl;
    cout << a * b << endl;
    a *= 2;
    cout << a << (a == a) << endl;
}
