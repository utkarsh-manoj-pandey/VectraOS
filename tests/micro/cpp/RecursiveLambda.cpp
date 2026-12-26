// A lambda that calls itself through std::function
#include <functional>
#include <iostream>
template <class... T> void print(const T&... x) { ((std::cout << x << ' '), ...); std::cout << '\n'; }
int main() {
    try { throw std::runtime_error("x"); } catch (const std::exception& e) { print(e.what()); }
    std::function<int(int)> fact = [&](int n) { return n < 2 ? 1 : n * fact(n - 1); };
    print(fact(10));
}
