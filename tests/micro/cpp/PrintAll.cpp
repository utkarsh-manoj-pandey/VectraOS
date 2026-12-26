// Packs of printable things
#include <iostream>
#include <concepts>
#include <string>
template <typename T> concept Printable = requires(std::ostream& os, T x) { { os << x } -> std::same_as<std::ostream&>; };
template <typename... Args> void print1(const Args&... args) { ((std::cout << args << ' '), ...); std::cout << '\n'; }
template <Printable... Args> void print2(const Args&... args) { ((std::cout << args << ' '), ...); std::cout << '\n'; }
template <typename... Args> void print(const Args&... args) { ((std::cout << args << ' '), ...); std::cout << '\n'; }
int main() {
    print1(1, "two", 3.5);
    print2(1, "two", 3.5);
    print(1, "two", 3.5);
}
