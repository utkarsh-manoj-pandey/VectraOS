// Matrices whose sizes are template arguments
#include <iostream>
#include <array>
#include <complex>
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
};
template <typename T, size_t N>
constexpr Matrix<T, N, N> pow(Matrix<T, N, N> b, unsigned e) {
    auto r = Matrix<T, N, N>::identity();
    cout << "e " << e << endl;
    for (; e; e >>= 1, b = b * b) { cout << e << ' ' << endl; if (e & 1) r = r * b; }
    return r;
}
int main() {
    cout << pow(Matrix<long long, 2, 2>{{1, 1}, {1, 0}}, 40)(0, 1) << endl;
}
