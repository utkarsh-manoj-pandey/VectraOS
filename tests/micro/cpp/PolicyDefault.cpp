// A policy class as default argument
#include <iostream>
template <class T> struct NoCheck { static void check(T) { std::cout << "no "; } };
template <class T, template <class> class Check = NoCheck> struct Safe : Check<T> { T last{}; T get(T x) { this->check(x); return last = x; } };
int main() {
    Safe<int> s; std::cout << s.get(-1);
}
