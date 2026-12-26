// Tuples, their sizes and their elements
#include <any>
#include <iostream>
#include <string>
#include <tuple>
template <class... T> void print(const T&... x) { ((std::cout << x << ' '), ...); std::cout << '\n'; }
int main() {
    std::tuple t{1, 2.5, std::string("x")};
    print(std::tuple_size_v<decltype(t)>);
    print(std::tuple_size<std::tuple<int, int>>::value, std::tuple_size_v<std::pair<int, int>>, std::tuple_size_v<std::array<int, 4>>);
    std::any a = std::string("q");
    try { std::any_cast<int>(a); } catch (const std::bad_any_cast& e) { print(e.what()); }
}
