// Member templates that deduce a number
#include <iostream>
#include <cstddef>
using namespace std;
template <typename T, size_t R, size_t C> struct M {
    T v = 1;
    template <size_t K> M<T, R, K> operator*(const M<T, C, K>& o) const { M<T, R, K> r; r.v = v * o.v * K; return r; }
    template <size_t K> M<T, R, K> mul(const M<T, C, K>& o) const { M<T, R, K> r; r.v = v * o.v * K; return r; }
};
template <typename T, size_t N> int f(M<T, N, N> b) { return b.mul(b).v; }
template <typename T, size_t N> int g(M<T, N, N> b) { return (b * b).v; }
template <typename T, size_t N> int h(M<T, N, N> b) { for (int i = 0; i < 2; i++, b = b * b) cout << i; return b.v; }
int main() {
    M<int, 2, 3> a; M<int, 3, 4> b; M<int, 2, 2> c;
    cout << a.mul(b).v << endl;
    cout << c.mul(c).v << endl;
    cout << (c * c).v << endl;
    cout << f(c) << endl;
    cout << g(c) << endl;
    cout << h(c) << endl;
}
