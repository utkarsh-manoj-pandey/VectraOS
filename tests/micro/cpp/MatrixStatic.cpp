// Static member functions of a class template
#include <array>
#include <iostream>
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
    constexpr T& operator()(size_t i, size_t j) { return m[i][j]; }
    constexpr const T& operator()(size_t i, size_t j) const { return m[i][j]; }
};
int main() {
    Matrix<int, 2, 3> a{{1, 2, 3}, {4, 5, 6}};
    cout << a(1, 2) << endl;
    constexpr Matrix<int, 2, 3> b{{1, 2, 3}, {4, 5, 6}};
    cout << b(1, 2) << endl;
}
