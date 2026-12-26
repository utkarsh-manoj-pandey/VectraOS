// A policy class as argument
#include <iostream>
template <class T> struct PosCheck { static void check(T x) { if (x < 0) std::cout << "neg "; } };
template <class T, template <class> class Check> struct Safe : Check<T> { T last{}; T get(T x) { Check<T>::check(x); return last = x; } };
int main() {
    Safe<int, PosCheck> s; std::cout << s.get(-1);
}
