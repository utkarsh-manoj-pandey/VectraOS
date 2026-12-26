// Numbers deduced from the arguments of a class
#include <iostream>
#include <cstddef>
using namespace std;
template <typename T, size_t R, size_t C> struct M {
    T v = 1;
    template <size_t K> int one(const M<T, C, K>& o) const { return K; }
    template <size_t K> int two(const M<T, R, K>& o) const { return K; }
    template <size_t K> int three(const M<T, C, K>& o) const { M<T, R, K> r; return r.v + K; }
    template <size_t Q> M<T, R, Q> four(const M<T, C, Q>& o) const { M<T, R, Q> r; r.v = Q; return r; }
};
int main() {
    M<int, 2, 3> a; M<int, 3, 4> b; M<int, 2, 2> c;
    cout << a.one(b) << endl;
    cout << a.two(c) << endl;
    cout << a.three(b) << endl;
    cout << a.four(b).v << endl;
}
