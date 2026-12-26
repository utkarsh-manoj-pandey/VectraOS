// std::any, std::function and their exceptions
#include <any>
#include <functional>
#include <iostream>
#include <string>
template <class... T> void print(const T&... x) { ((std::cout << x << ' '), ...); std::cout << '\n'; }
int main() {
    std::any a = 5; print(std::any_cast<int>(a), a.has_value(), a.type() == typeid(int)); a = std::string("any"); print(std::any_cast<std::string>(a));
    try { std::any_cast<int>(a); } catch (const std::bad_any_cast& e) { print(e.what()); }
    std::function<int(int)> fact = [&](int n) { return n < 2 ? 1 : n * fact(n - 1); };
    print(fact(10));
}
